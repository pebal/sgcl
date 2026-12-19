//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tls::identity::from_pem with the key's password (DESIGN 849, RULES 14.32):
// the key's PEM sealed by OpenSSL 3 (`openssl pkcs8 -topk8 -v2 aes-256-cbc`,
// and the traditional form of `openssl ec -aes256`, RFC 1421 headers), which
// no MAC authenticates, so every refusal after the decryption answers as a
// padding that does not read: a wrong password whose padding fails and one
// whose padding passes by chance (OpenSSL's EVP says which), a ciphertext
// altered so that its padding and its structure still read (the classic
// attack on CBC's last block), a key of another kind and a key that is not
// the leaf's under the right password. The same keys without a password,
// and the password form over a key that is not encrypted, keep their own
// errors; the right password reads the key.
#include <tests/types.h>

#if defined(SGCL_TEST_OPENSSL)
#include <tests/common/temp_dir.h>
#include <tests/net/capped_starts.h>

#include <sgcl/crypto.h>
#include <sgcl/net/tls.h>

#include <openssl/evp.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/pkcs12.h>
#include <openssl/x509.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

using namespace sgcl;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    // stdin from /dev/null: OpenSSL opens its console for a passphrase even
    // with -passin, and fails when the program's stdin is a socket. Under the
    // query's cap (tests/net/capped_starts.h): a run the cap ended fails the test
    int sh(const std::string& cmd) {
        return test_helpers::status_of(cmd + " < /dev/null > /dev/null 2>&1", test_helpers::QueryCap);
    }

    std::string read(const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    const uint8_t* u8(const std::string& s) {
        return reinterpret_cast<const uint8_t*>(s.data());
    }

    std::string message(const io::error& e) {
        return std::string(e.message().as_string_view());
    }

    const std::string Password = "pw";

    // The keys and the leaf, made and sealed by OpenSSL in a directory of
    // the test's own, removed with it
    struct Files {
        std::filesystem::path dir = sgcl_test::temp_root() / ("sgcl_tls_idpw_" + std::to_string(::getpid()));
        string chain;                 // the leaf's certificate (PEM), self-signed over leaf.key
        std::string leaf_p8, leaf_trad;   // the leaf's key sealed: PKCS #8, the traditional form
        std::string other_p8, other_trad, other_plain;   // a P-256 key that is not the leaf's
        std::string x25519_p8, x25519_plain;             // a key of a kind TLS does not sign with (PKCS #8)
        std::string k1_trad, k1_plain;                   // the same in the traditional form: secp256k1
        std::string leaf_plain;
        bool ok = false;

        std::string at(const char* name) const {
            return (dir / name).string();
        }

        Files() {
            std::filesystem::create_directories(dir);
            const std::string o = openssl();
            const std::string seal = " -passout pass:" + Password;
            ok = sh(o + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + at("leaf.key")) == 0
              && sh(o + " req -new -x509 -key " + at("leaf.key") + " -subj /CN=key.test -days 2 -out " + at("leaf.crt")) == 0
              && sh(o + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + at("other.key")) == 0
              && sh(o + " genpkey -algorithm X25519 -out " + at("x25519.key")) == 0
              && sh(o + " ecparam -name secp256k1 -genkey -noout -out " + at("k1.key")) == 0
              && sh(o + " pkcs8 -topk8 -v2 aes-256-cbc -in " + at("leaf.key") + seal + " -out " + at("leaf.p8")) == 0
              && sh(o + " pkcs8 -topk8 -v2 aes-256-cbc -in " + at("other.key") + seal + " -out " + at("other.p8")) == 0
              && sh(o + " pkcs8 -topk8 -v2 aes-256-cbc -in " + at("x25519.key") + seal + " -out " + at("x25519.p8")) == 0
              && sh(o + " ec -in " + at("leaf.key") + " -aes256" + seal + " -out " + at("leaf.trad")) == 0
              && sh(o + " ec -in " + at("other.key") + " -aes256" + seal + " -out " + at("other.trad")) == 0
              && sh(o + " ec -in " + at("k1.key") + " -aes256" + seal + " -out " + at("k1.trad")) == 0;
            chain = string(read(at("leaf.crt")));
            leaf_plain = read(at("leaf.key"));
            leaf_p8 = read(at("leaf.p8"));
            leaf_trad = read(at("leaf.trad"));
            other_plain = read(at("other.key"));
            other_p8 = read(at("other.p8"));
            other_trad = read(at("other.trad"));
            x25519_plain = read(at("x25519.key"));
            x25519_p8 = read(at("x25519.p8"));
            k1_plain = read(at("k1.key"));
            k1_trad = read(at("k1.trad"));
        }

        ~Files() {
            sgcl_test::remove_tree(dir);
        }
    };

    // OpenSSL's EVP: whether an ENCRYPTED PRIVATE KEY's padding reads under
    // the password (PKCS12_pbe_crypt fails at EVP_CipherFinal_ex, the padding)
    bool pkcs8_padding_reads(const std::string& pem, const std::string& password) {
        BIO* in = BIO_new_mem_buf(pem.data(), int(pem.size()));
        X509_SIG* sig = PEM_read_bio_PKCS8(in, nullptr, nullptr, nullptr);
        BIO_free(in);
        if (!sig) {
            ADD_FAILURE() << "OpenSSL does not read the ENCRYPTED PRIVATE KEY";
            return false;
        }
        const X509_ALGOR* alg = nullptr;
        const ASN1_OCTET_STRING* data = nullptr;
        X509_SIG_get0(sig, &alg, &data);
        unsigned char* out = nullptr;
        int n = 0;
        const bool reads = PKCS12_pbe_crypt(alg, password.data(), int(password.size()), ASN1_STRING_get0_data(data), ASN1_STRING_length(data), &out,
                                            &n, 0)
                        != nullptr;
        OPENSSL_free(out);
        X509_SIG_free(sig);
        ERR_clear_error();
        return reads;
    }

    int give_password(char* buf, int size, int, void* u) {
        const std::string& p = *static_cast<const std::string*>(u);
        const int n = int(p.size()) < size ? int(p.size()) : size;
        std::copy(p.data(), p.data() + n, buf);
        return n;
    }

    // OpenSSL's EVP: whether a traditional encrypted PEM's padding reads
    // under the password (PEM_do_header: EVP_BytesToKey, EVP_DecryptFinal_ex)
    bool traditional_padding_reads(const std::string& pem, const std::string& password) {
        BIO* in = BIO_new_mem_buf(pem.data(), int(pem.size()));
        char* name = nullptr;
        char* header = nullptr;
        unsigned char* data = nullptr;
        long n = 0;
        bool reads = false;
        if (PEM_read_bio(in, &name, &header, &data, &n) == 1) {
            EVP_CIPHER_INFO info;
            std::string pw = password;
            reads = PEM_get_EVP_CIPHER_INFO(header, &info) == 1 && PEM_do_header(&info, data, &n, give_password, &pw) == 1;
        } else {
            ADD_FAILURE() << "OpenSSL does not read the traditional PEM";
        }
        OPENSSL_free(name);
        OPENSSL_free(header);
        OPENSSL_free(data);
        BIO_free(in);
        ERR_clear_error();
        return reads;
    }

    // A wrong password whose padding reads (or fails) under the file, found by OpenSSL
    std::string wrong_password(const std::string& pem, bool traditional, bool reads) {
        for (int i = 0; i < 100000; ++i) {
            const std::string pw = "wrong-" + std::to_string(i);
            if ((traditional ? traditional_padding_reads(pem, pw) : pkcs8_padding_reads(pem, pw)) == reads) {
                return pw;
            }
        }
        return {};
    }

    std::string base64(const std::string& der) {
        std::string b64(4 * ((der.size() + 2) / 3) + 1, '\0');
        const int n = EVP_EncodeBlock(reinterpret_cast<uint8_t*>(b64.data()), u8(der), int(der.size()));
        b64.resize(size_t(n));
        std::string out;
        for (size_t i = 0; i < b64.size(); i += 64) {
            out += b64.substr(i, 64) + "\n";
        }
        return out;
    }

    std::string unbase64(const std::string& body) {
        std::string clean;
        for (char c : body) {
            if (c != '\n' && c != '\r') {
                clean += c;
            }
        }
        std::string der(clean.size() / 4 * 3, '\0');
        const int n = EVP_DecodeBlock(reinterpret_cast<uint8_t*>(der.data()), u8(clean), int(clean.size()));
        der.resize(size_t(n) - (clean.ends_with("==") ? 2 : clean.ends_with("=") ? 1 : 0));
        return der;
    }

    // The PEM with its ciphertext's second-to-last block XORed with 0x01 in
    // its first `bytes` bytes: under the right password the last block's
    // first bytes flip and the block before it is garbled, while the
    // padding (the last block's last bytes) stays as it was. The ciphertext
    // ends the DER (the EncryptedPrivateKeyInfo's OCTET STRING, or the whole
    // body of the traditional form), its blocks 16 bytes (AES)
    std::string altered(const std::string& pem, size_t bytes) {
        const size_t begin = pem.find("-----\n") + 6;
        const size_t end = pem.find("-----END");
        std::string body = pem.substr(begin, end - begin);
        std::string headers;
        if (const size_t blank = body.find("\n\n"); blank != std::string::npos) {
            headers = body.substr(0, blank + 2);
            body = body.substr(blank + 2);
        }
        std::string der = unbase64(body);
        for (size_t i = 0; i < bytes; ++i) {
            der[der.size() - 32 + i] = char(der[der.size() - 32 + i] ^ 0x01);
        }
        return pem.substr(0, begin) + headers + base64(der) + pem.substr(end);
    }

    // What the password form answers for a padding that does not read: the
    // code and the message crypto gives (the site's prefix none), as an
    // io::error of op "identity"
    const char* const Wrong = "the key does not decrypt (a wrong password?)";

    ::testing::AssertionResult the_one_answer(const expected<net::tls::identity, io::error>& r, const std::string& want) {
        if (r.has_value()) {
            return ::testing::AssertionFailure() << "an identity made";
        }
        if (r.error().code() == crypto::errc::authentication && message(r.error()) == want) {
            return ::testing::AssertionSuccess();
        }
        return ::testing::AssertionFailure() << "code " << r.error().code().value() << ", \"" << message(r.error()) << "\", not \"" << want << "\"";
    }

    expected<net::tls::identity, io::error> with(const string& chain, const std::string& key, const std::string& password) {
        return net::tls::identity::from_pem(chain, bytes(key), bytes(password));
    }

    // The message of a padding that fails under the leaf's sealed key: the
    // one answer every other refusal must equal
    std::string the_answer(const Files& f) {
        const std::string fails = wrong_password(f.leaf_p8, false, false);
        auto r = with(f.chain, f.leaf_p8, fails);
        EXPECT_FALSE(r.has_value());
        if (r.has_value()) {
            return {};
        }
        EXPECT_EQ(r.error().code(), crypto::errc::authentication);
        EXPECT_NE(message(r.error()).find(Wrong), std::string::npos) << message(r.error());
        return message(r.error());
    }
}

TEST(TlsIdentityPassword, TheRightPasswordReadsTheKey) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    for (const std::string* key : {&f.leaf_p8, &f.leaf_trad}) {
        auto r = with(f.chain, *key, Password);
        ASSERT_TRUE(r.has_value()) << message(r.error());
        EXPECT_EQ(r->certificates().size(), 1u);
    }
    auto plain = net::tls::identity::from_pem(f.chain, bytes(f.leaf_plain));
    ASSERT_TRUE(plain.has_value()) << message(plain.error());
    // a key that is not encrypted: the password unused
    EXPECT_TRUE(with(f.chain, f.leaf_plain, Password).has_value());
}

// A wrong password, whether its padding fails or passes by chance (OpenSSL's
// EVP finds one of each for each file), in both sealed forms
TEST(TlsIdentityPassword, AWrongPasswordIsTheOneAnswer) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    const std::string want = the_answer(f);
    ASSERT_FALSE(want.empty());
    for (bool traditional : {false, true}) {
        const std::string& key = traditional ? f.leaf_trad : f.leaf_p8;
        for (bool reads : {false, true}) {
            const std::string pw = wrong_password(key, traditional, reads);
            ASSERT_FALSE(pw.empty());
            EXPECT_TRUE(the_one_answer(with(f.chain, key, pw), want))
                << (traditional ? "traditional" : "PKCS #8") << (reads ? ", a padding that passes by chance" : ", a padding that fails");
        }
    }
}

// Under the right password: a ciphertext altered so that its padding and its
// structure read (what the attack on CBC's last block sends), a key of a kind
// TLS does not sign with, a key that is not the leaf's: each the one answer
TEST(TlsIdentityPassword, EveryRefusalAfterTheDecryptionIsTheOneAnswer) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    const std::string want = the_answer(f);
    ASSERT_FALSE(want.empty());
    // the altered ciphertexts: OpenSSL's EVP reads their padding under the right password
    // (P-256's PKCS #8 is 138 bytes, 6 of padding; its SEC 1 form 121, 7 of padding:
    // the bytes changed lie in the public key's BIT STRING)
    const std::string p8_altered = altered(f.leaf_p8, 10), trad_altered = altered(f.leaf_trad, 9);
    ASSERT_TRUE(pkcs8_padding_reads(p8_altered, Password));
    ASSERT_TRUE(traditional_padding_reads(trad_altered, Password));
    EXPECT_TRUE(the_one_answer(with(f.chain, p8_altered, Password), want)) << "PKCS #8, altered";
    EXPECT_TRUE(the_one_answer(with(f.chain, trad_altered, Password), want)) << "traditional, altered";
    EXPECT_TRUE(the_one_answer(with(f.chain, f.x25519_p8, Password), want)) << "X25519, PKCS #8";
    EXPECT_TRUE(the_one_answer(with(f.chain, f.k1_trad, Password), want)) << "secp256k1, traditional";
    EXPECT_TRUE(the_one_answer(with(f.chain, f.other_p8, Password), want)) << "not the leaf's, PKCS #8";
    EXPECT_TRUE(the_one_answer(with(f.chain, f.other_trad, Password), want)) << "not the leaf's, traditional";
}

// The same keys unencrypted keep their errors, in the form without a
// password and in the password form (a key that is not encrypted is read as
// the form without one reads it); the sealed files without a password are
// refused as before, before any decryption
TEST(TlsIdentityPassword, WithoutADecryptionTheErrorsStay) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    const std::string kind = "identity no private key of a kind TLS 1.3 signs with (Ed25519, Ed448, P-256, P-384, P-521, RSA)";
    const std::string not_leaf = "identity the private key is not the leaf certificate's";
    struct {
        const std::string* key;
        const std::string* want;
        const char* what;
    } cases[] = {{&f.x25519_plain, &kind, "X25519"}, {&f.k1_plain, &kind, "secp256k1"}, {&f.other_plain, &not_leaf, "not the leaf's"}};
    for (const auto& c : cases) {
        auto plain = net::tls::identity::from_pem(f.chain, bytes(*c.key));
        ASSERT_FALSE(plain.has_value()) << c.what;
        EXPECT_EQ(plain.error().code(), crypto::errc::malformed) << c.what;
        EXPECT_EQ(message(plain.error()).rfind(*c.want, 0), 0u) << c.what << ": " << message(plain.error());
        auto unused = with(f.chain, *c.key, Password);
        ASSERT_FALSE(unused.has_value()) << c.what;
        EXPECT_EQ(unused.error().code(), crypto::errc::malformed) << c.what;
        EXPECT_EQ(message(unused.error()), message(plain.error())) << c.what;
    }
    for (const std::string* sealed : {&f.leaf_p8, &f.leaf_trad, &f.x25519_p8, &f.k1_trad, &f.other_p8}) {
        auto r = net::tls::identity::from_pem(f.chain, bytes(*sealed));
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), crypto::errc::authentication) << message(r.error());
    }
}

namespace {
    // A PKCS #12 file OpenSSL writes of the key and the leaf, with its MAC or
    // without (-nomac). The leaf goes in as an extra certificate
    // (-nocerts -certfile): OpenSSL's -in refuses a key that is not the
    // certificate's, and the file then has a certificate bag beside the key
    // and no localKeyId, so the reader takes it as the leaf (the first)
    std::string p12(const Files& f, const char* key, const char* name, bool mac, const std::string& more = "") {
        const std::string out = f.at(name);
        const int rc = sh(openssl() + " pkcs12 -export" + (mac ? "" : " -nomac") + more + " -nocerts -inkey " + f.at(key) + " -certfile " + f.at("leaf.crt") +
                          " -passout pass:" + Password + " -out " + out);
        EXPECT_EQ(rc, 0) << name;
        return read(out);
    }

    expected<crypto::pkcs12, crypto::error> parsed(const std::string& file, bool mac) {
        return crypto::pkcs12::parse(bytes(file), bytes(Password), {.allow_no_mac = !mac});
    }

    // What parse answers for every failure after a decryption no MAC
    // authenticated (DESIGN 844, 849), as an io::error of op "identity" (the
    // words of the one-line form, which hands parse's error on so): a wrong
    // password over the file without a MAC
    std::string pkcs12_answer(const std::string& nomac) {
        auto r = crypto::pkcs12::parse(bytes(nomac), bytes(std::string("not-pw")), {.allow_no_mac = true});
        EXPECT_FALSE(r.has_value());
        if (r.has_value()) {
            return {};
        }
        EXPECT_EQ(r.error().code(), crypto::errc::authentication);
        EXPECT_NE(std::string(r.error().message().as_string_view()).find("the content does not decrypt (a wrong password?)"), std::string::npos)
            << r.error().message().as_string_view();
        return message(io::error(r.error().code(), "identity", r.error().message()));
    }
}

// identity::from_pkcs12(const pkcs12&) over a file read without a MAC
// (pkcs12::options::allow_no_mac; DESIGN 849's open item, 1062): its key was
// decrypted with nothing to authenticate it, so another certificate's key
// answers as parse's own refusals after a decryption do, one text; the same
// file with a MAC keeps the error that names it. A key of a kind TLS does
// not sign with never reaches the identity: pkcs12 reads the same six kinds
// (Pkcs12Key::read), and refuses an X25519 key itself — with the one text
// without a MAC (DESIGN 844), unsupported with one — so the program sees
// one text for the file's kind at parse or at the identity
TEST(TlsIdentityPassword, APkcs12FileWithoutAMacIsTheOneAnswer) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    const std::string other = p12(f, "other.key", "other-nomac.p12", false);
    const std::string want = pkcs12_answer(other);
    ASSERT_FALSE(want.empty());
    {
        auto p = parsed(other, false);
        ASSERT_TRUE(p.has_value()) << p.error().message().as_string_view();
        EXPECT_TRUE(the_one_answer(net::tls::identity::from_pkcs12(*p), want)) << "not the leaf's";
    }
    {
        auto p = parsed(p12(f, "other.key", "other-mac.p12", true), true);
        ASSERT_TRUE(p.has_value()) << p.error().message().as_string_view();
        auto r = net::tls::identity::from_pkcs12(*p);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), crypto::errc::malformed);
        EXPECT_EQ(message(r.error()).rfind("identity the private key is not the leaf certificate's", 0), 0u) << message(r.error());
        // allow_no_mac over a file that has a MAC: the MAC is checked all
        // the same, so the key is authenticated and the error names it
        auto lenient = crypto::pkcs12::parse(bytes(read(f.at("other-mac.p12"))), bytes(Password), {.allow_no_mac = true});
        ASSERT_TRUE(lenient.has_value()) << lenient.error().message().as_string_view();
        auto l = net::tls::identity::from_pkcs12(*lenient);
        ASSERT_FALSE(l.has_value());
        EXPECT_EQ(l.error().code(), crypto::errc::malformed);
        EXPECT_EQ(message(l.error()), message(r.error()));
        auto wrong = crypto::pkcs12::parse(bytes(read(f.at("other-mac.p12"))), bytes(std::string("not-pw")), {.allow_no_mac = true});
        ASSERT_FALSE(wrong.has_value());
        EXPECT_NE(std::string(wrong.error().message().as_string_view()).find("the MAC does not verify"), std::string::npos)
            << wrong.error().message().as_string_view();
    }
    auto x25519 = parsed(p12(f, "x25519.key", "x25519-nomac.p12", false), false);
    ASSERT_FALSE(x25519.has_value());
    EXPECT_EQ(x25519.error().code(), crypto::errc::authentication);
    EXPECT_EQ(message(io::error(x25519.error().code(), "identity", x25519.error().message())), want);
    auto x25519_mac = parsed(p12(f, "x25519.key", "x25519-mac.p12", true), true);
    ASSERT_FALSE(x25519_mac.has_value());
    EXPECT_EQ(x25519_mac.error().code(), crypto::errc::unsupported) << x25519_mac.error().message().as_string_view();
}

// The rest of from_pkcs12 over a file without a MAC, as before: the right
// key reads; a closed file answers closed and a file without a key its own
// error, both before anything is decrypted; the one-line form parses with
// the default options, which refuse the file (a MAC required)
TEST(TlsIdentityPassword, APkcs12FileWithoutAMacKeepsItsOtherAnswers) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    const std::string leaf = p12(f, "leaf.key", "leaf-nomac.p12", false);
    auto p = parsed(leaf, false);
    ASSERT_TRUE(p.has_value()) << p.error().message().as_string_view();
    auto id = net::tls::identity::from_pkcs12(*p);
    ASSERT_TRUE(id.has_value()) << message(id.error());
    EXPECT_EQ(id->certificates().size(), 1u);
    for (const char* key : {"leaf.key", "other.key"}) {
        auto c = parsed(p12(f, key, "closed-nomac.p12", false), false);
        ASSERT_TRUE(c.has_value());
        c->close();
        auto r = net::tls::identity::from_pkcs12(*c);
        ASSERT_FALSE(r.has_value()) << key;
        EXPECT_EQ(r.error().code(), crypto::errc::closed) << key << ": " << message(r.error());
    }
    ASSERT_EQ(sh(openssl() + " pkcs12 -export -nomac -nokeys -in " + f.at("leaf.crt") + " -passout pass:" + Password + " -out " + f.at("certs-nomac.p12")), 0);
    auto certs = parsed(read(f.at("certs-nomac.p12")), false);
    ASSERT_TRUE(certs.has_value()) << certs.error().message().as_string_view();
    auto none = net::tls::identity::from_pkcs12(*certs);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), crypto::errc::malformed);
    EXPECT_EQ(message(none.error()).rfind("identity a PKCS #12 file without a key and its certificate", 0), 0u) << message(none.error());
    const vector<byte> held(from_range, bytes(leaf));
    auto line = net::tls::identity::from_pkcs12(held.as_slice(), bytes(Password));
    ASSERT_FALSE(line.has_value());
    EXPECT_EQ(line.error().code(), crypto::errc::authentication);
    EXPECT_NE(message(line.error()).find("the file has no MAC"), std::string::npos) << message(line.error());
}
// Review D4 (round 1): a file without a MAC whose key is not encrypted
// (OpenSSL's -keypbe NONE -certpbe NONE: a keyBag in plain data) had nothing
// decrypted, so no padding oracle to hide (RULES §5 "Damaged data"): another
// certificate's key keeps its specific error, as under a MAC
TEST(TlsIdentityPassword, APkcs12KeyNotEncryptedKeepsItsAnswer) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    auto p = parsed(p12(f, "other.key", "other-plain-nomac.p12", false, " -keypbe NONE -certpbe NONE"), false);
    ASSERT_TRUE(p.has_value()) << p.error().message().as_string_view();
    auto r = net::tls::identity::from_pkcs12(*p);
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), crypto::errc::malformed) << message(r.error());
    EXPECT_EQ(message(r.error()).rfind("identity the private key is not the leaf certificate's", 0), 0u) << message(r.error());
    // the leaf's own key in the same shape reads
    auto own = parsed(p12(f, "leaf.key", "leaf-plain-nomac.p12", false, " -keypbe NONE -certpbe NONE"), false);
    ASSERT_TRUE(own.has_value()) << own.error().message().as_string_view();
    EXPECT_TRUE(net::tls::identity::from_pkcs12(*own).has_value());
}
// Review R1 (round 2): a file without a MAC whose key is not encrypted but
// whose certificates are (OpenSSL's -keypbe NONE -certpbe AES-256-CBC): the
// leaf the key is matched against is the plaintext of a decryption nothing
// authenticated, so a key that is not the leaf's answers as parse's one text
// (a change of the certificate's public key would otherwise read apart);
// only a file in which nothing was decrypted keeps the specific answer
// (APkcs12KeyNotEncryptedKeepsItsAnswer)
TEST(TlsIdentityPassword, APkcs12FileWithEncryptedCertificatesIsTheOneAnswer) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Files f;
    ASSERT_TRUE(f.ok);
    const std::string file = p12(f, "other.key", "other-pk-ec-nomac.p12", false, " -keypbe NONE -certpbe AES-256-CBC");
    const std::string want = pkcs12_answer(file);
    ASSERT_FALSE(want.empty());
    auto p = parsed(file, false);
    ASSERT_TRUE(p.has_value()) << p.error().message().as_string_view();
    EXPECT_TRUE(the_one_answer(net::tls::identity::from_pkcs12(*p), want));
    auto own = parsed(p12(f, "leaf.key", "leaf-pk-ec-nomac.p12", false, " -keypbe NONE -certpbe AES-256-CBC"), false);
    ASSERT_TRUE(own.has_value()) << own.error().message().as_string_view();
    EXPECT_TRUE(net::tls::identity::from_pkcs12(*own).has_value());
}
#endif
