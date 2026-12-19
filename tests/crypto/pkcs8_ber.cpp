//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Encrypted private keys whose decrypted bytes are BER (PKCS #8 has the
// PrivateKeyInfo in BER, from memory; X.690 §8: an indefinite length, a string
// in pieces, a length in more bytes than it needs), read as OpenSSL reads them
// (RULES §5, read leniently; DESIGN 844): a PKCS #12 shrouded key bag, an
// ENCRYPTED PRIVATE KEY (pkcs8::decrypt, from_pem, from_pkcs8_der) and
// OpenSSL's traditional encrypted PEM (RFC 1421 headers), each read to the key
// OpenSSL reads from the same file. The files are written here: the key made
// by OpenSSL 3.6, its DER rewritten into BER by the test's own writer, sealed
// by OpenSSL's PBKDF2, EVP_BytesToKey and AES-256-CBC, the PKCS #12 MAC by RFC
// 7292 Appendix B. And the errors (RULES 14.32): where no MAC authenticated
// the decryption, every failure after it (a padding that does not read,
// bytes that are not one SEQUENCE, a SEQUENCE the key's reader refuses, a
// PKCS #12 part or bag that does not read) answers with the code and message
// of a padding that does not read, for a padding that fails and one that
// passes by chance alike (OpenSSL's EVP says which); under a PKCS #12 MAC
// that verified the password each keeps its own error; the definite form a
// BER plaintext is written in is zeroed as it goes (a failed write too).
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/crypto/wiping_probe.h>

#include <sgcl/crypto.h>
#include <src/crypto/pkcs12_state.h>   // the MAC's key and HMAC (the library's, DESIGN 571)

#include <openssl/evp.h>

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
namespace pkcs8 = sgcl::crypto::pkcs8;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_p8ber_" + std::to_string(::getpid()));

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

    const uint8_t* u8(const std::string& s) {
        return reinterpret_cast<const uint8_t*>(s.data());
    }

    std::string message(const crypto::error& e) {
        return std::string(e.message().as_string_view());
    }

    // Whether two keys' bytes are equal, compared without printing them (a
    // failure names the sizes only)
    ::testing::AssertionResult same_key(const std::string& a, const std::string& b) {
        if (a == b) {
            return ::testing::AssertionSuccess();
        }
        return ::testing::AssertionFailure() << "keys differ (" << a.size() << " and " << b.size() << " bytes)";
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

    // X.690 §8.3: the shortest two's complement of a value that is not negative
    std::string integer(uint32_t v) {
        std::string b;
        for (uint32_t x = v; x; x >>= 8) {
            b.insert(b.begin(), char(x & 0xFF));
        }
        if (b.empty() || (uint8_t(b[0]) & 0x80)) {
            b.insert(b.begin(), '\0');
        }
        return tlv(0x02, b);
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

    // RFC 8018, RFC 7292 and RFC 5652's object identifiers
    const std::string Pbes2 = "1.2.840.113549.1.5.13";
    const std::string Pbkdf2 = "1.2.840.113549.1.5.12";
    const std::string HmacSha256 = "1.2.840.113549.2.9";
    const std::string Aes256Cbc = "2.16.840.1.101.3.4.1.42";
    const std::string Data = "1.2.840.113549.1.7.1";
    const std::string EncryptedData = "1.2.840.113549.1.7.6";
    const std::string ShroudedKeyBag = "1.2.840.113549.1.12.10.1.2";
    const std::string SecretBag = "1.2.840.113549.1.12.10.1.5";
    const std::string LocalKeyId = "1.2.840.113549.1.9.21";
    const std::string Sha256 = "2.16.840.1.101.3.4.2.1";

    // An element's header in DER bytes
    struct Head {
        uint8_t tag;
        size_t size;
        size_t length;
    };

    Head head(const std::string& der, size_t at) {
        Head h{uint8_t(der[at]), 2, uint8_t(der[at + 1])};
        if (h.length & 0x80) {
            const size_t k = h.length & 0x7F;
            h.length = 0;
            for (size_t i = 0; i < k; ++i) {
                h.length = (h.length << 8) | uint8_t(der[at + 2 + i]);
            }
            h.size += k;
        }
        return h;
    }

    // The BER of DER bytes, every element of them rewritten in one of BER's
    // forms: indefinite, every constructed element of indefinite length
    // (X.690 §8.1.3.6); pieces, every OCTET STRING of more than one byte a
    // constructed one of pieces of five (§8.7.3); long, every length in five
    // bytes, 0x84 and four (§8.1.3.5: BER takes a length in more bytes than
    // it needs, DER does not). An OCTET STRING's content is not looked into
    enum class Ber { der, indefinite, pieces, long_lengths };

    std::string ber(const std::string& der, Ber m) {
        if (m == Ber::der) {
            return der;
        }
        std::string out;
        size_t at = 0;
        while (at < der.size()) {
            const Head h = head(der, at);
            const std::string content = der.substr(at + h.size, h.length);
            auto put = [&](uint8_t tag, const std::string& c) {
                if (m != Ber::long_lengths) {
                    return tlv(tag, c);
                }
                const size_t n = c.size();
                return std::string(1, char(tag)) + '\x84' + char(n >> 24) + char(n >> 16) + char(n >> 8) + char(n) + c;
            };
            if (h.tag & 0x20) {
                const std::string inner = ber(content, m);
                out += m == Ber::indefinite ? std::string(1, char(h.tag)) + '\x80' + inner + std::string(2, '\0') : put(h.tag, inner);
            } else if (h.tag == 0x04 && m == Ber::pieces && h.length > 1) {
                std::string pieces;
                for (size_t i = 0; i < h.length; i += 5) {
                    pieces += octets(content.substr(i, 5));
                }
                out += tlv(0x24, pieces);
            } else {
                out += put(h.tag, content);
            }
            at += h.size + h.length;
        }
        return out;
    }

    // The probe's file f2_plainber (the report of package 843): the SEQUENCE
    // of indefinite length, its privateKey OCTET STRING one of indefinite
    // length in pieces of three, the other elements as DER has them
    std::string probe_form(const std::string& pki) {
        const Head top = head(pki, 0);
        const std::string body = pki.substr(top.size, top.length);
        std::string out = "\x30\x80";
        for (size_t at = 0; at < body.size();) {
            const Head h = head(body, at);
            if (h.tag == 0x04) {
                const std::string c = body.substr(at + h.size, h.length);
                out += "\x24\x80";
                for (size_t i = 0; i < c.size(); i += 3) {
                    out += octets(c.substr(i, 3));
                }
                out += std::string(2, '\0');
            } else {
                out += body.substr(at, h.size + h.length);
            }
            at += h.size + h.length;
        }
        return out + std::string(2, '\0');
    }

    struct Form {
        const char* name;
        Ber mode;
        bool probe;   // the probe's form instead of mode's
    };

    const Form Forms[] = {
        {"DER", Ber::der, false},
        {"indefinite lengths", Ber::indefinite, false},
        {"strings in pieces", Ber::pieces, false},
        {"long lengths", Ber::long_lengths, false},
        {"the probe's f2_plainber", Ber::der, true},
    };

    std::string form_of(const std::string& der, const Form& f) {
        return f.probe ? probe_form(der) : ber(der, f.mode);
    }

    const std::string Password = "pw";
    const std::string Salt = "0123456789abcdef";
    const std::string Iv = "fedcba9876543210";
    constexpr uint32_t Iterations = 2048;

    // AES-256-CBC with PKCS #7's padding by OpenSSL's EVP; for a decryption,
    // ok is whether the padding read
    std::string aes(const std::string& key, const std::string& iv, const std::string& in, bool encrypt, bool* ok = nullptr) {
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_CipherInit_ex(ctx, EVP_aes_256_cbc(), nullptr, u8(key), u8(iv), encrypt ? 1 : 0);
        std::string out(in.size() + 16, '\0');
        int n = 0, m = 0;
        EVP_CipherUpdate(ctx, reinterpret_cast<uint8_t*>(out.data()), &n, u8(in), int(in.size()));
        const int done = EVP_CipherFinal_ex(ctx, reinterpret_cast<uint8_t*>(out.data()) + n, &m);
        if (ok) {
            *ok = done == 1;
        }
        EVP_CIPHER_CTX_free(ctx);
        out.resize(size_t(n + m));
        return out;
    }

    // PBKDF2-HMAC-SHA-256 (RFC 8018 §5.2) by OpenSSL
    std::string pbkdf2(const std::string& password, uint32_t iterations) {
        std::string key(32, '\0');
        PKCS5_PBKDF2_HMAC(password.data(), int(password.size()), u8(Salt), int(Salt.size()), int(iterations), EVP_sha256(), 32,
                          reinterpret_cast<uint8_t*>(key.data()));
        return key;
    }

    // An EncryptedPrivateKeyInfo (RFC 5958 §3) of the plaintext: PBES2 (RFC
    // 8018 §6.2, A.4) with PBKDF2-HMAC-SHA-256 and AES-256-CBC, sealed by OpenSSL
    std::string pbes2(uint32_t iterations) {
        return seq({oid(Pbes2), seq({seq({oid(Pbkdf2), seq({octets(Salt), integer(iterations), seq({oid(HmacSha256), std::string("\x05\x00", 2)})})}),
                                     seq({oid(Aes256Cbc), octets(Iv)})})});
    }

    std::string epki(const std::string& plain, uint32_t iterations = Iterations) {
        return seq({pbes2(iterations), octets(aes(pbkdf2(Password, iterations), Iv, plain, true))});
    }

    // Whether the plaintext an EncryptedPrivateKeyInfo of epki() decrypts
    // to under the password has a padding that reads (OpenSSL's EVP)
    bool padding_reads(const std::string& plain, const std::string& password, uint32_t iterations) {
        bool ok = false;
        aes(pbkdf2(password, iterations), Iv, aes(pbkdf2(Password, iterations), Iv, plain, true), false, &ok);
        return ok;
    }

    std::string pem(const std::string& label, const std::string& der, const std::string& headers = "") {
        std::string b64(4 * ((der.size() + 2) / 3) + 1, '\0');
        const int n = EVP_EncodeBlock(reinterpret_cast<uint8_t*>(b64.data()), u8(der), int(der.size()));
        b64.resize(size_t(n));
        std::string out = "-----BEGIN " + label + "-----\n" + headers;
        for (size_t i = 0; i < b64.size(); i += 64) {
            out += b64.substr(i, 64) + "\n";
        }
        return out + "-----END " + label + "-----\n";
    }

    // OpenSSL's traditional encryption (RFC 1421 headers): AES-256-CBC, the
    // key by EVP_BytesToKey (MD5, one round, the IV's first 8 bytes the salt)
    std::string traditional(const std::string& label, const std::string& plain, const std::string& password = Password, bool* ok = nullptr) {
        std::string key(32, '\0');
        EVP_BytesToKey(EVP_aes_256_cbc(), EVP_md5(), u8(Iv), u8(password), int(password.size()), 1, reinterpret_cast<uint8_t*>(key.data()), nullptr);
        if (ok) {
            // the padding under this password of what the right one sealed
            std::string right(32, '\0');
            EVP_BytesToKey(EVP_aes_256_cbc(), EVP_md5(), u8(Iv), u8(Password), int(Password.size()), 1, reinterpret_cast<uint8_t*>(right.data()), nullptr);
            aes(key, Iv, aes(right, Iv, plain, true), false, ok);
            key = right;
        }
        std::string hex;
        for (unsigned char c : Iv) {
            char b[3];
            std::snprintf(b, sizeof b, "%02X", c);
            hex += b;
        }
        return pem(label, aes(key, Iv, plain, true), "Proc-Type: 4,ENCRYPTED\nDEK-Info: AES-256-CBC," + hex + "\n\n");
    }

    // Where a PFX holds the plaintext sealed under Password (RFC 7292 §4.2):
    // a shrouded key bag's PrivateKeyInfo, Java's shrouded secret bag's (a
    // SecretBag whose value is an EncryptedPrivateKeyInfo), or the
    // SafeContents of an EncryptedData part (RFC 5652 §8)
    enum class Part { key_bag, secret_bag, encrypted_data };

    const Part Parts[] = {Part::key_bag, Part::secret_bag, Part::encrypted_data};

    const char* name_of(Part p) {
        return p == Part::key_bag ? "shrouded key bag" : p == Part::secret_bag ? "Java's shrouded secret bag" : "EncryptedData";
    }

    // A PFX of the plaintext in the part: version 3, the MAC (HMAC-SHA-256
    // under the key of RFC 7292 Appendix B, id 3, one iteration) over the
    // AuthenticatedSafe, or no MAC
    std::string p12_of(const std::string& plain, bool mac = true, Part part = Part::key_bag, uint32_t iterations = Iterations) {
        std::string ci;
        if (part == Part::encrypted_data) {
            const std::string eci = seq({oid(Data), pbes2(iterations), tlv(0x80, aes(pbkdf2(Password, iterations), Iv, plain, true))});
            ci = seq({oid(EncryptedData), ctx0(seq({integer(0), eci}))});
        } else {
            const std::string bag = part == Part::key_bag
                                      ? seq({oid(ShroudedKeyBag), ctx0(epki(plain, iterations)), tlv(0x31, seq({oid(LocalKeyId), tlv(0x31, octets("key"))}))})
                                      : seq({oid(SecretBag), ctx0(seq({oid(ShroudedKeyBag), ctx0(octets(epki(plain, iterations)))}))});
            ci = seq({oid(Data), ctx0(octets(seq({bag})))});
        }
        const std::string auth = seq({ci});
        if (!mac) {
            return seq({integer(3), seq({oid(Data), ctx0(octets(auth))})});
        }
        const std::string salt = "p12-salt";
        auto bmp = p12::bmp_password(bytes(Password));
        auto key = pbe::pkcs12_kdf(crypto::hash_id::sha256, 3, bmp.as_span(), bytes(salt), 1, 32);
        auto tag = p12::hmac_of(crypto::hash_id::sha256, key.as_span(), bytes(auth));
        const std::string m = seq({seq({seq({oid(Sha256), std::string("\x05\x00", 2)}), octets(text(tag.as_span()))}), octets(salt), integer(1)});
        return seq({integer(3), seq({oid(Data), ctx0(octets(auth))}), m});
    }

    // A key OpenSSL makes: its PKCS #8 DER and its traditional DER (SEC 1's
    // ECPrivateKey, PKCS #1's RSAPrivateKey)
    struct Key {
        const char* name;
        std::string pkcs8;
        std::string traditional;
        const char* label;   // the traditional PEM's
    };

    std::vector<Key> keys(const Dir& d) {
        std::vector<Key> out;
        struct Kind {
            const char* name;
            const char* genpkey;
            const char* tool;
            const char* label;
        };
        const Kind kinds[] = {{"p256", "-algorithm EC -pkeyopt ec_paramgen_curve:P-256", "ec", "EC PRIVATE KEY"},
                              {"rsa", "-algorithm RSA -pkeyopt rsa_keygen_bits:2048", "rsa -traditional", "RSA PRIVATE KEY"}};
        for (const Kind& k : kinds) {
            const std::string f = d / k.name;
            EXPECT_EQ(sh(openssl() + " genpkey " + k.genpkey + " -out " + f + ".pem"), 0) << k.name;
            EXPECT_EQ(sh(openssl() + " pkey -in " + f + ".pem -outform DER -out " + f + ".p8"), 0) << k.name;
            EXPECT_EQ(sh(openssl() + " " + k.tool + " -in " + f + ".pem -outform DER -out " + f + ".trad"), 0) << k.name;
            out.push_back(Key{k.name, read(f + ".p8"), read(f + ".trad"), k.label});
            EXPECT_FALSE(out.back().pkcs8.empty()) << k.name;
            EXPECT_FALSE(out.back().traditional.empty()) << k.name;
        }
        return out;
    }

    // The PKCS #8 DER of the key OpenSSL reads from a file under the password
    std::string openssl_reads(const std::string& file, bool pkcs12) {
        const std::string out = file + ".read";
        if (pkcs12) {
            if (sh(openssl() + " pkcs12 -in " + file + " -passin pass:" + Password + " -nocerts -nodes -out " + out + ".pem") != 0) {
                return {};
            }
            if (sh(openssl() + " pkey -in " + out + ".pem -outform DER -out " + out) != 0) {
                return {};
            }
        } else if (sh(openssl() + " pkey -in " + file + " -passin pass:" + Password + " -outform DER -out " + out) != 0) {
            return {};
        }
        return read(out);
    }

    // The key's PKCS #8 as the key type reads it from encrypted PEM
    std::string from_pem(const Key& k, const std::string& text_pem, const std::string& password, crypto::error* e = nullptr) {
        auto take = [&](auto r) -> std::string {
            if (!r) {
                if (e) {
                    *e = r.error();
                }
                return {};
            }
            return text(r->to_pkcs8_der().as_span());
        };
        if (std::string(k.name) == "rsa") {
            return take(crypto::rsa::private_key::from_pem(bytes(text_pem), bytes(password)));
        }
        return take(crypto::p256::private_key::from_pem(bytes(text_pem), bytes(password)));
    }

    std::string from_pkcs8_der(const Key& k, const std::string& encrypted) {
        auto take = [&](auto r) -> std::string {
            return r ? text(r->to_pkcs8_der().as_span()) : std::string();
        };
        if (std::string(k.name) == "rsa") {
            return take(crypto::rsa::private_key::from_pkcs8_der(bytes(encrypted), bytes(Password)));
        }
        return take(crypto::p256::private_key::from_pkcs8_der(bytes(encrypted), bytes(Password)));
    }

    // What the probe of secret_bytes' allocator was shown: the size of each
    // block it let go of, and whether every byte of every one was zero
    struct Shown {
        std::vector<size_t> sizes;
        bool all_zero = true;
    };

    Shown shown;

    void record(const void* block, size_t n) noexcept {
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
        const wiping_probe::Hold hold{crypto::detail::WipingPolicy::probe, record, [] { shown = Shown{}; }};

        static size_t count(size_t n) {
            const std::lock_guard<std::mutex> g(wiping_probe::lock());
            return size_t(std::count(shown.sizes.begin(), shown.sizes.end(), n));
        }

        static bool all_zero() {
            return wiping_probe::read(shown.all_zero);
        }
    };

    // The one answer of a decryption no MAC authenticated (RULES 14.32):
    // the code and message of a padding that does not read, the site's prefix
    // first
    const char* const Wrong = "the key does not decrypt (a wrong password?)";
    const char* const Pkcs12Wrong = "sgcl::crypto::pkcs12: the content does not decrypt (a wrong password?)";

    ::testing::AssertionResult the_one_answer(const crypto::error& e, const std::string& want) {
        if (e.code() == crypto::errc::authentication && message(e) == want) {
            return ::testing::AssertionSuccess();
        }
        return ::testing::AssertionFailure() << "code " << int(e.code()) << ", \"" << message(e) << "\", not authentication, \"" << want << "\"";
    }

    // Every password form that decrypts sealed (an EncryptedPrivateKeyInfo
    // of plain) and pem_trad (plain under OpenSSL's traditional headers),
    // with the password: each fails with the one answer
    void every_form_answers_wrong(const std::string& sealed, const std::string& pem_trad, const std::string& password, const std::string& what) {
        auto r = pkcs8::decrypt(bytes(sealed), bytes(password));
        ASSERT_FALSE(r) << what;
        EXPECT_TRUE(the_one_answer(r.error(), std::string("sgcl::crypto::pkcs8: ") + Wrong)) << what << ": pkcs8::decrypt";
        auto k = crypto::p256::private_key::from_pem(bytes(pem("ENCRYPTED PRIVATE KEY", sealed)), bytes(password));
        ASSERT_FALSE(k) << what;
        EXPECT_TRUE(the_one_answer(k.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << what << ": from_pem, PKCS #8";
        auto der = crypto::p256::private_key::from_pkcs8_der(bytes(sealed), bytes(password));
        ASSERT_FALSE(der) << what;
        EXPECT_TRUE(the_one_answer(der.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << what << ": from_pkcs8_der";
        auto rsa = crypto::rsa::private_key::from_pkcs8_der(bytes(sealed), bytes(password));
        ASSERT_FALSE(rsa) << what;
        EXPECT_TRUE(the_one_answer(rsa.error(), std::string("sgcl::crypto::rsa: ") + Wrong)) << what << ": rsa from_pkcs8_der";
        auto jwk = crypto::jose::jwk::from_pem(string(pem("ENCRYPTED PRIVATE KEY", sealed)), bytes(password));
        ASSERT_FALSE(jwk) << what;
        EXPECT_TRUE(the_one_answer(jwk.error(), std::string("sgcl::crypto::jose::jwk: ") + Wrong)) << what << ": jwk::from_pem";
        if (!pem_trad.empty()) {
            auto t = crypto::p256::private_key::from_pem(bytes(pem_trad), bytes(password));
            ASSERT_FALSE(t) << what;
            EXPECT_TRUE(the_one_answer(t.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << what << ": from_pem, traditional";
        }
    }
}

// A PKCS #12 shrouded key bag whose PrivateKeyInfo is BER, in every form, read
// to the key OpenSSL reads from the same file (the MAC verified)
TEST(Pkcs8_Ber, ShroudedKeyBagReadsToOpensslsKey) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    for (const Key& k : keys(d)) {
        for (const Form& f : Forms) {
            const std::string what = std::string(k.name) + ", " + f.name;
            const std::string file = p12_of(form_of(k.pkcs8, f));
            const std::string path = d / (std::string(k.name) + "-" + std::to_string(&f - Forms) + ".p12");
            write(path, file);
            const std::string want = openssl_reads(path, true);
            ASSERT_TRUE(same_key(want, k.pkcs8)) << what << ": OpenSSL reads the file to the key it was made of";
            auto r = crypto::pkcs12::parse(bytes(file), bytes(Password));
            ASSERT_TRUE(r) << what << ": " << message(r.error());
            EXPECT_EQ(r->key_kind(), std::string(k.name) == "rsa" ? crypto::x509::key_kind::rsa : crypto::x509::key_kind::p256) << what;
            EXPECT_TRUE(same_key(text(r->key_pkcs8().as_span()), want)) << what;
        }
    }
}

// The same PrivateKeyInfo in an ENCRYPTED PRIVATE KEY, and the key's
// traditional form under RFC 1421 headers, read by pkcs8::decrypt, the key
// types' from_pem and from_pkcs8_der to the key OpenSSL reads
TEST(Pkcs8_Ber, EncryptedPemReadsToOpensslsKey) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    for (const Key& k : keys(d)) {
        for (const Form& f : Forms) {
            const std::string what = std::string(k.name) + ", " + f.name;
            const std::string i = std::to_string(&f - Forms);
            const std::string sealed = epki(form_of(k.pkcs8, f));
            const std::string p8 = pem("ENCRYPTED PRIVATE KEY", sealed);
            write(d / (std::string(k.name) + "-" + i + ".p8.pem"), p8);
            ASSERT_TRUE(same_key(openssl_reads(d / (std::string(k.name) + "-" + i + ".p8.pem"), false), k.pkcs8)) << what << " (PKCS #8): OpenSSL's key";
            auto plain = pkcs8::decrypt(bytes(sealed), bytes(Password));
            ASSERT_TRUE(plain) << what << ": " << message(plain.error());
            EXPECT_TRUE(same_key(text(plain->as_span()), k.pkcs8)) << what << ": pkcs8::decrypt gives DER";
            vector<byte> owned(reinterpret_cast<const byte*>(sealed.data()), reinterpret_cast<const byte*>(sealed.data()) + sealed.size());
            auto family = pkcs8::decrypt(owned, bytes(Password));
            ASSERT_TRUE(family) << what << " (the family form): " << message(family.error());
            EXPECT_TRUE(same_key(text(family->as_span()), k.pkcs8)) << what << " (the family form)";
            EXPECT_TRUE(same_key(from_pem(k, p8, Password), k.pkcs8)) << what << ": from_pem";
            EXPECT_TRUE(same_key(from_pkcs8_der(k, sealed), k.pkcs8)) << what << ": from_pkcs8_der";

            if (f.probe) {
                continue;   // the probe's form is of a PrivateKeyInfo
            }
            const std::string trad = traditional(k.label, form_of(k.traditional, f));
            const std::string path = d / (std::string(k.name) + "-" + i + ".trad.pem");
            write(path, trad);
            ASSERT_TRUE(same_key(openssl_reads(path, false), k.pkcs8)) << what << " (traditional): OpenSSL's key";
            crypto::error e;
            EXPECT_TRUE(same_key(from_pem(k, trad, Password, &e), k.pkcs8)) << what << " (traditional): from_pem: " << message(e);
        }
    }
}

// A plaintext whose padding reads (the right password) and that is not one
// SEQUENCE in DER or BER (text, bytes after a SEQUENCE, an indefinite length
// never ended, BER whose definite form cannot be written): where no MAC
// authenticated the decryption (pkcs8, both encrypted PEM forms,
// from_pkcs8_der, jwk::from_pem, PKCS #12 without a MAC) the one answer of a
// padding that does not read; under a PKCS #12 MAC that verified the
// password, the shrouded key bag's own errc::malformed (DESIGN 844)
TEST(Pkcs8_Ber, PlaintextThatIsNotOneSequence) {
    const std::string plains[] = {
        "not a key at all",
        std::string("\x30\x03\x02\x01\x00\x00", 6),
        std::string("\x30\x80\x02\x01\x00", 5),
        std::string("\x30\x80\x2C\x03\x04\x01\xFF\x00\x00", 9),
    };
    for (const std::string& plain : plains) {
        const std::string what = "a plaintext of " + std::to_string(plain.size()) + " bytes";
        every_form_answers_wrong(epki(plain, 1), traditional("EC PRIVATE KEY", plain), Password, what);

        auto p = crypto::pkcs12::parse(bytes(p12_of(plain)), bytes(Password));
        ASSERT_FALSE(p);
        EXPECT_EQ(p.error().code(), crypto::errc::malformed) << message(p.error());
        EXPECT_EQ(message(p.error()), "sgcl::crypto::pkcs12: a shrouded key bag decrypts, but to bytes that are not a PrivateKeyInfo");

        crypto::pkcs12::options o;
        o.allow_no_mac = true;
        auto n = crypto::pkcs12::parse(bytes(p12_of(plain, false)), bytes(Password), o);
        ASSERT_FALSE(n);
        EXPECT_TRUE(the_one_answer(n.error(), Pkcs12Wrong)) << what << ": PKCS #12 without a MAC";
    }
}

// One SEQUENCE that is not a key: pkcs8::decrypt returns it (only one
// SEQUENCE is checked; bytes that read as neither DER nor BER as they
// decrypted), while every password form that reads a key from it answers as a
// wrong password, the key's reader's error being an oracle too (RULES 14.32);
// the forms without a password keep the reader's error. A key of another
// kind (OpenSSL's RSA key under p256) reads so as well
TEST(Pkcs8_Ber, SequenceThatIsNotAKey) {
    const std::string plains[] = {
        std::string("\x30\x03\x02\x01\x00", 5),   // DER: an INTEGER 0
        std::string("\x30\x03\xFF\xFF\xFF", 5),   // its header alone: a tag of no end
    };
    for (const std::string& plain : plains) {
        const std::string what = "a SEQUENCE of " + std::to_string(plain.size()) + " bytes, " + std::to_string(uint8_t(plain[2]));
        const std::string sealed = epki(plain, 1);
        auto r = pkcs8::decrypt(bytes(sealed), bytes(Password));
        ASSERT_TRUE(r) << what << ": " << message(r.error());
        EXPECT_EQ(text(r->as_span()), plain) << what << ": as it decrypted";

        // the reader's own error without a password
        auto plain_key = crypto::p256::private_key::from_pkcs8_der(bytes(plain));
        ASSERT_FALSE(plain_key) << what;
        EXPECT_NE(message(plain_key.error()), std::string("sgcl::crypto::p256: ") + Wrong) << what;

        // the password forms: the one answer
        auto k = crypto::p256::private_key::from_pkcs8_der(bytes(sealed), bytes(Password));
        ASSERT_FALSE(k) << what;
        EXPECT_TRUE(the_one_answer(k.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << what << ": from_pkcs8_der";
        auto e = crypto::p256::private_key::from_pem(bytes(pem("ENCRYPTED PRIVATE KEY", sealed)), bytes(Password));
        ASSERT_FALSE(e) << what;
        EXPECT_TRUE(the_one_answer(e.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << what << ": from_pem, PKCS #8";
        auto t = crypto::p256::private_key::from_pem(bytes(traditional("EC PRIVATE KEY", plain)), bytes(Password));
        ASSERT_FALSE(t) << what;
        EXPECT_TRUE(the_one_answer(t.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << what << ": from_pem, traditional";
        auto j = crypto::jose::jwk::from_pem(string(pem("ENCRYPTED PRIVATE KEY", sealed)), bytes(Password));
        ASSERT_FALSE(j) << what;
        EXPECT_TRUE(the_one_answer(j.error(), std::string("sgcl::crypto::jose::jwk: ") + Wrong)) << what << ": jwk::from_pem";

        // PKCS #12: a key of a kind the module does not have under a MAC
        // that verified, the one answer without a MAC
        auto p = crypto::pkcs12::parse(bytes(p12_of(plain)), bytes(Password));
        ASSERT_FALSE(p) << what;
        EXPECT_EQ(p.error().code(), crypto::errc::unsupported) << what << ": " << message(p.error());
        EXPECT_EQ(message(p.error()), "sgcl::crypto::pkcs12: a private key of a kind the module does not have") << what;
        crypto::pkcs12::options o;
        o.allow_no_mac = true;
        auto n = crypto::pkcs12::parse(bytes(p12_of(plain, false)), bytes(Password), o);
        ASSERT_FALSE(n) << what;
        EXPECT_TRUE(the_one_answer(n.error(), Pkcs12Wrong)) << what << ": PKCS #12 without a MAC";
    }

    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line makes the RSA key of the last case (SGCL_OPENSSL)";
    }
    Dir d;
    const auto all = keys(d);
    const Key& rsa = all[1];
    auto own = crypto::p256::private_key::from_pkcs8_der(bytes(rsa.pkcs8));
    ASSERT_FALSE(own);
    EXPECT_NE(message(own.error()), std::string("sgcl::crypto::p256: ") + Wrong);
    auto sealed = crypto::p256::private_key::from_pkcs8_der(bytes(epki(rsa.pkcs8)), bytes(Password));
    ASSERT_FALSE(sealed);
    EXPECT_TRUE(the_one_answer(sealed.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << "an RSA key under p256";
    ASSERT_TRUE(crypto::rsa::private_key::from_pkcs8_der(bytes(epki(rsa.pkcs8)), bytes(Password)));
}

// The other parts of PKCS #12 a password decrypts (Java's shrouded secret
// bag, an EncryptedData part): each failure in what they decrypt to keeps its
// own errc::malformed under a MAC that verified, and is the one answer
// without a MAC
TEST(Pkcs8_Ber, Pkcs12PartsWithoutAMac) {
    struct Case {
        Part part;
        std::string plain;
        const char* malformed;   // under the MAC
    };
    const Case cases[] = {
        {Part::secret_bag, "not a key at all", "sgcl::crypto::pkcs12: a secret bag whose key does not read"},
        {Part::secret_bag, std::string("\x30\x03\x02\x01\x00", 5), "sgcl::crypto::pkcs12: a secret bag whose key does not read"},
        {Part::encrypted_data, "not SafeContents", "sgcl::crypto::pkcs12: decrypted SafeContents that do not read"},
        {Part::encrypted_data, std::string("\x30\x03\x02\x01\x00", 5), "sgcl::crypto::pkcs12: a SafeBag that does not read"},
    };
    crypto::pkcs12::options o;
    o.allow_no_mac = true;
    for (const Case& c : cases) {
        const std::string what = std::string(name_of(c.part)) + ", " + std::to_string(c.plain.size()) + " bytes";
        auto m = crypto::pkcs12::parse(bytes(p12_of(c.plain, true, c.part)), bytes(Password));
        ASSERT_FALSE(m) << what;
        EXPECT_EQ(m.error().code(), crypto::errc::malformed) << what << ": " << message(m.error());
        EXPECT_EQ(message(m.error()), c.malformed) << what;
        auto n = crypto::pkcs12::parse(bytes(p12_of(c.plain, false, c.part)), bytes(Password), o);
        ASSERT_FALSE(n) << what;
        EXPECT_TRUE(the_one_answer(n.error(), Pkcs12Wrong)) << what << ": without a MAC";
    }
    // the control: a secret bag and an EncryptedData part that read
    const std::string secret = seq({integer(0), seq({oid("1.2.840.113549.2.9")}), octets("a secret")});
    auto s = crypto::pkcs12::parse(bytes(p12_of(secret, false, Part::secret_bag)), bytes(Password), o);
    ASSERT_TRUE(s) << message(s.error());
    EXPECT_EQ(s->secret_count(), 1u);
    auto e = crypto::pkcs12::parse(bytes(p12_of(seq({}), false, Part::encrypted_data)), bytes(Password), o);
    ASSERT_TRUE(e) << message(e.error());
}

// A wrong password gives the one answer whether its padding reads by chance
// or not (OpenSSL's EVP finds a password of each kind), in every form and in
// every part of PKCS #12 without a MAC; with the MAC, the MAC refuses it
TEST(Pkcs8_Ber, WrongPasswordIsAuthentication) {
    const std::string key = std::string("\x30\x03\x02\x01\x00", 5);   // one SEQUENCE: what the right password gives
    // a wrong password of each kind under the plaintext, found by OpenSSL
    auto find = [](const std::string& plain, bool reads) {
        for (int i = 0; i < 100000; ++i) {
            const std::string pw = "wrong-" + std::to_string(i);
            if (padding_reads(plain, pw, 1) == reads) {
                return pw;
            }
        }
        return std::string();
    };
    const std::string fails = find(key, false), passes = find(key, true);
    ASSERT_FALSE(fails.empty());
    ASSERT_FALSE(passes.empty());
    const std::string sealed = epki(key, 1);
    auto right = pkcs8::decrypt(bytes(sealed), bytes(Password));
    ASSERT_TRUE(right) << message(right.error());
    EXPECT_EQ(text(right->as_span()), key);
    every_form_answers_wrong(sealed, "", fails, "a padding that fails");
    every_form_answers_wrong(sealed, "", passes, "a padding that passes by chance");

    // the traditional form's own derivation: a password of each kind
    std::string trad_fails, trad_passes;
    for (int i = 0; i < 100000 && (trad_fails.empty() || trad_passes.empty()); ++i) {
        bool ok = true;
        const std::string pw = "wrong-" + std::to_string(i);
        traditional("EC PRIVATE KEY", key, pw, &ok);
        std::string& slot = ok ? trad_passes : trad_fails;
        if (slot.empty()) {
            slot = pw;
        }
    }
    ASSERT_FALSE(trad_fails.empty());
    ASSERT_FALSE(trad_passes.empty());
    for (const std::string& pw : {trad_fails, trad_passes}) {
        auto t = crypto::p256::private_key::from_pem(bytes(traditional("EC PRIVATE KEY", key)), bytes(pw));
        ASSERT_FALSE(t);
        EXPECT_TRUE(the_one_answer(t.error(), std::string("sgcl::crypto::p256: ") + Wrong)) << "traditional, " << pw;
    }

    // PKCS #12 without a MAC: every part, a password of each kind
    crypto::pkcs12::options o;
    o.allow_no_mac = true;
    for (Part part : Parts) {
        const std::string plain = part == Part::encrypted_data ? seq({}) : key;
        for (bool reads : {false, true}) {
            const std::string pw = find(plain, reads);
            ASSERT_FALSE(pw.empty());
            auto n = crypto::pkcs12::parse(bytes(p12_of(plain, false, part, 1)), bytes(pw), o);
            ASSERT_FALSE(n) << name_of(part);
            EXPECT_TRUE(the_one_answer(n.error(), Pkcs12Wrong)) << name_of(part) << (reads ? ", a padding that passes" : ", a padding that fails");
        }
    }

    // PKCS #12: the MAC refuses the password first
    auto p = crypto::pkcs12::parse(bytes(p12_of(key)), bytes(fails));
    ASSERT_FALSE(p);
    EXPECT_EQ(p.error().code(), crypto::errc::authentication);
    EXPECT_EQ(message(p.error()), "sgcl::crypto::pkcs12: the MAC does not verify (a wrong password?)");
}

// The definite form of a BER plaintext lies in a secret_bytes, zeroed when
// it is let go of: a PKCS #12 parse lets go of it once the key is read (one
// block of the key's DER size, which a DER plaintext never makes), pkcs8's
// result is it; a definite form whose writing fails after the key is zeroed
// as well
TEST(Pkcs8_Ber, TheDefiniteFormIsZeroed) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    const auto all = keys(d);
    const Key& k = all[0];   // P-256: a PrivateKeyInfo past secret_bytes' 64 inline bytes
    ASSERT_GT(k.pkcs8.size(), crypto::secret_bytes::inline_capacity);
    for (const Form& f : Forms) {
        const std::string file = p12_of(form_of(k.pkcs8, f));
        {
            Probe probe;
            auto r = crypto::pkcs12::parse(bytes(file), bytes(Password));
            ASSERT_TRUE(r) << f.name << ": " << message(r.error());
            EXPECT_EQ(Probe::count(k.pkcs8.size()), f.mode == Ber::der && !f.probe ? 0u : 1u) << f.name << ": the definite form let go of";
            EXPECT_TRUE(Probe::all_zero()) << f.name;
        }
        const std::string sealed = epki(form_of(k.pkcs8, f));
        {
            Probe probe;
            {
                auto r = pkcs8::decrypt(bytes(sealed), bytes(Password));
                ASSERT_TRUE(r) << f.name << ": " << message(r.error());
                EXPECT_EQ(Probe::count(k.pkcs8.size()), 0u) << f.name << ": the definite form is the result";
            }
            // a DER plaintext is the result itself, its block the ciphertext's size
            EXPECT_EQ(Probe::count(k.pkcs8.size()), f.mode == Ber::der && !f.probe ? 0u : 1u) << f.name << ": the result let go of";
            EXPECT_TRUE(Probe::all_zero()) << f.name;
        }
    }
    // the key's elements, then a UTF8String in a piece that is not UTF-8:
    // the first walk takes it, the writing of the definite form fails on it
    // with the key written already
    const Head top = head(k.pkcs8, 0);
    const std::string body = k.pkcs8.substr(top.size, top.length);
    const std::string broken = "\x30\x80" + body + std::string("\x2C\x03\x04\x01\xFF\x00\x00", 7);
    const std::string definite = tlv(0x30, body + std::string("\x0C\x01\xFF", 3));
    Probe probe;
    auto r = pkcs8::decrypt(bytes(epki(broken)), bytes(Password));
    ASSERT_FALSE(r);
    EXPECT_TRUE(the_one_answer(r.error(), std::string("sgcl::crypto::pkcs8: ") + Wrong));
    EXPECT_EQ(Probe::count(definite.size()), 1u) << "the definite form written in part";
    EXPECT_TRUE(Probe::all_zero());
}
