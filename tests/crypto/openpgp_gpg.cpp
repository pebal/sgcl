//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::openpgp against GnuPG 2.5 (run as a program in a home of its own,
// never read), the v4 world sq's RFC 9580 profile does not write: GnuPG's v4
// keys (Ed25519 with Curve25519 ECDH, RSA) read here, public and secret,
// unprotected and protected (S2K usage 254, iterated SHA-1); its signatures
// (detached binary and text, inline, cleartext) verified; its SEIPD v1
// messages (PKESK v3 to ECDH and RSA, compressed by ZIP, ZLIB, BZip2 and not,
// signed inside, to anonymous recipients, and by password: SKESK v4)
// decrypted whole and as streams; and back: the certificates as written here
// imported by gpg, which verifies its signatures with them. GnuPG reads no
// v6 data, and this module writes no v4 (RFC 9580 profile, DESIGN 537), so
// messages and signatures go one way. Then RSA's session key decoding
// (EME-PKCS1-v1_5 with implicit rejection) against OpenSSL's raw RSA, and a
// mauled RSA PKESK failing as a changed message does.
#include <sgcl/compress.h>
#include <sgcl/crypto.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/io.h>
#include <src/crypto/openpgp/pgp.h>
#include <tests/common/temp_dir.h>
#include <tests/crypto/freed_watch.h>

#include <gtest/gtest.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/sha.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace sgcl;
namespace pgp = sgcl::crypto::openpgp;
namespace det = sgcl::crypto::openpgp::detail;
using u8 = uint8_t;
using bytes_t = std::vector<u8>;

namespace {
    span<const byte> sv(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    span<const byte> sv(const bytes_t& b) {
        return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
    }

    std::string text(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string text(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string text(const crypto::secret_bytes& s) {
        auto v = s.as_span();
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string text(const crypto::secret_text& t) {
        return std::string(t.as_string_view());
    }

    bool have_gpg() {
        static const bool yes = std::system("command -v gpg > /dev/null 2>&1") == 0;
        return yes;
    }

    // gpg in a home of the test's own: keys made once per run of the suite
    class Gpg {
    public:
        Gpg() {
            std::filesystem::create_directories(home());
            std::filesystem::permissions(home(), std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
            // no OCB (LibrePGP's packet 20) in the keys' preferences: gpg
            // then writes SEIPD v1, the format RFC 9580 reads
            put("h/gpg.conf", "default-preference-list AES256 AES192 AES SHA512 SHA384 SHA256 ZLIB BZIP2 ZIP Uncompressed\n");
        }

        ~Gpg() {
            // the agent this home started ends with it
            run("gpgconf --homedir '" + home().string() + "' --kill all", true);
        }

        std::filesystem::path home() const {
            return dir.path() / "h";
        }

        std::string run(const std::string& args, bool raw_command = false, int* status = nullptr) {
            const std::string cmd = raw_command ? args
                                                : "cd '" + dir.path().string() + "' && LANG=C LC_ALL=C gpg --homedir '" + home().string() +
                                                      "' --batch --yes --pinentry-mode loopback " + args + " 2>&1";
            std::string out;
            FILE* p = ::popen(cmd.c_str(), "r");
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) {
                out.append(buf, n);
            }
            const int rc = ::pclose(p);
            if (status) {
                *status = rc;
            }
            return out;
        }

        std::string file(const std::string& name) const {
            std::ifstream f(dir.path() / name, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }

        void put(const std::string& name, const std::string& data) {
            std::ofstream(dir.path() / name, std::ios::binary).write(data.data(), std::streamsize(data.size()));
        }

        // the primary key's fingerprint of a user ID, as gpg lists it
        std::string fingerprint(const std::string& uid) {
            const std::string out = run("--with-colons --fingerprint '" + uid + "'");
            const size_t at = out.find("\nfpr:");
            if (at == std::string::npos) {
                return {};
            }
            const size_t start = out.find_first_not_of(':', at + 5);
            return out.substr(start, out.find(':', start) - start);
        }

        sgcl_test::TempDir dir;
    };
}

class OpenPgpGpg : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        if (!have_gpg()) {
            return;
        }
        gpg = new Gpg();
        int rc = 0;
        // Ed25519 (EdDSALegacy) with a Curve25519 ECDH subkey, and RSA 2048
        // with an RSA encryption subkey, unprotected; Ed25519 protected by "pw"
        auto out = gpg->run("--passphrase '' --quick-gen-key 'Bob <bob@example.org>' ed25519 sign,cert never", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        bob = gpg->fingerprint("bob@example.org");
        out = gpg->run("--passphrase '' --quick-add-key " + bob + " cv25519 encr never", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        out = gpg->run("--passphrase '' --quick-gen-key 'Rsa <rsa@example.org>' rsa2048 sign,cert never", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        rsa = gpg->fingerprint("rsa@example.org");
        out = gpg->run("--passphrase '' --quick-add-key " + rsa + " rsa2048 encr never", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        out = gpg->run("--passphrase 'pw' --quick-gen-key 'Pw <pw@example.org>' ed25519 sign,cert never", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        pw = gpg->fingerprint("pw@example.org");
        out = gpg->run("--passphrase 'pw' --quick-add-key " + pw + " cv25519 encr never", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        for (const auto& [name, fp, pass] : {std::tuple{"bob", bob, ""}, std::tuple{"rsa", rsa, ""}, std::tuple{"pw", pw, "pw"}}) {
            gpg->run(std::string("--armor --export ") + fp + " > " + name + ".cert", false, &rc);
            gpg->run(std::string("--passphrase '") + pass + "' --export-secret-keys " + fp + " > " + name + ".key", false, &rc);
        }
        gpg->put("doc.txt", "A document\nof two lines.\n");
    }

    static void TearDownTestSuite() {
        delete gpg;
        gpg = nullptr;
    }

    void SetUp() override {
        if (!gpg) {
            GTEST_SKIP() << "no gpg";
        }
    }

    static pgp::certificate cert(const std::string& name) {
        auto c = pgp::certificate::parse(sv(gpg->file(name + ".cert")));
        EXPECT_TRUE(c) << c.error().message().as_string_view();
        return *c;
    }

    static vector<pgp::secret_key> keys(const std::string& name, const std::string& pass = "") {
        auto k = pgp::secret_key::parse(sv(gpg->file(name + ".key")), sv(pass));
        EXPECT_TRUE(k) << k.error().message().as_string_view();
        vector<pgp::secret_key> v;
        v.push_back(std::move(*k));
        return v;
    }

    static vector<pgp::certificate> certs(std::initializer_list<const char*> names) {
        vector<pgp::certificate> v;
        for (const char* n : names) {
            v.push_back(cert(n));
        }
        return v;
    }

    static inline Gpg* gpg = nullptr;
    static inline std::string bob, rsa, pw;
};

TEST_F(OpenPgpGpg, V4CertificatesRead) {
    for (const auto& [name, fp] : {std::pair{"bob", bob}, std::pair{"rsa", rsa}, std::pair{"pw", pw}}) {
        auto c = cert(name);
        EXPECT_EQ(c.version(), 4);
        EXPECT_EQ(text(c.fingerprint()), fp);
        EXPECT_TRUE(c.problems().empty()) << text(c.problems()[0]);
        EXPECT_TRUE(c.usable_for_signing(time::now()));
        ASSERT_EQ(c.user_ids().size(), 1u);
        EXPECT_FALSE(c.usable_for_encryption(time::now()));   // v4: messages are written to v6 keys alone
        // and the secret keys, unprotected and protected
        auto k = keys(name, std::string(name) == "pw" ? "pw" : "");
        ASSERT_EQ(k.size(), 1u);
        EXPECT_EQ(text(k[0].public_certificate().fingerprint()), fp);
    }
    auto wrong = pgp::secret_key::parse(sv(gpg->file("pw.key")), sv(std::string("pW")));
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), crypto::errc::authentication);
}

TEST_F(OpenPgpGpg, CertificatesWrittenHereReadByGpg) {
    // the certificates as written here, into a home that has none
    Gpg other;
    for (const char* name : {"bob", "rsa"}) {
        other.put(std::string(name) + ".asc", text(cert(name).to_armor()));
        int rc = 0;
        auto out = other.run(std::string("--import ") + name + ".asc", false, &rc);
        EXPECT_EQ(rc, 0) << out;
    }
    EXPECT_EQ(other.fingerprint("bob@example.org"), bob);
    EXPECT_EQ(other.fingerprint("rsa@example.org"), rsa);
    // gpg's signatures verified there with them
    int rc = 0;
    auto out = gpg->run("--local-user " + rsa + " --detach-sign --output doc.rsa.sig doc.txt", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    other.put("doc.txt", gpg->file("doc.txt"));
    other.put("doc.rsa.sig", gpg->file("doc.rsa.sig"));
    out = other.run("--verify doc.rsa.sig doc.txt", false, &rc);
    EXPECT_EQ(rc, 0) << out;
    EXPECT_NE(out.find("Good signature"), std::string::npos) << out;
}

TEST_F(OpenPgpGpg, SignaturesOfGpgVerified) {
    const std::string doc = gpg->file("doc.txt");
    for (const auto& [name, fp] : {std::pair{"bob", bob}, std::pair{"rsa", rsa}}) {
        int rc = 0;
        const std::string u = std::string("--local-user ") + fp + " ";
        ASSERT_EQ((gpg->run(u + "--detach-sign --output d.sig doc.txt", false, &rc), rc), 0);
        ASSERT_EQ((gpg->run(u + "--armor --textmode --detach-sign --output t.asc doc.txt", false, &rc), rc), 0);
        ASSERT_EQ((gpg->run(u + "--clearsign --output c.asc doc.txt", false, &rc), rc), 0);
        ASSERT_EQ((gpg->run(u + "--sign --output s.gpg doc.txt", false, &rc), rc), 0);
        ASSERT_EQ((gpg->run(u + "--compress-algo none --sign --output n.gpg doc.txt", false, &rc), rc), 0);
        auto ks = certs({"bob", "rsa"});
        for (const char* f : {"d.sig", "t.asc"}) {
            auto v = pgp::verify(sv(doc), sv(gpg->file(f)), ks);
            ASSERT_EQ(v.size(), 1u) << f;
            EXPECT_TRUE(v[0].valid) << name << " " << f << ": " << text(v[0].reason);
            EXPECT_EQ(text(v[0].signer), fp);
            EXPECT_FALSE(pgp::verify(sv(doc + "x"), sv(gpg->file(f)), ks)[0].valid);
        }
        auto c = pgp::verify_message(sv(gpg->file("c.asc")), ks);
        ASSERT_TRUE(c) << c.error().message().as_string_view();
        ASSERT_EQ(c->signatures.size(), 1u);
        EXPECT_TRUE(c->signatures[0].valid) << name << " cleartext: " << text(c->signatures[0].reason) << gpg->file("c.asc");
        // the document's last line end is the one before the signature, not signed (§7.1)
        EXPECT_EQ(text(c->data), "A document\r\nof two lines.");
        for (const char* f : {"s.gpg", "n.gpg"}) {
            auto s = pgp::verify_message(sv(gpg->file(f)), ks);
            ASSERT_TRUE(s) << f << ": " << s.error().message().as_string_view();
            ASSERT_EQ(s->signatures.size(), 1u);
            EXPECT_TRUE(s->signatures[0].valid) << name << " " << f << ": " << text(s->signatures[0].reason);
            EXPECT_EQ(text(s->data), doc);
            EXPECT_EQ(text(s->file_name), "doc.txt");
        }
    }
}

TEST_F(OpenPgpGpg, SeipdV1MessagesOfGpgDecrypted) {
    const std::string doc = gpg->file("doc.txt");
    struct Case {
        const char* to;
        const char* key;
        const char* pass;
        std::string options;
    };
    const Case cases[] = {
        {"bob@example.org", "bob", "", ""},                                     // ZLIB (gpg's default)
        {"bob@example.org", "bob", "", "--compress-algo zip"},
        {"bob@example.org", "bob", "", "--compress-algo bzip2"},
        {"bob@example.org", "bob", "", "--compress-algo none"},
        {"rsa@example.org", "rsa", "", ""},
        {"rsa@example.org", "rsa", "", "--compress-algo none --throw-keyids"},   // an anonymous recipient
        {"pw@example.org", "pw", "pw", "--cipher-algo AES"},                     // AES-128, a protected key
        {"bob@example.org", "bob", "", "--sign --local-user " + rsa},           // signed inside
    };
    for (const auto& c : cases) {
        int rc = 0;
        auto out = gpg->run(c.options + " --recipient " + c.to + " --encrypt --output m.gpg doc.txt", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        const std::string m = gpg->file("m.gpg");
        ASSERT_EQ(uint8_t(m[0]) & 0x3c, 1 << 2) << "a PKESK first";   // a legacy-format PKESK header
        auto k = keys(c.key, c.pass);
        auto d = pgp::decrypt(sv(m), k, certs({"bob", "rsa"}));
        ASSERT_TRUE(d) << c.to << " " << c.options << ": " << d.error().message().as_string_view();
        EXPECT_EQ(text(d->data), doc);
        if (c.options.starts_with("--sign")) {
            ASSERT_EQ(d->signatures.size(), 1u);
            EXPECT_TRUE(d->signatures[0].valid) << text(d->signatures[0].reason);
            EXPECT_EQ(text(d->signatures[0].signer), rsa);
        }
        io::buffer in(sv(m)), sink;
        auto s = pgp::decrypt_stream(in, sink, k);
        ASSERT_TRUE(s) << c.options << ": " << s.error().message().as_string_view() << " " << s.error().path().as_string_view();
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(sink.data().data()), sink.data().size()), doc);
        // armored the same
        out = gpg->run(c.options + " --armor --recipient " + c.to + " --encrypt --output m.asc doc.txt", false, &rc);
        ASSERT_EQ(rc, 0) << out;
        auto a = pgp::decrypt(sv(gpg->file("m.asc")), k);
        ASSERT_TRUE(a) << a.error().message().as_string_view();
        EXPECT_EQ(text(a->data), doc);
    }
    // by password: SKESK v4 and SEIPD v1
    int rc = 0;
    auto out = gpg->run("--passphrase 'hunter2' --symmetric --cipher-algo AES256 --output p.gpg doc.txt", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    const std::string p = gpg->file("p.gpg");
    auto ps = det::packets_of(reinterpret_cast<const u8*>(p.data()), p.size());
    ASSERT_TRUE(ps);
    if ((*ps)[1].tag == 18) {
        auto d = pgp::decrypt_with_password(sv(p), sv(std::string("hunter2")));
        ASSERT_TRUE(d) << d.error().message().as_string_view();
        EXPECT_EQ(text(d->data), doc);
        EXPECT_EQ(pgp::decrypt_with_password(sv(p), sv(std::string("hunter3"))).error().code(), crypto::errc::authentication);
    } else {
        // gpg wrote LibrePGP's OCB packet: refused by name
        auto d = pgp::decrypt_with_password(sv(p), sv(std::string("hunter2")));
        ASSERT_FALSE(d);
        EXPECT_EQ(d.error().code(), crypto::errc::unsupported);
    }
}

TEST_F(OpenPgpGpg, LibrePgpOcbPacketRefusedByName) {
    // a key of gpg's own default preferences (they announce OCB) gets packet 20
    Gpg plain;
    plain.put("h/gpg.conf", "");
    int rc = 0;
    auto out = plain.run("--passphrase '' --quick-gen-key 'Ocb <ocb@example.org>' ed25519 sign,cert never", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    const std::string fp = plain.fingerprint("ocb@example.org");
    out = plain.run("--passphrase '' --quick-add-key " + fp + " cv25519 encr never", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    plain.run("--passphrase '' --export-secret-keys " + fp + " > ocb.key", false, &rc);
    plain.put("doc.txt", "x");
    out = plain.run("--recipient ocb@example.org --encrypt --output o.gpg doc.txt", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    const std::string m = plain.file("o.gpg");
    auto ps = det::packets_of(reinterpret_cast<const u8*>(m.data()), m.size());
    ASSERT_TRUE(ps);
    if (ps->size() < 2 || (*ps)[1].tag != 20) {
        GTEST_SKIP() << "gpg wrote no OCB packet";
    }
    auto k = pgp::secret_key::parse(sv(plain.file("ocb.key")));
    ASSERT_TRUE(k) << k.error().message().as_string_view();
    vector<pgp::secret_key> ks;
    ks.push_back(std::move(*k));
    auto d = pgp::decrypt(sv(m), ks);
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().code(), crypto::errc::unsupported);
    EXPECT_NE(std::string(d.error().message().as_string_view()).find("LibrePGP"), std::string::npos);
}

// What a password or a passphrase leaves in plain memory: none of it in a
// block freed during the call. The iterated S2K hashes salt || password
// over and over; the hash state held the password's bytes (the chaining
// value's input and the tail not yet compressed) and went back to the
// allocator unzeroed (module review C1: 1 block with 8 bytes of a
// 33-character password, a gpg SKESK v4 of SHA-256 and count 65536).
// Every piece of 8 consecutive bytes of the password searched for, in
// every block allocated and freed meanwhile on this thread
TEST_F(OpenPgpGpg, PasswordsLeftNowhere) {
    static constexpr char password[] = "Correct-Horse-Battery-Staple-0123";
    const std::string pass(password, sizeof password - 1);
    int rc = 0;
    // by password: SKESK v4 of an iterated and salted S2K (§3.7.1.3)
    auto out = gpg->run("--passphrase '" + pass + "' --symmetric --s2k-mode 3 --s2k-digest-algo SHA256 --s2k-count 65536 --cipher-algo AES256 "
                        "--output long.gpg doc.txt",
                        false, &rc);
    ASSERT_EQ(rc, 0) << out;
    const std::string m = gpg->file("long.gpg");
    auto ps = det::packets_of(reinterpret_cast<const u8*>(m.data()), m.size());
    ASSERT_TRUE(ps);
    ASSERT_EQ((*ps)[0].tag, 3) << "an SKESK first";
    // the decryption half needs SEIPD v1 (18): gpg writing anything else
    // (LibrePGP's OCB packet, 20) fails here rather than skip the half
    // (review 1000 O-1)
    ASSERT_EQ((*ps)[1].tag, 18) << "gpg wrote no SEIPD v1 after the SKESK: the freed-block watch of decrypt_with_password would not run";
    crypto_test::begin_freed_watch(password, sizeof password - 1, 8);
    {
        auto d = pgp::decrypt_with_password(sv(m), sv(pass));
        ASSERT_TRUE(d) << d.error().message().as_string_view();
        EXPECT_EQ(text(d->data), gpg->file("doc.txt"));
    }
    EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "decrypt_with_password";
    // a key protected by the passphrase (S2K usage 254, iterated SHA-1)
    out = gpg->run("--passphrase '" + pass + "' --quick-gen-key 'Long <long@example.org>' ed25519 sign,cert never", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    const std::string fp = gpg->fingerprint("long@example.org");
    out = gpg->run("--passphrase '" + pass + "' --quick-add-key " + fp + " cv25519 encr never", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    gpg->run("--passphrase '" + pass + "' --export-secret-keys " + fp + " > long.key", false, &rc);
    const std::string key = gpg->file("long.key");
    crypto_test::begin_freed_watch(password, sizeof password - 1, 8);
    {
        auto k = pgp::secret_key::parse(sv(key), sv(pass));
        ASSERT_TRUE(k) << k.error().message().as_string_view();
    }
    EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "secret_key::parse";
}

namespace {
    // The bytes of a secret part's material, whatever holds them
    template<class S>
    std::string material_of(const S& s) {
        if constexpr (requires { s.as_span(); }) {
            return std::string(reinterpret_cast<const char*>(s.as_span().data()), s.size());
        } else {
            return std::string(reinterpret_cast<const char*>(s.data()), s.size());
        }
    }
}

// A protected v4 key's material decrypts followed by its SHA-1 (§5.5.3,
// S2K usage 254), checked and cut off: the cut left the SHA-1 of the
// secret material in the block, which a check of guessed keys can use,
// and the block went back to the allocator so (module review D2: the
// openpgp's own Secret zeroed its size, not its room). The SHA-1 of the
// material of one MPI (its two bytes of bit length and its value, as the
// key packet holds it) searched for in every block freed during the parse.
// Both forms the packet may hold: gpg writes an Ed25519 or Curve25519
// secret as an octet string of 8 bits a byte (256 for 32 bytes, its SOS
// form), a strict MPI holds no leading zero byte and counts from the top
// bit set. A random secret begins with a zero byte once in 256: the
// secret is asserted over its whole length (not all zeros), never by its
// first byte (DESIGN 1035)
TEST_F(OpenPgpGpg, ProtectedKeyChecksumLeftNowhere) {
    auto ks = keys("pw", "pw");
    ASSERT_EQ(ks.size(), 1u);
    const auto& kd = det::OpenPgpAccess::state(ks[0]);
    ASSERT_EQ(kd.subkeys.size(), 1u);
    std::vector<std::string> materials = {material_of(kd.primary.material), material_of(kd.subkeys[0].material)};
    const std::string file = gpg->file("pw.key");
    for (const std::string& value : materials) {
        const size_t first = value.find_first_not_of('\0');
        ASSERT_NE(first, std::string::npos) << "a secret of " << value.size() << " zero bytes";
        const std::string strict = value.substr(first);
        unsigned top = 8;
        while (!((uint8_t(strict[0]) >> (top - 1)) & 1)) {
            --top;
        }
        const std::vector<std::pair<size_t, std::string>> forms = {{8 * (strict.size() - 1) + top, strict}, {8 * value.size(), value}};
        for (const auto& [bits, octets] : forms) {
            std::string mpi;
            mpi.push_back(char(bits >> 8));
            mpi.push_back(char(bits & 0xff));
            mpi += octets;
            unsigned char sum[SHA_DIGEST_LENGTH];
            SHA1(reinterpret_cast<const unsigned char*>(mpi.data()), mpi.size(), sum);
            crypto_test::begin_freed_watch(reinterpret_cast<const char*>(sum), sizeof sum);
            {
                auto k = pgp::secret_key::parse(sv(file), sv(std::string("pw")));
                ASSERT_TRUE(k) << k.error().message().as_string_view();
            }
            EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << bits << " bits";
        }
    }
}

// A mauled RSA PKESK fails as the encrypted data that does not open: the
// same error, whatever the padding check found (§13.5)
TEST_F(OpenPgpGpg, RsaFailureIsUniform) {
    int rc = 0;
    auto out = gpg->run("--compress-algo none --recipient rsa@example.org --encrypt --output r.gpg doc.txt", false, &rc);
    ASSERT_EQ(rc, 0) << out;
    const std::string m = gpg->file("r.gpg");
    auto ps = det::packets_of(reinterpret_cast<const u8*>(m.data()), m.size());
    ASSERT_TRUE(ps);
    ASSERT_EQ((*ps)[0].tag, 1);
    const size_t mpi_end = (*ps)[1].offset;   // the PKESK ends with its MPI
    auto k = keys("rsa");
    auto error_of = [&](size_t at) {
        std::string bad = m;
        bad[at] ^= 1;
        auto d = pgp::decrypt(sv(bad), k);
        EXPECT_FALSE(d) << at;
        return d ? std::string() : std::to_string(int(d.error().code())) + " " + std::string(d.error().message().as_string_view());
    };
    const std::string data_error = error_of(m.size() - 5);   // the MDC
    EXPECT_NE(data_error.find("MDC"), std::string::npos) << data_error;
    for (size_t back = 1; back <= 4; ++back) {   // the PKESK's ciphertext: its padding and message broken
        EXPECT_EQ(error_of(mpi_end - back), data_error);
    }
    EXPECT_EQ(error_of((*ps)[0].offset + 20), data_error);
}

// RSA's session key (§5.1.3) decoded in constant time with implicit
// rejection: encodings made here, encrypted with OpenSSL's raw RSA
TEST(OpenPgpRsa, SessionKeyDecoding) {
    EVP_PKEY* pkey = EVP_RSA_gen(2048);
    ASSERT_NE(pkey, nullptr);
    auto num = [&](const char* name) {
        BIGNUM* b = nullptr;
        EVP_PKEY_get_bn_param(pkey, name, &b);
        return b;
    };
    BIGNUM *n = num(OSSL_PKEY_PARAM_RSA_N), *e = num(OSSL_PKEY_PARAM_RSA_E), *d = num(OSSL_PKEY_PARAM_RSA_D);
    BIGNUM *p = num(OSSL_PKEY_PARAM_RSA_FACTOR1), *q = num(OSSL_PKEY_PARAM_RSA_FACTOR2);
    if (BN_cmp(p, q) > 0) {
        std::swap(p, q);   // OpenPGP's p < q
    }
    BN_CTX* ctx = BN_CTX_new();
    BIGNUM* u = BN_mod_inverse(nullptr, p, q, ctx);
    auto be = [](const BIGNUM* b) {
        bytes_t out(size_t(BN_num_bytes(b)));
        BN_bn2bin(b, out.data());
        return out;
    };
    // a v4 RSA key packet's public part, and the secret made from d, p, q, u
    bytes_t body = {4, 0x60, 0, 0, 0, 1};
    det::Writer w{body};
    const bytes_t nb = be(n), eb = be(e), db = be(d), pb = be(p), qb = be(q), ub = be(u);
    w.mpi(nb.data(), nb.size());
    w.mpi(eb.data(), eb.size());
    auto pub = det::public_key_of(body.data(), body.size());
    ASSERT_TRUE(pub);
    det::SecretPart sp;
    sp.rsa = det::rsa_key_of(*pub, db.data(), db.size(), pb.data(), pb.size(), qb.data(), qb.size(), ub.data(), ub.size(), sp.rejection);
    ASSERT_NE(sp.rsa, nullptr);
    sp.present = true;
    // u wrong: refused when read
    {
        crypto::secret_bytes r;
        bytes_t bad = ub;
        bad.back() ^= 1;
        EXPECT_EQ(det::rsa_key_of(*pub, db.data(), db.size(), pb.data(), pb.size(), qb.data(), qb.size(), bad.data(), bad.size(), r), nullptr);
    }
    const size_t k = nb.size();
    auto encrypt = [&](const bytes_t& em) {
        bytes_t c(k);
        EVP_PKEY_CTX* x = EVP_PKEY_CTX_new(pkey, nullptr);
        EVP_PKEY_encrypt_init(x);
        EVP_PKEY_CTX_set_rsa_padding(x, RSA_NO_PADDING);
        size_t cl = k;
        EXPECT_EQ(EVP_PKEY_encrypt(x, c.data(), &cl, em.data(), em.size()), 1);
        EVP_PKEY_CTX_free(x);
        return c;
    };
    // EM = 00 || 02 || PS || 00 || M (§12.1.1), PS of ps bytes
    auto encode = [&](const bytes_t& m, size_t ps) {
        bytes_t em = {0, 2};
        for (size_t i = 0; i < ps; ++i) {
            u8 b = 0;
            while (b == 0) {
                RAND_bytes(&b, 1);
            }
            em.push_back(b);
        }
        em.push_back(0);
        em.insert(em.end(), m.begin(), m.end());
        EXPECT_EQ(em.size(), k);
        return em;
    };
    auto message = [](u8 cipher, size_t ks) {
        bytes_t m;
        if (cipher) {
            m.push_back(cipher);
        }
        unsigned sum = 0;
        for (size_t i = 0; i < ks; ++i) {
            const u8 b = u8(i * 37 + 11);
            m.push_back(b);
            sum += b;
        }
        m.push_back(u8(sum >> 8));
        m.push_back(u8(sum));
        return m;
    };
    auto session = [&](const bytes_t& c, size_t key_size) {
        u8 out[35];
        size_t len = 0;
        det::rsa_session(sp, c.data(), c.size(), key_size, out, len);
        return bytes_t(out, out + len);
    };
    // a v3 message's form: an AES cipher, its key and the key's checksum
    auto well_formed_v3 = [](const bytes_t& m) {
        if (m.empty() || m[0] < 7 || m[0] > 9) {
            return false;
        }
        const size_t ks = m[0] == 7 ? 16 : m[0] == 8 ? 24 : 32;
        unsigned sum = 0;
        for (size_t i = 1; i <= ks; ++i) {
            sum += m[i];
        }
        return m.size() == ks + 3 && m[ks + 1] == u8(sum >> 8) && m[ks + 2] == u8(sum);
    };
    // the valid ones: the message back, for every AES and PS at its least (8)
    for (u8 cipher : {u8(7), u8(8), u8(9)}) {
        const size_t ks = cipher == 7 ? 16 : cipher == 8 ? 24 : 32;
        const bytes_t m = message(cipher, ks);
        EXPECT_EQ(session(encrypt(encode(m, k - 3 - m.size())), 0), m);
        const bytes_t m6 = message(0, ks);
        EXPECT_EQ(session(encrypt(encode(m6, k - 3 - m6.size())), ks), m6);
    }
    const bytes_t m = message(9, 32);
    // the invalid ones: each a fake of the right form, the same for the same ciphertext, not the message
    std::vector<bytes_t> bad;
    {
        bytes_t em = encode(m, k - 3 - m.size());
        em[0] = 1;
        bad.push_back(em);
        em = encode(m, k - 3 - m.size());
        em[1] = 1;
        bad.push_back(em);
        em = encode(m, k - 3 - m.size());
        em[k - m.size() - 1] = 0x55;   // no zero byte before M
        for (size_t i = 2; i < k; ++i) {
            if (em[i] == 0) {
                em[i] = 0x66;
            }
        }
        bad.push_back(em);
        bytes_t short_ps = {0, 2, 1, 2, 3, 4, 5, 6, 7, 0};   // PS of 7 bytes
        short_ps.resize(k, 0x42);
        bad.push_back(short_ps);
        bytes_t sum = m;
        sum.back() ^= 1;   // the checksum
        bad.push_back(encode(sum, k - 3 - sum.size()));
        bytes_t ten = m;
        ten[0] = 10;   // not an AES cipher
        bad.push_back(encode(ten, k - 3 - ten.size()));
        const bytes_t short_key = message(9, 16);   // AES-256 named, 16 bytes of key
        bad.push_back(encode(short_key, k - 3 - short_key.size()));
    }
    for (size_t i = 0; i < bad.size(); ++i) {
        const bytes_t c = encrypt(bad[i]);
        const bytes_t s = session(c, 0);
        EXPECT_TRUE(well_formed_v3(s)) << i;
        EXPECT_NE(s, m) << i;
        EXPECT_EQ(session(c, 0), s) << i;   // deterministic: the ciphertext decides it
    }
    // a v6 message of another key size than the data's cipher: a fake of the asked size
    {
        const bytes_t m6 = message(0, 32);
        const bytes_t s = session(encrypt(encode(m6, k - 3 - m6.size())), 16);
        EXPECT_EQ(s.size(), 18u);
    }
    // a ciphertext not below n, and one longer than n: fakes
    EXPECT_TRUE(well_formed_v3(session(nb, 0)));
    bytes_t longer(k + 1, 0x01);
    EXPECT_TRUE(well_formed_v3(session(longer, 0)));
    BN_free(n);
    BN_free(e);
    BN_free(d);
    BN_free(p);
    BN_free(q);
    BN_free(u);
    BN_CTX_free(ctx);
    EVP_PKEY_free(pkey);
}
