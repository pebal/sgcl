//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// PKCS #12 (RFC 7292) against OpenSSL 3.6, both ways: files OpenSSL writes
// for every kind of key the module has (P-256, P-384, P-521, Ed25519, RSA),
// with a chain, under its default PBES2 and MAC and under the others it
// offers (AES-128/192-CBC, MACs of SHA-1 and SHA-512, PBMAC1, no MAC, no
// encryption, a UTF-8 password, an empty one), read here to the same key
// and certificates; files written here read by OpenSSL to the same key and
// chain; the legacy PBEs read (pkcs12_legacy.cpp); a tls::identity made of a file;
// and the contract at its boundaries: a file without a MAC refused unless
// asked for, the iterations of all of a file's derivations together held to
// a budget (DESIGN 540, the audit's crypto-pki 2 and 3).
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <tests/crypto/freed_watch.h>
#include <tests/crypto/live_heap.h>

#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/collector.h>
#include <sgcl/net/tls.h>
#include <src/crypto/pkcs12_state.h>   // the encodings of pkcs12 read (the library's, DESIGN 571)

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

using namespace sgcl;
namespace x509 = sgcl::crypto::x509;
namespace p12 = sgcl::crypto::detail::p12;
using sgcl::encoding::asn1;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_p12_" + std::to_string(::getpid()));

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

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // A key of the kind, a CA of P-256 and a leaf of the key signed by it
    struct Material {
        Dir& d;
        std::string kind;

        Material(Dir& dir, const std::string& k) : d(dir), kind(k) {
            const std::string o = openssl();
            const std::string gen = k == "rsa" ? "-algorithm RSA -pkeyopt rsa_keygen_bits:2048"
                                  : k == "ed25519" ? "-algorithm ED25519"
                                  : k == "ed448"   ? "-algorithm ED448"
                                                   : "-algorithm EC -pkeyopt ec_paramgen_curve:" + k;
            sh(o + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + d / "ca.key");
            sh(o + " req -x509 -new -key " + d / "ca.key" + " -subj /CN=p12-ca -days 30 -out " + d / "ca.pem");
            sh(o + " genpkey " + gen + " -out " + d / (k + ".key"));
            sh(o + " req -new -key " + d / (k + ".key") + " -subj /CN=p12-leaf -out " + d / (k + ".csr"));
            sh(o + " x509 -req -in " + d / (k + ".csr") + " -CA " + d / "ca.pem" + " -CAkey " + d / "ca.key" + " -days 30 -out " + d / (k + ".pem"));
            sh(o + " pkey -in " + d / (k + ".key") + " -pubout -outform DER -out " + d / (k + ".pub"));
            sh(o + " x509 -in " + d / (k + ".pem") + " -outform DER -out " + d / (k + ".der"));
            sh(o + " x509 -in " + d / "ca.pem" + " -outform DER -out " + d / "ca.der");
        }

        std::string key() const {
            return d / (kind + ".key");
        }

        std::string leaf() const {
            return d / (kind + ".pem");
        }
    };

    // The file read here is the key and the chain OpenSSL was given
    void check_contents(const crypto::pkcs12& p, const Material& m, const std::string& what) {
        EXPECT_NE(p.key_kind(), x509::key_kind::none) << what;
        auto pub = p.signing_key().public_key_der();
        EXPECT_EQ(text(pub), read(m.d / (m.kind + ".pub"))) << what;
        ASSERT_EQ(p.certificates().size(), 2u) << what;
        EXPECT_EQ(text(p.certificates()[0].raw()), read(m.d / (m.kind + ".der"))) << what << ": the leaf first";
        EXPECT_EQ(text(p.certificates()[1].raw()), read(m.d / "ca.der")) << what;
    }
}

TEST(Pkcs12_OpenSsl, FilesOfEveryKindRead) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Dir d;
    for (const char* kind : {"P-256", "P-384", "P-521", "ed25519", "ed448", "rsa"}) {
        Material m(d, kind);
        const std::string out = d / (std::string(kind) + ".p12");
        ASSERT_EQ(sh(openssl() + " pkcs12 -export -in " + m.leaf() + " -inkey " + m.key() + " -certfile " + d / "ca.pem" + " -name leaf-name -out " + out +
                     " -passout pass:secret"),
                  0)
            << kind;
        auto p = crypto::pkcs12::parse(bytes(read(out)), crypto::secret_text("secret").as_span());
        ASSERT_TRUE(p) << kind << ": " << p.error().message().as_string_view();
        check_contents(*p, m, kind);
        EXPECT_EQ(std::string(p->friendly_name().as_string_view()), "leaf-name") << kind;
        // the typed key in one line, and the same key as the file's PKCS #8
        auto pkcs8 = p->key_pkcs8();
        EXPECT_TRUE(crypto::jose::jwk::from_pem(crypto::detail::write_key_pem("PRIVATE KEY", pkcs8))) << kind;
        // a wrong password: the MAC refuses it
        auto wrong = crypto::pkcs12::parse(bytes(read(out)), crypto::secret_text("Secret").as_span());
        ASSERT_FALSE(wrong) << kind;
        EXPECT_EQ(wrong.error().code(), crypto::errc::authentication) << kind;
    }
}

TEST(Pkcs12_OpenSsl, TheOtherAlgorithmsOpenSslWrites) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Dir d;
    Material m(d, "P-256");
    struct Case {
        const char* what;
        const char* options;
        const char* password;
    };
    const Case cases[] = {
        {"AES-128 key, AES-192 certificates", "-keypbe AES-128-CBC -certpbe AES-192-CBC", "pw"},
        {"a MAC of SHA-1", "-macalg sha1", "pw"},
        {"a MAC of SHA-512, 10000 iterations", "-macalg sha512 -iter 10000 -maciter", "pw"},
        {"PBMAC1 (RFC 9579)", "-pbmac1_pbkdf2", "pw"},
        {"no MAC", "-nomac", "pw"},
        {"no encryption", "-keypbe NONE -certpbe NONE", "pw"},
        {"a UTF-8 password", "", "za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87 \xf0\x9f\x94\x91"},
        {"an empty password", "", ""},
    };
    for (const auto& c : cases) {
        const std::string out = d / "o.p12";
        std::filesystem::remove(out);
        const int rc = sh(openssl() + " pkcs12 -export " + c.options + " -in " + m.leaf() + " -inkey " + m.key() + " -certfile " + d / "ca.pem" + " -out " +
                          out + " -passout 'pass:" + c.password + "'");
        if (rc != 0) {
            std::printf("[ pkcs12 ] OpenSSL does not write: %s\n", c.what);
            continue;
        }
        // a file without a MAC binds nothing to the password: read only when asked
        const bool no_mac = std::string(c.what) == "no MAC";
        if (no_mac) {
            auto refused = crypto::pkcs12::parse(bytes(read(out)), bytes(c.password));
            ASSERT_FALSE(refused) << c.what;
            EXPECT_EQ(refused.error().code(), crypto::errc::authentication) << c.what;
        }
        auto p = crypto::pkcs12::parse(bytes(read(out)), bytes(c.password), {.allow_no_mac = no_mac});
        ASSERT_TRUE(p) << c.what << ": " << p.error().message().as_string_view();
        check_contents(*p, m, c.what);
    }
    // the legacy PBEs (3DES for the key, RC2-40 for the certificates): read
    // (pkcs12_legacy.cpp has every one of them)
    const std::string legacy = d / "legacy.p12";
    ASSERT_EQ(sh(openssl() + " pkcs12 -export -legacy -in " + m.leaf() + " -inkey " + m.key() + " -certfile " + d / "ca.pem" + " -out " + legacy +
                 " -passout pass:pw"),
              0);
    {
        auto p = crypto::pkcs12::parse(bytes(read(legacy)), crypto::secret_text("pw").as_span());
        ASSERT_TRUE(p) << p.error().message().as_string_view();
        check_contents(*p, m, "-legacy");
    }
    // certificates alone: no key
    const std::string certs = d / "certs.p12";
    ASSERT_EQ(sh(openssl() + " pkcs12 -export -nokeys -in " + m.leaf() + " -certfile " + d / "ca.pem" + " -out " + certs + " -passout pass:pw"), 0);
    auto p = crypto::pkcs12::parse(bytes(read(certs)), crypto::secret_text("pw").as_span());
    ASSERT_TRUE(p) << p.error().message().as_string_view();
    EXPECT_EQ(p->key_kind(), x509::key_kind::none);
    EXPECT_EQ(p->certificates().size(), 2u);
    EXPECT_THROW((void)p->signing_key(), std::logic_error);
    EXPECT_THROW((void)p->key_pkcs8(), std::logic_error);
    EXPECT_FALSE(net::tls::identity::from_pkcs12(*p));
}

// identity::from_pkcs12 over a file read without a MAC (DESIGN 1040 §13.3,
// 1062): no byte of the key's private scalar (any 16 in a row: the DER of
// PKCS #8 and SEC 1, the typed key's copies) in a plain block let go by the
// parse and the call, on the key that reads and on another certificate's
// key, which the identity refuses with the one answer (shrouded, or plain
// beside encrypted certificates); the files OpenSSL's
// (-nomac), the scalar read from its own DER of the key
TEST(Pkcs12_OpenSsl, AnIdentityOfAFileWithoutAMacLeavesNoKeyBehind) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Dir d;
    Material m(d, "P-256");
    ASSERT_EQ(sh(openssl() + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + d / "other.key"), 0);
    struct Case {
        const char* key;
        const char* export_args;
        bool reads;
    };
    const std::string leaf_key = m.key(), other_key = d / "other.key";
    const Case cases[] = {{leaf_key.c_str(), " -in ", true},
                          {other_key.c_str(), " -nocerts -certfile ", false},
                          {other_key.c_str(), " -keypbe NONE -certpbe AES-256-CBC -nocerts -certfile ", false}};   // the key plain, the leaf decrypted (review R1)
    for (const auto& c : cases) {
        ASSERT_EQ(sh(openssl() + " pkey -in " + c.key + " -outform DER -out " + d / "key.der"), 0);
        const std::string der = read(d / "key.der");
        // ECPrivateKey (RFC 5915): version 1, then the scalar's OCTET STRING of 32
        const auto at = der.find(std::string("\x02\x01\x01\x04\x20", 5));
        ASSERT_NE(at, std::string::npos);
        const std::string scalar = der.substr(at + 5, 32);
        ASSERT_EQ(scalar.size(), 32u);
        ASSERT_EQ(sh(openssl() + " pkcs12 -export -nomac -inkey " + c.key + c.export_args + m.leaf() + " -passout pass:pw -out " + d / "nomac.p12"), 0);
        const std::string file = read(d / "nomac.p12");
        bool made = false;
        std::string answer;
        crypto_test::begin_freed_watch(scalar.data(), scalar.size(), 16);
        {
            auto p = crypto::pkcs12::parse(bytes(file), crypto::secret_text("pw").as_span(), {.allow_no_mac = true});
            ASSERT_TRUE(p) << p.error().message().as_string_view();
            auto id = net::tls::identity::from_pkcs12(*p);
            made = id.has_value();
            if (!id) {
                answer = std::string(id.error().message().as_string_view());
            }
        }
        const size_t blocks = crypto_test::freed_watch_blocks();
        EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << c.key << ": a block freed with the key's scalar in it";
        EXPECT_GE(blocks, 1u) << "the watch saw no block let go";
        EXPECT_EQ(made, c.reads) << answer;
        if (!c.reads) {
            EXPECT_EQ(answer.rfind("identity sgcl::crypto::pkcs12: the content does not decrypt (a wrong password?)", 0), 0u) << answer;
        }
    }
}

#if defined(__APPLE__)
// RULES 3.17 (DESIGN 1082 B): identity::from_pkcs12 of a file's bytes and a
// password parses a file of its own; once it answers, that file's key is
// zeroed (its close()), never left to the sweep of the file's state. A file
// of OpenSSL's whose key is another certificate's (under its MAC: the
// specific refusal) is refused, the collector held paused: the key's scalar
// (either byte order) is in no block of plain memory in use after the call
// (live_heap.h). On the old code the file's key stayed in use until the
// file's sweep: found after the refusal (2 on f9d0ce0e3, the two byte
// orders' searches together)
TEST(Pkcs12_OpenSsl, ARefusedIdentityOfAFilesBytesHoldsNoKey) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no openssl@3";
    }
    Dir d;
    Material m(d, "P-256");
    ASSERT_EQ(sh(openssl() + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + d / "other.key"), 0);
    ASSERT_EQ(sh(openssl() + " pkey -in " + d / "other.key" + " -outform DER -out " + d / "other.der"), 0);
    ASSERT_EQ(sh(openssl() + " pkcs12 -export -inkey " + d / "other.key" + " -nocerts -certfile " + m.leaf() + " -passout pass:pw -out " + d / "other.p12"), 0);
    crypto_test::P256Scalar s;
    {
        std::string der = read(d / "other.der");
        ASSERT_TRUE(s.read(reinterpret_cast<const unsigned char*>(der.data()), der.size()));
        crypto::detail::secure_zero(der.data(), der.size());   // the test's own copy, never what the search finds
    }
    const std::string text = read(d / "other.p12");
    const sgcl::vector<byte> file(reinterpret_cast<const byte*>(text.data()), reinterpret_cast<const byte*>(text.data()) + text.size());
    const crypto::secret_text pw("pw");
    auto [paused, live] = collector::get_live_objects();   // no sweep until the test ends
    live.clear();
    crypto_test::LiveHeapWindow window;   // the blocks the search sees under the address sanitizer (live_heap.h)
    if (s.live() != 0) {
        GTEST_SKIP() << "the scalar is in plain memory before the call: nothing to tell";
    }
    std::string answer;
    off_frame([&] {
        auto id = net::tls::identity::from_pkcs12(file.as_slice(), pw.as_span());
        ASSERT_FALSE(id.has_value());
        answer = std::string(id.error().message().as_string_view());
    });
    EXPECT_NE(answer.find("the private key is not the leaf certificate's"), std::string::npos) << answer;
    EXPECT_EQ(s.live(), 0u) << "the file's key in plain memory in use after the refusal";
    // the control: the file read by the program holds its key while it lives
    off_frame([&] {
        const size_t before = s.live();
        auto p = crypto::pkcs12::parse(file, pw.as_span());
        ASSERT_TRUE(p) << p.error().message().as_string_view();
        EXPECT_GT(s.live(), before) << "the file's own key not found: the search does not see the key where it lies";
        p->close();
        EXPECT_EQ(s.live(), before) << "close() zeroes the key";
    });
}
#endif

TEST(Pkcs12_OpenSsl, OursReadByOpenSsl) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Dir d;
    for (const char* kind : {"P-256", "P-384", "P-521", "ed25519", "ed448", "rsa"}) {
        Material m(d, kind);
        const std::string theirs = d / "t.p12";
        ASSERT_EQ(sh(openssl() + " pkcs12 -export -in " + m.leaf() + " -inkey " + m.key() + " -certfile " + d / "ca.pem" + " -out " + theirs + " -passout pass:a"), 0);
        auto read_back = crypto::pkcs12::parse(bytes(read(theirs)), crypto::secret_text("a").as_span());
        ASSERT_TRUE(read_back) << kind;
        // ours, of the key and the chain, under another password and a name
        auto ours = crypto::pkcs12::encode(read_back->signing_key(), read_back->certificates(), crypto::secret_text("an other one").as_span(), {.friendly_name = "zażółć"});
        const std::string file = d / "ours.p12";
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(ours.data()), std::streamsize(ours.size()));
        ASSERT_EQ(sh(openssl() + " pkcs12 -in " + file + " -passin 'pass:an other one' -nocerts -nodes -out " + d / "k.pem"), 0) << kind;
        ASSERT_EQ(sh(openssl() + " pkey -in " + d / "k.pem" + " -pubout -outform DER -out " + d / "k.pub"), 0) << kind;
        EXPECT_EQ(read(d / "k.pub"), read(d / (std::string(kind) + ".pub"))) << kind;
        ASSERT_EQ(sh(openssl() + " pkcs12 -in " + file + " -passin 'pass:an other one' -nokeys -clcerts -out " + d / "leaf.pem"), 0) << kind;
        ASSERT_EQ(sh(openssl() + " x509 -in " + d / "leaf.pem" + " -outform DER -out " + d / "leaf.der"), 0) << kind;
        EXPECT_EQ(read(d / "leaf.der"), read(d / (std::string(kind) + ".der"))) << kind << ": the leaf, tied to the key";
        ASSERT_EQ(sh(openssl() + " pkcs12 -in " + file + " -passin 'pass:an other one' -nokeys -cacerts -out " + d / "ca2.pem"), 0) << kind;
        ASSERT_EQ(sh(openssl() + " x509 -in " + d / "ca2.pem" + " -outform DER -out " + d / "ca2.der"), 0) << kind;
        EXPECT_EQ(read(d / "ca2.der"), read(d / "ca.der")) << kind;
        // the wrong password: OpenSSL's MAC check refuses it too
        EXPECT_NE(sh(openssl() + " pkcs12 -in " + file + " -passin pass:wrong -nokeys -out " + d / "x.pem"), 0) << kind;
        // and ours read here
        auto again = crypto::pkcs12::parse(ours, crypto::secret_text("an other one").as_span());
        ASSERT_TRUE(again) << kind;
        check_contents(*again, m, kind);
        EXPECT_EQ(std::string(again->friendly_name().as_string_view()), "zażółć");
    }
}

TEST(Pkcs12, ATlsIdentityOfAFile) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Dir d;
    Material m(d, "P-256");
    const std::string file = d / "id.p12";
    ASSERT_EQ(sh(openssl() + " pkcs12 -export -in " + m.leaf() + " -inkey " + m.key() + " -certfile " + d / "ca.pem" + " -out " + file + " -passout pass:pw"), 0);
    auto id = net::tls::identity::from_pkcs12(kept_bytes(bytes(read(file))), crypto::secret_text("pw").as_span());
    ASSERT_TRUE(id) << id.error().message().as_string_view();
    EXPECT_EQ(id->certificates().size(), 2u);
    auto wrong = net::tls::identity::from_pkcs12(kept_bytes(bytes(read(file))), crypto::secret_text("nope").as_span());
    ASSERT_FALSE(wrong);
    EXPECT_TRUE(wrong.error().code() == crypto::errc::authentication);
    // the throwing constructor of a file read
    auto p = crypto::pkcs12::parse(bytes(read(file)), crypto::secret_text("pw").as_span());
    net::tls::identity same(*p);
    EXPECT_EQ(same.certificates().size(), 2u);
}

namespace {
    // The ContentInfo of EncryptedData of the certificates under PBES2 of
    // the iterations, as encode writes it
    asn1 encrypted_certificates(const x509::chain& chain, const std::string& password, uint32_t iterations) {
        vector<asn1> bags;
        for (size_t i = 0; i < chain.size(); ++i) {
            bags.push_back(asn1::sequence({asn1::object_identifier(p12::cert_bag),
                                           asn1::explicit_tag(0, asn1::sequence({asn1::object_identifier(p12::x509_certificate),
                                                                                 asn1::explicit_tag(0, asn1::octet_string(chain[i].raw()))}))}));
        }
        const asn1 certs = asn1::sequence(bags);
        auto [alg, ct] = p12::pbes2_encrypt(certs.bytes(), bytes(password), iterations);
        return asn1::sequence({asn1::object_identifier(p12::encrypted_data),
                               asn1::explicit_tag(0, asn1::sequence({asn1::integer(0), asn1::sequence({asn1::object_identifier(p12::data), alg,
                                                                                                        asn1::implicit_tag(0, asn1::octet_string(ct))})}))});
    }

    // A PFX of the ContentInfos, its MAC of HMAC-SHA-256 under the key of
    // RFC 7292 Appendix B of the iterations, as encode writes it
    vector<byte> pfx_of(const vector<asn1>& contents, const std::string& password, uint32_t mac_iterations) {
        const asn1 auth_safe = asn1::sequence(contents);
        const auto auth_bytes = auth_safe.bytes();
        auto salt = crypto::random::bytes(8);
        auto bmp = p12::bmp_password(bytes(password));
        auto key = crypto::detail::pbe::pkcs12_kdf(crypto::hash_id::sha256, 3, bmp.as_span(), salt.as_span(), mac_iterations, 32);
        auto tag = crypto::hmac<crypto::sha256>::of(auth_bytes, key.as_span());
        const asn1 pfx = asn1::sequence(
            {asn1::integer(3), asn1::sequence({asn1::object_identifier(p12::data), asn1::explicit_tag(0, asn1::octet_string(auth_bytes))}),
             asn1::sequence({asn1::sequence({asn1::sequence({asn1::object_identifier(p12::d_sha256), asn1::null()}), asn1::octet_string(kept_bytes(span<const byte>(tag.data(), tag.size())))}),
                             asn1::octet_string(salt.as_slice()), asn1::integer(mac_iterations)})});
        auto b = pfx.bytes();
        return vector<byte>(b.data(), b.data() + b.size());
    }

    x509::chain one_certificate() {
        auto key = crypto::p256::private_key::generate();
        x509::certificate_template t;
        t.common_name = "leaf";
        x509::chain chain;
        chain.push_back(value_of(x509::create_certificate(t, key)));
        return chain;
    }
}

// A file without MacData (RFC 7292 §4: integrity mode by password, the MAC
// left out): its bags are bound to nothing, so whoever can change the file
// can put certificates and a key of their own in it. Refused as Go refuses
// it (errc::authentication), read with options::allow_no_mac
TEST(Pkcs12, AFileWithoutAMacIsRefused) {
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template t;
    t.common_name = "leaf";
    x509::chain chain;
    chain.push_back(value_of(x509::create_certificate(t, key)));
    auto file = crypto::pkcs12::encode(key, chain, crypto::secret_text("pw").as_span(), {.iterations = 100});
    // the MacData stripped: version and authSafe left
    auto pfx = asn1::parse(file).value();
    ASSERT_EQ(pfx.size(), 3u);
    auto stripped_bytes = asn1::sequence({pfx[0], pfx[1]}).bytes();
    const vector<byte> stripped(stripped_bytes.data(), stripped_bytes.data() + stripped_bytes.size());
    for (const std::string password : {"pw", "any other", ""}) {
        auto refused = crypto::pkcs12::parse(stripped, bytes(password));
        ASSERT_FALSE(refused) << password;
        EXPECT_EQ(refused.error().code(), crypto::errc::authentication) << password;
        EXPECT_NE(std::string(refused.error().message().as_string_view()).find("no MAC"), std::string::npos) << refused.error().message().as_string_view();
    }
    // asked for: read, its encrypted bags still under the password
    auto read_anyway = crypto::pkcs12::parse(stripped, crypto::secret_text("pw").as_span(), {.allow_no_mac = true});
    ASSERT_TRUE(read_anyway) << read_anyway.error().message().as_string_view();
    EXPECT_EQ(read_anyway->key_kind(), x509::key_kind::p256);
    EXPECT_EQ(read_anyway->certificates().size(), 1u);
    // a wrong password: the padding refuses it, or (one time in about 256) the bytes it decrypts to;
    // without a MAC both give a padding's one answer (RULES 14.32, DESIGN 844)
    auto wrong = crypto::pkcs12::parse(stripped, crypto::secret_text("Pw").as_span(), {.allow_no_mac = true});
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), crypto::errc::authentication) << wrong.error().message().as_string_view();
    EXPECT_EQ(wrong.error().message().as_string_view(), "sgcl::crypto::pkcs12: the content does not decrypt (a wrong password?)");
    // the file with its MAC: allow_no_mac changes nothing
    EXPECT_TRUE(crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.allow_no_mac = true}));
    EXPECT_FALSE(crypto::pkcs12::parse(file, crypto::secret_text("Pw").as_span(), {.allow_no_mac = true}));
}

// options::max_iterations bounds one derivation; a file may hold any number
// of EncryptedData, each a derivation of its own: the sum of all of a
// file's iterations (the MAC's and every decryption's) is held to
// options::max_total_iterations, checked before each derivation runs
TEST(Pkcs12, TheIterationsOfAWholeFile) {
    const auto chain = one_certificate();
    // the defaults: a million a derivation, four million in all
    EXPECT_EQ(crypto::pkcs12::options().max_iterations, 1000000u);
    EXPECT_EQ(crypto::pkcs12::options().max_total_iterations, 4000000u);
    EXPECT_FALSE(crypto::pkcs12::options().allow_no_mac);
    // the audit's file at a thousandth of its cost: fifty EncryptedData of
    // the most iterations allowed each, a budget of four of them: refused
    // after three derivations (the MAC's one iteration taken first), never fifty
    {
        const asn1 heavy = encrypted_certificates(chain, "pw", 1000);
        vector<asn1> contents;
        for (int i = 0; i < 50; ++i) {
            contents.push_back(heavy);
        }
        const auto file = pfx_of(contents, "pw", 1);
        auto r = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.max_iterations = 1000, .max_total_iterations = 4000});
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), crypto::errc::unsupported);
        EXPECT_NE(std::string(r.error().message().as_string_view()).find("max_total_iterations"), std::string::npos) << r.error().message().as_string_view();
    }
    // at its boundaries: a MAC of 7 iterations and ten parts of 1000 are
    // 10007 in all
    const asn1 part = encrypted_certificates(chain, "pw", 1000);
    vector<asn1> contents;
    for (int i = 0; i < 10; ++i) {
        contents.push_back(part);
    }
    const auto file = pfx_of(contents, "pw", 7);
    auto all = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.max_iterations = 1000, .max_total_iterations = 10007});
    ASSERT_TRUE(all) << all.error().message().as_string_view();
    EXPECT_EQ(all->certificates().size(), 10u);
    auto one_short = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.max_iterations = 1000, .max_total_iterations = 10006});
    ASSERT_FALSE(one_short);
    EXPECT_EQ(one_short.error().code(), crypto::errc::unsupported);
    EXPECT_NE(std::string(one_short.error().message().as_string_view()).find("max_total_iterations"), std::string::npos);
    // one derivation past max_iterations: that limit named
    auto each = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.max_iterations = 999});
    ASSERT_FALSE(each);
    EXPECT_EQ(each.error().code(), crypto::errc::unsupported);
    EXPECT_NE(std::string(each.error().message().as_string_view()).find("max_iterations"), std::string::npos);
    // a budget of the MAC alone: refused at the first part
    auto mac_only = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.max_total_iterations = 7});
    ASSERT_FALSE(mac_only);
    EXPECT_EQ(mac_only.error().code(), crypto::errc::unsupported);
    // nothing: refused at the MAC; the MAC's own count past the budget too
    EXPECT_EQ(crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.max_total_iterations = 0}).error().code(), crypto::errc::unsupported);
    EXPECT_EQ(crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), {.max_total_iterations = 6}).error().code(), crypto::errc::unsupported);
    // a file encode writes: the MAC, the certificates and the key, 3 derivations
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template t;
    t.common_name = "leaf";
    x509::chain mine;
    mine.push_back(value_of(x509::create_certificate(t, key)));
    auto written = crypto::pkcs12::encode(key, mine, crypto::secret_text("pw").as_span(), {.iterations = 100});
    EXPECT_TRUE(crypto::pkcs12::parse(written, crypto::secret_text("pw").as_span(), {.max_total_iterations = 300}));
    EXPECT_FALSE(crypto::pkcs12::parse(written, crypto::secret_text("pw").as_span(), {.max_total_iterations = 299}));
}

TEST(Pkcs12, Boundaries) {
    auto key = crypto::p256::private_key::generate();
    auto other = crypto::ed25519::private_key::generate();
    x509::certificate_template t;
    t.common_name = "leaf";
    auto leaf = value_of(x509::create_certificate(t, key));
    x509::chain chain;
    chain.push_back(leaf);
    // a round trip: the key, the chain, the name, the kind
    auto file = crypto::pkcs12::encode(key, chain, crypto::secret_text("pw").as_span(), {.friendly_name = "n", .iterations = 100});
    auto p = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span());
    ASSERT_TRUE(p) << p.error().message().as_string_view();
    EXPECT_EQ(p->key_kind(), x509::key_kind::p256);
    EXPECT_EQ(std::string(p->friendly_name().as_string_view()), "n");
    EXPECT_TRUE(crypto::p256::private_key::from_pkcs8_der(p->key_pkcs8())->public_key() == key.public_key());
    // a copy shares the key; the view of the key lives with the handle
    auto copy = *p;
    EXPECT_EQ(copy.signing_key().public_key_der().size(), p->signing_key().public_key_der().size());
    // no chain: the key alone; an empty password
    auto bare = crypto::pkcs12::encode(other, x509::chain(), crypto::secret_text("").as_span());
    auto b = crypto::pkcs12::parse(bare, crypto::secret_text("").as_span());
    ASSERT_TRUE(b) << b.error().message().as_string_view();
    EXPECT_EQ(b->key_kind(), x509::key_kind::ed25519);
    EXPECT_TRUE(b->certificates().empty());
    EXPECT_FALSE(net::tls::identity::from_pkcs12(*b));
    // a leaf of another key, iterations of 0: the program's mistakes
    EXPECT_THROW((void)crypto::pkcs12::encode(other, chain, crypto::secret_text("pw").as_span()), std::invalid_argument);
    EXPECT_THROW((void)crypto::pkcs12::encode(key, chain, crypto::secret_text("pw").as_span(), {.iterations = 0}), std::invalid_argument);
    // max_iterations: a file past it is refused before any derivation
    auto many = crypto::pkcs12::encode(key, chain, crypto::secret_text("pw").as_span(), {.iterations = 5000});
    auto refused = crypto::pkcs12::parse(many, crypto::secret_text("pw").as_span(), {.max_iterations = 4999});
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), crypto::errc::unsupported);
    EXPECT_TRUE(crypto::pkcs12::parse(many, crypto::secret_text("pw").as_span(), {.max_iterations = 5000}));
    // nothing, a byte cut off anywhere, a byte changed anywhere: refused, never read
    EXPECT_FALSE(crypto::pkcs12::parse(slice<const byte>(), crypto::secret_text("pw").as_span()));
    for (size_t n = 0; n < file.size(); n += 37) {
        EXPECT_FALSE(crypto::pkcs12::parse(span<const byte>(file.data(), n), crypto::secret_text("pw").as_span())) << n;
    }
    for (size_t i = 0; i < file.size(); i += 29) {
        auto bad = file;
        bad[i] = byte(uint8_t(bad[i]) ^ 0x20);
        auto r = crypto::pkcs12::parse(bad, crypto::secret_text("pw").as_span());
        if (r) {
            // a change in a tag's class bit the parse reads alike: the contents are still the file's
            EXPECT_EQ(r->certificates().size(), 1u) << i;
        }
    }
    // the password is the bytes given: one of other bytes is refused
    const char pw0[3] = {'p', 'w', 0};
    EXPECT_FALSE(crypto::pkcs12::parse(file, span<const byte>(reinterpret_cast<const byte*>(pw0), 3)));
    EXPECT_FALSE(crypto::pkcs12::parse(file, crypto::secret_text("Pw").as_span()));
}

// The password's BMPString (RFC 7292 B.1: UTF-16 big-endian with two zero
// bytes after it) is made without a buffer that grows: its code points
// went one by one into a std::vector that let go of each smaller block
// unzeroed (module review C2: a 13-character password freed 4 blocks, 2
// holding its first code points). Every block freed while a file is
// written and read searched for 3 code points of the password in a row as
// UTF-32 (the vector's form) and for 4 as UTF-16BE (the BMPString's), for
// an ASCII password and one with letters past ASCII and the BMP
TEST(Pkcs12, ThePasswordsUnitsLeftNowhere) {
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template t;
    t.common_name = "leaf";
    x509::chain chain;
    chain.push_back(value_of(x509::create_certificate(t, key)));
    const std::u32string passwords[] = {U"Correct-Horse-Battery", U"Za\u017c\u00f3\u0142\u0107-g\u0119\u015bl\u0105-\U0001F511-ja\u017a\u0144"};
    for (const std::u32string& cps : passwords) {
        std::string utf8, utf32, utf16;
        for (char32_t c : cps) {
            for (int i = 0; i < 4; ++i) {
                utf32.push_back(char((uint32_t(c) >> (8 * i)) & 0xff));   // the host's order (arm64, x86-64: little-endian)
            }
            if (c < 0x80) {
                utf8.push_back(char(c));
            } else if (c < 0x800) {
                utf8 += {char(0xc0 | (c >> 6)), char(0x80 | (c & 0x3f))};
            } else if (c < 0x10000) {
                utf8 += {char(0xe0 | (c >> 12)), char(0x80 | ((c >> 6) & 0x3f)), char(0x80 | (c & 0x3f))};
            } else {
                utf8 += {char(0xf0 | (c >> 18)), char(0x80 | ((c >> 12) & 0x3f)), char(0x80 | ((c >> 6) & 0x3f)), char(0x80 | (c & 0x3f))};
            }
            if (c >= 0x10000) {
                const uint32_t v = uint32_t(c) - 0x10000, hi = 0xd800 | (v >> 10), lo = 0xdc00 | (v & 0x3ff);
                utf16 += {char(hi >> 8), char(hi & 0xff), char(lo >> 8), char(lo & 0xff)};
            } else {
                utf16 += {char(uint32_t(c) >> 8), char(uint32_t(c) & 0xff)};
            }
        }
        const span<const byte> pw(reinterpret_cast<const byte*>(utf8.data()), utf8.size());
        for (const auto& [form, piece] : {std::pair{&utf32, size_t(12)}, std::pair{&utf16, size_t(8)}}) {
            const bool wide = form == &utf32;
            crypto_test::begin_freed_watch(form->data(), form->size(), piece);
            auto file = crypto::pkcs12::encode(key, chain, pw, {.iterations = 100});
            EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "encode, " << (wide ? "UTF-32" : "UTF-16BE");
            crypto_test::begin_freed_watch(form->data(), form->size(), piece);
            {
                auto p = crypto::pkcs12::parse(file, pw);
                ASSERT_TRUE(p) << p.error().message().as_string_view();
            }
            EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "parse, " << (wide ? "UTF-32" : "UTF-16BE");
        }
    }
}

// The bag attributes of a file pkcs12::encode writes are a SET OF in DER's
// order (X.690 §11.6, through asn1::set_of): the friendlyName attribute, the
// shorter, ahead of the localKeyId written before it; the file reads back.
// A guard against regressions: asn1::set wrote them in that order already
// (a repeated tag: a SET OF's order), so it passes on the code before too
TEST(Pkcs12, TheBagAttributesInDerOrder) {
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template t;
    t.common_name = "leaf";
    x509::chain chain;
    chain.push_back(value_of(x509::create_certificate(t, key)));
    auto file = crypto::pkcs12::encode(key, chain, crypto::secret_text("pw").as_span(), {.friendly_name = "n", .iterations = 100});
    auto pfx = asn1::parse(slice<const byte>(file));
    ASSERT_TRUE(pfx.has_value());
    auto auth_bytes = (*pfx)[1][1][0].as_bytes();   // authSafe: data, [0], OCTET STRING
    ASSERT_TRUE(auth_bytes.has_value());
    auto auth = asn1::parse(*auth_bytes);
    ASSERT_TRUE(auth.has_value());
    const asn1 keys = (*auth)[auth->size() - 1];   // the data ContentInfo of the shrouded key
    auto bag_bytes = keys[1][0].as_bytes();
    ASSERT_TRUE(bag_bytes.has_value());
    auto bags = asn1::parse(*bag_bytes);
    ASSERT_TRUE(bags.has_value());
    const asn1 bag = (*bags)[0];
    ASSERT_EQ(bag.size(), 3u);
    const asn1 attributes = bag[2];
    ASSERT_EQ(attributes.size(), 2u);
    EXPECT_TRUE(attributes.as_set_of().has_value());
    EXPECT_EQ(attributes[0][0].as_oid(), optional<asn1::oid>(p12::friendly_name));
    auto back = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span());
    ASSERT_TRUE(back) << back.error().message().as_string_view();
}

// --- close() (DESIGN 1035; RULES 3.17, 3.13) ------------------------------------

namespace {
    // A file of a P-256 key and its self-signed leaf, read back
    struct KeyFile {
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        x509::certificate leaf;
        vector<byte> file;

        KeyFile() : leaf(value_of(x509::create_certificate({.common_name = "leaf"}, key))) {
            x509::chain chain;
            chain.push_back(leaf);
            file = crypto::pkcs12::encode(key, chain, crypto::secret_text("pw").as_span(), {.friendly_name = "n", .iterations = 100});
        }

        crypto::pkcs12 read() const {
            return *crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span());
        }
    };

    // A signature of the data through the signing_key, checked against the
    // leaf's public key: true when made and right, false for closed, a
    // failure of the test otherwise
    bool signs(const x509::signing_key& k, const x509::certificate& leaf, std::string_view data, std::atomic<size_t>& wrong) {
        const x509::detail::SignerUse use(k);
        auto sig = x509::detail::SignerAccess::sign(use, bytes(std::string(data)));
        if (!sig) {
            if (sig.error().code() != crypto::errc::closed) {
                ++wrong;
            }
            return false;
        }
        if (!leaf.public_key().p256().verify(bytes(std::string(data)), *sig)) {
            ++wrong;
        }
        return true;
    }
}

// close() zeroes the key and the secret bags at once: the file's blocks are
// searched as they are let go (the method of the reviews of packages 1000
// and 1001: tests/crypto/freed_watch.h), the typed key is destroyed in
// place (its destructor zeroes it), the PKCS #8 bytes and every secret's
// block given back zeroed. On the code before there was no close()
TEST(Pkcs12, CloseZeroesTheKeyAndTheSecrets) {
    KeyFile f;
    const auto pkcs8 = f.key.to_pkcs8_der();
    // 16 bytes of the private scalar, as the PKCS #8 bytes hold it (its last 16)
    const std::string tail(reinterpret_cast<const char*>(pkcs8.as_span().data()) + pkcs8.size() - 16, 16);
    {
        // the file read inside the watch: its blocks are the watch's
        crypto_test::begin_freed_watch(tail.data(), tail.size());
        auto p = f.read();
        const size_t before = crypto_test::freed_watch_blocks();
        p.close();
        const size_t freed = crypto_test::freed_watch_blocks() - before;
        EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "a block freed with the key in it";
        EXPECT_GE(freed, 1u) << "close() let no block of the key go";
        const auto& s = *crypto::detail::Pkcs12Access::state(p);
        ASSERT_TRUE(s.key);
        EXPECT_FALSE(s.key->p256.has_value()) << "the typed key destroyed";
        EXPECT_TRUE(s.key->pkcs8.empty());
        EXPECT_EQ(p.key_kind(), x509::key_kind::p256) << "the kind stays";
    }
    // a store of secret keys: each secret's bytes (past the 64 kept inline:
    // a block of its own) let go zeroed
    std::string value(100, '\0');
    for (size_t i = 0; i < value.size(); ++i) {
        value[i] = char(0x41 + (i * 7) % 53);
    }
    crypto::pkcs12::secret_entry e[] = {{.name = "k", .algorithm = "2.16.840.1.101.3.4.1", .value = crypto::secret_text(value).into_bytes()}};
    const auto store = crypto::pkcs12::encode_secrets(e, crypto::secret_text("pw").as_span(), {.iterations = 1});
    crypto_test::begin_freed_watch(value.data() + 30, 32);
    auto p = *crypto::pkcs12::parse(store, crypto::secret_text("pw").as_span());
    const size_t before = crypto_test::freed_watch_blocks();
    p.close();
    const size_t freed = crypto_test::freed_watch_blocks() - before;
    EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "a secret's block freed with it in it";
    EXPECT_GE(freed, 1u);
    EXPECT_EQ(p.secret_count(), 1u);
    EXPECT_EQ(std::string(p.secret_name(0).as_string_view()), "k") << "the names stay";
    EXPECT_EQ(std::string(p.secret_algorithm(0).as_string_view()), "2.16.840.1.101.3.4.1");
    EXPECT_THROW((void)p.secret(0), std::logic_error);
    EXPECT_THROW((void)p.secret("k"), std::logic_error);
}

// After close(): what reads the key throws std::logic_error (signing_key(),
// key_pkcs8(), secret()) or, through a signing_key made before, answers
// errc::closed where the signing function has an error and throws
// std::logic_error where it has none; the public facts stay (certificates,
// friendly name, kind, the public half); every copy of the handle, and a
// moved-from one, is closed with it; close() twice does nothing
TEST(Pkcs12, CloseAnswersClosed) {
    KeyFile f;
    auto p = f.read();
    const crypto::pkcs12 copy = p;
    crypto::pkcs12 moved_from = p;
    const crypto::pkcs12 moved = std::move(moved_from);
    const x509::signing_key before = p.signing_key();
    ASSERT_TRUE(crypto::cades::sign(bytes("data"), f.leaf, before));
    moved_from.close();   // NOLINT(bugprone-use-after-move): the moved-from handle is the same handle
    p.close();            // a second call does nothing
    for (const crypto::pkcs12* h : {static_cast<const crypto::pkcs12*>(&p), &copy, &moved}) {
        EXPECT_THROW((void)h->signing_key(), std::logic_error);
        EXPECT_THROW((void)h->key_pkcs8(), std::logic_error);
        EXPECT_EQ(h->key_kind(), x509::key_kind::p256);
        EXPECT_EQ(std::string(h->friendly_name().as_string_view()), "n");
        ASSERT_EQ(h->certificates().size(), 1u);
        EXPECT_TRUE(h->certificates()[0] == f.leaf);
        EXPECT_EQ(h->secret_count(), 0u);
    }
    // the signing_key made before: the public half answers, a signature does not
    EXPECT_EQ(before.public_key_der().size(), f.key.public_key().to_pkix_der().size());
    EXPECT_EQ(before.kind(), x509::key_kind::p256);
    auto cades = crypto::cades::sign(bytes("data"), f.leaf, before);
    ASSERT_FALSE(cades);
    EXPECT_EQ(cades.error().code(), crypto::errc::closed);
    EXPECT_EQ(crypto::jades::sign(bytes("data"), f.leaf, before).error().code(), crypto::errc::closed);
    EXPECT_EQ(crypto::xades::sign_enveloping(bytes("data"), f.leaf, before).error().code(), crypto::errc::closed);
    EXPECT_EQ(crypto::cades::async_sign(vector<byte>(from_range, bytes("data")), f.leaf, before, {}).wait().error().code(), crypto::errc::closed);
    // the functions DESIGN 1035 gave an error: errc::closed, nothing thrown
    EXPECT_EQ(error_of(x509::create_certificate({.common_name = "again"}, before)).code(), crypto::errc::closed);
    EXPECT_EQ(error_of(x509::create_certificate({.common_name = "again"}, before.public_key_der(), f.leaf, before)).code(),
              crypto::errc::closed);
    EXPECT_EQ(error_of(x509::create_certificate_request({.common_name = "again"}, before)).code(), crypto::errc::closed);
    EXPECT_EQ(error_of(crypto::cms::sign(bytes("data"), f.leaf, before)).code(), crypto::errc::closed);
    EXPECT_EQ(error_of(crypto::smime::sign(bytes("Content-Type: text/plain\r\n\r\nx\r\n"), f.leaf, before)).code(), crypto::errc::closed);
    x509::chain chain;
    chain.push_back(f.leaf);
    EXPECT_THROW((void)crypto::pkcs12::encode(before, chain, crypto::secret_text("pw").as_span()), std::logic_error);
    x509::chain to;
    to.push_back(f.leaf);
    auto env = crypto::cms::encrypt(bytes("sealed"), to);
    EXPECT_EQ(crypto::cms::decrypt(env, f.leaf, before).error().code(), crypto::errc::closed);
    // a file without a key: close() does nothing visible
    auto bare = f.read();
    bare.close();
    bare.close();
    EXPECT_THROW((void)bare.key_pkcs8(), std::logic_error);
}

namespace {
    // The signing_key of a handle that is gone when this returns
    SGCL_NOINLINE x509::signing_key key_of_a_dropped_handle(const KeyFile& f) {
        return f.read().signing_key();
    }
}

// A signing_key kept past the handle it came from, the handle dropped and
// collected: it holds the file's state and signs right (on the code before
// it was a view of the typed key in a state the collector took, its key
// destroyed under it); then the file closed through another handle read
// from the same bytes is another state: this one still signs
// net::tls::identity::from_pkcs12 of a closed file (noexcept): the closed
// file is its error, crypto::errc::closed as an io::error of op "identity",
// nothing thrown; the identity's constructor of a file throws
// std::invalid_argument with that message, as for any file it cannot take.
// On 8cdd2398c from_pkcs12 called key_pkcs8(), which throws after close():
// std::terminate through the noexcept frame (DESIGN 1035 round 2)
TEST(Pkcs12, AClosedFileIsTheIdentitysError) {
    KeyFile f;
    auto p = f.read();
    auto open = net::tls::identity::from_pkcs12(p);
    ASSERT_TRUE(open) << open.error().message().as_string_view();
    const crypto::pkcs12 copy = p;
    p.close();
    for (const crypto::pkcs12* h : {static_cast<const crypto::pkcs12*>(&p), &copy}) {
        expected<net::tls::identity, io::error> id = unexpected(io::error());
        EXPECT_NO_THROW(id = net::tls::identity::from_pkcs12(*h));
        ASSERT_FALSE(id);
        EXPECT_TRUE(id.error().code() == crypto::errc::closed);
        EXPECT_NE(std::string(id.error().message().as_string_view()).find("closed"), std::string::npos)
            << id.error().message().as_string_view();
    }
    try {
        const net::tls::identity id(p);
        ADD_FAILURE() << "the constructor of a closed file threw nothing";
    } catch (const std::invalid_argument& e) {
        EXPECT_NE(std::string(e.what()).find("closed"), std::string::npos) << e.what();
    }
    // the identity made before the close keeps its own key (a clone): it stays
    EXPECT_EQ(open->certificates().size(), 1u);
}

TEST(Pkcs12, ASigningKeyOutlivesItsHandle) {
    KeyFile f;
    std::atomic<size_t> wrong{0};
    const x509::signing_key k = key_of_a_dropped_handle(f);
    for (int i = 0; i < 3; ++i) {
        collector::clear_stack();
        collector::force_collect(true);
    }
    EXPECT_TRUE(signs(k, f.leaf, "kept past the handle", wrong));
    EXPECT_TRUE(crypto::cades::sign(bytes("data"), f.leaf, k));
    auto other = f.read();
    other.close();
    EXPECT_TRUE(signs(k, f.leaf, "another state closed", wrong));
    EXPECT_EQ(wrong.load(), 0u);
}

// close() on another thread while signatures run through signing_keys of
// the file (copies of one, each a use of the file's key per signature):
// each signature is made right or answers closed, never a signature of a
// zeroed key; after close() returns every signature answers closed, and
// once the uses have left the key is gone. Nothing is asserted of how many
// signatures ran first
TEST(Pkcs12, CloseBesideSignatures) {
    KeyFile f;
    for (int round = 0; round < 4; ++round) {
        auto p = f.read();
        const x509::signing_key k = p.signing_key();
        std::atomic<bool> go{false};
        std::atomic<size_t> wrong{0}, done{0}, closed{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t] {
                const x509::signing_key mine = k;   // a copy shares the file's state
                while (!go.load()) {
                    std::this_thread::yield();
                }
                const std::string data = "data of thread " + std::to_string(t);
                for (int i = 0; i < 150; ++i) {
                    (signs(mine, f.leaf, data, wrong) ? done : closed)++;
                }
            });
        }
        go = true;
        while (done.load() < 20 && done.load() + closed.load() + wrong.load() < 4u * 150u) {   // the close lands among running signatures
            std::this_thread::yield();
        }
        p.close();
        EXPECT_FALSE(signs(k, f.leaf, "after", wrong));
        for (auto& th : threads) {
            th.join();
        }
        EXPECT_EQ(wrong.load(), 0u);
        EXPECT_EQ(done.load() + closed.load(), 4u * 150u);
        EXPECT_FALSE(crypto::detail::Pkcs12Access::state(p)->key->p256.has_value()) << "zeroed once the last use left";
    }
}
