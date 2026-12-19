//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Encrypted private keys (pkcs8.h, the password-taking from_pem / to_pem of
// the key types) against OpenSSL 3.6, both ways: keys OpenSSL seals under
// every encryption it writes — PBES2 with AES, 3DES, DES, RC2 and scrypt,
// PBES1, the PBEs of PKCS #12, the traditional DEK-Info form — read here to
// the key OpenSSL was given; keys sealed here (PBKDF2 and scrypt) read by
// `openssl pkey`. Under them the legacy ciphers of detail/legacy_cipher.h
// (DES, 3DES, RC2) against the standards' vectors and against OpenSSL's
// EVP. And the contract at its boundaries: wrong passwords of every family,
// the iteration and memory limits, RC4 named, truncated and padded input,
// iterations of 0, a key moved from, the managed pages searched for the key.
#include <sgcl/encoding/base64.h>
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/own_new_probe.h>
#include <tests/managed_scan.h>

#include <sgcl/crypto.h>
#include <sgcl/net/tls.h>
#include <src/crypto/detail/legacy_cipher.h>   // the legacy ciphers read (the library's, DESIGN 571)
#include <src/crypto/detail/pbe.h>

#include <openssl/evp.h>
#include <openssl/provider.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

using namespace sgcl;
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
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_pkcs8_" + std::to_string(::getpid()));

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

    std::vector<uint8_t> unhex(const std::string& h) {
        std::vector<uint8_t> out(h.size() / 2);
        for (size_t i = 0; i < out.size(); ++i) {
            out[i] = uint8_t(std::stoul(h.substr(2 * i, 2), nullptr, 16));
        }
        return out;
    }

    template<class R>
    crypto::errc code(const R& r) {
        return r ? crypto::errc{} : r.error().code();
    }

    template<class R>
    std::string message(const R& r) {
        return r ? std::string() : std::string(r.error().message().as_string_view());
    }

    // OpenSSL's legacy provider (DES, RC2) beside its default one, loaded
    // once for the process
    bool legacy_loaded() {
        static const bool ok = OSSL_PROVIDER_load(nullptr, "legacy") != nullptr && OSSL_PROVIDER_load(nullptr, "default") != nullptr;
        return ok;
    }

    // CBC encryption by OpenSSL's EVP, no padding
    std::vector<uint8_t> evp_cbc(const char* name, const std::vector<uint8_t>& key, const std::vector<uint8_t>& iv, const std::vector<uint8_t>& in,
                                 int rc2_bits = 0) {
        EVP_CIPHER* c = EVP_CIPHER_fetch(nullptr, name, nullptr);
        EXPECT_NE(c, nullptr) << name;
        if (!c) {
            return {};
        }
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex2(ctx, c, nullptr, nullptr, nullptr);
        EVP_CIPHER_CTX_set_key_length(ctx, int(key.size()));
        if (rc2_bits) {
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_SET_RC2_KEY_BITS, rc2_bits, nullptr);
        }
        EVP_EncryptInit_ex2(ctx, nullptr, key.data(), iv.data(), nullptr);
        EVP_CIPHER_CTX_set_padding(ctx, 0);
        std::vector<uint8_t> out(in.size() + 16);
        int n = 0, m = 0;
        EVP_EncryptUpdate(ctx, out.data(), &n, in.data(), int(in.size()));
        EVP_EncryptFinal_ex(ctx, out.data() + n, &m);
        out.resize(size_t(n + m));
        EVP_CIPHER_CTX_free(ctx);
        EVP_CIPHER_free(c);
        return out;
    }

    std::vector<uint8_t> random_bytes(size_t n, uint32_t seed) {
        std::mt19937 g(seed);
        std::vector<uint8_t> out(n);
        for (auto& b : out) {
            b = uint8_t(g());
        }
        return out;
    }

    // The key types and how OpenSSL makes each
    struct Kind {
        const char* name;
        const char* genpkey;
        bool traditional;    // OpenSSL writes it in the traditional form (RSA, EC)
    };

    constexpr Kind Kinds[] = {
        {"rsa", "-algorithm RSA -pkeyopt rsa_keygen_bits:2048", true},
        {"p256", "-algorithm EC -pkeyopt ec_paramgen_curve:P-256", true},
        {"p384", "-algorithm EC -pkeyopt ec_paramgen_curve:P-384", true},
        {"p521", "-algorithm EC -pkeyopt ec_paramgen_curve:P-521", true},
        {"ed25519", "-algorithm ED25519", false},
        {"x25519", "-algorithm X25519", false},
        {"ed448", "-algorithm ED448", false},   // the encrypted forms of mixin::private_key (DESIGN 647)
        {"x448", "-algorithm X448", false},
    };

    // The key's PKCS #8 as the module re-encodes it, of PEM text with an
    // optional password: one string per kind, so that two reads compare
    expected<std::string, crypto::error> reencoded(const std::string& kind, const std::string& pem, const std::string* password,
                                                   const pkcs8::options& o = {}) {
        auto go = [&](auto r) -> expected<std::string, crypto::error> {
            if (!r) {
                return unexpected(r.error());
            }
            return text(r->to_pkcs8_der().as_span());
        };
        if (kind == "rsa") {
            return password ? go(crypto::rsa::private_key::from_pem(bytes(pem), bytes(*password), o)) : go(crypto::rsa::private_key::from_pem(bytes(pem)));
        }
        if (kind == "p256") {
            return password ? go(crypto::p256::private_key::from_pem(bytes(pem), bytes(*password), o)) : go(crypto::p256::private_key::from_pem(bytes(pem)));
        }
        if (kind == "p384") {
            return password ? go(crypto::p384::private_key::from_pem(bytes(pem), bytes(*password), o)) : go(crypto::p384::private_key::from_pem(bytes(pem)));
        }
        if (kind == "p521") {
            return password ? go(crypto::p521::private_key::from_pem(bytes(pem), bytes(*password), o)) : go(crypto::p521::private_key::from_pem(bytes(pem)));
        }
        if (kind == "ed25519") {
            return password ? go(crypto::ed25519::private_key::from_pem(bytes(pem), bytes(*password), o))
                            : go(crypto::ed25519::private_key::from_pem(bytes(pem)));
        }
        if (kind == "ed448") {
            return password ? go(crypto::ed448::private_key::from_pem(bytes(pem), bytes(*password), o)) : go(crypto::ed448::private_key::from_pem(bytes(pem)));
        }
        if (kind == "x448") {
            return password ? go(crypto::x448::private_key::from_pem(bytes(pem), bytes(*password), o)) : go(crypto::x448::private_key::from_pem(bytes(pem)));
        }
        return password ? go(crypto::x25519::private_key::from_pem(bytes(pem), bytes(*password), o)) : go(crypto::x25519::private_key::from_pem(bytes(pem)));
    }
}

// FIPS 46-3's worked example and the RFC 2268 §5 vectors, each decrypted
TEST(Crypto_Pkcs8, LegacyCipherVectors) {
    using namespace crypto::detail;
    auto k = unhex("133457799BBCDFF1");
    DesKey dk;
    des_schedule(k.data(), dk);
    EXPECT_EQ(des_block(dk, 0x0123456789ABCDEFull, false), 0x85E813540F0AB405ull);
    EXPECT_EQ(des_block(dk, 0x85E813540F0AB405ull, true), 0x0123456789ABCDEFull);
    struct V {
        const char* key;
        unsigned bits;
        const char* pt;
        const char* ct;
    };
    const V vectors[] = {{"0000000000000000", 63, "0000000000000000", "ebb773f993278eff"},
                         {"ffffffffffffffff", 64, "ffffffffffffffff", "278b27e42e2f0d49"},
                         {"3000000000000000", 64, "1000000000000001", "30649edf9be7d2c2"},
                         {"88", 64, "0000000000000000", "61a8a244adacccf0"},
                         {"88bca90e90875a", 64, "0000000000000000", "6ccf4308974c267f"},
                         {"88bca90e90875a7f0f79c384627bafb2", 64, "0000000000000000", "1a807d272bbe5db1"},
                         {"88bca90e90875a7f0f79c384627bafb2", 128, "0000000000000000", "2269552ab0f85ca6"},
                         {"88bca90e90875a7f0f79c384627bafb216f80a6f85920584c42fceb0be255daf1e", 129, "0000000000000000", "5b78d3a43dfff1f1"}};
    for (const auto& v : vectors) {
        auto key = unhex(v.key), pt = unhex(v.pt), ct = unhex(v.ct);
        Rc2Key rk;
        rc2_schedule(key.data(), key.size(), v.bits, rk);
        uint8_t out[8];
        rc2_decrypt_block(rk, ct.data(), out);
        EXPECT_EQ(std::memcmp(out, pt.data(), 8), 0) << v.ct;
        rc2_encrypt_block(rk, pt.data(), out);
        EXPECT_EQ(std::memcmp(out, ct.data(), 8), 0) << v.ct;
    }
}

// CBC over random data: OpenSSL's EVP encrypts, the module decrypts
TEST(Crypto_Pkcs8, LegacyCipherCbcAgainstOpenssl) {
    using namespace crypto::detail;
    ASSERT_TRUE(legacy_loaded()) << "OpenSSL's legacy provider (DES, RC2) is the oracle of this test";
    const auto data = random_bytes(4096, 7);
    const auto iv = random_bytes(8, 8);
    {
        auto key = random_bytes(24, 9);
        auto ct = evp_cbc("DES-EDE3-CBC", key, iv, data);
        DesKey dk[3];
        for (int i = 0; i < 3; ++i) {
            des_schedule(key.data() + 8 * i, dk[i]);
        }
        std::vector<uint8_t> out(ct.size());
        des_cbc_decrypt(dk, 3, iv.data(), ct.data(), out.data(), ct.size());
        EXPECT_EQ(out, data) << "3DES";
        // in place
        des_cbc_decrypt(dk, 3, iv.data(), ct.data(), ct.data(), ct.size());
        EXPECT_EQ(ct, data) << "3DES in place";
    }
    {
        auto key = random_bytes(8, 10);
        auto ct = evp_cbc("DES-CBC", key, iv, data);
        DesKey dk;
        des_schedule(key.data(), dk);
        std::vector<uint8_t> out(ct.size());
        des_cbc_decrypt(&dk, 1, iv.data(), ct.data(), out.data(), ct.size());
        EXPECT_EQ(out, data) << "DES";
    }
    for (int bits : {40, 64, 128}) {
        auto key = random_bytes(size_t(bits / 8), uint32_t(bits));
        auto ct = evp_cbc("RC2-CBC", key, iv, data, bits);
        Rc2Key rk;
        rc2_schedule(key.data(), key.size(), unsigned(bits), rk);
        std::vector<uint8_t> out(ct.size());
        rc2_cbc_decrypt(rk, iv.data(), ct.data(), out.data(), ct.size());
        EXPECT_EQ(out, data) << "RC2-" << bits;
    }
}

// Every encryption OpenSSL writes, over P-256, read to the key OpenSSL was given
TEST(Crypto_Pkcs8, ReadsWhatOpensslSeals) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    const std::string o = openssl() + " ";
    const std::string legacy = " -provider legacy -provider default";
    ASSERT_EQ(sh(o + "genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + d / "k.pem"), 0);
    const std::string plain = read(d / "k.pem");
    auto want = reencoded("p256", plain, nullptr);
    ASSERT_TRUE(want);
    const std::string pw = "s3cret pass";
    struct Case {
        const char* name;
        std::string args;
    };
    const Case cases[] = {
        {"PBES2 default (AES-256-CBC, HMAC-SHA-256)", "pkcs8 -topk8"},
        {"PBES2 AES-128-CBC HMAC-SHA-1", "pkcs8 -topk8 -v2 aes-128-cbc -v2prf hmacWithSHA1"},
        {"PBES2 AES-192-CBC HMAC-SHA-512", "pkcs8 -topk8 -v2 aes-192-cbc -v2prf hmacWithSHA512"},
        {"PBES2 AES-256-CBC HMAC-SHA-384", "pkcs8 -topk8 -v2 aes-256-cbc -v2prf hmacWithSHA384"},
        {"PBES2 AES-256-CBC HMAC-SHA-224", "pkcs8 -topk8 -v2 aes-256-cbc -v2prf hmacWithSHA224"},
        {"PBES2 DES-EDE3-CBC", "pkcs8 -topk8 -v2 des3" + legacy},
        {"PBES2 DES-CBC", "pkcs8 -topk8 -v2 des" + legacy},
        {"PBES2 RC2-64", "pkcs8 -topk8 -v2 rc2-64-cbc" + legacy},
        {"PBES2 RC2-40", "pkcs8 -topk8 -v2 rc2-40-cbc" + legacy},
        {"PBES2 RC2-128", "pkcs8 -topk8 -v2 rc2-cbc" + legacy},
        {"PBES2 scrypt", "pkcs8 -topk8 -scrypt"},
        {"PBES1 MD5-DES", "pkcs8 -topk8 -v1 PBE-MD5-DES" + legacy},
        {"PBES1 MD5-RC2-64", "pkcs8 -topk8 -v1 PBE-MD5-RC2-64" + legacy},
        {"PBES1 SHA1-DES", "pkcs8 -topk8 -v1 PBE-SHA1-DES" + legacy},
        {"PBES1 SHA1-RC2-64", "pkcs8 -topk8 -v1 PBE-SHA1-RC2-64" + legacy},
        {"PKCS #12 3DES", "pkcs8 -topk8 -v1 PBE-SHA1-3DES" + legacy},
        {"PKCS #12 2-key 3DES", "pkcs8 -topk8 -v1 PBE-SHA1-2DES" + legacy},
        {"PKCS #12 RC2-128", "pkcs8 -topk8 -v1 PBE-SHA1-RC2-128" + legacy},
        {"PKCS #12 RC2-40", "pkcs8 -topk8 -v1 PBE-SHA1-RC2-40" + legacy},
        {"traditional AES-256-CBC", "ec -aes256"},
        {"traditional AES-128-CBC", "ec -aes128"},
        {"traditional AES-192-CBC", "ec -aes192"},
        {"traditional DES-EDE3-CBC", "ec -des3"},
        {"traditional DES-CBC", "ec -des" + legacy},
    };
    for (const auto& c : cases) {
        const std::string out = d / "sealed.pem";
        std::filesystem::remove(out);
        ASSERT_EQ(sh(o + c.args + " -in " + d / "k.pem" + " -out " + out + " -passout pass:'" + pw + "'"), 0) << c.name;
        const std::string sealed = read(out);
        auto got = reencoded("p256", sealed, &pw);
        ASSERT_TRUE(got) << c.name << ": " << got.error().message().as_string_view();
        EXPECT_EQ(*got, *want) << c.name;
        // a wrong password: errc::authentication with the one message
        const std::string wrong = "s3cret pasS";
        auto bad = crypto::p256::private_key::from_pem(bytes(sealed), bytes(wrong));
        EXPECT_EQ(code(bad), crypto::errc::authentication) << c.name;
        EXPECT_EQ(message(bad), "sgcl::crypto::p256: the key does not decrypt (a wrong password?)") << c.name;
        // without a password: the key is encrypted
        auto none = crypto::p256::private_key::from_pem(bytes(sealed));
        EXPECT_EQ(code(none), crypto::errc::authentication) << c.name;
        EXPECT_EQ(message(none), "sgcl::crypto::p256: the key is encrypted: from_pem(text, password)") << c.name;
        // the DER form through from_pkcs8_der and pkcs8::decrypt
        if (std::string(c.name).rfind("traditional", 0) != 0) {
            ASSERT_EQ(sh(o + "pkcs8 -topk8 -nocrypt -in " + d / "k.pem" + " -outform DER -out " + d / "k.der"), 0);
            ASSERT_EQ(sh(o + c.args + " -in " + d / "k.pem" + " -outform DER -out " + d / "sealed.der" + " -passout pass:'" + pw + "'"), 0);
            const std::string der = read(d / "sealed.der");
            auto k = crypto::p256::private_key::from_pkcs8_der(bytes(der), bytes(pw));
            ASSERT_TRUE(k) << c.name << ": " << k.error().message().as_string_view();
            EXPECT_EQ(text(k->to_pkcs8_der().as_span()), *want) << c.name;
            auto pki = pkcs8::decrypt(bytes(der), bytes(pw));
            ASSERT_TRUE(pki) << c.name;
            EXPECT_EQ(text(pki->as_span()), read(d / "k.der")) << c.name << ": the PrivateKeyInfo OpenSSL sealed";
        }
    }
}

// Every kind of key, sealed by OpenSSL under its default PBES2, a legacy PBE
// and (RSA, EC) the traditional form, read here
TEST(Crypto_Pkcs8, ReadsEveryKind) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    const std::string o = openssl() + " ";
    const std::string pw = "pw";
    for (const auto& kind : Kinds) {
        const std::string k = d / (std::string(kind.name) + ".pem");
        ASSERT_EQ(sh(o + "genpkey " + kind.genpkey + " -out " + k), 0) << kind.name;
        auto want = reencoded(kind.name, read(k), nullptr);
        ASSERT_TRUE(want) << kind.name;
        std::vector<std::string> args = {"pkcs8 -topk8", "pkcs8 -topk8 -v1 PBE-SHA1-3DES -provider legacy -provider default"};
        if (kind.traditional) {
            args.push_back(std::string(kind.name) == "rsa" ? "rsa -traditional -aes256" : "ec -aes256");
        }
        for (const auto& a : args) {
            const std::string out = d / "sealed.pem";
            std::filesystem::remove(out);
            ASSERT_EQ(sh(o + a + " -in " + k + " -out " + out + " -passout pass:" + pw), 0) << kind.name << " " << a;
            auto got = reencoded(kind.name, read(out), &pw);
            ASSERT_TRUE(got) << kind.name << " " << a << ": " << got.error().message().as_string_view();
            EXPECT_EQ(*got, *want) << kind.name << " " << a;
        }
    }
}

// Keys sealed here, read by OpenSSL to the same public key (PBKDF2 at the
// default count, and scrypt)
TEST(Crypto_Pkcs8, OpensslReadsWhatIsSealedHere) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    const std::string o = openssl() + " ";
    auto check = [&](const std::string& name, const std::string& sealed, const std::string& public_der, const std::string& pw) {
        write(d / "ours.pem", sealed);
        const std::string read_key = o + "pkey -in " + d / "ours.pem" + " -passin pass:'" + pw + "' -pubout -outform DER -out " + d / "pub.der";
        const int rc = std::system((read_key + " < /dev/null > " + d / "err.txt" + " 2>&1").c_str());
        ASSERT_EQ(rc, 0) << name << ": " << read(d / "err.txt") << " (the file: " << read(d / "ours.pem").size() << " bytes)";
        EXPECT_EQ(read(d / "pub.der"), public_der) << name;
        EXPECT_NE(sh(o + "pkey -in " + d / "ours.pem" + " -passin pass:wrong -noout"), 0) << name << ": a wrong password read";
    };
    auto pub = [](const crypto::x509::signing_key& k) {
        auto b = k.public_key_der();
        return text(b);
    };
    const pkcs8::options fast{.iterations = 1000, .scrypt = {.cost = 1024, .block_size = 8, .parallelism = 1}};
    const pkcs8::options fast_scrypt{.kdf = pkcs8::kdf::scrypt, .scrypt = {.cost = 1024, .block_size = 8, .parallelism = 1}};
    {
        auto k = crypto::p256::private_key::generate();
        check("P-256 PBKDF2 600000", text(k.to_pem(crypto::secret_text("pw").as_span()).as_span()), pub(k), "pw");
        check("P-256 scrypt", text(k.to_pem(crypto::secret_text("pw").as_span(), fast_scrypt).as_span()), pub(k), "pw");
    }
    {
        auto k = crypto::p384::private_key::generate();
        check("P-384", text(k.to_pem(crypto::secret_text("pw").as_span(), fast).as_span()), pub(k), "pw");
    }
    {
        auto k = crypto::p521::private_key::generate();
        check("P-521", text(k.to_pem(crypto::secret_text("pw").as_span(), fast).as_span()), pub(k), "pw");
    }
    {
        auto k = crypto::ed25519::private_key::generate();
        check("Ed25519", text(k.to_pem(crypto::secret_text("zażółć").as_span(), fast).as_span()), pub(k), "zażółć");
    }
    {
        auto k = crypto::rsa::private_key::generate(2048);
        check("RSA", text(k.to_pem(crypto::secret_text("pw").as_span(), fast_scrypt).as_span()), pub(k), "pw");
    }
    {
        auto k = crypto::x25519::private_key::generate();
        write(d / "ours.pem", text(k.to_pem(crypto::secret_text("pw").as_span(), fast).as_span()));
        ASSERT_EQ(sh(o + "pkey -in " + d / "ours.pem" + " -passin pass:pw -outform DER -out " + d / "x.der"), 0);
        EXPECT_EQ(read(d / "x.der"), text(k.to_pkcs8_der().as_span())) << "X25519";
    }
    {
        // Ed448 and X448: the encrypted forms of mixin::private_key (DESIGN 647)
        auto k = crypto::ed448::private_key::generate();
        auto spki = k.public_key().to_pkix_der();
        check("Ed448", text(k.to_pem(crypto::secret_text("pw").as_span(), fast).as_span()), text(span<const byte>(spki.data(), spki.size())), "pw");
        auto x = crypto::x448::private_key::generate();
        write(d / "ours.pem", text(x.to_pem(crypto::secret_text("pw").as_span(), fast).as_span()));
        ASSERT_EQ(sh(o + "pkey -in " + d / "ours.pem" + " -passin pass:pw -outform DER -out " + d / "x.der"), 0);
        EXPECT_EQ(read(d / "x.der"), text(x.to_pkcs8_der().as_span())) << "X448";
        auto der = x.to_pkcs8_der(crypto::secret_text("pw").as_span(), fast);
        write(d / "ours.der", text(span<const byte>(der.data(), der.size())));
        ASSERT_EQ(sh(o + "pkey -inform DER -in " + d / "ours.der" + " -passin pass:pw -outform DER -out " + d / "x.der"), 0);
        EXPECT_EQ(read(d / "x.der"), text(x.to_pkcs8_der().as_span())) << "X448, DER";
    }
    {
        auto k = crypto::p256::ecdh_key::generate();
        auto der = k.to_pkcs8_der(crypto::secret_text("pw").as_span(), fast);
        write(d / "ours.der", text(span<const byte>(der.data(), der.size())));
        ASSERT_EQ(sh(o + "pkey -inform DER -in " + d / "ours.der" + " -passin pass:pw -outform DER -out " + d / "x.der"), 0);
        auto back = crypto::p256::ecdh_key::from_pkcs8_der(bytes(read(d / "x.der")));
        ASSERT_TRUE(back);
        EXPECT_TRUE(back->public_key() == k.public_key()) << "P-256 ECDH, DER";
    }
}

// Sealed and read here for every kind, the iterations and scrypt costs as written
TEST(Crypto_Pkcs8, RoundTripEveryKind) {
    const pkcs8::options fast{.iterations = 1000};
    auto rt = [&](const auto& k, const char* name) {
        using K = std::decay_t<decltype(k)>;
        auto pem = k.to_pem(crypto::secret_text("pw").as_span(), fast);
        EXPECT_TRUE(pem.as_string_view().starts_with("-----BEGIN ENCRYPTED PRIVATE KEY-----\n")) << name;
        auto back = K::from_pem(pem.as_span(), crypto::secret_text("pw").as_span());
        ASSERT_TRUE(back) << name;
        EXPECT_TRUE(back->to_pkcs8_der() == k.to_pkcs8_der()) << name;
        auto der = k.to_pkcs8_der(crypto::secret_text("pw").as_span(), fast);
        auto back2 = K::from_pkcs8_der(der, crypto::secret_text("pw").as_span());
        ASSERT_TRUE(back2) << name;
        EXPECT_TRUE(back2->to_pkcs8_der() == k.to_pkcs8_der()) << name;
        EXPECT_EQ(code(K::from_pkcs8_der(der, crypto::secret_text("Pw").as_span())), crypto::errc::authentication) << name;
    };
    rt(crypto::p256::private_key::generate(), "P-256");
    rt(crypto::p384::private_key::generate(), "P-384");
    rt(crypto::p521::private_key::generate(), "P-521");
    rt(crypto::p256::ecdh_key::generate(), "P-256 ECDH");
    rt(crypto::p384::ecdh_key::generate(), "P-384 ECDH");
    rt(crypto::p521::ecdh_key::generate(), "P-521 ECDH");
    rt(crypto::ed25519::private_key::generate(), "Ed25519");
    rt(crypto::x25519::private_key::generate(), "X25519");
    rt(crypto::rsa::private_key::generate(2048), "RSA");
    rt(crypto::ed448::private_key::generate(), "Ed448");
    rt(crypto::x448::private_key::generate(), "X448");
}

// The PBKDF2 count a key from outside may ask by default: 1 000 000, as
// pkcs12 has it for the same structure in a .p12, not 10 000 000 (ten times
// the derivation at the cap, whose CPU time the test prints); at the cap
// read, past it errc::unsupported naming the option before the derivation
// (its CPU time under a tenth of the derivation's at the cap, measured in
// the same run); raised by the program (DESIGN 1000)
TEST(Crypto_Pkcs8, IterationCapByDefault) {
    auto cpu = [] {
        timespec t{};
        ::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
    };
    auto k = crypto::ed25519::private_key::generate();
    auto at = pkcs8::encrypt(k.to_pkcs8_der(), crypto::secret_text("pw").as_span(), {.iterations = 1000000});
    double before = cpu();
    auto read = pkcs8::decrypt(at, text_bytes("pw"));
    const double derivation = cpu() - before;
    ASSERT_TRUE(read) << message(read);
    auto der = pkcs8::encrypt(k.to_pkcs8_der(), crypto::secret_text("pw").as_span(), {.iterations = 1000001});
    before = cpu();
    auto over = pkcs8::decrypt(der, text_bytes("pw"));
    const double refusal = cpu() - before;
    ASSERT_FALSE(over);
    EXPECT_EQ(over.error().code(), crypto::errc::unsupported);
    EXPECT_NE(message(over).find("max_iterations"), std::string::npos) << message(over);
    EXPECT_LT(refusal, derivation / 10) << "refused before the derivation; the derivation at the cap took " << derivation << " s";
    std::printf("pkcs8 at the cap: %.3f s of CPU; refused one above: %.6f s\n", derivation, refusal);
    EXPECT_TRUE(pkcs8::decrypt(der, text_bytes("pw"), {.max_iterations = 1000001}));
}

// The PBES2 parameters written: PBKDF2-HMAC-SHA-256 of the count (600000 by
// default) or scrypt of the costs, AES-256-CBC, 16-byte salt and IV
TEST(Crypto_Pkcs8, WhatIsWritten) {
    using encoding::asn1;
    EXPECT_EQ(pkcs8::options().iterations, 600000u);
    EXPECT_EQ(pkcs8::options().kdf, pkcs8::kdf::pbkdf2);
    EXPECT_EQ(pkcs8::options().max_iterations, 1000000u);   // DESIGN 1000: pkcs12's per derivation
    EXPECT_EQ(pkcs8::options().max_memory, 268435456u);
    auto k = crypto::ed25519::private_key::generate();
    auto der = pkcs8::encrypt(k.to_pkcs8_der(), crypto::secret_text("pw").as_span(), {.iterations = 1234});
    auto e = asn1::parse(der);
    ASSERT_TRUE(e);
    const asn1 alg = (*e)[0];
    EXPECT_EQ(alg[0].as_oid(), optional<asn1::oid>(asn1::oid("1.2.840.113549.1.5.13")));
    EXPECT_EQ(alg[1][0][0].as_oid(), optional<asn1::oid>(asn1::oid("1.2.840.113549.1.5.12")));
    EXPECT_EQ(alg[1][0][1][0].as_bytes()->size(), 16u);
    EXPECT_EQ(alg[1][0][1][1].as_int(), optional<int64_t>(1234));
    EXPECT_EQ(alg[1][0][1][2][0].as_oid(), optional<asn1::oid>(asn1::oid("1.2.840.113549.2.9")));
    EXPECT_EQ(alg[1][1][0].as_oid(), optional<asn1::oid>(asn1::oid("2.16.840.1.101.3.4.1.42")));
    EXPECT_EQ(alg[1][1][1].as_bytes()->size(), 16u);
    // 48 bytes of PKCS #8 in AES-CBC with PKCS #7 padding: four blocks
    EXPECT_EQ((*e)[1].as_bytes()->size(), 64u);
    auto s = pkcs8::encrypt(k.to_pkcs8_der(), crypto::secret_text("pw").as_span(), {.kdf = pkcs8::kdf::scrypt, .scrypt = {.cost = 2048, .block_size = 4, .parallelism = 2}});
    auto se = asn1::parse(s);
    ASSERT_TRUE(se);
    const asn1 sk = (*se)[0][1][0];
    EXPECT_EQ(sk[0].as_oid(), optional<asn1::oid>(asn1::oid("1.3.6.1.4.1.11591.4.11")));
    EXPECT_EQ(sk[1][1].as_int(), optional<int64_t>(2048));
    EXPECT_EQ(sk[1][2].as_int(), optional<int64_t>(4));
    EXPECT_EQ(sk[1][3].as_int(), optional<int64_t>(2));
    EXPECT_TRUE(pkcs8::decrypt(s, text_bytes("pw")));
}

// The contract at its boundaries
TEST(Crypto_Pkcs8, Boundaries) {
    using encoding::asn1;
    auto k = crypto::p256::private_key::generate();
    const auto pki = k.to_pkcs8_der();
    // empty, non-ASCII and non-UTF-8 passwords
    for (const std::string pw : {std::string(), std::string("zażółć gęślą jaźń"), std::string("\xff\xfe\x80", 3)}) {
        auto der = pkcs8::encrypt(pki, bytes(pw), {.iterations = 10});
        auto back = pkcs8::decrypt(der, bytes(pw));
        ASSERT_TRUE(back) << pw.size();
        EXPECT_TRUE(*back == pki);
    }
    // iterations of 0 and scrypt costs out of range: invalid_argument
    EXPECT_THROW(pkcs8::encrypt(pki, crypto::secret_text("pw").as_span(), {.iterations = 0}), std::invalid_argument);
    EXPECT_THROW(pkcs8::encrypt(pki, crypto::secret_text("pw").as_span(), {.kdf = pkcs8::kdf::scrypt, .scrypt = {.cost = 3}}), std::invalid_argument);
    EXPECT_THROW(k.to_pem(crypto::secret_text("pw").as_span(), {.iterations = 0}), std::invalid_argument);
    // the limits: a count one past max_iterations, scrypt's memory past max_memory
    auto der = pkcs8::encrypt(pki, crypto::secret_text("pw").as_span(), {.iterations = 101});
    EXPECT_TRUE(pkcs8::decrypt(der, text_bytes("pw"), {.max_iterations = 101}));
    auto over = pkcs8::decrypt(der, text_bytes("pw"), {.max_iterations = 100});
    EXPECT_EQ(code(over), crypto::errc::unsupported);
    EXPECT_NE(message(over).find("max_iterations"), std::string::npos) << message(over);
    auto sc = pkcs8::encrypt(pki, crypto::secret_text("pw").as_span(), {.kdf = pkcs8::kdf::scrypt, .scrypt = {.cost = 1024, .block_size = 8, .parallelism = 1}});
    EXPECT_TRUE(pkcs8::decrypt(sc, text_bytes("pw"), {.max_memory = 128u * 8 * 1024}));
    auto mem = pkcs8::decrypt(sc, text_bytes("pw"), {.max_memory = 128u * 8 * 1024 - 1});
    EXPECT_EQ(code(mem), crypto::errc::unsupported);
    EXPECT_NE(message(mem).find("max_memory"), std::string::npos) << message(mem);
    // RC4, named
    {
        const asn1 alg = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.1.12.1.1")),
                                         asn1::sequence({asn1::octet_string(kept_bytes(bytes("12345678"))), asn1::integer(1)})});
        auto rc4 = asn1::sequence({alg, asn1::octet_string(kept_bytes(bytes("0123456789abcdef")))}).bytes();
        auto r = pkcs8::decrypt(rc4, text_bytes("pw"));
        EXPECT_EQ(code(r), crypto::errc::unsupported);
        EXPECT_NE(message(r).find("RC4"), std::string::npos) << message(r);
    }
    // an encryption not listed, named
    {
        const asn1 alg = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.3.4"))});
        auto r = pkcs8::decrypt(asn1::sequence({alg, asn1::octet_string(kept_bytes(bytes("0123456789abcdef")))}).bytes(), text_bytes("pw"));
        EXPECT_EQ(code(r), crypto::errc::unsupported);
        EXPECT_NE(message(r).find("1.2.3.4"), std::string::npos) << message(r);
    }
    // data after the structure, a truncated ciphertext, not whole blocks
    {
        std::vector<byte> after(der.begin(), der.end());
        after.push_back(byte{0});
        EXPECT_EQ(code(pkcs8::decrypt(span<const byte>(after.data(), after.size()), text_bytes("pw"))), crypto::errc::malformed);
        auto e = asn1::parse(der);
        auto ct = *(*e)[1].as_bytes();
        auto short_ct = asn1::sequence({(*e)[0], asn1::octet_string(ct.subslice(0, ct.size() - 16))}).bytes();
        auto r = pkcs8::decrypt(short_ct, text_bytes("pw"));
        EXPECT_TRUE(code(r) == crypto::errc::authentication || code(r) == crypto::errc::malformed);
        auto odd = asn1::sequence({(*e)[0], asn1::octet_string(ct.subslice(0, ct.size() - 1))}).bytes();
        EXPECT_EQ(code(pkcs8::decrypt(odd, text_bytes("pw"))), crypto::errc::malformed);
        auto none = asn1::sequence({(*e)[0], asn1::octet_string(slice<const byte>())}).bytes();
        EXPECT_EQ(code(pkcs8::decrypt(none, text_bytes("pw"))), crypto::errc::malformed);
        EXPECT_EQ(code(pkcs8::decrypt(bytes("not DER"), text_bytes("pw"))), crypto::errc::malformed);
        EXPECT_EQ(code(pkcs8::decrypt(slice<const byte>(), text_bytes("pw"))), crypto::errc::malformed);
    }
    // RC2 parameter versions: one that names no key size
    {
        const asn1 kdf = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.1.5.12")),
                                         asn1::sequence({asn1::octet_string(kept_bytes(bytes("saltsalt"))), asn1::integer(1), asn1::integer(8)})});
        const asn1 scheme = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.3.2")),
                                            asn1::sequence({asn1::integer(100), asn1::octet_string(kept_bytes(bytes("12345678")))})});
        const asn1 alg = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.1.5.13")), asn1::sequence({kdf, scheme})});
        auto r = pkcs8::decrypt(asn1::sequence({alg, asn1::octet_string(kept_bytes(bytes("0123456789abcdef")))}).bytes(), text_bytes("pw"));
        EXPECT_EQ(code(r), crypto::errc::unsupported);
        EXPECT_NE(message(r).find("RC2"), std::string::npos) << message(r);
    }
    // a key moved from
    {
        auto a = crypto::p256::private_key::generate();
        auto b = std::move(a);
        EXPECT_THROW((void)a.to_pem(crypto::secret_text("pw").as_span()), std::logic_error);
        (void)b;
    }
    // an unencrypted key through the password overload: read, the password unused
    {
        auto pem = k.to_pem();
        auto r = crypto::p256::private_key::from_pem(pem.as_span(), crypto::secret_text("anything").as_span());
        ASSERT_TRUE(r);
        EXPECT_TRUE(r->public_key() == k.public_key());
    }
    // a block of another key's type, decrypted, is not this type's: no MAC
    // authenticated the decryption, so the reader's refusal answers as a
    // wrong password, a padding's one answer (RULES 14.32, DESIGN 844); the
    // reader's own errc::unsupported without the encryption
    {
        auto e = crypto::ed25519::private_key::generate();
        auto pem = e.to_pem(crypto::secret_text("pw").as_span(), {.iterations = 10});
        auto other = crypto::p256::private_key::from_pem(pem.as_span(), crypto::secret_text("pw").as_span());
        EXPECT_EQ(code(other), crypto::errc::authentication);
        EXPECT_EQ(message(other), "sgcl::crypto::p256: the key does not decrypt (a wrong password?)");
        EXPECT_EQ(code(crypto::p256::private_key::from_pem(e.to_pem().as_span())), crypto::errc::unsupported);
        EXPECT_TRUE(crypto::ed25519::private_key::from_pem(pem.as_span(), crypto::secret_text("pw").as_span()));
    }
}

// The traditional form at its boundaries: headers that are not
// Proc-Type 4,ENCRYPTED, an unknown cipher (named), an IV of another length
TEST(Crypto_Pkcs8, TraditionalBoundaries) {
    auto r = [](const std::string& pem) { return crypto::rsa::private_key::from_pem(bytes(pem), bytes(std::string("pw"))); };
    EXPECT_EQ(code(r("-----BEGIN RSA PRIVATE KEY-----\nProc-Type: 4,ENCRYPTED\nDEK-Info: AES-128-CBC,00\n\nAAAA\n-----END RSA PRIVATE KEY-----\n")),
              crypto::errc::malformed);
    auto unknown = r("-----BEGIN RSA PRIVATE KEY-----\nProc-Type: 4,ENCRYPTED\nDEK-Info: CAMELLIA-128-CBC,00112233445566778899AABBCCDDEEFF\n\nAAAA\n"
                     "-----END RSA PRIVATE KEY-----\n");
    EXPECT_EQ(code(unknown), crypto::errc::unsupported);
    EXPECT_NE(message(unknown).find("CAMELLIA-128-CBC"), std::string::npos) << message(unknown);
    EXPECT_EQ(code(r("-----BEGIN RSA PRIVATE KEY-----\nProc-Type: 4,MIC-ONLY\nDEK-Info: AES-128-CBC,00112233445566778899AABBCCDDEEFF\n\nAAAA\n"
                     "-----END RSA PRIVATE KEY-----\n")),
              crypto::errc::malformed);
    // a ciphertext of no whole block
    EXPECT_EQ(code(r("-----BEGIN RSA PRIVATE KEY-----\nProc-Type: 4,ENCRYPTED\nDEK-Info: AES-128-CBC,00112233445566778899AABBCCDDEEFF\n\nAAAA\n"
                     "-----END RSA PRIVATE KEY-----\n")),
              crypto::errc::malformed);
    // a whole block that does not decrypt to a key: the wrong password's error
    EXPECT_EQ(code(r("-----BEGIN RSA PRIVATE KEY-----\nProc-Type: 4,ENCRYPTED\nDEK-Info: AES-128-CBC,00112233445566778899AABBCCDDEEFF\n\n"
                     "AAAAAAAAAAAAAAAAAAAAAA==\n-----END RSA PRIVATE KEY-----\n")),
              crypto::errc::authentication);
}

// An empty password under a PBE of PKCS #12: OpenSSL writes it as no
// bytes, RFC 7292 as the BMPString's two zero bytes; both read
TEST(Crypto_Pkcs8, EmptyPasswordPkcs12Pbe) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    const std::string o = openssl() + " ";
    ASSERT_EQ(sh(o + "genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + d / "k.pem"), 0);
    auto want = reencoded("p256", read(d / "k.pem"), nullptr);
    ASSERT_TRUE(want);
    ASSERT_EQ(sh(o + "pkcs8 -topk8 -v1 PBE-SHA1-3DES -provider legacy -provider default -in " + d / "k.pem" + " -out " + d / "e.pem" + " -passout pass:"),
              0);
    const std::string empty;
    auto got = reencoded("p256", read(d / "e.pem"), &empty);
    ASSERT_TRUE(got) << got.error().message().as_string_view();
    EXPECT_EQ(*got, *want);
}

// jose::jwk and net::tls::identity read an encrypted key with its password
TEST(Crypto_Pkcs8, JwkAndIdentity) {
    auto k = crypto::p256::private_key::generate();
    const pkcs8::options fast{.iterations = 100};
    const string pem = k.to_pem(crypto::secret_text("pw").as_span(), fast);
    auto j = crypto::jose::jwk::from_pem(pem, crypto::secret_text("pw").as_span());
    ASSERT_TRUE(j);
    EXPECT_TRUE(j->is_private());
    EXPECT_EQ(code(crypto::jose::jwk::from_pem(pem, crypto::secret_text("Pw").as_span())), crypto::errc::authentication);
    EXPECT_EQ(code(crypto::jose::jwk::from_pem(pem)), crypto::errc::authentication);
    auto cert = value_of(crypto::x509::create_certificate({.common_name = "pkcs8.test", .dns_names = {"pkcs8.test"}}, k));
    const string chain = string(std::string("-----BEGIN CERTIFICATE-----\n") +
                                std::string(encoding::base64::standard.encode(cert.raw()).as_string_view()) + "\n-----END CERTIFICATE-----\n");
    auto id = net::tls::identity::from_pem(chain, pem.as_span(), crypto::secret_text("pw").as_span());
    ASSERT_TRUE(id) << id.error().message().as_string_view();
    EXPECT_EQ(id->certificates().size(), 1u);
    EXPECT_FALSE(net::tls::identity::from_pem(chain, pem.as_span(), crypto::secret_text("Pw").as_span()));
    EXPECT_FALSE(net::tls::identity::from_pem(chain, pem.as_span()));
    EXPECT_THROW(net::tls::identity(chain, pem.as_span(), crypto::secret_text("Pw").as_span()), std::invalid_argument);
    EXPECT_NO_THROW(net::tls::identity(chain, pem.as_span(), crypto::secret_text("pw").as_span()));
}

// Reading a sealed key leaves no byte of the key, of the PrivateKeyInfo or
// of the derived key in a managed page (1000 loads)
TEST(Crypto_Pkcs8, NothingSecretInManagedMemory) {
    std::vector<managed_scan::bytes_t> patterns;
    auto k = crypto::p256::private_key::generate();
    {
        auto d = k.bytes();
        patterns.emplace_back(reinterpret_cast<const uint8_t*>(d.bytes().data()), reinterpret_cast<const uint8_t*>(d.bytes().data()) + 32);
        auto pki = k.to_pkcs8_der();
        patterns.emplace_back(reinterpret_cast<const uint8_t*>(pki.as_span().data()), reinterpret_cast<const uint8_t*>(pki.as_span().data()) + pki.size());
    }
    const std::string pem(k.to_pem(crypto::secret_text("pw").as_span(), {.iterations = 2}).as_string_view());
    const std::string trad_key = "pw";
    const size_t found = managed_scan::found_after(patterns, [&] {
        for (int i = 0; i < 1000; ++i) {
            auto r = crypto::p256::private_key::from_pem(bytes(pem), bytes(trad_key));
            ASSERT_TRUE(r);
        }
    });
    EXPECT_EQ(found, 0u) << "a key byte in managed memory";
}

// The reader's memory grows with the ciphertext alone: a unit is 64 bytes
// of ciphertext (8 DES blocks), decrypted into one block of plain memory of
// the ciphertext's size, so 64 bytes a unit; the bound leaves half again
// for the allocator's rounding. Nothing else grows with the input (the
// DER is read where it lies)
TEST(Crypto_Pkcs8, DecryptMemoryIsLinear) {
    using encoding::asn1;
    auto gen = [](size_t n) {
        std::vector<byte> data(n * 64, byte{0x30});
        const asn1 kdf = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.1.5.12")),
                                         asn1::sequence({asn1::octet_string(kept_bytes(bytes("saltsalt"))), asn1::integer(1)})});
        const asn1 scheme = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.3.7")), asn1::octet_string(kept_bytes(bytes("12345678")))});
        const asn1 alg = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.1.5.13")), asn1::sequence({kdf, scheme})});
        auto der = asn1::sequence({alg, asn1::octet_string(kept_bytes(span<const byte>(data.data(), data.size())))}).bytes();
        return std::vector<byte>(der.data(), der.data() + der.size());
    };
    // this program replaces operator new (secret_bytes.cpp): its blocks are
    // own_new_probe's, the plain memory secret_bytes takes among them
    auto measure = [&](size_t n) {
        const auto der = gen(n);
        (void)pkcs8::decrypt(span<const byte>(der.data(), der.size()), text_bytes("pw"));   // what a first call makes once
        own_new_probe::meter m;
        (void)pkcs8::decrypt(span<const byte>(der.data(), der.size()), text_bytes("pw"));
        m.stop();
        return pair<double, double>(double(m.peak_bytes()), double(m.allocated_bytes()));
    };
    const size_t n = 256;
    const auto a = measure(n), b = measure(4 * n);
    const double peak = (b.first - a.first) / double(3 * n), allocated = (b.second - a.second) / double(3 * n);
    EXPECT_LE(peak, 96.0) << "peak bytes a unit";
    EXPECT_LE(allocated, 96.0) << "allocated bytes a unit";
    EXPECT_GE(peak, 64.0) << "the plaintext's block is the ciphertext's size: the meter counts it";
}
