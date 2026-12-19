//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// PKCS #12 files whose key lies in the clear, in BER (RFC 7292 allows BER,
// X.690 §8: a string in pieces, an indefinite length), and the memory a parse
// leaves (RULES 3.17, DESIGN 843): a key bag in a data ContentInfo with its
// SafeContents, its AuthenticatedSafe or the whole PFX in pieces or of
// indefinite lengths, a key bag in the SafeContents of an EncryptedData in
// DER, in pieces and of indefinite lengths, a secret bag in the clear, and
// SafeContents whose definite form fails to write after the key; each read
// in the span form (the file copied for the parse) and the family form (the
// caller's bytes). The files are written here (an own DER writer, the MAC of
// RFC 7292 Appendix B, PBES2 for the EncryptedData), the key of each made by
// OpenSSL 3.6, and each file read by OpenSSL to the key it holds, which is
// the key read here. Every buffer of the parse that held the key's bytes is
// shown zeroed as it goes (crypto::detail::ZeroedBytes::probe), and after
// the parse the managed pages hold no byte string of a key's scalar.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/managed_scan.h>
#include <tests/crypto/wiping_probe.h>

#include <sgcl/crypto.h>
#include <src/crypto/pkcs12_state.h>       // the MAC's key and HMAC, PBES2 (the library's, DESIGN 571)
#include <src/crypto/detail/owned_bytes.h> // ZeroedBytes::probe

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

using namespace sgcl;
namespace p12 = sgcl::crypto::detail::p12;
namespace pbe = sgcl::crypto::detail::pbe;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_p12ber_" + std::to_string(::getpid()));

        Dir() {
            std::filesystem::create_directories(path);
        }

        ~Dir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }

        std::string operator/(const std::string& name) const {
            return (path / name).string();
        }
    };

    // stdin from /dev/null: OpenSSL opens its console for a passphrase even
    // with -passin, and fails when the program's stdin is a socket
    int sh(const std::string& cmd) {
        return std::system((cmd + " < /dev/null > /dev/null 2>&1").c_str());
    }

    std::string read(const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }

    void write(const std::string& file, const std::string& data) {
        std::ofstream out(file, std::ios::binary);
        out << data;
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // DER (X.690 §8, §10): a tag of one byte, the length in its shortest form
    std::string length_of(size_t n) {
        if (n < 0x80) {
            return std::string(1, char(n));
        }
        std::string b;
        for (size_t v = n; v; v >>= 8) {
            b.insert(b.begin(), char(v & 0xFF));
        }
        return std::string(1, char(0x80 | b.size())) + b;
    }

    std::string tlv(uint8_t tag, const std::string& content) {
        return std::string(1, char(tag)) + length_of(content.size()) + content;
    }

    std::string cat(std::initializer_list<std::string> xs) {
        std::string s;
        for (const auto& x : xs) {
            s += x;
        }
        return s;
    }

    std::string seq(std::initializer_list<std::string> xs) {
        return tlv(0x30, cat(xs));
    }

    std::string ctx0(const std::string& x) {
        return tlv(0xA0, x);
    }

    std::string octets(const std::string& b) {
        return tlv(0x04, b);
    }

    std::string integer(uint8_t v) {
        return v < 0x80 ? tlv(0x02, std::string(1, char(v))) : tlv(0x02, std::string(1, '\0') + char(v));
    }

    // X.690 §8.19: the first two arcs in one, then base 128
    std::string oid(const std::string& dotted) {
        std::vector<uint64_t> arcs;
        std::istringstream in(dotted);
        std::string a;
        while (std::getline(in, a, '.')) {
            arcs.push_back(std::stoull(a));
        }
        std::string c;
        auto put = [&](uint64_t v) {
            std::string b(1, char(v & 0x7F));
            for (v >>= 7; v; v >>= 7) {
                b.insert(b.begin(), char(0x80 | (v & 0x7F)));
            }
            c += b;
        };
        put(arcs[0] * 40 + arcs[1]);
        for (size_t i = 2; i < arcs.size(); ++i) {
            put(arcs[i]);
        }
        return tlv(0x06, c);
    }

    // RFC 7292 and RFC 5652's object identifiers
    const std::string Data = "1.2.840.113549.1.7.1";
    const std::string EncryptedData = "1.2.840.113549.1.7.6";
    const std::string KeyBag = "1.2.840.113549.1.12.10.1.1";
    const std::string SecretBag = "1.2.840.113549.1.12.10.1.5";
    const std::string LocalKeyId = "1.2.840.113549.1.9.21";
    const std::string Sha256 = "2.16.840.1.101.3.4.2.1";
    const std::string Aes256Cbc = "2.16.840.1.101.3.4.1.42";

    // The BER of DER bytes (one element), every element of it rewritten:
    // pieces, every OCTET STRING of more than one byte a constructed one of
    // pieces of five (X.690 §8.7.3); indefinite, every constructed element of
    // indefinite length (§8.1.3.6). An OCTET STRING's content is not looked into
    enum class Ber { pieces, indefinite };

    std::string ber(const std::string& der, Ber m) {
        std::string out;
        size_t at = 0;
        while (at < der.size()) {
            const uint8_t tag = uint8_t(der[at]);
            size_t n = uint8_t(der[at + 1]);
            size_t head = 2;
            if (n & 0x80) {
                const size_t k = n & 0x7F;
                n = 0;
                for (size_t i = 0; i < k; ++i) {
                    n = (n << 8) | uint8_t(der[at + 2 + i]);
                }
                head += k;
            }
            const std::string content = der.substr(at + head, n);
            if (tag & 0x20) {
                const std::string inner = ber(content, m);
                out += m == Ber::indefinite ? std::string(1, char(tag)) + '\x80' + inner + std::string(2, '\0') : tlv(tag, inner);
            } else if (tag == 0x04 && m == Ber::pieces && n > 1) {
                std::string pieces;
                for (size_t i = 0; i < n; i += 5) {
                    pieces += octets(content.substr(i, 5));
                }
                out += tlv(0x24, pieces);
            } else {
                out += der.substr(at, head + n);
            }
            at += head + n;
        }
        return out;
    }

    const std::string Password = "pw";
    const std::string Salt = "p12-salt";

    // A PFX of the AuthenticatedSafe's bytes as they lie in its OCTET
    // STRING: version 3, the data ContentInfo, the MAC (HMAC-SHA-256 under
    // the key of RFC 7292 Appendix B, id 3, of one iteration) over those bytes
    std::string pfx_of(const std::string& auth) {
        auto bmp = p12::bmp_password(bytes(Password));
        auto key = pbe::pkcs12_kdf(crypto::hash_id::sha256, 3, bmp.as_span(), bytes(Salt), 1, 32);
        auto tag = p12::hmac_of(crypto::hash_id::sha256, key.as_span(), bytes(auth));
        const std::string mac = seq({seq({seq({oid(Sha256), std::string("\x05\x00", 2)}), octets(text(tag.as_span()))}), octets(Salt), integer(1)});
        return seq({integer(3), seq({oid(Data), ctx0(octets(auth))}), mac});
    }

    // Where a file is BER: nowhere, its SafeContents (as they lie in the
    // data ContentInfo, or as the EncryptedData encrypts them), its
    // AuthenticatedSafe, the whole PFX
    enum class Where { der, safe_contents, auth_safe, pfx };

    struct Case {
        const char* name;
        bool encrypted;     // the bags in an EncryptedData, else in a data ContentInfo
        Where where;
        Ber mode;
        bool secret;        // a secret bag (a PrivateKeyInfo of an AES key in the clear) instead of a key bag
        bool broken;        // SafeContents whose definite form fails to write after the key bag
    };

    const Case Cases[] = {
        {"a key bag, DER", false, Where::der, Ber::pieces, false, false},
        {"a key bag, SafeContents in pieces", false, Where::safe_contents, Ber::pieces, false, false},
        {"a key bag, SafeContents of indefinite lengths", false, Where::safe_contents, Ber::indefinite, false, false},
        {"a key bag, the AuthenticatedSafe in pieces", false, Where::auth_safe, Ber::pieces, false, false},
        {"a key bag, the AuthenticatedSafe of indefinite lengths", false, Where::auth_safe, Ber::indefinite, false, false},
        {"a key bag, the PFX in pieces", false, Where::pfx, Ber::pieces, false, false},
        {"a key bag, the PFX of indefinite lengths", false, Where::pfx, Ber::indefinite, false, false},
        {"a key bag in EncryptedData, DER", true, Where::der, Ber::pieces, false, false},
        {"a key bag in EncryptedData, SafeContents in pieces", true, Where::safe_contents, Ber::pieces, false, false},
        {"a key bag in EncryptedData, SafeContents of indefinite lengths", true, Where::safe_contents, Ber::indefinite, false, false},
        {"a secret bag, SafeContents in pieces", false, Where::safe_contents, Ber::pieces, true, false},
        {"a key bag, SafeContents whose definite form fails", false, Where::safe_contents, Ber::indefinite, false, true},
        {"a key bag in EncryptedData, SafeContents whose definite form fails", true, Where::safe_contents, Ber::indefinite, false, true},
    };

    struct File {
        const Case* c;
        std::string bytes;
        std::string secret;          // the bytes searched for: the key's scalar, or the secret bag's value
        std::string pkcs8;           // the key's PrivateKeyInfo as OpenSSL reads it from the file
        std::vector<size_t> zeroed;  // the sizes of the parse's buffers that held the secret, the file's copy aside
    };

    // P-256's ECPrivateKey (RFC 5915) in a PKCS #8 OpenSSL writes: version 1,
    // then the 32 bytes of the scalar
    std::string scalar_of(const std::string& pkcs8) {
        const std::string mark("\x02\x01\x01\x04\x20", 5);
        const size_t at = pkcs8.find(mark);
        return at == std::string::npos ? std::string() : pkcs8.substr(at + mark.size(), 32);
    }

    // Each case's file of a key of its own (or a secret of its own), and
    // what OpenSSL reads from it; `set` names the files and tells the
    // secrets of one set from another's
    std::vector<File> files(const Dir& d, const std::string& set) {
        std::vector<File> out;
        int i = 0;
        for (const Case& c : Cases) {
            File f{&c, {}, {}, {}, {}};
            const std::string k = d / (set + std::to_string(i));
            std::string bag;
            if (c.secret) {
                // 32 bytes of an AES key: the SHA-256 of the case's name
                auto h = crypto::sha256::of(bytes(set + c.name));
                f.secret = text(span<const byte>(h.data(), h.size()));
                const std::string pki = seq({integer(0), seq({oid(Aes256Cbc)}), octets(f.secret)});
                bag = seq({oid(SecretBag), ctx0(seq({oid(KeyBag), ctx0(octets(pki))}))});
            } else {
                EXPECT_EQ(sh(openssl() + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + k + ".pem"), 0) << c.name;
                EXPECT_EQ(sh(openssl() + " pkey -in " + k + ".pem -outform DER -out " + k + ".der"), 0) << c.name;
                const std::string pki = read(k + ".der");
                f.secret = scalar_of(pki);
                EXPECT_EQ(f.secret.size(), 32u) << c.name;
                bag = seq({oid(KeyBag), ctx0(pki), tlv(0x31, seq({oid(LocalKeyId), tlv(0x31, octets("key-" + std::to_string(i)))}))});
            }
            const std::string safe_der = seq({bag});
            std::string safe = c.where == Where::safe_contents ? ber(safe_der, c.mode) : safe_der;
            std::string definite = safe_der;   // the definite form of what the parse rewrites
            if (c.broken) {
                // after the bag, a UTF8String in one piece that is not UTF-8:
                // the first walk takes it, the writing of the definite form
                // fails on it with the bag written already
                safe = "\x30\x80" + ber(bag, c.mode) + std::string("\x2C\x03\x04\x01\xFF\x00\x00", 7);
                definite = tlv(0x30, bag + std::string("\x0C\x01\xFF", 3));
            }
            std::string ci;
            if (c.encrypted) {
                auto [alg, ct] = p12::pbes2_encrypt(bytes(safe), bytes(Password), 1);
                const std::string ed = seq({integer(0), seq({oid(Data), text(span<const byte>(alg.bytes().data(), alg.bytes().size())), tlv(0x80, text(span<const byte>(ct.data(), ct.size())))})});
                ci = seq({oid(EncryptedData), ctx0(ed)});
                f.zeroed.push_back(safe.size());   // the decrypted SafeContents copied for the parse
            } else {
                ci = seq({oid(Data), ctx0(octets(safe))});
            }
            const std::string auth_der = seq({ci});
            const std::string auth = c.where == Where::auth_safe ? ber(auth_der, c.mode) : auth_der;
            const std::string pfx_der = pfx_of(auth);
            f.bytes = c.where == Where::pfx ? ber(pfx_der, c.mode) : pfx_der;
            switch (c.where) {
                case Where::der: break;
                case Where::safe_contents: f.zeroed.push_back(definite.size()); break;
                case Where::auth_safe: f.zeroed.push_back(auth_der.size()); break;
                case Where::pfx: f.zeroed.push_back(pfx_der.size()); break;
            }
            write(k + ".p12", f.bytes);
            if (!c.secret && !c.broken) {
                // OpenSSL reads the file (the MAC verified) to its key
                EXPECT_EQ(sh(openssl() + " pkcs12 -in " + k + ".p12 -passin pass:" + Password + " -nocerts -nodes -out " + k + ".out.pem"), 0) << c.name;
                EXPECT_EQ(sh(openssl() + " pkey -in " + k + ".out.pem -outform DER -out " + k + ".out.der"), 0) << c.name;
                f.pkcs8 = read(k + ".out.der");
                EXPECT_FALSE(f.pkcs8.empty()) << c.name;
            } else if (c.secret) {
                EXPECT_EQ(sh(openssl() + " pkcs12 -in " + k + ".p12 -passin pass:" + Password + " -info -noout"), 0) << c.name;
            }
            out.push_back(std::move(f));
            ++i;
        }
        return out;
    }

    // What the probe of ZeroedBytes was shown: the size of each buffer that
    // held bytes, and whether every byte of every one was zero
    struct Shown {
        std::vector<size_t> sizes;
        bool all_zero = true;
    };

    Shown shown;

    void record(const void* block, size_t n) noexcept {
        if (n == 0) {
            return;   // a holder nothing was written to (an input in its definite form)
        }
        const std::lock_guard<std::mutex> g(wiping_probe::lock());
        shown.sizes.push_back(n);
        const auto* p = static_cast<const unsigned char*>(block);
        for (size_t i = 0; i < n; ++i) {
            if (p[i]) {
                shown.all_zero = false;
            }
        }
    }

    // The probe for a scope (wiping_probe.h: the collector settled first,
    // what was shown read under the lock)
    struct Probe {
        const wiping_probe::Hold hold{crypto::detail::ZeroedBytes::probe, record, [] { shown = Shown{}; }};
    };

    // The file read, the result checked against what OpenSSL read (the
    // secret against the bytes the file was written with), dropped
    void parse(const File& f, bool family) {
        const Case& c = *f.c;
        const std::string what = std::string(c.name) + (family ? " (the family form)" : " (the span form)");
        optional<expected<crypto::pkcs12, crypto::error>> r;
        vector<byte> v;
        if (family) {
            v = vector<byte>(reinterpret_cast<const byte*>(f.bytes.data()), reinterpret_cast<const byte*>(f.bytes.data()) + f.bytes.size());
            r.emplace(crypto::pkcs12::parse(v, bytes(Password)));
        } else {
            r.emplace(crypto::pkcs12::parse(bytes(f.bytes), bytes(Password)));
        }
        if (c.broken) {
            ASSERT_FALSE(*r) << what;
            EXPECT_EQ((*r).error().code(), crypto::errc::malformed) << what;
        } else {
            ASSERT_TRUE(*r) << what << ": " << (*r).error().message().as_string_view();
            if (c.secret) {
                ASSERT_EQ((*r)->secret_count(), 1u) << what;
                EXPECT_EQ(text((*r)->secret(0).as_span()), f.secret) << what;
                EXPECT_EQ(std::string((*r)->secret_algorithm(0).as_string_view()), Aes256Cbc) << what;
            } else {
                EXPECT_EQ((*r)->key_kind(), crypto::x509::key_kind::p256) << what;
                EXPECT_EQ(text((*r)->key_pkcs8().as_span()), f.pkcs8) << what << ": the key OpenSSL reads";
            }
        }
        r.reset();
        // the caller's bytes are the caller's to zero
        crypto::secure_zero(span<byte>(v.data(), v.size()));
    }
}

// Every buffer of a parse that held the key's bytes (the file's copy in the
// span form, the decrypted SafeContents, the definite form of each part in
// BER) is zeroed as the parse lets go of it, on success and on a failed
// rewrite alike; the key is the one OpenSSL reads from the file
TEST(Pkcs12_Ber, EveryBufferThatHeldTheKeyIsZeroed) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    const auto all = files(d, "k");
    for (const File& f : all) {
        for (bool family : {false, true}) {
            std::vector<size_t> want = f.zeroed;
            if (!family) {
                want.push_back(f.bytes.size());   // the copy of the file the span form parses
            }
            Probe probe;
            parse(f, family);
            std::sort(want.begin(), want.end());
            Shown seen = wiping_probe::read(shown);
            std::sort(seen.sizes.begin(), seen.sizes.end());
            EXPECT_EQ(seen.sizes, want) << f.c->name << (family ? " (the family form)" : " (the span form)");
            EXPECT_TRUE(seen.all_zero) << f.c->name;
        }
    }
}

// After the parses, the results dropped, no managed page holds a key's
// scalar or a secret bag's value: the slots of the buffers the parses let
// go of, not swept yet, are searched as they lie (the collector parked).
// Each form reads files of keys of its own, so that a slot the one left is
// not taken for the other's
TEST(Pkcs12_Ber, NoKeyByteLeftInManagedMemory) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    for (bool family : {false, true}) {
        const auto all = files(d, family ? "f" : "s");
        std::vector<managed_scan::bytes_t> patterns;
        for (const File& f : all) {
            patterns.emplace_back(f.secret.begin(), f.secret.end());
        }
        std::vector<size_t> which;
        const size_t found = managed_scan::found_after(
            patterns,
            [&] {
                for (const File& f : all) {
                    parse(f, family);
                }
            },
            &which);
        EXPECT_EQ(found, 0u) << (family ? "the family form" : "the span form");
        for (size_t i : which) {
            ADD_FAILURE() << "a secret left in managed memory: " << all[i].c->name << (family ? " (the family form)" : " (the span form)");
        }
    }
}
