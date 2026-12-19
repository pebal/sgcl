//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OOXML encryption ([MS-OFFCRYPTO] 2.3.4) on any bytes, with a fixed
// password and the spin count held to 64 (password_limits). The first byte
// chooses: the input whole as the file; a compound file around the input
// as EncryptionInfo (agile's header, then the input as its XML, or the
// input whole as a standard descriptor) and an EncryptedPackage of the
// rest; a valid agile file (spin count 1) with the input's bytes XORed into
// its streams; or a package of the input's bytes encrypted and decrypted
// again: decrypt(encrypt(x)) == x.
//
//   tests/fuzz/run.sh tests/office/fuzz/ooxml_encrypted_fuzz.cpp 300
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>
#include <tests/office/fuzz/sheet_check.h>
#include <sgcl/encoding/compound_file.h>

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

    vector<std::byte> bytes_of(const uint8_t* p, size_t n) {
        vector<std::byte> v(n);
        if (n) {
            std::memcpy(v.data(), p, n);
        }
        return v;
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

    void opened(const slice<const std::byte>& file) {
        auto d = office::decrypt_package(file, pw(), limits());
        if (d) {
            sgcl_fuzz::output(d->size() + 64);
        }
        office::sheet_read_options o;
        o.password = pw();
        o.kdf = limits();
        o.max_cells = 1u << 12;
        o.max_part_bytes = 4u << 20;
        auto book = office::workbook::from_bytes(file, o);
        if (book) {
            for (size_t i = 0; i < book->sheet_count() && i < 4; ++i) {
                if (auto s = book->sheet_at(i)) {
                    for (auto& r : s->rows()) {
                        if (!r) {
                            break;
                        }
                        sgcl_fuzz::output(r->size() * 64 + 64);
                    }
                }
            }
        }
    }

    // A plain OOXML package of one part holding the input
    vector<std::byte> package_of(const uint8_t* p, size_t n) {
        return office_fuzz::stored({{"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"},
                                    {"data.bin", std::string(reinterpret_cast<const char*>(p), n)}});
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    const uint8_t* in = data + 1;
    size_t n = size - 1;
    switch (data[0] % 4) {
        case 0: {
            const sgcl_fuzz::exact input(in, n);   // the owner the kept slice holds (DESIGN 825, 832)
            opened(input.bytes());
            break;
        }
        case 1: {
            // EncryptionInfo of the input: agile's version and reserved, then the input; or the input whole
            size_t split = n ? size_t(data[0] >> 2) * n / 64 : 0;
            encoding::compound_file_writer w;
            vector<std::byte> info;
            if (data[0] & 0x80) {
                info = bytes_of(in, split);
            } else {
                info = vector<std::byte>(8 + split);
                const uint8_t head[8] = {4, 0, 4, 0, 0x40, 0, 0, 0};
                std::memcpy(info.data(), head, 8);
                if (split) {
                    std::memcpy(info.data() + 8, in, split);
                }
            }
            check(w.add_stream("EncryptionInfo", std::move(info)).has_value());
            check(w.add_stream("EncryptedPackage", bytes_of(in + split, n - split)).has_value());
            auto file = w.to_bytes();
            check(file.has_value());
            opened(file->as_slice());
            break;
        }
        case 2: {
            // a valid file, its bytes changed where the input says
            static const std::vector<uint8_t> valid = [] {   // plain memory: no handle in a static
                auto plain = package_of(reinterpret_cast<const uint8_t*>("x"), 1);
                office::workbook_write_options o;
                o.spin_count = 1;
                auto e = office::encrypt_package(plain.as_slice(), pw(), o);
                return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(e->data()), reinterpret_cast<const uint8_t*>(e->data()) + e->size());
            }();
            vector<std::byte> file = bytes_of(valid.data(), valid.size());
            for (size_t i = 0; i + 2 < n; i += 3) {
                size_t at = (size_t(in[i]) | size_t(in[i + 1]) << 8) % file.size();
                file[at] ^= std::byte(in[i + 2]);
            }
            opened(file.as_slice());
            break;
        }
        default: {
            // decrypt(encrypt(x)) == x
            auto plain = package_of(in, n);
            office::workbook_write_options o;
            o.spin_count = 1;
            auto enc = office::encrypt_package(plain.as_slice(), pw(), o);
            check(enc.has_value());
            auto dec = office::decrypt_package(enc->as_slice(), pw(), limits());
            check(dec && dec->size() == plain.size() && std::memcmp(dec->data(), plain.data(), plain.size()) == 0);
            sgcl_fuzz::output(enc->size() + dec->size());
            break;
        }
    }
    return 0;
}
