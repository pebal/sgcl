//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of decrypt_package and encrypt_package (sgcl/office/sheets.h),
// and the ODS reader's view of a per-entry encrypted package's parts
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/compress/flate.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/encoding/compound_file.h>
#include <src/office/detail/odf_package.h>
#include <src/office/detail/package.h>
#include <src/office/detail/package_crypto.h>
#include <src/compress/zip_state.h>
#include <src/office/sheets_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office {
    namespace detail {
        expected<size_t, io::error> BytesReader::read(span<byte> b) {
            size_t n = std::min(b.size(), _data.size() - _at);
            if (n) {
                sgcl::detail::copy_bytes(b.data(), _data.data() + _at, n);
                _at += n;
            }
            return n;
        }

        expected<optional<PartStream>, error> open_book_part(const BookData& b, std::string_view name) {
            const auto& parts = b.odf_parts;
            auto it = std::lower_bound(parts.begin(), parts.end(), name, [](const OdfDecrypted::Part& p, std::string_view n) {
                return std::string_view(p.name) < n;
            });
            if (it == parts.end() || it->name != name) {
                return open_part(*b.zip, b.limits, name);
            }
            // the part's deflated bytes inflated as they are read, bounded as
            // a zip entry's: max_part_bytes, max_ratio
            tracked_ptr<detail::BytesReader> source = make_tracked<BytesReader>(it->deflated);
            compress::flate::reader inflate{io::reader(source)};   // a handle: the value binds its state (DESIGN 872)
            PartStream s;
            s.guard = make_tracked<BoundedReader>(io::reader(inflate), part_bound(it->deflated.size(), false, b.limits));
            s.in = io::reader(s.guard);
            return optional<PartStream>(std::move(s));
        }
    }

    namespace {
        constexpr uint64_t MaxPackage = uint64_t(2) << 30;   // what sheet_read_options::max_part_bytes allows by default

        bool is_cfb(span<const byte> d) noexcept {
            static const uint8_t Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
            return d.size() >= 8 && std::equal(Magic, Magic + 8, reinterpret_cast<const uint8_t*>(d.data()));
        }

        error cfb_failure(const encoding::error& e) {
            auto why = e.code() == encoding::errc::io ? error::reason::io
                     : e.code() == encoding::errc::limit_exceeded ? error::reason::limit_exceeded
                                                                   : error::reason::corrupt;
            return detail::make_error(why, {}, {}, e.message().as_string_view());
        }

        // A per-entry encrypted package with its entries decrypted: a plain
        // package of the same entries (deflated again, each with its time,
        // mode and comment: what the file would be had it been saved
        // without a password, never the clock's time, so two calls on the
        // same bytes give the same bytes; detail::as_in_file, DESIGN 1111),
        // its manifest without encryption data
        expected<vector<byte>, error> rebuilt(const compress::zip::archive& z, const std::vector<detail::OdfEntry>& manifest, const detail::OdfDecrypted& d,
                                              const detail::PartLimits& pl) {
            auto mime = detail::odf_mimetype(z, pl);
            if (!mime) {
                return unexpected<error>(mime.error());
            }
            tracked_ptr<detail::VectorSink> sink = make_tracked<detail::VectorSink>(0);
            compress::zip::options zo;
            zo.method = compress::zip::method::deflate;
            compress::zip::writer w(io::writer(sink), zo);
            auto fail = [](std::string_view part, const compress::error& e) {
                return unexpected<error>(detail::make_error(error::reason::io, part, {}, e.message().as_string_view()));
            };
            // the two entries written anew keep the file's entries' times too;
            // an entry the new package writes that the zip writer cannot take
            // as it is (detail::odf_rewritable: a name or comment that is not
            // UTF-8 under the UTF-8 flag, a name that leaves the package: the
            // zip's own damage, corrupt; a name or comment past 65535 bytes as
            // read, unsupported) is refused here, before anything is written
            // and before the writer would refuse it as its own failure (io)
            compress::zip::entry mime_in, manifest_in;
            mime_in.name = string("mimetype");
            manifest_in.name = string("META-INF/manifest.xml");
            for (const auto& e : z.entries()) {
                std::string_view name = e.name.as_string_view();
                if (!e.is_directory()) {
                    if (auto r = detail::odf_rewritable(e); !r) {
                        return unexpected<error>(r.error());
                    }
                }
                if (name == "mimetype") {
                    mime_in = e;
                } else if (name == "META-INF/manifest.xml") {
                    manifest_in = e;
                }
            }
            if (!mime->empty()) {
                const compress::zip::entry e = detail::as_in_file(mime_in, compress::zip::method::store);
                if (auto r = compress::zip::detail::WriterAccess::add_stored(w, e, span<const byte>(reinterpret_cast<const byte*>(mime->data()), mime->size())); !r) {
                    return fail("mimetype", r.error());
                }
            }
            for (const auto& e : z.entries()) {
                std::string_view name = e.name.as_string_view();
                if (name == "mimetype" || name == "META-INF/manifest.xml" || e.is_directory()) {
                    continue;
                }
                auto it = std::lower_bound(d.parts.begin(), d.parts.end(), name, [](const detail::OdfDecrypted::Part& p, std::string_view n) {
                    return std::string_view(p.name) < n;
                });
                if (it != d.parts.end() && it->name == name) {
                    if (it->inflated) {
                        // bytes no tag authenticated (CBC): inflated exactly at their decryption, every
                        // failure of them the one answer there (pitfall 32; review R1)
                        if (auto r = compress::zip::detail::WriterAccess::add(w, detail::as_in_file(e, zo.method), it->plain.as_slice()); !r) {
                            return fail(name, r.error());
                        }
                        continue;
                    }
                    compress::limits lim;
                    lim.max_size = detail::part_bound(it->deflated.size(), false, pl);
                    auto plain = compress::flate::decompress(it->deflated.as_slice(), lim);
                    if (!plain) {
                        auto why = plain.error().code() == compress::errc::too_large ? error::reason::limit_exceeded : error::reason::corrupt;
                        return unexpected<error>(detail::make_error(why, name, {}, plain.error().message().as_string_view()));
                    }
                    if (auto r = compress::zip::detail::WriterAccess::add(w, detail::as_in_file(e, zo.method), plain->as_slice()); !r) {
                        return fail(name, r.error());
                    }
                    continue;
                }
                // an entry the package keeps plain: within the bound of every part (max_part_bytes, max_ratio)
                compress::limits lim;
                lim.max_size = detail::part_bound(e.compressed_size, e.method == compress::zip::method::store, pl);
                auto data = z.read(e, lim);
                if (!data) {
                    auto why = data.error().code() == compress::errc::too_large ? error::reason::limit_exceeded : error::reason::corrupt;
                    return unexpected<error>(detail::make_error(why, name, {}, data.error().message().as_string_view()));
                }
                if (auto r = compress::zip::detail::WriterAccess::add(w, detail::as_in_file(e, zo.method), data->as_slice()); !r) {
                    return fail(name, r.error());
                }
            }
            std::vector<std::pair<std::string, std::string>> files;
            for (const auto& e : manifest) {
                if (e.path != "/") {
                    files.push_back({e.path, e.media_type});
                }
            }
            std::string m = detail::odf_manifest_xml(*mime, files);
            if (auto r = compress::zip::detail::WriterAccess::add(w, detail::as_in_file(manifest_in, zo.method), span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size())); !r) {
                return fail("META-INF/manifest.xml", r.error());
            }
            if (auto c = w.close(); !c) {
                return fail({}, c.error());
            }
            return std::move(sink->data);
        }
    }

    expected<vector<byte>, error> decrypt_package(span<const byte> file, const crypto::secret_text& password, const password_limits& l) {
        vector<byte> copy(from_range, file);
        return detail::decrypt_package(copy.as_slice(), password, l);
    }

    expected<vector<byte>, error> encrypt_package(span<const byte> package, const crypto::secret_text& password, const workbook_write_options& o) {
        vector<byte> copy(from_range, package);
        return detail::encrypt_package(copy.as_slice(), password, o);
    }

    expected<vector<byte>, error> detail::decrypt_package(const slice<const byte>& file, const crypto::secret_text& password, const password_limits& l) {
        auto pw = detail::checked_password(password.as_span(), false);
        if (!pw) {
            return unexpected<error>(pw.error());
        }
        if (is_cfb(file)) {
            auto cfb = encoding::compound_file::read(file);
            if (!cfb) {
                return unexpected<error>(cfb_failure(cfb.error()));
            }
            if (!detail::ooxml_encrypted(*cfb)) {
                return unexpected<error>(detail::make_error(error::reason::unsupported, {}, {}, "a CFB container without EncryptionInfo: a legacy binary file, which is not read"));
            }
            return detail::ooxml_decrypt(*cfb, &*pw, l, MaxPackage);
        }
        auto z = compress::zip::archive::from(file);
        if (!z) {
            return unexpected<error>(detail::make_error(error::reason::not_recognized, {}, {}, z.error().message().as_string_view()));
        }
        detail::PartLimits pl;
        auto manifest = detail::odf_manifest(*z, pl);
        if (!manifest) {
            return unexpected<error>(manifest.error());
        }
        if (!detail::odf_any_encrypted(*manifest)) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a package that is not encrypted"));
        }
        auto d = detail::odf_open_encrypted(*z, file.size(), *manifest, pl, &*pw, l, true);
        if (!d) {
            return unexpected<error>(d.error());
        }
        if (d->whole) {
            return std::move(d->inner);
        }
        return rebuilt(*z, *manifest, *d, pl);
    }

    expected<vector<byte>, error> detail::encrypt_package(const slice<const byte>& package, const crypto::secret_text& password, const workbook_write_options& o) {
        auto pw = detail::checked_password(password.as_span(), true);
        if (!pw) {
            return unexpected<error>(pw.error());
        }
        if (o.spin_count < 1 || o.spin_count > 10'000'000) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a spin_count outside 1 to 10 000 000"));
        }
        auto z = compress::zip::archive::from(package);
        if (!z) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "not a zip package"));
        }
        if (detail::find_part(*z, "[Content_Types].xml")) {
            vector<byte> framed(8 + package.size());
            if (package.size()) {
                sgcl::detail::copy_bytes(framed.data() + 8, package.data(), package.size());
            }
            auto keys = detail::agile_keys(*pw, o.spin_count);
            return detail::agile_bytes(*keys, std::move(framed), package.size());
        }
        detail::PartLimits pl;
        auto mime = detail::odf_mimetype(*z, pl);
        if (!mime) {
            return unexpected<error>(mime.error());
        }
        if (mime->empty()) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "neither an OOXML package ([Content_Types].xml) nor an OpenDocument one (mimetype)"));
        }
        size_t parts = 0;
        for (const auto& e : z->entries()) {
            std::string_view n = e.name.as_string_view();
            if (n != "mimetype" && !e.is_directory() && n.rfind("META-INF/", 0) != 0) {
                ++parts;
            }
        }
        auto keys = detail::odf_write_keys(*pw, o.odf, o.spin_count, parts);
        tracked_ptr<detail::VectorSink> sink = make_tracked<detail::VectorSink>(0);
        if (auto r = detail::odf_encrypt(*keys, package, io::writer(sink)); !r) {
            return unexpected<error>(r.error());
        }
        return std::move(sink->data);
    }
}
