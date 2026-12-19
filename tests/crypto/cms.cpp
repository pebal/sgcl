//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// CMS (RFC 5652, 5083, 5753, 8419) and S/MIME 4.0 (RFC 8551) against
// OpenSSL 3.6's `cms` and `smime`, both ways, for every kind of key the
// module has: SignedData made here verified by OpenSSL and OpenSSL's
// verified here (embedded and detached, RSA, ECDSA on the three curves,
// Ed25519, RSASSA-PSS and signatures without signed attributes from
// OpenSSL); EnvelopedData and AuthEnvelopedData made here decrypted by
// OpenSSL and OpenSSL's decrypted here (RSAES-OAEP, ECDH on the three
// curves, AES-GCM and AES-CBC of every key size); S/MIME messages signed
// and encrypted both ways; and the contract at its boundaries (a changed
// byte, the wrong recipient, a chain that does not verify, PKCS #1 v1.5
// key transport refused). And what the audit found (DESIGN 540,
// crypto-pki 5, 12, 13): a signed attribute given twice and a signer whose
// key usage is not for signatures refused; the boundary of a
// multipart/signed read as RFC 2045 reads it (never from inside a quoted
// parameter), a header field given twice refused, a line that only begins
// with the delimiter kept as text.
#include <sgcl/encoding/base64.h>
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <tests/common/linearity.h>

#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <src/crypto/detail/cms.h>     // the encodings of cms and the MIME of smime read (the library's, DESIGN 571)
#include <src/crypto/detail/smime.h>
#include <src/crypto/detail/der_plan.h>   // the one-pass DER writer, against asn1's builders

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

using namespace sgcl;
namespace x509 = sgcl::crypto::x509;
namespace cms = sgcl::crypto::cms;
namespace dc = sgcl::crypto::detail::cms;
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
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_cms_" + std::to_string(::getpid()));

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

    int sh(const std::string& cmd) {
        return std::system((cmd + " > /dev/null 2>&1").c_str());
    }

    std::string read(const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }

    void write(const std::string& file, span<const byte> b) {
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // A CA of P-256 and, for each kind, a leaf of S/MIME (emailProtection)
    // signed by it, with its key read here
    struct Pki {
        Dir d;
        x509::certificate_pool roots;

        Pki() {
            const std::string o = openssl();
            sh(o + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + d / "ca.key");
            std::ofstream(d / "ca.ext") << "basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n";
            sh(o + " req -x509 -new -key " + d / "ca.key" + " -subj /CN=cms-ca -days 30 -extensions v3_ca -addext basicConstraints=critical,CA:TRUE -addext keyUsage=critical,keyCertSign,cRLSign -out " +
               d / "ca.pem");
            roots = x509::certificate_pool::from_pem(string(read(d / "ca.pem")));
        }

        // The leaf of a kind ("rsa", "ed25519", "P-256"…): its PEM file and key file
        void leaf(const std::string& k) {
            if (std::filesystem::exists(d / (k + ".pem"))) {
                return;
            }
            const std::string o = openssl();
            const std::string gen = k == "rsa" ? "-algorithm RSA -pkeyopt rsa_keygen_bits:2048" : k == "ed25519" ? "-algorithm ED25519" : "-algorithm EC -pkeyopt ec_paramgen_curve:" + k;
            const std::string usage = k == "rsa" ? "digitalSignature,keyEncipherment" : k == "ed25519" ? "digitalSignature" : "digitalSignature,keyAgreement";
            std::ofstream(d / (k + ".ext")) << "basicConstraints=CA:FALSE\nkeyUsage=critical," << usage << "\nextendedKeyUsage=emailProtection\nsubjectKeyIdentifier=hash\nsubjectAltName=email:" << k
                                            << "@example.test\n";
            sh(o + " genpkey " + gen + " -out " + d / (k + ".key"));
            sh(o + " req -new -key " + d / (k + ".key") + " -subj /CN=" + k + " -out " + d / (k + ".csr"));
            sh(o + " x509 -req -in " + d / (k + ".csr") + " -CA " + d / "ca.pem" + " -CAkey " + d / "ca.key" + " -days 30 -extfile " + d / (k + ".ext") + " -out " + d / (k + ".pem"));
        }

        x509::certificate certificate(const std::string& k) {
            leaf(k);
            return x509::certificate::from_pem(string(read(d / (k + ".pem")))).value();
        }

        // The key as a PKCS #12 file read gives it: every kind through one type
        crypto::pkcs12 key(const std::string& k) {
            leaf(k);
            const std::string p12 = d / (k + ".p12");
            sh(openssl() + " pkcs12 -export -in " + d / (k + ".pem") + " -inkey " + d / (k + ".key") + " -out " + p12 + " -passout pass:x");
            return crypto::pkcs12::parse(bytes(read(p12)), crypto::secret_text("x").as_span()).value();
        }

        cms::verify_options options() const {
            cms::verify_options o;
            o.chain.roots = roots;
            return o;
        }
    };

    const char* const Kinds[] = {"rsa", "P-256", "P-384", "P-521", "ed25519"};
}

TEST(Cms_OpenSsl, SignaturesBothWays) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Pki pki;
    const std::string content = "The content signed,\r\nof two lines.\r\n";
    std::ofstream(pki.d / "content.txt", std::ios::binary) << content;
    for (const char* k : Kinds) {
        auto cert = pki.certificate(k);
        auto key = pki.key(k);
        for (bool detached : {false, true}) {
            const std::string what = std::string(k) + (detached ? " detached" : " embedded");
            // ours, verified by OpenSSL
            auto sd = value_of(cms::sign(bytes(content), cert, key.signing_key(), {.detached = detached}));
            write(pki.d / "ours.der", sd);
            const std::string verify = openssl() + " cms -verify -binary -inform DER -in " + pki.d / "ours.der" + " -CAfile " + pki.d / "ca.pem" + " -purpose smimesign -out " + pki.d / "out.txt" +
                                       (detached ? " -content " + pki.d / "content.txt" : "");
            EXPECT_EQ(sh(verify), 0) << what << ": OpenSSL does not verify ours";
            EXPECT_EQ(read(pki.d / "out.txt"), content) << what;
            // and here
            auto v = detached ? cms::verify_detached(sd, bytes(content), pki.options()) : cms::verify(sd, pki.options());
            ASSERT_TRUE(v) << what << ": " << v.error().message().as_string_view();
            EXPECT_EQ(text(v->content), content) << what;
            ASSERT_EQ(v->signer.size(), 2u) << what;
            EXPECT_TRUE(v->signing_time.has_value()) << what;
            // OpenSSL's, verified here
            const std::string sign = openssl() + " cms -sign -binary -outform DER -in " + pki.d / "content.txt" + " -signer " + pki.d / (std::string(k) + ".pem") + " -inkey " +
                                     pki.d / (std::string(k) + ".key") + " -out " + pki.d / "theirs.der" + (detached ? "" : " -nodetach") +
                                     (std::string(k) == "ed25519" ? " -md sha512" : "");
            ASSERT_EQ(sh(sign), 0) << what;
            auto theirs = read(pki.d / "theirs.der");
            auto t = detached ? cms::verify_detached(bytes(theirs), bytes(content), pki.options()) : cms::verify(bytes(theirs), pki.options());
            ASSERT_TRUE(t) << what << ": " << t.error().message().as_string_view();
            EXPECT_EQ(text(t->content), content) << what;
        }
    }
    // OpenSSL's RSASSA-PSS, and a signature without signed attributes
    struct Extra {
        const char* what;
        const char* options;
    };
    for (Extra e : {Extra{"RSASSA-PSS", "-keyopt rsa_padding_mode:pss"}, Extra{"no signed attributes", "-noattr"}}) {
        ASSERT_EQ(sh(openssl() + " cms -sign -binary -nodetach -outform DER -in " + pki.d / "content.txt" + " -signer " + pki.d / "rsa.pem" + " -inkey " + pki.d / "rsa.key" + " " + e.options +
                     " -out " + pki.d / "x.der"),
                  0)
            << e.what;
        auto v = cms::verify(bytes(read(pki.d / "x.der")), pki.options());
        ASSERT_TRUE(v) << e.what << ": " << v.error().message().as_string_view();
        EXPECT_EQ(text(v->content), content) << e.what;
    }
}

TEST(Cms_OpenSsl, EncryptionBothWays) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Pki pki;
    const std::string content(1000, 'c');
    std::ofstream(pki.d / "content.txt", std::ios::binary) << content;
    for (const char* k : {"rsa", "P-256", "P-384", "P-521"}) {
        auto cert = pki.certificate(k);
        auto key = pki.key(k);
        for (auto cipher : {cms::content_cipher::aes256_gcm, cms::content_cipher::aes256_cbc}) {
            const std::string what = std::string(k) + (cipher == cms::content_cipher::aes256_gcm ? " GCM" : " CBC");
            // ours, decrypted by OpenSSL
            x509::chain to;
            to.push_back(cert);
            auto env = cms::encrypt(bytes(content), to, {.cipher = cipher});
            write(pki.d / "ours.der", env);
            EXPECT_EQ(sh(openssl() + " cms -decrypt -binary -inform DER -in " + pki.d / "ours.der" + " -recip " + pki.d / (std::string(k) + ".pem") + " -inkey " + pki.d / (std::string(k) + ".key") +
                         " -out " + pki.d / "out.txt"),
                      0)
                << what << ": OpenSSL does not decrypt ours";
            EXPECT_EQ(read(pki.d / "out.txt"), content) << what;
            auto mine = cms::decrypt(env, cert, key.signing_key());
            ASSERT_TRUE(mine) << what << ": " << mine.error().message().as_string_view();
            EXPECT_EQ(text(*mine), content) << what;
        }
        // OpenSSL's, of every AES size, decrypted here
        for (const char* c : {"-aes-128-gcm", "-aes-256-gcm", "-aes-128-cbc", "-aes-192-cbc", "-aes-256-cbc"}) {
            const std::string what = std::string(k) + " " + c;
            const std::string rsa_opts = std::string(k) == "rsa" ? " -keyopt rsa_padding_mode:oaep -keyopt rsa_oaep_md:sha256" : "";
            ASSERT_EQ(sh(openssl() + " cms -encrypt -binary -outform DER " + c + " -in " + pki.d / "content.txt" + " -recip " + pki.d / (std::string(k) + ".pem") + rsa_opts + " -out " +
                         pki.d / "theirs.der"),
                      0)
                << what;
            auto mine = cms::decrypt(bytes(read(pki.d / "theirs.der")), cert, key.signing_key());
            ASSERT_TRUE(mine) << what << ": " << mine.error().message().as_string_view();
            EXPECT_EQ(text(*mine), content) << what;
        }
    }
    // OpenSSL's default RSA key transport, PKCS #1 v1.5: refused by name
    auto cert = pki.certificate("rsa");
    auto key = pki.key("rsa");
    ASSERT_EQ(sh(openssl() + " cms -encrypt -binary -outform DER -aes-256-cbc -in " + pki.d / "content.txt" + " -recip " + pki.d / "rsa.pem" + " -out " + pki.d / "v15.der"), 0);
    auto refused = cms::decrypt(bytes(read(pki.d / "v15.der")), cert, key.signing_key());
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), crypto::errc::unsupported);
    // two recipients: each decrypts
    x509::chain both;
    both.push_back(pki.certificate("rsa"));
    both.push_back(pki.certificate("P-384"));
    auto env = cms::encrypt(bytes(content), both);
    EXPECT_TRUE(cms::decrypt(env, pki.certificate("rsa"), pki.key("rsa").signing_key()));
    EXPECT_TRUE(cms::decrypt(env, pki.certificate("P-384"), pki.key("P-384").signing_key()));
    auto none = cms::decrypt(env, pki.certificate("P-256"), pki.key("P-256").signing_key());
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), crypto::errc::invalid_key);
}

TEST(Cms_OpenSsl, SmimeBothWays) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Pki pki;
    const std::string entity = "Content-Type: text/plain; charset=utf-8\r\n\r\nHello,\r\nsigned and sealed.\r\n";
    std::ofstream(pki.d / "entity.txt", std::ios::binary) << entity;
    for (const char* k : {"rsa", "P-256", "ed25519"}) {
        auto cert = pki.certificate(k);
        auto key = pki.key(k);
        // ours signed, verified by OpenSSL (its cms: its smime speaks PKCS #7, without Ed25519)
        auto signed_ = value_of(crypto::smime::sign(bytes(entity), cert, key.signing_key()));
        write(pki.d / "signed.eml", signed_);
        EXPECT_EQ(sh(openssl() + " cms -verify -in " + pki.d / "signed.eml" + " -CAfile " + pki.d / "ca.pem" + " -purpose smimesign -out " + pki.d / "out.txt"), 0) << k;
        auto v = crypto::smime::verify(signed_, pki.options());
        ASSERT_TRUE(v) << k << ": " << v.error().message().as_string_view();
        EXPECT_EQ(text(v->content), entity) << k;
        // OpenSSL's signed (multipart and opaque), verified here
        for (const char* mode : {"", " -nodetach"}) {
            ASSERT_EQ(sh(openssl() + " cms -sign -in " + pki.d / "entity.txt" + " -signer " + pki.d / (std::string(k) + ".pem") + " -inkey " + pki.d / (std::string(k) + ".key") + mode +
                         (std::string(k) == "ed25519" ? " -md sha512" : "") + " -out " + pki.d / "theirs.eml"),
                      0)
                << k << mode;
            auto t = crypto::smime::verify(bytes(read(pki.d / "theirs.eml")), pki.options());
            ASSERT_TRUE(t) << k << mode << ": " << t.error().message().as_string_view();
            EXPECT_EQ(text(t->content), entity) << k << mode;
        }
        // a changed body: refused
        auto bad = signed_;
        const std::string sv = text(bad);
        bad[sv.find("Hello")] = byte('J');
        EXPECT_FALSE(crypto::smime::verify(bad, pki.options())) << k;
    }
    for (const char* k : {"rsa", "P-384"}) {
        auto cert = pki.certificate(k);
        auto key = pki.key(k);
        x509::chain to;
        to.push_back(cert);
        // ours sealed, opened by OpenSSL
        auto sealed = crypto::smime::encrypt(bytes(entity), to);
        write(pki.d / "sealed.eml", sealed);
        EXPECT_EQ(sh(openssl() + " cms -decrypt -in " + pki.d / "sealed.eml" + " -recip " + pki.d / (std::string(k) + ".pem") + " -inkey " + pki.d / (std::string(k) + ".key") + " -out " +
                     pki.d / "out.txt"),
                  0)
            << k;
        EXPECT_EQ(read(pki.d / "out.txt"), entity) << k;
        auto back = crypto::smime::decrypt(sealed, cert, key.signing_key());
        ASSERT_TRUE(back) << k << ": " << back.error().message().as_string_view();
        EXPECT_EQ(text(*back), entity) << k;
        // OpenSSL's sealed (GCM), opened here
        const std::string rsa_opts = std::string(k) == "rsa" ? " -keyopt rsa_padding_mode:oaep -keyopt rsa_oaep_md:sha256" : "";
        ASSERT_EQ(sh(openssl() + " cms -encrypt -aes-256-gcm -in " + pki.d / "entity.txt" + " -recip " + pki.d / (std::string(k) + ".pem") + rsa_opts + " -out " + pki.d / "theirs.eml"), 0) << k;
        auto theirs = crypto::smime::decrypt(bytes(read(pki.d / "theirs.eml")), cert, key.signing_key());
        ASSERT_TRUE(theirs) << k << ": " << theirs.error().message().as_string_view();
        EXPECT_EQ(text(*theirs), entity) << k;
    }
    // what is neither signed nor sealed
    EXPECT_FALSE(crypto::smime::verify(bytes(entity), pki.options()));
    EXPECT_FALSE(crypto::smime::decrypt(bytes(entity), pki.certificate("rsa"), pki.key("rsa").signing_key()));
    EXPECT_FALSE(crypto::smime::verify(slice<const byte>(), pki.options()));
}

TEST(Cms, Boundaries) {
    auto ca_key = crypto::p256::private_key::generate();
    x509::certificate_template ct;
    ct.common_name = "ca";
    ct.is_ca = true;
    auto ca = value_of(x509::create_certificate(ct, ca_key));
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template lt;
    lt.common_name = "leaf";
    lt.ext_key_usages = {x509::ext_key_usage::email_protection};
    lt.key_usage = x509::key_usage(uint16_t(x509::key_usage::digital_signature) | uint16_t(x509::key_usage::key_agreement));
    auto leaf = value_of(x509::create_certificate(lt, key.public_key().to_pkix_der(), ca, ca_key));
    x509::certificate_pool roots;
    roots.add(ca);
    cms::verify_options vo;
    vo.chain.roots = roots;
    // empty content; a megabyte
    for (size_t n : {size_t(0), size_t(1) << 20}) {
        std::string c(n, 'x');
        auto sd = value_of(cms::sign(bytes(c), leaf, key));
        auto v = cms::verify(sd, vo);
        ASSERT_TRUE(v) << n << ": " << v.error().message().as_string_view();
        EXPECT_EQ(v->content.size(), n);
    }
    // the signing time given is the one read
    auto when = time::datetime::from_unix(1700000000, time::zone::utc());
    auto sd = value_of(cms::sign(bytes(std::string("m")), leaf, key, {.signing_time = when}));
    auto v = cms::verify(sd, vo);
    ASSERT_TRUE(v) << v.error().message().as_string_view();
    EXPECT_EQ(v->signing_time->unix_seconds(), 1700000000);
    // a changed byte anywhere: refused, or (in what no signature covers: the
    // digestAlgorithms list, a version, the certificates' order) the same content
    size_t refused = 0;
    for (size_t i = 0; i < sd.size(); i += 3) {
        auto bad = sd;
        bad[i] = byte(uint8_t(bad[i]) ^ 0x01);
        auto r = cms::verify(bad, vo);
        if (r) {
            EXPECT_EQ(text(r->content), "m") << i;
        } else {
            ++refused;
        }
    }
    EXPECT_GT(refused, sd.size() / 3 * 9 / 10);
    // detached: the content needed, the other content refused; the embedded refuses a detached content
    auto det = value_of(cms::sign(bytes(std::string("detached")), leaf, key, {.detached = true}));
    EXPECT_FALSE(cms::verify(det, vo));
    EXPECT_TRUE(cms::verify_detached(det, bytes(std::string("detached")), vo));
    EXPECT_FALSE(cms::verify_detached(det, bytes(std::string("Detached")), vo));
    EXPECT_FALSE(cms::verify_detached(sd, bytes(std::string("m")), vo));
    // without the certificates: the signer must be given
    auto bare = value_of(cms::sign(bytes(std::string("m")), leaf, key, {.include_certificates = false}));
    auto nobody = cms::verify(bare, vo);
    ASSERT_FALSE(nobody);
    EXPECT_EQ(nobody.error().code(), crypto::errc::verification);
    cms::verify_options with = vo;
    with.certificates.push_back(leaf);
    EXPECT_TRUE(cms::verify(bare, with));
    // a chain to other roots, a signature of another key's certificate
    EXPECT_FALSE(cms::verify(sd, cms::verify_options{.chain = {.roots = x509::certificate_pool()}}));
    auto other = crypto::p256::private_key::generate();
    EXPECT_THROW((void)value_of(cms::sign(bytes(std::string("m")), leaf, other)), std::invalid_argument);
    // encryption: no recipient, an Ed25519 recipient; a round trip; the wrong key
    EXPECT_THROW((void)cms::encrypt(bytes(std::string("m")), x509::chain()), std::invalid_argument);
    auto ed = crypto::ed25519::private_key::generate();
    x509::chain eds;
    eds.push_back(value_of(x509::create_certificate(lt, ed)));
    EXPECT_THROW((void)cms::encrypt(bytes(std::string("m")), eds), std::invalid_argument);
    x509::chain to;
    to.push_back(leaf);
    for (auto cipher : {cms::content_cipher::aes256_gcm, cms::content_cipher::aes256_cbc}) {
        auto env = cms::encrypt(bytes(std::string("secret")), to, {.cipher = cipher});
        auto back = cms::decrypt(env, leaf, key);
        ASSERT_TRUE(back) << back.error().message().as_string_view();
        EXPECT_EQ(text(*back), "secret");
        EXPECT_FALSE(cms::decrypt(env, leaf, other));
        for (size_t i = 0; i < env.size(); i += 7) {
            auto bad = env;
            bad[i] = byte(uint8_t(bad[i]) ^ 0x01);
            auto r = cms::decrypt(bad, leaf, key);
            if (r && cipher == cms::content_cipher::aes256_gcm) {
                EXPECT_EQ(text(*r), "secret") << i;   // a change outside what is authenticated (a tag's class)
            }
        }
    }
    // nothing to read
    EXPECT_FALSE(cms::verify(slice<const byte>(), vo));
    EXPECT_FALSE(cms::decrypt(slice<const byte>(), leaf, key));
}

namespace {
    // A CA and a leaf of S/MIME made here, the leaf's key usage given, and
    // the options that trust the CA
    struct Signer {
        crypto::p256::private_key key;
        x509::certificate certificate;
        cms::verify_options options;
    };

    Signer local_signer(x509::key_usage usage = x509::key_usage::digital_signature | x509::key_usage::key_agreement) {
        auto ca_key = crypto::p256::private_key::generate();
        x509::certificate_template ct;
        ct.common_name = "ca";
        ct.is_ca = true;
        auto ca = value_of(x509::create_certificate(ct, ca_key));
        auto key = crypto::p256::private_key::generate();
        x509::certificate_template lt;
        lt.common_name = "leaf";
        lt.ext_key_usages = {x509::ext_key_usage::email_protection};
        lt.key_usage = usage;
        auto leaf = value_of(x509::create_certificate(lt, key.public_key().to_pkix_der(), ca, ca_key));
        x509::certificate_pool roots;
        roots.add(ca);
        cms::verify_options o;
        o.chain.roots = roots;
        return Signer{std::move(key), leaf, o};
    }

    // A SignedData of the content by the signer whose signed attributes are
    // those given, signed as cms::sign signs its own; `signers` SignerInfos
    // of it
    vector<byte> signed_with(const std::string& content, const Signer& s, const vector<asn1>& attributes, size_t signers = 1) {
        const asn1 attrs = asn1::set(attributes);
        const x509::signing_key key(s.key);
        const x509::detail::SignerUse use(key);
        auto sig = x509::detail::SignerAccess::sign(use, attrs.bytes());
        auto alg_der = x509::detail::SignerAccess::algorithm(key);
        const vector<byte> alg_bytes(reinterpret_cast<const byte*>(alg_der.data()), reinterpret_cast<const byte*>(alg_der.data()) + alg_der.size());
        auto sig_alg = asn1::parse(slice<const byte>(alg_bytes));
        const asn1 digest_alg = dc::algorithm(dc::d_sha256);
        const asn1 signer_info = asn1::sequence({asn1::integer(1), dc::issuer_and_serial(s.certificate), digest_alg, asn1::implicit_tag(0, attrs), *sig_alg,
                                                 asn1::octet_string(sig)});
        const asn1 encap = asn1::sequence({asn1::object_identifier(dc::data), asn1::explicit_tag(0, asn1::octet_string(kept_bytes(bytes(content))))});
        vector<asn1> infos;
        for (size_t i = 0; i < signers; ++i) {
            infos.push_back(signer_info);
        }
        const asn1 sd = asn1::sequence({asn1::integer(1), asn1::set({digest_alg}), encap, asn1::implicit_tag(0, asn1::set({*asn1::parse(s.certificate.raw())})),
                                        asn1::set_of(infos)});
        auto b = asn1::sequence({asn1::object_identifier(dc::signed_data), asn1::explicit_tag(0, sd)}).bytes();
        return vector<byte>(b.data(), b.data() + b.size());
    }

    asn1 content_type_attribute() {
        return asn1::sequence({asn1::object_identifier(dc::attr_content_type), asn1::set({asn1::object_identifier(dc::data)})});
    }

    asn1 digest_attribute(const std::string& content) {
        return asn1::sequence({asn1::object_identifier(dc::attr_message_digest),
                               asn1::set({asn1::octet_string(dc::digest_of_bytes(crypto::hash_id::sha256, bytes(content)))})});
    }

    asn1 time_attribute(int64_t unix_seconds) {
        return asn1::sequence({asn1::object_identifier(dc::attr_signing_time), asn1::set({asn1::utc_time(time::datetime::from_unix(unix_seconds, time::zone::utc()))})});
    }
}

// RFC 5652 §11.1-11.3: content-type, message-digest and signing-time are
// each one attribute; a second one was read over the first (the last
// kept), so that two readers could take two digests of one signature
TEST(Cms, ASignedAttributeGivenTwice) {
    auto s = local_signer();
    const std::string content = "the content";
    // the helper writes what verifies
    auto once = cms::verify(signed_with(content, s, {content_type_attribute(), digest_attribute(content), time_attribute(1700000000)}), s.options);
    ASSERT_TRUE(once) << once.error().message().as_string_view();
    EXPECT_EQ(text(once->content), content);
    EXPECT_EQ(once->signing_time->unix_seconds(), 1700000000);
    struct Case {
        const char* what;
        vector<asn1> attributes;
    };
    const Case cases[] = {
        {"the digest twice", {content_type_attribute(), digest_attribute(content), digest_attribute(content)}},
        {"a digest of other content, then the right one", {content_type_attribute(), digest_attribute("other"), digest_attribute(content)}},
        {"the content type twice", {content_type_attribute(), content_type_attribute(), digest_attribute(content)}},
        {"the signing time twice", {content_type_attribute(), digest_attribute(content), time_attribute(1700000000), time_attribute(1800000000)}},
    };
    for (const auto& c : cases) {
        auto r = cms::verify(signed_with(content, s, c.attributes), s.options);
        ASSERT_FALSE(r) << c.what;
        EXPECT_EQ(r.error().code(), crypto::errc::malformed) << c.what << ": " << r.error().message().as_string_view();
    }
}

// Thousands of message-digest attributes over a large content: refused at
// the second, the content hashed once (each was hashed for each attribute
// before the duplicates were counted at the end: quadratic, before the
// signature was checked); n attributes over a content of 64·n bytes
TEST(Cms, ManyDigestAttributesCostLinearTime) {
    auto s = local_signer();
    EXPECT_LINEAR(
        [&](size_t n) {
            const std::string content(64 * n, 'c');
            const asn1 digest = digest_attribute(content);   // one made, given n times
            vector<asn1> attributes = {content_type_attribute()};
            for (size_t i = 0; i < n; ++i) {
                attributes.push_back(digest);
            }
            return signed_with(content, s, attributes);
        },
        [&](const vector<byte>& sd) {
            auto r = cms::verify(sd, s.options);
            return r.has_value() ? 0 : int(r.error().code());
        },
        linearity::Options{.n = 256, .max_n = size_t(1) << 16});
    auto r = cms::verify(signed_with("m", s, {content_type_attribute(), digest_attribute("m"), digest_attribute("m")}), s.options);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);
}

// The SignerInfos verified are bounded (verify_options::max_signers, 64 by
// default): each hashes the content and builds a chain. 64 verify, 65 are
// errc::unsupported before any work, and verify under a larger bound
TEST(Cms, TheSignersAreBounded) {
    auto s = local_signer();
    const std::string content = "the content";
    const vector<asn1> attributes = {content_type_attribute(), digest_attribute(content)};
    auto at_limit = cms::verify(signed_with(content, s, attributes, 64), s.options);
    EXPECT_TRUE(at_limit) << at_limit.error().message().as_string_view();
    const auto over = signed_with(content, s, attributes, 65);
    auto r = cms::verify(over, s.options);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::unsupported);
    cms::verify_options more = s.options;
    more.max_signers = 65;
    auto wider = cms::verify(over, more);
    EXPECT_TRUE(wider) << wider.error().message().as_string_view();
}

// RFC 8550 §4.4.2: a signer's certificate with a keyUsage asserts
// digitalSignature or nonRepudiation; one of key agreement alone (an
// encryption certificate of the same person) does not sign
TEST(Cms, TheSignersKeyUsage) {
    for (auto usage : {x509::key_usage::digital_signature, x509::key_usage::content_commitment,
                       x509::key_usage::digital_signature | x509::key_usage::key_agreement}) {
        auto s = local_signer(usage);
        auto r = cms::verify(value_of(cms::sign(bytes(std::string("m")), s.certificate, s.key)), s.options);
        EXPECT_TRUE(r) << uint16_t(usage) << ": " << r.error().message().as_string_view();
    }
    for (auto usage : {x509::key_usage::key_agreement, x509::key_usage::key_encipherment | x509::key_usage::key_agreement}) {
        auto s = local_signer(usage);
        auto sd = value_of(cms::sign(bytes(std::string("m")), s.certificate, s.key));
        auto r = cms::verify(sd, s.options);
        ASSERT_FALSE(r) << uint16_t(usage);
        EXPECT_EQ(r.error().code(), crypto::errc::verification);
        EXPECT_EQ(r.error().reason(), x509::reason::incompatible_usage);
        // S/MIME the same
        auto m = value_of(crypto::smime::sign(bytes(std::string("Content-Type: text/plain\r\n\r\nm\r\n")), s.certificate, s.key));
        EXPECT_FALSE(crypto::smime::verify(m, s.options)) << uint16_t(usage);
    }
}

// The boundary of a multipart/signed: RFC 2045 §5.1's parameters, a quoted
// value skipped whole. A boundary read from inside protocol="x;boundary=…"
// let the genuine signed parts stand under a hidden boundary while every
// other reader of MIME shows the text under the real one
TEST(Smime, TheBoundaryEveryMimeReaderTakes) {
    auto s = local_signer();
    const std::string entity = "Content-Type: text/plain\r\n\r\nthe signed text\r\n";
    auto genuine = value_of(crypto::smime::sign(bytes(entity), s.certificate, s.key));
    ASSERT_TRUE(crypto::smime::verify(genuine, s.options));
    const std::string t = text(genuine);
    const size_t b = t.find("boundary=\"") + 10;
    const std::string boundary = t.substr(b, t.find('"', b) - b);
    const std::string body = t.substr(t.find("\r\n\r\n") + 4);
    const std::string forged = "MIME-Version: 1.0\r\nContent-Type: multipart/signed; protocol=\"x;boundary=" + boundary +
                               ";\"; boundary=REAL\r\n\r\n--REAL\r\nContent-Type: text/plain\r\n\r\nforged text\r\n--REAL--\r\n" + body;
    auto r = crypto::smime::verify(bytes(forged), s.options);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::malformed) << r.error().message().as_string_view();
    // the parameter reader at its edges
    auto param = [](const char* field) {
        return crypto::detail::smime::param(field, "boundary");
    };
    EXPECT_EQ(param("multipart/signed; boundary=\"abc\""), "abc");
    EXPECT_EQ(param("multipart/signed; protocol=\"x;boundary=evil\"; boundary=good"), "good");
    EXPECT_EQ(param("multipart/signed; protocol=\"x\\\";boundary=evil\"; boundary=good"), "good");   // a quoted pair of a quote
    EXPECT_EQ(param("multipart/signed; BOUNDARY = \"q\\\"x\" (a comment; boundary=evil) ; micalg=sha-256"), "q\"x");
    EXPECT_EQ(param("multipart/signed; (boundary=evil) boundary=good"), "good");
    EXPECT_EQ(param("multipart/signed; boundary=----=_Part_1.2"), "----=_Part_1.2");
    EXPECT_EQ(param("multipart/signed;boundary=x;"), "x");
    EXPECT_EQ(param("multipart/signed; boundary=a; boundary=b"), "");       // twice: readers differ in which they take
    EXPECT_EQ(param("multipart/signed; boundary=\"open"), "");             // a quoted string without its end
    EXPECT_EQ(param("multipart/signed; boundary=a b"), "");                 // what is no parameter after a value
    EXPECT_EQ(param("multipart/signed; (open boundary=a"), "");             // a comment without its end
    EXPECT_EQ(param("multipart/signed; boundary="), "");
    EXPECT_EQ(param("multipart/signed"), "");
    EXPECT_EQ(param(""), "");
    EXPECT_EQ(param("multipart/signed; boundary=a; boundary*=''b"), "");   // RFC 2231's form beside: a reader of it takes b
    EXPECT_EQ(param("multipart/signed; boundary*0=a"), "");
    // a boundary is 1 to 70 characters (RFC 2046 §5.1.1): one longer is refused, a cost of a search
    // for every one of its characters
    for (size_t n : {size_t(70), size_t(71)}) {
        std::string m = t;
        for (size_t at = m.find(boundary); at != std::string::npos; at = m.find(boundary, at + n)) {
            m.replace(at, boundary.size(), std::string(n, 'b'));
        }
        auto v = crypto::smime::verify(bytes(m), s.options);
        EXPECT_EQ(bool(v), n == 70) << n;
    }
    // a third part (RFC 1847 §2.1: two exactly), shown by a reader as more of the message
    std::string third = t;
    const size_t close = third.rfind("--" + boundary + "--");
    ASSERT_NE(close, std::string::npos);
    third.insert(close + 2 + boundary.size(), "\r\nContent-Type: text/plain\r\n\r\nunsigned text\r\n--" + boundary);
    auto three = crypto::smime::verify(bytes(third), s.options);
    ASSERT_FALSE(three);
    EXPECT_EQ(three.error().code(), crypto::errc::malformed);
}

// Content-Type (or Content-Transfer-Encoding) given twice: readers keep the
// first or the last, so the entity verified and the one shown could differ
TEST(Smime, AHeaderFieldGivenTwice) {
    auto s = local_signer();
    auto genuine = value_of(crypto::smime::sign(bytes(std::string("Content-Type: text/plain\r\n\r\nsigned\r\n")), s.certificate, s.key));
    const std::string t = text(genuine);
    ASSERT_EQ(t.rfind("MIME-Version: 1.0\r\n", 0), 0u);
    const std::string twice = "MIME-Version: 1.0\r\nContent-Type: text/plain\r\n" + t.substr(19);
    auto r = crypto::smime::verify(bytes(twice), s.options);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);
    // white space before the colon (RFC 5322 §4.5.8's obsolete form, read by lenient readers): the same field
    std::string spaced = t;
    spaced.insert(spaced.find("\r\n\r\n"), "\r\nContent-Type : text/plain");
    auto sp = crypto::smime::verify(bytes(spaced), s.options);
    ASSERT_FALSE(sp);
    EXPECT_EQ(sp.error().code(), crypto::errc::malformed);
    // in the signature part
    const size_t at = t.find("Content-Transfer-Encoding: base64\r\n");
    ASSERT_NE(at, std::string::npos);
    std::string sig_twice = t;
    sig_twice.insert(at, "Content-Transfer-Encoding: 7bit\r\n");
    EXPECT_FALSE(crypto::smime::verify(bytes(sig_twice), s.options));
    // an enveloped message
    x509::chain to;
    to.push_back(s.certificate);
    const std::string sealed = text(crypto::smime::encrypt(bytes(std::string("Content-Type: text/plain\r\n\r\nsecret\r\n")), to));
    ASSERT_TRUE(crypto::smime::decrypt(bytes(sealed), s.certificate, s.key));
    const std::string sealed_twice = "Content-Type: text/plain\r\n" + sealed;
    EXPECT_FALSE(crypto::smime::decrypt(bytes(sealed_twice), s.certificate, s.key));
}

// A delimiter is a whole line (RFC 2046 §5.1.1): "--boundary", white space,
// the line's end (or "--" for the last); a line of the signed part that only
// begins with it is text, and the signature over the whole part verifies
TEST(Smime, ALineThatBeginsWithTheDelimiter) {
    auto s = local_signer();
    const std::string entity = "Content-Type: text/plain\r\n\r\nline one\r\n--abcdef is text\r\n--abc--x too\r\n--abc\tand this\r\nend\r\n";
    auto genuine = value_of(crypto::smime::sign(bytes(entity), s.certificate, s.key));
    std::string t = text(genuine);
    const size_t b = t.find("boundary=\"") + 10;
    const std::string boundary = t.substr(b, t.find('"', b) - b);
    for (size_t at = t.find(boundary); at != std::string::npos; at = t.find(boundary, at + 3)) {
        t.replace(at, boundary.size(), "abc");
    }
    ASSERT_NE(t.find("boundary=\"abc\""), std::string::npos);
    auto r = crypto::smime::verify(bytes(t), s.options);
    ASSERT_TRUE(r) << r.error().message().as_string_view();
    EXPECT_EQ(text(r->content), entity);
    // white space after a delimiter (transport padding) is the delimiter's
    const size_t first = t.find("\r\n--abc\r\n");
    ASSERT_NE(first, std::string::npos);
    std::string padded = t;
    padded.replace(first, 9, "\r\n--abc \t\r\n");
    EXPECT_TRUE(crypto::smime::verify(bytes(padded), s.options));
    // no closing delimiter is no third
    std::string unclosed = t;
    unclosed.erase(unclosed.rfind("--abc--"));
    EXPECT_FALSE(crypto::smime::verify(bytes(unclosed), s.options));
}

TEST(Cms_OpenSsl, SignerWithANameOutOfDerOrder) {
    // a multi-valued RDN whose two AVAs stand in the order its issuer wrote,
    // not DER's: x509 reads the certificate, and cms took its names again
    // with asn1's DER check of a SET's order (sign threw
    // bad_expected_access); now as x509 read them
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Pki pki;
    const std::string o = openssl();
    ASSERT_EQ(sh(o + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + pki.d / "mv.key"), 0);
    ASSERT_EQ(sh(o + " req -x509 -new -key " + pki.d / "mv.key" + " -subj '/CN=a signer with a long common name+serialNumber=1' -days 30 -outform DER -out " +
                 pki.d / "mv.der"),
              0);
    ASSERT_EQ(sh(o + " x509 -inform DER -in " + pki.d / "mv.der" + " -out " + pki.d / "mv.pem"), 0);
    ASSERT_EQ(sh(o + " pkcs12 -export -in " + pki.d / "mv.pem" + " -inkey " + pki.d / "mv.key" + " -out " + pki.d / "mv.p12" + " -passout pass:x"), 0);
    auto key = crypto::pkcs12::parse(bytes(read(pki.d / "mv.p12")), crypto::secret_text("x").as_span()).value();
    // OpenSSL writes the RDN in DER's order, serialNumber's AVA (the
    // shorter) first: the two swapped in the issuer and in the subject
    std::string der = read(pki.d / "mv.der");
    const std::string serial_oid("\x06\x03\x55\x04\x05", 5), cn_oid("\x06\x03\x55\x04\x03", 5);
    size_t swapped = 0;
    for (size_t at = 0; (at = der.find(serial_oid, at)) != std::string::npos; at += serial_oid.size()) {
        const size_t sn = at - 2;
        const size_t sn_end = sn + 2 + uint8_t(der[sn + 1]);
        if (uint8_t(der[sn]) != 0x30 || sn_end + 7 > der.size() || uint8_t(der[sn_end]) != 0x30 || der.compare(sn_end + 2, cn_oid.size(), cn_oid) != 0) {
            continue;
        }
        const size_t cn_end = sn_end + 2 + uint8_t(der[sn_end + 1]);
        der.replace(sn, cn_end - sn, der.substr(sn_end, cn_end - sn_end) + der.substr(sn, sn_end - sn));
        ++swapped;
    }
    ASSERT_EQ(swapped, 2u);   // the issuer's RDN and the subject's
    auto cert = x509::certificate::parse(bytes(der));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    const std::string content = "signed by a name out of order";
    vector<byte> sd;
    EXPECT_NO_THROW(sd = value_of(cms::sign(bytes(content), *cert, key.signing_key())));
    ASSERT_FALSE(sd.empty());
    // the SignerInfo names the issuer as the certificate writes it, not
    // re-sorted (without the certificate, whose bytes would hold it anyway)
    vector<byte> bare;
    EXPECT_NO_THROW(bare = value_of(cms::sign(bytes(content), *cert, key.signing_key(), {.include_certificates = false})));
    const std::string issuer = text(cert->raw_issuer());
    EXPECT_NE(text(bare).find(issuer), std::string::npos);
}

// What cms::sign writes holds every SET OF in DER's order (X.690 §11.6,
// through asn1::set_of): the digest algorithms, the certificates (the
// signer's, the longer, and a short CA's, which comes first), the signers,
// the signed attributes and each attribute's values; it verifies. A guard
// against regressions: asn1::set wrote these in DER's order already (it
// falls back to a SET OF's order when a tag repeats), so the test passes on
// the code before set_of too
TEST(Cms, WhatIsSignedHasItsSetsInDerOrder) {
    auto ca_key = crypto::p256::private_key::generate();
    x509::certificate_template ct;
    ct.common_name = "ca";
    ct.is_ca = true;
    auto ca = value_of(x509::create_certificate(ct, ca_key));
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template lt;
    lt.common_name = "a leaf whose certificate is the longer";
    lt.ext_key_usages = {x509::ext_key_usage::email_protection};
    lt.key_usage = x509::key_usage::digital_signature;
    for (int i : range(20)) {
        lt.dns_names.push_back(sgcl::string("name" + std::to_string(i) + ".example"));
    }
    auto leaf = value_of(x509::create_certificate(lt, key.public_key().to_pkix_der(), ca, ca_key));
    ASSERT_LT(ca.raw().size(), leaf.raw().size());
    x509::chain more;
    more.push_back(ca);
    auto sd = value_of(cms::sign(bytes(std::string("m")), leaf, key, {.certificates = more}));
    auto ci = asn1::parse(slice<const byte>(sd));
    ASSERT_TRUE(ci.has_value());
    const asn1 signed_data = (*ci)[1][0];
    ASSERT_GE(signed_data.size(), 5u);
    EXPECT_TRUE(signed_data[1].as_set_of().has_value());   // digestAlgorithms
    const asn1 certs = signed_data[3];
    ASSERT_TRUE(certs.is_context(0));
    ASSERT_EQ(certs.size(), 2u);
    EXPECT_TRUE(certs.as_set_of().has_value());
    EXPECT_EQ(text(certs[0].bytes()), text(ca.raw()));   // the shorter first, not the signer's
    const asn1 signers = signed_data[4];
    EXPECT_TRUE(signers.as_set_of().has_value());
    const asn1 attributes = signers[0][3];
    ASSERT_TRUE(attributes.is_context(0));
    EXPECT_TRUE(attributes.as_set_of().has_value());
    for (const asn1 a : attributes) {
        EXPECT_TRUE(a[1].as_set_of().has_value());
    }
    x509::certificate_pool roots;
    roots.add(ca);
    cms::verify_options vo;
    vo.chain.roots = roots;
    auto v = cms::verify(sd, vo);
    EXPECT_TRUE(v) << v.error().message().as_string_view();
}

// The one-pass DER writer of cms and smime (src/crypto/detail/der_plan.h):
// what it writes equals what encoding::asn1's builders write (the oracle:
// they are checked against X.690 and OpenSSL elsewhere), at every length
// form of the content (short, one, two and three bytes of length: 0, 127,
// 128, 255, 256, 65535, 65536, 70000) and at every depth, a room filled
// after write() where the builder had the bytes; an element of nothing (an
// absent OPTIONAL) writes nothing
TEST(Cms, ThePlanWritesWhatTheBuildersWrite) {
    for (size_t n : {size_t(0), size_t(1), size_t(127), size_t(128), size_t(255), size_t(256), size_t(65535), size_t(65536), size_t(70000)}) {
        std::string content(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            content[i] = char(i * 7 + 3);
        }
        const std::string tag(16, 't');
        const asn1 type = asn1::object_identifier(dc::auth_enveloped_data);
        const asn1 version = asn1::integer(0);
        const asn1 want = asn1::sequence(
            {type, asn1::explicit_tag(0, asn1::sequence({version, asn1::octet_string(kept_bytes(bytes(content))), asn1::implicit_tag(0, asn1::octet_string(kept_bytes(bytes(content)))),
                                                         asn1()})),
             asn1::octet_string(kept_bytes(bytes(tag)))});
        crypto::detail::DerPlan d;
        d.open(0x30);
        d.element(type.bytes());
        d.open(0xa0);
        d.open(0x30);
        d.element(version.bytes());
        d.primitive(0x04, bytes(content));
        const size_t room = d.room(0x80, n);
        d.element(asn1().bytes());
        d.close();
        d.close();
        d.primitive(0x04, bytes(tag));
        d.close();
        ASSERT_EQ(d.size(), want.bytes().size()) << n;
        auto got = d.write();
        ASSERT_EQ(got.size(), want.bytes().size()) << n;
        sgcl::detail::copy_bytes(got.data() + d.content_at(room), content.data(), n);
        EXPECT_EQ(text(got), text(want.bytes())) << n;
    }
    // nothing at all, and a lone empty constructed element
    crypto::detail::DerPlan none;
    EXPECT_EQ(none.size(), 0u);
    EXPECT_TRUE(none.write().empty());
    crypto::detail::DerPlan empty;
    empty.open(0x30);
    empty.close();
    EXPECT_EQ(text(empty.write()), std::string("\x30\x00", 2));
}

// Contents at the edges of the lengths DER writes and of the blocks the
// ciphers take (0, 15, 16, 17, 127, 128, 65535, 65553 and 300 000 bytes),
// made here and read by OpenSSL, made by OpenSSL and read here: an
// AuthEnvelopedData and an EnvelopedData each way, a SignedData with the
// content attached each way (the content now written once into its place
// in the output, sealed and padded there)
TEST(Cms_OpenSsl, ContentsAtTheEdges) {
    if (openssl().empty()) {
        GTEST_SKIP() << "no OpenSSL";
    }
    Pki pki;
    auto cert = pki.certificate("P-256");
    auto key = pki.key("P-256");
    x509::chain to;
    to.push_back(cert);
    const std::string recip = " -recip " + pki.d / "P-256.pem" + " -inkey " + pki.d / "P-256.key";
    for (size_t n : {size_t(0), size_t(15), size_t(16), size_t(17), size_t(127), size_t(128), size_t(65535), size_t(65553), size_t(300000)}) {
        std::string content(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            content[i] = char(i * 131 + 7);
        }
        std::ofstream(pki.d / "content.bin", std::ios::binary) << content;
        for (auto cipher : {cms::content_cipher::aes256_gcm, cms::content_cipher::aes256_cbc}) {
            const std::string what = std::to_string(n) + (cipher == cms::content_cipher::aes256_gcm ? " GCM" : " CBC");
            write(pki.d / "ours.der", cms::encrypt(bytes(content), to, {.cipher = cipher}));
            std::filesystem::remove(pki.d / "out.bin");
            EXPECT_EQ(sh(openssl() + " cms -decrypt -binary -inform DER -in " + pki.d / "ours.der" + recip + " -out " + pki.d / "out.bin"), 0) << what;
            EXPECT_TRUE(read(pki.d / "out.bin") == content) << what;
            ASSERT_EQ(sh(openssl() + " cms -encrypt -binary -outform DER " + (cipher == cms::content_cipher::aes256_gcm ? "-aes-256-gcm" : "-aes-256-cbc") + " -in " +
                         pki.d / "content.bin" + " -recip " + pki.d / "P-256.pem" + " -out " + pki.d / "theirs.der"),
                      0)
                << what;
            auto mine = cms::decrypt(bytes(read(pki.d / "theirs.der")), cert, key.signing_key());
            ASSERT_TRUE(mine) << what << ": " << mine.error().message().as_string_view();
            EXPECT_TRUE(text(*mine) == content) << what;
        }
        const std::string what = std::to_string(n) + " signed";
        write(pki.d / "signed.der", value_of(cms::sign(bytes(content), cert, key.signing_key())));
        std::filesystem::remove(pki.d / "out.bin");
        EXPECT_EQ(sh(openssl() + " cms -verify -binary -inform DER -in " + pki.d / "signed.der" + " -CAfile " + pki.d / "ca.pem" + " -purpose smimesign -out " +
                     pki.d / "out.bin"),
                  0)
            << what;
        EXPECT_TRUE(read(pki.d / "out.bin") == content) << what;
        ASSERT_EQ(sh(openssl() + " cms -sign -binary -nodetach -outform DER -in " + pki.d / "content.bin" + " -signer " + pki.d / "P-256.pem" + " -inkey " +
                     pki.d / "P-256.key" + " -out " + pki.d / "theirs.der"),
                  0)
            << what;
        auto v = cms::verify(bytes(read(pki.d / "theirs.der")), pki.options());
        ASSERT_TRUE(v) << what << ": " << v.error().message().as_string_view();
        EXPECT_TRUE(text(v->content) == content) << what;
    }
}

// The base64 body of a message read without a cleaned copy
// (src/crypto/detail/smime.h, base64_body): decoded a piece of 4096
// characters at a time, the white space (CR, LF, space, tab) skipped
// wherever it is; refused as before for a length that is not whole groups,
// a character outside the alphabet, padding before the end (also where a
// piece ends: a piece then decodes short) and bits past the data
TEST(Smime, TheBase64BodyIsReadInPieces) {
    namespace ds = sgcl::crypto::detail::smime;
    for (size_t n : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(3071), size_t(3072), size_t(3073), size_t(10000)}) {
        std::string raw(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            raw[i] = char(i * 13 + 1);
        }
        const std::string b64(encoding::base64::standard.encode(bytes(raw)).as_string_view());
        // as written: lines of 64 and CRLF; one line; spaces and tabs everywhere
        std::string lines, spaced;
        for (size_t i = 0; i < b64.size(); i += 64) {
            lines += b64.substr(i, 64) + "\r\n";
        }
        for (size_t i = 0; i < b64.size(); ++i) {
            spaced += b64[i];
            spaced += i % 3 == 0 ? " " : i % 5 == 0 ? "\t\n" : "";
        }
        for (const std::string& body : {lines, b64, spaced}) {
            auto d = ds::base64_body(body);
            ASSERT_TRUE(d) << n;
            EXPECT_TRUE(text(*d) == raw) << n;
        }
    }
    EXPECT_FALSE(ds::base64_body("QQ="));          // not whole groups
    EXPECT_FALSE(ds::base64_body("QQ=*"));         // outside the alphabet
    EXPECT_FALSE(ds::base64_body("QR=="));         // bits past the data
    EXPECT_FALSE(ds::base64_body("QQ==QUJD"));     // padding inside one piece
    // padding where the first piece of 4096 characters ends, data after it
    std::string split = std::string(4092, 'A') + "QQ==" + "QUJD";
    EXPECT_FALSE(ds::base64_body(split));
    // the same padding at the very end: one byte more
    auto end = ds::base64_body(std::string(4092, 'A') + "QQ==");
    ASSERT_TRUE(end);
    EXPECT_EQ(end->size(), 4092u / 4 * 3 + 1);
}

// An entity is made canonical (CRLF) only when it has a bare LF: in CRLF it
// is read where it lies (canonical returns the input itself), with a bare
// LF the copy has every LF after a CR, and a message made of either reads
// back as the canonical form
TEST(Smime, AnEntityIsCopiedOnlyForItsBareLineFeeds) {
    namespace ds = sgcl::crypto::detail::smime;
    std::string storage;
    const std::string crlf = "Content-Type: text/plain\r\n\r\na\r\nb\r\n";
    const std::string_view same = ds::canonical(crlf, storage);
    EXPECT_EQ(same.data(), crlf.data());
    EXPECT_TRUE(storage.empty());
    EXPECT_EQ(ds::canonical("", storage), "");
    EXPECT_EQ(ds::canonical("\n", storage), "\r\n");
    EXPECT_EQ(ds::canonical("a\r\nb\nc\r\rd\n", storage), "a\r\nb\r\nc\r\rd\r\n");
    auto s = local_signer();
    x509::chain to;
    to.push_back(s.certificate);
    const std::string lf = "Content-Type: text/plain\n\na\nb\n";
    for (const std::string& entity : {crlf, lf}) {
        auto back = crypto::smime::decrypt(crypto::smime::encrypt(bytes(entity), to), s.certificate, s.key);
        ASSERT_TRUE(back) << back.error().message().as_string_view();
        EXPECT_EQ(text(*back), crlf);
        auto v = crypto::smime::verify(value_of(crypto::smime::sign(bytes(entity), s.certificate, s.key)), s.options);
        ASSERT_TRUE(v) << v.error().message().as_string_view();
        EXPECT_EQ(text(v->content), crlf);
    }
}
