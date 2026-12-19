//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/files.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/codec/bmp.h>
#include <sgcl/codec/decode.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/exr.h>
#include <sgcl/codec/files.h>
#include <sgcl/codec/gif.h>
#include <sgcl/codec/hdr.h>
#include <sgcl/codec/heif.h>
#include <sgcl/codec/ico.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/jpeg.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/png.h>
#include <sgcl/codec/pnm.h>
#include <sgcl/codec/qoi.h>
#include <sgcl/codec/tiff.h>
#include <sgcl/codec/webp.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/save_file.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::codec {
    namespace detail {
        SaveFormat save_format(string_view path, std::string& extension) noexcept {
            const std::string_view p = path;
            const size_t dot = p.rfind('.');
            const size_t slash = p.find_last_of("/\\");
            if (dot == std::string::npos || (slash != std::string::npos && slash > dot)) {
                extension.clear();
                return SaveFormat::unknown;
            }
            extension = p.substr(dot + 1);
            for (char& c : extension) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c - 'A' + 'a');
                }
            }
            if (extension == "png") {
                return SaveFormat::png;
            }
            if (extension == "jpg" || extension == "jpeg") {
                return SaveFormat::jpeg;
            }
            if (extension == "gif") {
                return SaveFormat::gif;
            }
            if (extension == "webp") {
                return SaveFormat::webp;
            }
            struct Named {
                const char* name;
                SaveFormat format;
            };
            static constexpr Named more[] = {{"bmp", SaveFormat::bmp}, {"tif", SaveFormat::tiff}, {"tiff", SaveFormat::tiff}, {"ico", SaveFormat::ico},
                                             {"cur", SaveFormat::cur}, {"qoi", SaveFormat::qoi}, {"pbm", SaveFormat::pbm}, {"pgm", SaveFormat::pgm},
                                             {"ppm", SaveFormat::ppm}, {"pam", SaveFormat::pam}, {"pnm", SaveFormat::pnm}, {"pfm", SaveFormat::pfm},
                                             {"hdr", SaveFormat::hdr}, {"pic", SaveFormat::hdr}, {"exr", SaveFormat::exr}};
            for (const Named& m : more) {
                if (extension == m.name) {
                    return m.format;
                }
            }
            if (extension == "heic" || extension == "heif") {
                return SaveFormat::heif;
            }
            if (extension == "avif" || extension == "jxl") {
                return SaveFormat::unwritten;
            }
            return SaveFormat::unknown;
        }

        auto PartFile::done() noexcept -> expected<void, error> {
            auto closed = _file->close();
            _file.reset();
            if (!closed) {
                return unexpected(error(closed.error(), 0));
            }
            if (!_temp.commit()) {
                return unexpected(error(io::last_error("rename", _path), 0));
            }
            return {};
        }

        expected<void, error> save(const image& im, string_view path, const save_options& o) {
            std::string extension;
            const SaveFormat f = save_format(path, extension);
            // the extension is the program's path's: into the message through
            // escape_controls, which writes as \xHH what a terminal or a log
            // would act on and the bytes that are not UTF-8 (RULES 4 "Errors")
            if (f == SaveFormat::unwritten) {
                std::string m = "codec: .";
                sgcl::detail::append_escaped_controls(m, extension);
                m += " is read, not written (no encoder)";
                return unexpected(error(errc::unsupported, 0, string(m)));
            }
            if (f == SaveFormat::unknown) {
                if (extension.empty()) {
                    return unexpected(error(errc::unsupported, 0,
                                            string("codec: a path with no extension (.png, .jpg, .jpeg, .gif, .webp, .heic, .heif, .bmp, .tiff, .ico, .qoi, .pnm...)")));
                }
                std::string m = "codec: .";
                sgcl::detail::append_escaped_controls(m, extension);
                m += " is no format the module writes";
                return unexpected(error(errc::unsupported, 0, string(m)));
            }
            PartFile part(path);
            if (auto c = part.create(); !c) {
                return c;
            }
            const io::writer out(part.file());
            expected<void, error> written;
            switch (f) {
                case SaveFormat::png:
                    written = png::encode(im, out, png::options{.level = o.level});
                    break;
                case SaveFormat::jpeg:
                    written = jpeg::encode(im, out, jpeg::options{.quality = o.quality, .subsampling = o.subsampling});
                    break;
                case SaveFormat::gif:
                    written = gif::encode(im, out);
                    break;
                case SaveFormat::webp:
                    written = webp::encode(im, out, webp::options{.lossless = o.lossless, .quality = o.quality});
                    break;
                case SaveFormat::bmp:
                    written = bmp::encode(im, out);
                    break;
                case SaveFormat::tiff:
                    written = tiff::encode(im, out);
                    break;
                case SaveFormat::ico:
                case SaveFormat::cur:
                    written = ico::encode(im, out, ico::options{.cursor = f == SaveFormat::cur});
                    break;
                case SaveFormat::qoi:
                    written = qoi::encode(im, out);
                    break;
                case SaveFormat::hdr:
                    written = hdr::encode(im, out);
                    break;
                case SaveFormat::exr:
                    written = exr::encode(im, out);
                    break;
                case SaveFormat::pfm:
                    written = pnm::encode(im, out, pnm::options{.kind = pnm::kind::pfm});
                    break;
                case SaveFormat::pbm:
                case SaveFormat::pgm:
                case SaveFormat::ppm:
                case SaveFormat::pam:
                case SaveFormat::pnm: {
                    const pnm::kind k = f == SaveFormat::pbm ? pnm::kind::pbm : f == SaveFormat::pgm ? pnm::kind::pgm : f == SaveFormat::ppm ? pnm::kind::ppm
                                        : f == SaveFormat::pam                                       ? pnm::kind::pam
                                                                                                     : pnm::kind::automatic;
                    written = pnm::encode(im, out, pnm::options{.kind = k});
                    break;
                }
                default:
                    written = heif::encode(im, out, heif::options{.quality = o.quality});
                    break;
            }
            if (!written) {
                return written;
            }
            return part.done();
        }
    }
}

namespace sgcl::inline v1::codec {
    expected<image, error> load(string_view path, const decode_options& o) {
        auto bytes = io::read_file(path);
        if (!bytes) {
            return unexpected(error(bytes.error(), 0));
        }
        return decode(bytes->as_slice(), o);
    }
}

namespace sgcl::inline v1::codec {
    async::task<expected<image, error>> async_load(const string& path, const decode_options& o) noexcept {
        return detail::load_task(path, o);
    }
}

namespace sgcl::inline v1::codec {
    expected<void, error> save(const image& im, string_view path, const save_options& o) {
        return detail::save(im, path, o);
    }
}

namespace sgcl::inline v1::codec {
    async::task<expected<void, error>> async_save(const image& im, const string& path, const save_options& o) noexcept {
        return detail::save_task(im, path, o);
    }
}

namespace sgcl::inline v1::codec {
    expected<void, error> image::save(string_view path) const {
        return detail::save(*this, path, save_options{});
    }

    expected<void, error> image::save(string_view path, const save_options& o) const {
        return detail::save(*this, path, o);
    }

    async::task<expected<void, error>> image::async_save(const string& path) const noexcept {
        return detail::save_task(*this, path, save_options{});
    }

    async::task<expected<void, error>> image::async_save(const string& path, const save_options& o) const noexcept {
        return detail::save_task(*this, path, o);
    }
}
