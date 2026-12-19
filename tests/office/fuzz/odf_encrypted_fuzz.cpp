//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenDocument encryption (ODF 1.3/1.4 Part 2, 3.4 and 4.4-4.16, and
// LibreOffice's whole-package form) on any bytes, with a fixed password and
// the key derivations held small (password_limits: 64 PBKDF2 rounds, Argon2id
// of 64 KiB, one pass, one lane). The first byte chooses: the input whole
// as the file; an encrypted ODS of ours (both forms, made once with those
// costs: the per-entry form by encrypt_package, the whole-package form
// assembled here with Argon2id's least costs) whose manifest is the input,
// or whose entries' bytes the input changes; or a sheet of the input's texts written with the password in
// the per-entry form (the whole package form's Argon2id costs the writer 64
// MiB a call) and read back: open(write(cells, pw), pw) == cells.
// When only the bytes of the per-entry form's AES-CBC entries changed,
// decrypt_package and from_bytes answer wrong_password naming the first
// changed entry of their plan (the manifest's order; from_bytes plans
// content.xml, styles.xml, meta.xml): nothing authenticates those bytes, so
// any other answer, or another entry named, tells the plaintext's structure
// (DESIGN 1012, review R1).
// Over any input (DESIGN 1148): no answer of decrypt_package, from_bytes or
// a sheet's rows is io: the file is bytes in memory and the plain package
// goes to memory, so nothing but the data can fail, and once the password
// is verified a failure is the data's (corrupt, unsupported, a limit), never
// the zip writer's refusal of what the file holds answered as io (DESIGN
// 1111 round 1). Every package the harness has the library write (the
// per-entry form by encrypt_package, the sheets written with the password,
// decrypt_package's plain package of the per-entry form) has its mimetype
// entry first, stored, with no extra field in its local header and its
// sizes there: the name at 30, the media type at 38 (ODF 1.3 Part 2, 3.3).
//
//   tests/fuzz/run.sh tests/office/fuzz/odf_encrypted_fuzz.cpp 300
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>
#include <tests/office/fuzz/sheet_check.h>
#include <src/office/detail/package_crypto.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    const std::string Password = "fuzz";

    crypto::secret_text pw() {
        return crypto::secret_text(string_view(Password));
    }

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    office::password_limits limits() {
        office::password_limits l;
        l.max_spin_count = 64;
        l.max_iterations = 64;
        l.max_argon2_memory_kib = 64;
        l.max_argon2_passes = 1;
        l.max_argon2_lanes = 1;
        return l;
    }

    // The PBKDF2 rounds a call ran: within its budget (re-review N1: never
    // more than the limit, whatever the declared sizes and the manifest's repeats)
    struct RoundsBound {
        uint64_t before = office::detail::pbkdf2_rounds();
        ~RoundsBound() {
            check(office::detail::pbkdf2_rounds() - before <= limits().max_iterations);
        }
    };

    // How many inputs reached the invariants below: an input whose CBC entries'
    // bytes alone changed, and one of them with two entries or more changed
    // (the review's shape), and the packages the library wrote for an input
    // whose mimetype entry was checked (the two start checks of the statics
    // not counted); a run of 1000 inputs or more missing any of them fails
    struct Reach {
        size_t inputs = 0;
        size_t one_answer = 0;
        size_t two_entries = 0;
        size_t mimetypes = 0;   // the inputs' packages of the library whose mimetype entry was checked
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    // No answer over bytes in memory is io (the header's invariant)
    void not_io(const office::error& e) {
        check(e.why() != office::error::reason::io);
    }

    // ODF 1.3 Part 2, 3.3, of a package the library wrote: when it has a
    // mimetype entry, that entry is the first, stored, with no data
    // descriptor and no extra field in its local header (APPNOTE 4.3.7:
    // the flags at 6, the method at 8, the sizes at 18 and 22, the name's
    // length at 26, the extra field's at 28), the name at 30, its data at 38
    // counted: an input's own check, not a start check of the statics (review D2)
    void check_mimetype(const slice<const std::byte>& file, bool counted = true) {
        auto z = compress::zip::archive::from(file);   // the package read where it lies: no copy beside the output
        check(z.has_value());
        auto e = z->find("mimetype");
        if (!e) {
            return;
        }
        auto data = z->read(*e);
        check(data.has_value());
        const auto* p = reinterpret_cast<const uint8_t*>(file.data());
        auto u16 = [&](size_t at) {
            return unsigned(p[at]) | unsigned(p[at + 1]) << 8;
        };
        auto u32 = [&](size_t at) {
            return uint32_t(u16(at)) | uint32_t(u16(at + 2)) << 16;
        };
        check(file.size() >= 38 + data->size());
        check(u32(0) == 0x04034B50 && (u16(6) & 8) == 0 && u16(8) == 0 && u16(26) == 8 && std::memcmp(p + 30, "mimetype", 8) == 0);
        check(u16(28) == 0 && u32(18) == data->size() && u32(22) == data->size());
        check(data->empty() || std::memcmp(p + 38, data->data(), data->size()) == 0);
        reach.mimetypes += counted;
    }

    // Whether decrypt_package may take the whole package form on the file,
    // which gives back the package it holds as it is (not written by the
    // library): the zip holds an "encrypted-package" entry
    bool may_be_whole(const slice<const std::byte>& file) {
        auto z = compress::zip::archive::from(file);
        return z && z->find("encrypted-package");
    }

    void opened(const slice<const std::byte>& file) {
        office::sheet_read_options o;
        o.password = pw();
        o.kdf = limits();
        o.max_cells = 1u << 12;
        o.max_part_bytes = 4u << 20;
        optional<office::workbook> held;
        {
            RoundsBound bound;
            auto b = office::workbook::from_bytes(file, o);
            if (b) {
                held = *b;
            } else {
                not_io(b.error());
            }
        }
        auto book = held;
        if (book) {
            for (size_t i = 0; i < book->sheet_count() && i < 4; ++i) {
                auto s = book->sheet_at(i);
                if (!s) {
                    not_io(s.error());
                    continue;
                }
                for (auto& r : s->rows()) {
                    if (!r) {
                        not_io(r.error());
                        break;
                    }
                    sgcl_fuzz::output(r->size() * 64 + 64);
                }
            }
        }
        RoundsBound bound;
        auto d = office::decrypt_package(file, pw(), limits());
        if (d) {
            sgcl_fuzz::output(d->size() + 64);
            if (!may_be_whole(file)) {
                check_mimetype(d->as_slice());
            }
        } else {
            not_io(d.error());
        }
    }

    std::vector<uint8_t> plain_of(const vector<std::byte>& v) {
        return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + v.size());
    }

    // An ODS of a few cells, plain
    vector<std::byte> plain_ods() {
        io::buffer out;
        office::workbook_write_options o;
        o.format = office::workbook_format::ods;
        auto w = office::workbook_writer::create(out, o);
        check(w.has_value());
        check(w->add_sheet("S").has_value());
        check(w->write_row({"a", 1, 2.5}).has_value());
        check(w->close().has_value());
        auto d = out.data();
        return vector<std::byte>(d.begin(), d.end());
    }

    // The per-entry form, as the library writes it (PBKDF2 of 16 rounds)
    std::vector<uint8_t> per_entry_ods() {
        auto plain = plain_ods();
        office::workbook_write_options o;
        o.spin_count = 16;
        o.odf = office::odf_encryption::per_entry;
        auto e = office::encrypt_package(plain.as_slice(), pw(), o);
        check(e.has_value());
        return plain_of(*e);
    }

    // The whole-package form built here as LibreOffice lays it out (the
    // package deflated, AES-256-GCM with the IV before the data, Argon2id
    // of the SHA-256 start key) with Argon2id's least costs (one pass, 64
    // KiB, one lane), which the library's writer does not take
    std::vector<uint8_t> whole_ods() {
        auto plain = plain_ods();
        auto deflated = compress::flate::compress(plain.as_slice());
        crypto::sha256 h;
        h.update(pw().as_span());
        auto start = h.value();
        const uint8_t salt[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        const uint8_t iv[12] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 1, 2};
        crypto::argon2::options a;
        a.iterations = 1;
        a.memory = 64;
        a.parallelism = 1;
        std::byte key[32];
        crypto::argon2::derive_to(span<std::byte>(key, 32), span<const std::byte>(start.data(), start.size()),
                                  span<const std::byte>(reinterpret_cast<const std::byte*>(salt), 16), a);
        crypto::aes_gcm g(span<const std::byte>(key, 32));
        auto sealed = g.seal(span<const std::byte>(reinterpret_cast<const std::byte*>(iv), 12), deflated.as_slice());
        std::string data(reinterpret_cast<const char*>(iv), 12);
        data.append(reinterpret_cast<const char*>(sealed.data()), sealed.size());
        auto b64 = [](const void* p, size_t n) {
            return std::string(encoding::base64::standard.encode(span<const std::byte>(static_cast<const std::byte*>(p), n)).as_string_view());
        };
        std::string manifest = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\""
                               " manifest:version=\"1.4\" xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0\">"
                               "<manifest:file-entry manifest:full-path=\"encrypted-package\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\" manifest:size=\"" +
                               std::to_string(plain.size()) +
                               "\"><manifest:encryption-data><manifest:algorithm manifest:algorithm-name=\"http://www.w3.org/2009/xmlenc11#aes256-gcm\" manifest:initialisation-vector=\"" +
                               b64(iv, 12) +
                               "\"/><manifest:start-key-generation manifest:start-key-generation-name=\"http://www.w3.org/2001/04/xmlenc#sha256\" manifest:key-size=\"32\"/>"
                               "<manifest:key-derivation manifest:key-derivation-name=\"urn:org:documentfoundation:names:experimental:office:manifest:argon2id\""
                               " loext:argon2-iterations=\"1\" loext:argon2-memory=\"64\" loext:argon2-lanes=\"1\" manifest:salt=\"" +
                               b64(salt, 16) + "\" manifest:key-size=\"32\"/></manifest:encryption-data></manifest:file-entry></manifest:manifest>";
        return plain_of(office_fuzz::stored({{"mimetype", "application/vnd.oasis.opendocument.spreadsheet"}, {"encrypted-package", data}, {"META-INF/manifest.xml", manifest}}));
    }

    // The per-entry form's AES-CBC entries, in the manifest's order
    std::vector<std::string> cbc_entries(const std::vector<uint8_t>& file) {
        auto z = compress::zip::archive::from(sgcl::vector<std::byte>(sgcl::from_range, span<const std::byte>(reinterpret_cast<const std::byte*>(file.data()), file.size())));
        check(z.has_value());
        auto m = office::detail::odf_manifest(*z, office::detail::PartLimits{});
        check(m.has_value());
        std::vector<std::string> out;
        for (const auto& e : *m) {
            if (e.encryption && !office::detail::odf_authenticated(e)) {
                out.push_back(e.path);
            }
        }
        return out;
    }

    void report_reach() {
        std::fprintf(stderr, "odf_encrypted: %zu inputs; CBC entries alone changed in %zu, two of them or more in %zu; %zu mimetype entries checked\n",
                     reach.inputs, reach.one_answer, reach.two_entries, reach.mimetypes);
        if (reach.inputs >= ReachInputs && (reach.one_answer == 0 || reach.two_entries == 0 || reach.mimetypes == 0)) {
            std::fprintf(stderr, "odf_encrypted: an invariant was never reached (CBC entries alone changed, two of them, or an input's mimetype check)\n");
            std::_Exit(1);
        }
    }

    // The invariant of an unauthenticated entry's changed bytes: the one
    // answer, at the first changed entry of the plan
    void one_answer(const slice<const std::byte>& file, const std::vector<std::string>& cbc, const std::vector<std::string>& changed) {
        auto first_of = [&](bool open) -> std::string {
            for (const auto& name : cbc) {
                bool planned = !open || name == "content.xml" || name == "styles.xml" || name == "meta.xml";
                if (planned && std::find(changed.begin(), changed.end(), name) != changed.end()) {
                    return name;
                }
            }
            return {};
        };
        auto is_the_answer = [](const office::error& e, const std::string& name) {
            return e.why() == office::error::reason::wrong_password && std::string(e.part().as_string_view()) == name &&
                   std::string(e.message().as_string_view()) == name + ": the password does not open the package (or the entry is damaged)";
        };
        {
            RoundsBound bound;
            auto d = office::decrypt_package(file, pw(), limits());
            check(!d && is_the_answer(d.error(), first_of(false)));
        }
        std::string at_open = first_of(true);
        if (!at_open.empty()) {
            office::sheet_read_options o;
            o.password = pw();
            o.kdf = limits();
            RoundsBound bound;
            auto b = office::workbook::from_bytes(file, o);
            check(!b && is_the_answer(b.error(), at_open));
        }
    }

    std::vector<std::pair<std::string, std::string>> parts_of(const std::vector<uint8_t>& file) {
        auto z = compress::zip::archive::from(sgcl::vector<std::byte>(sgcl::from_range, span<const std::byte>(reinterpret_cast<const std::byte*>(file.data()), file.size())));
        check(z.has_value());
        std::vector<std::pair<std::string, std::string>> parts;
        for (const auto& e : z->entries()) {
            auto d = z->read(e);
            check(d.has_value());
            parts.emplace_back(std::string(e.name.as_string_view()), std::string(reinterpret_cast<const char*>(d->data()), d->size()));
        }
        return parts;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    ++reach.inputs;
    const uint8_t* in = data + 1;
    size_t n = size - 1;
    // plain memory: no handle in a static
    static const std::vector<uint8_t> per_entry = per_entry_ods();
    static const std::vector<uint8_t> whole = whole_ods();
    static const bool opens = [] {
        // both open with the password: the mutations start from files that read
        office::sheet_read_options o;
        o.password = pw();
        o.kdf = limits();
        for (const auto* f : {&per_entry, &whole}) {
            check(office::workbook::from_bytes(sgcl::vector<std::byte>(sgcl::from_range, span<const std::byte>(reinterpret_cast<const std::byte*>(f->data()), f->size())), o).has_value());
        }
        return true;
    }();
    (void)opens;
    static const bool decrypts = [] {
        // the file whole decrypts within the harness's budget: the invariant's start;
        // encrypt_package's file and the plain package decrypt_package writes of it
        // have the mimetype entry at its fixed offsets
        const sgcl::vector<std::byte> file(sgcl::from_range, span<const std::byte>(reinterpret_cast<const std::byte*>(per_entry.data()), per_entry.size()));
        check_mimetype(file.as_slice(), false);
        auto d = office::decrypt_package(file.as_slice(), pw(), limits());
        check(d.has_value());
        check_mimetype(d->as_slice(), false);
        return true;
    }();
    (void)decrypts;
    switch (data[0] % 4) {
        case 0: {
            const sgcl_fuzz::exact input(in, n);   // the owner the kept slice holds (DESIGN 825, 832)
            opened(input.bytes());
            break;
        }
        case 1: {
            // the manifest the input's bytes
            auto parts = parts_of((data[0] & 4) ? whole : per_entry);
            for (auto& [name, d] : parts) {
                if (name == "META-INF/manifest.xml") {
                    d.assign(reinterpret_cast<const char*>(in), n);
                }
            }
            auto file = office_fuzz::stored(parts);
            opened(file.as_slice());
            break;
        }
        case 2: {
            // the entries' bytes changed where the input says
            const bool per = !(data[0] & 4);
            auto parts = parts_of(per ? per_entry : whole);
            const auto original = parts;
            for (size_t i = 0; i + 3 < n; i += 4) {
                auto& d = parts[in[i] % parts.size()].second;
                if (!d.empty()) {
                    d[(size_t(in[i + 1]) | size_t(in[i + 2]) << 8) % d.size()] ^= char(in[i + 3]);
                }
            }
            auto file = office_fuzz::stored(parts);
            if (per) {
                static const std::vector<std::string> cbc = cbc_entries(per_entry);
                std::vector<std::string> changed;
                bool others = false;
                for (size_t k = 0; k < parts.size(); ++k) {
                    if (parts[k].second != original[k].second) {
                        if (std::find(cbc.begin(), cbc.end(), parts[k].first) != cbc.end()) {
                            changed.push_back(parts[k].first);
                        } else {
                            others = true;
                        }
                    }
                }
                if (!changed.empty() && !others) {
                    ++reach.one_answer;
                    reach.two_entries += changed.size() >= 2;
                    one_answer(file.as_slice(), cbc, changed);
                }
            }
            opened(file.as_slice());
            break;
        }
        default: {
            // open(write(cells, pw), pw) == cells: texts of the input, a row each 32 bytes
            std::vector<std::string> texts;
            for (size_t i = 0; i < n; i += 32) {
                std::string t(reinterpret_cast<const char*>(in + i), std::min<size_t>(32, n - i));
                std::string clean;
                for (unsigned char c : t) {
                    clean += c >= 0x20 && c < 0x7F ? char(c) : '.';
                }
                texts.push_back(clean);
            }
            io::buffer out;
            office::workbook_write_options o;
            o.format = office::workbook_format::ods;
            o.password = pw();
            o.spin_count = 16;
            o.odf = office::odf_encryption::per_entry;
            {
                auto w = office::workbook_writer::create(out, o);
                check(w.has_value());
                check(w->add_sheet("S").has_value());
                for (auto& t : texts) {
                    check(w->write_row({string(t), double(t.size())}).has_value());
                }
                check(w->close().has_value());
            }
            auto d = out.data();
            check_mimetype(d);
            office::sheet_read_options r;
            r.password = pw();
            auto book = office::workbook::from_bytes(d, r);
            check(book.has_value());
            auto s = book->sheet_at(0);
            check(s.has_value());
            size_t row = 0;
            for (auto& cells : s->rows()) {
                check(cells.has_value() && row < texts.size());
                check((*cells)[0].text() == string(texts[row]) && (*cells)[1].number() == double(texts[row].size()));
                ++row;
            }
            check(row == texts.size());
            sgcl_fuzz::output(d.size() * 4);
            break;
        }
    }
    return 0;
}
