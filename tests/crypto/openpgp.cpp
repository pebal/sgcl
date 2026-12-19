//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::openpgp (sgcl/crypto/openpgp.h) against Sequoia's sq 1.4.1 (the
// RFC 9580 oracle, run as a program in a home of its own): keys made here
// read by sq and sq's keys read here (v6 Ed25519/X25519 and Ed448/X448, and
// v4 keys of the RFC 4880 profile), messages both ways (to keys, to
// passwords, signed inside), signatures both ways (detached, inline,
// cleartext), SEIPD v1 messages to v4 keys read; then the rules of the
// reader: bindings that do not verify, expiry and revocation, every packet
// cut, the legacy refusals, the limits, streams; encrypt_stream over an
// out that fails after its first bytes, what it leaves read by the reader
// here and by sq (inventory 1273, crypto.16).
#include <sgcl/crypto.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/compress.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <tests/common/memory_meter.h>
#include <tests/common/own_new_probe.h>
#include <tests/common/plain_per_object.h>
#include <tests/common/temp_dir.h>
#include <tests/managed_scan.h>
#include <tests/crypto/freed_watch.h>
#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <fcntl.h>
#include <unistd.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
namespace pgp = sgcl::crypto::openpgp;

namespace {
    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    span<const byte> bytes(const std::vector<uint8_t>& v) {
        return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size());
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

    std::string read_file(const std::filesystem::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }

    void write_file(const std::filesystem::path& p, const std::string& s) {
        std::ofstream(p, std::ios::binary).write(s.data(), std::streamsize(s.size()));
    }

    bool have_sq() {
        static const bool yes = std::system("command -v sq > /dev/null 2>&1") == 0;
        return yes;
    }

    // sq in a home of the test's own, no certificate or key store
    struct Sq {
        sgcl_test::TempDir dir;

        std::string run(const std::string& args, int* status = nullptr) {
            const std::string cmd = "cd '" + dir.path().string() + "' && sq --home='" + (dir.path() / "home").string() +
                                    "' --cert-store=none --key-store=none --overwrite " + args + " 2>&1";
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

        std::filesystem::path path(const std::string& name) const {
            return dir.path() / name;
        }

        std::string file(const std::string& name) const {
            return read_file(path(name));
        }

        void put(const std::string& name, const std::string& data) {
            write_file(path(name), data);
        }
    };

    // verify_message's verifications, or one not valid naming its error
    vector<pgp::verification> signed_message(span<const byte> m, const vector<pgp::certificate>& c) {
        auto r = pgp::verify_message(m, c);
        if (!r) {
            vector<pgp::verification> v;
            pgp::verification x;
            x.reason = r.error().message();
            v.push_back(x);
            return v;
        }
        return r->signatures;
    }

    pgp::secret_key key(const char* uid = "Ada <ada@example.org>", pgp::key_options::suite s = pgp::key_options::suite::curve25519) {
        pgp::key_options o;
        o.user_ids = {string(uid)};
        o.algorithms = s;
        return pgp::secret_key::generate(o);
    }

    vector<pgp::secret_key> keys_of(const pgp::secret_key& k) {
        vector<pgp::secret_key> v;
        v.push_back(k.clone());
        return v;
    }

    vector<pgp::certificate> certs_of(const pgp::certificate& c) {
        vector<pgp::certificate> v;
        v.push_back(c);
        return v;
    }
}

// --- keys --------------------------------------------------------------------------

TEST(OpenPgp, KeysMadeHereReadBySq) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    for (auto suite : {pgp::key_options::suite::curve25519, pgp::key_options::suite::curve448}) {
        Sq sq;
        auto k = key("Ada <ada@example.org>", suite);
        auto cert = k.public_certificate();
        EXPECT_EQ(cert.version(), 6);
        EXPECT_EQ(cert.fingerprint().size(), 64u);
        EXPECT_TRUE(cert.problems().empty()) << text(cert.problems()[0]);
        sq.put("cert.asc", text(cert.to_armor()));
        sq.put("key.asc", text(k.to_armor()));
        auto out = sq.run("inspect --certifications cert.asc");
        EXPECT_NE(out.find(text(cert.fingerprint())), std::string::npos) << out;
        EXPECT_NE(out.find("ada@example.org"), std::string::npos) << out;
        EXPECT_EQ(out.find("Invalid"), std::string::npos) << out;
        EXPECT_EQ(out.find("invalid"), std::string::npos) << out;
        auto kout = sq.run("inspect key.asc");
        EXPECT_NE(kout.find("Transferable Secret Key"), std::string::npos) << kout;
        // a protected key: sq opens it with the passphrase
        sq.put("locked.asc", text(k.to_armor(bytes(std::string("correct horse")))));
        sq.put("pw.txt", "correct horse");
        auto lout = sq.run("inspect locked.asc");
        EXPECT_NE(lout.find("Encrypted"), std::string::npos) << lout;
        // our own reading of all three
        auto back = pgp::secret_key::parse(bytes(text(k.to_armor())));
        ASSERT_TRUE(back) << back.error().message().as_string_view();
        EXPECT_EQ(text(back->public_certificate().fingerprint()), text(cert.fingerprint()));
        auto locked = pgp::secret_key::parse(bytes(sq.file("locked.asc")), bytes(std::string("correct horse")));
        ASSERT_TRUE(locked) << locked.error().message().as_string_view();
        EXPECT_EQ(pgp::secret_key::parse(bytes(sq.file("locked.asc")), bytes(std::string("wrong"))).error().code(), crypto::errc::authentication);
        auto c2 = pgp::certificate::parse(bytes(text(cert.to_armor())));
        ASSERT_TRUE(c2);
        EXPECT_EQ(text(c2->fingerprint()), text(cert.fingerprint()));
        EXPECT_EQ(c2->user_ids().size(), 1u);
    }
}

// A key written without a passphrase holds its secrets as they are: the
// armor is a secret_text (plain memory, zeroed when it goes), and no line
// of it lies in managed memory after the export and a read back; with a
// passphrase the protected armor is a string; an empty passphrase is
// refused (to_armor() is the unprotected form), never the secrets in a
// string
TEST(OpenPgp, UnprotectedArmorNeverInManagedMemory) {
    EXPECT_TRUE((std::is_same_v<decltype(std::declval<const pgp::secret_key&>().to_armor()), crypto::secret_text>));
    EXPECT_TRUE((std::is_same_v<decltype(std::declval<const pgp::secret_key&>().to_armor(slice<const byte>())), string>));
    for (auto suite : {pgp::key_options::suite::curve25519, pgp::key_options::suite::curve448}) {
        auto k = key("Ada <ada@example.org>", suite);
        const std::string fingerprint = text(k.public_certificate().fingerprint());
        std::vector<managed_scan::bytes_t> patterns;
        const size_t found = managed_scan::found_after(patterns, [&] {
            const auto a = k.to_armor();
            // every whole line of base64 (64 characters): the secret parts are in some of them
            const std::string t = text(a);
            EXPECT_EQ(t.rfind("-----BEGIN PGP PRIVATE KEY BLOCK-----\n\n", 0), 0u);
            for (size_t at = t.find("\n\n") + 2, end; (end = t.find('\n', at)) != std::string::npos; at = end + 1) {
                if (end - at == 64) {
                    patterns.emplace_back(t.begin() + ptrdiff_t(at), t.begin() + ptrdiff_t(end));
                }
            }
            auto back = pgp::secret_key::parse(a.as_span());
            EXPECT_TRUE(back);
            if (back) {
                EXPECT_EQ(text(back->public_certificate().fingerprint()), fingerprint);
            }
        });
        EXPECT_GE(patterns.size(), 2u);
        EXPECT_EQ(found, 0u);
    }
    auto k = key();
    EXPECT_THROW((void)k.to_armor(slice<const byte>()), std::invalid_argument);
    auto locked = pgp::secret_key::parse(bytes(text(k.to_armor(bytes(std::string("pw"))))), bytes(std::string("pw")));
    ASSERT_TRUE(locked) << locked.error().message().as_string_view();
}

TEST(OpenPgp, KeysOfSqReadHere) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    Sq sq;
    sq.run("key generate --own-key --name Bob --email bob@example.org --profile rfc9580 --without-password --output bob.key --rev-cert bob.rev");
    sq.run("key delete --cert-file=bob.key --output=bob.cert");
    auto cert = pgp::certificate::parse(bytes(sq.file("bob.cert")));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    EXPECT_EQ(cert->version(), 6);
    EXPECT_TRUE(cert->problems().empty()) << text(cert->problems()[0]);
    EXPECT_TRUE(cert->usable_for_encryption(time::now()));
    EXPECT_TRUE(cert->usable_for_signing(time::now()));
    EXPECT_TRUE(cert->expires().has_value());
    auto fp = sq.run("inspect bob.cert");
    EXPECT_NE(fp.find(text(cert->fingerprint())), std::string::npos) << fp;
    auto k = pgp::secret_key::parse(bytes(sq.file("bob.key")));
    ASSERT_TRUE(k) << k.error().message().as_string_view();
    // a v4 key of the RFC 4880 profile: read as a certificate
    sq.run("key generate --own-key --name Old --email old@example.org --profile rfc4880 --without-password --output old.key --rev-cert old.rev");
    sq.run("key delete --cert-file=old.key --output=old.cert");
    auto old = pgp::certificate::parse(bytes(sq.file("old.cert")));
    ASSERT_TRUE(old) << old.error().message().as_string_view();
    EXPECT_EQ(old->version(), 4);
    EXPECT_EQ(old->fingerprint().size(), 40u);
    EXPECT_FALSE(old->usable_for_encryption(time::now()));   // v4: messages are not written to it
    EXPECT_TRUE(old->usable_for_signing(time::now()));
}

// --- messages ----------------------------------------------------------------------

TEST(OpenPgp, MessagesBothWays) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    for (auto suite : {pgp::key_options::suite::curve25519, pgp::key_options::suite::curve448}) {
        for (auto mode : {pgp::encrypt_options::aead::ocb, pgp::encrypt_options::aead::gcm}) {
            Sq sq;
            auto k = key("Ada <ada@example.org>", suite);
            sq.put("key.asc", text(k.to_armor()));
            sq.put("cert.asc", text(k.public_certificate().to_armor()));
            for (size_t n : {size_t(0), size_t(1), size_t(65536), size_t(200000)}) {
                std::string msg(n, 'x');
                for (size_t i = 0; i < n; ++i) {
                    msg[i] = char('a' + (i * 7 + i / 13) % 26);
                }
                // ours, read by sq
                pgp::encrypt_options o;
                o.mode = mode;
                auto enc = pgp::encrypt(bytes(msg), certs_of(k.public_certificate()), o);
                ASSERT_TRUE(enc) << enc.error().message().as_string_view();
                sq.put("ours.asc", text(*enc));
                int rc = 0;
                auto out = sq.run("decrypt --recipient-file key.asc --output plain.txt ours.asc", &rc);
                EXPECT_EQ(rc, 0) << out;
                EXPECT_EQ(sq.file("plain.txt"), msg) << n;
                // sq's, read here
                sq.put("msg.txt", msg);
                out = sq.run("encrypt --for-file cert.asc --without-signature --output theirs.asc msg.txt", &rc);
                ASSERT_EQ(rc, 0) << out;
                auto dec = pgp::decrypt(bytes(sq.file("theirs.asc")), keys_of(k));
                ASSERT_TRUE(dec) << dec.error().message().as_string_view();
                EXPECT_EQ(text(dec->data), msg) << n;
                std::filesystem::remove(sq.path("plain.txt"));
            }
            // signed inside: ours checked by sq, sq's checked here
            auto enc = pgp::encrypt(bytes(std::string("signed")), certs_of(k.public_certificate()), k);
            ASSERT_TRUE(enc);
            sq.put("signed.asc", text(*enc));
            int rc = 0;
            auto out = sq.run("decrypt --recipient-file key.asc --signer-file cert.asc --output s.txt signed.asc", &rc);
            EXPECT_EQ(rc, 0) << out;
            EXPECT_EQ(sq.file("s.txt"), "signed");
            sq.put("m.txt", "from sq");
            out = sq.run("encrypt --for-file cert.asc --signer-file key.asc --output ts.asc m.txt", &rc);
            ASSERT_EQ(rc, 0) << out;
            auto dec = pgp::decrypt(bytes(sq.file("ts.asc")), keys_of(k), certs_of(k.public_certificate()));
            ASSERT_TRUE(dec) << dec.error().message().as_string_view();
            EXPECT_EQ(text(dec->data), "from sq");
            ASSERT_EQ(dec->signatures.size(), 1u);
            EXPECT_TRUE(dec->signatures[0].valid) << text(dec->signatures[0].reason);
            EXPECT_EQ(text(dec->signatures[0].signer), text(k.public_certificate().fingerprint()));
        }
    }
}

TEST(OpenPgp, PasswordMessagesBothWays) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    Sq sq;
    auto enc = pgp::encrypt_with_password(bytes(std::string("by password")), bytes(std::string("hunter2")));
    ASSERT_TRUE(enc);
    sq.put("pw.asc", text(*enc));
    sq.put("pw.txt", "hunter2");
    int rc = 0;
    auto out = sq.run("decrypt --password-file pw.txt --output p.txt pw.asc", &rc);
    EXPECT_EQ(rc, 0) << out;
    EXPECT_EQ(sq.file("p.txt"), "by password");
    EXPECT_EQ(pgp::decrypt_with_password(*enc, bytes(std::string("hunter3"))).error().code(), crypto::errc::authentication);
    // sq 1.4.1 writes password messages as SKESK v4 and SEIPD v1, even in its
    // RFC 9580 profile: a row of RFC 9580's Table 26 that is generated, read
    // here (a wrong password shows as the MDC that does not match)
    sq.put("m.txt", "from sq by password");
    out = sq.run("encrypt --profile rfc9580 --with-password-file pw.txt --without-signature --output t.asc m.txt", &rc);
    ASSERT_EQ(rc, 0) << out;
    auto dec = pgp::decrypt_with_password(bytes(sq.file("t.asc")), bytes(std::string("hunter2")));
    ASSERT_TRUE(dec) << dec.error().message().as_string_view();
    EXPECT_EQ(text(dec->data), "from sq by password");
    EXPECT_EQ(pgp::decrypt_with_password(bytes(sq.file("t.asc")), bytes(std::string("hunter3"))).error().code(), crypto::errc::authentication);
    // our own, both AEAD modes, and every limit of the Argon2 parameters
    for (auto mode : {pgp::encrypt_options::aead::ocb, pgp::encrypt_options::aead::gcm}) {
        pgp::encrypt_options o;
        o.mode = mode;
        o.armor = false;
        auto m = pgp::encrypt_with_password(bytes(std::string("x")), bytes(std::string("pw")), o);
        ASSERT_TRUE(m);
        auto d = pgp::decrypt_with_password(*m, bytes(std::string("pw")));
        ASSERT_TRUE(d) << d.error().message().as_string_view();
        EXPECT_EQ(text(d->data), "x");
        // 64 MiB of Argon2 above a limit of 32 MiB: refused before any is spent
        pgp::limits l;
        l.max_argon2_memory = uint64_t(32) << 20;
        EXPECT_EQ(pgp::decrypt_with_password(*m, bytes(std::string("pw")), {}, l).error().code(), crypto::errc::unsupported);
    }
}

// --- signatures --------------------------------------------------------------------

TEST(OpenPgp, SignaturesBothWays) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    for (auto suite : {pgp::key_options::suite::curve25519, pgp::key_options::suite::curve448}) {
        Sq sq;
        auto k = key("Ada <ada@example.org>", suite);
        auto cert = k.public_certificate();
        sq.put("key.asc", text(k.to_armor()));
        sq.put("cert.asc", text(cert.to_armor()));
        const std::string doc = "a document\n-- with a dash line\n  trailing spaces   \nend";
        sq.put("doc.txt", doc);
        int rc = 0;
        // detached
        auto sig = pgp::sign(bytes(doc), k);
        sq.put("doc.sig", text(sig));
        auto out = sq.run("verify --signer-file cert.asc --signature-file doc.sig doc.txt", &rc);
        EXPECT_EQ(rc, 0) << out;
        // inline
        pgp::sign_options io;
        io.as = pgp::sign_options::form::inline_;
        sq.put("inline.asc", text(pgp::sign(bytes(doc), k, io)));
        out = sq.run("verify --signer-file cert.asc --message --output inline.out inline.asc", &rc);
        EXPECT_EQ(rc, 0) << out;
        EXPECT_EQ(sq.file("inline.out"), doc);
        // cleartext
        pgp::sign_options co;
        co.as = pgp::sign_options::form::cleartext;
        auto clear = pgp::sign(bytes(doc), k, co);
        sq.put("clear.asc", text(clear));
        out = sq.run("verify --signer-file cert.asc --cleartext --output clear.out clear.asc", &rc);
        EXPECT_EQ(rc, 0) << out << text(clear);
        // and ours read back
        auto v = pgp::verify(bytes(doc), sig, certs_of(cert));
        ASSERT_EQ(v.size(), 1u);
        EXPECT_TRUE(v[0].valid) << text(v[0].reason);
        auto vi = signed_message(bytes(sq.file("inline.asc")), certs_of(cert));
        ASSERT_EQ(vi.size(), 1u);
        EXPECT_TRUE(vi[0].valid) << text(vi[0].reason);
        auto vc = signed_message(clear, certs_of(cert));
        ASSERT_EQ(vc.size(), 1u);
        EXPECT_TRUE(vc[0].valid) << text(vc[0].reason);
        // sq's, verified here
        out = sq.run("sign --signer-file key.asc --signature-file theirs.sig doc.txt", &rc);
        ASSERT_EQ(rc, 0) << out;
        auto tv = pgp::verify(bytes(doc), bytes(sq.file("theirs.sig")), certs_of(cert));
        ASSERT_EQ(tv.size(), 1u);
        EXPECT_TRUE(tv[0].valid) << text(tv[0].reason);
        out = sq.run("sign --signer-file key.asc --cleartext --output theirs_clear.asc doc.txt", &rc);
        ASSERT_EQ(rc, 0) << out;
        auto tc = signed_message(bytes(sq.file("theirs_clear.asc")), certs_of(cert));
        ASSERT_EQ(tc.size(), 1u);
        EXPECT_TRUE(tc[0].valid) << text(tc[0].reason) << sq.file("theirs_clear.asc");
        out = sq.run("sign --signer-file key.asc --message --output theirs_inline.asc doc.txt", &rc);
        ASSERT_EQ(rc, 0) << out;
        auto ti = signed_message(bytes(sq.file("theirs_inline.asc")), certs_of(cert));
        ASSERT_EQ(ti.size(), 1u);
        EXPECT_TRUE(ti[0].valid) << text(ti[0].reason);
        auto tm = pgp::verify_message(bytes(sq.file("theirs_inline.asc")), certs_of(cert));
        ASSERT_TRUE(tm);
        EXPECT_EQ(text(tm->data), doc);   // what sq signed, given back
        // a detached call without a signature: one result, not valid
        auto empty = pgp::verify(bytes(doc), slice<const byte>(), certs_of(cert));
        ASSERT_EQ(empty.size(), 1u);
        EXPECT_FALSE(empty[0].valid);
        // another document, another key: not valid, with the reason
        auto bad = pgp::verify(bytes(doc + "x"), sig, certs_of(cert));
        ASSERT_EQ(bad.size(), 1u);
        EXPECT_FALSE(bad[0].valid);
        EXPECT_EQ(text(bad[0].reason), "bad signature");
        auto none = pgp::verify(bytes(doc), sig, certs_of(key().public_certificate()));
        ASSERT_EQ(none.size(), 1u);
        EXPECT_EQ(text(none[0].reason), "no key");
    }
}

// --- v4: the profile's reading of old data ------------------------------------------

TEST(OpenPgp, V4SignaturesAndSeipdV1Read) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    Sq sq;
    sq.run("key generate --own-key --name Old --email old@example.org --profile rfc4880 --without-password --output old.key --rev-cert old.rev");
    sq.run("key delete --cert-file=old.key --output=old.cert");
    auto cert = pgp::certificate::parse(bytes(sq.file("old.cert")));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    sq.put("doc.txt", "an old document\n");
    int rc = 0;
    auto out = sq.run("sign --signer-file old.key --signature-file doc.sig doc.txt", &rc);
    ASSERT_EQ(rc, 0) << out;
    auto v = pgp::verify(bytes(std::string("an old document\n")), bytes(sq.file("doc.sig")), certs_of(*cert));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(v[0].valid) << text(v[0].reason);
    // a SEIPD v1 message to the v4 key (sq's RFC 4880 profile), compressed and not
    auto k = pgp::secret_key::parse(bytes(sq.file("old.key")));
    ASSERT_TRUE(k) << k.error().message().as_string_view();
    for (const char* comp : {"none", "zip", "zlib", "bzip2"}) {
        sq.put("m.txt", std::string("for the old key ") + comp);
        out = sq.run(std::string("encrypt --for-file old.cert --without-signature --compression ") + comp + " --output m.asc m.txt", &rc);
        ASSERT_EQ(rc, 0) << out;
        auto dec = pgp::decrypt(bytes(sq.file("m.asc")), keys_of(*k));
        ASSERT_TRUE(dec) << comp << ": " << dec.error().message().as_string_view();
        EXPECT_EQ(text(dec->data), std::string("for the old key ") + comp);
    }
    // writing to it: refused
    EXPECT_EQ(pgp::encrypt(bytes(std::string("x")), certs_of(*cert)).error().code(), crypto::errc::invalid_key);
}

// --- streams ----------------------------------------------------------------------------

namespace {
    std::string mixed(size_t n, uint32_t seed) {
        std::mt19937 g(seed);
        std::string s(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            s[i] = (i / 4096) % 2 ? char('a' + i % 13) : char(g());
        }
        return s;
    }

    std::string out_of(io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }
}

TEST(OpenPgp, StreamsBothWays) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    Sq sq;
    auto k = key();
    sq.put("key.asc", text(k.to_armor()));
    sq.put("cert.asc", text(k.public_certificate().to_armor()));
    for (size_t n : {size_t(0), size_t(1), size_t(65535), size_t(65536), size_t(65537), size_t(10) << 20}) {
        const std::string data = mixed(n, uint32_t(n));
        for (bool armor : {false, true}) {
            pgp::encrypt_options o;
            o.armor = armor;
            io::buffer in(bytes(data)), out;
            auto r = pgp::encrypt_stream(in, out, certs_of(k.public_certificate()), o);
            ASSERT_TRUE(r) << n;
            const std::string msg = out_of(out);
            // sq reads it, our whole-message decrypt reads it, our stream reads it
            sq.put("s.pgp", msg);
            int rc = 0;
            auto so = sq.run("decrypt --recipient-file key.asc --output s.out s.pgp", &rc);
            EXPECT_EQ(rc, 0) << n << " " << so;
            EXPECT_TRUE(sq.file("s.out") == data) << n;
            auto whole = pgp::decrypt(bytes(msg), keys_of(k));
            ASSERT_TRUE(whole) << n << " " << whole.error().message().as_string_view();
            EXPECT_TRUE(text(whole->data) == data) << n;
            io::buffer min(bytes(msg)), mout;
            auto d = pgp::decrypt_stream(min, mout, keys_of(k));
            ASSERT_TRUE(d) << n << " " << d.error().path().as_string_view();
            EXPECT_TRUE(out_of(mout) == data) << n;
        }
        // sq's message through our stream
        sq.put("m.txt", data);
        int rc = 0;
        auto so = sq.run("encrypt --for-file cert.asc --without-signature --output t.pgp m.txt", &rc);
        ASSERT_EQ(rc, 0) << so;
        io::buffer tin(bytes(sq.file("t.pgp"))), tout;
        auto d = pgp::decrypt_stream(tin, tout, keys_of(k));
        ASSERT_TRUE(d) << n << " " << d.error().path().as_string_view();
        EXPECT_TRUE(out_of(tout) == data) << n;
    }
}

TEST(OpenPgp, StreamMemoryIsOneChunk) {
    auto k = key();
    size_t peak[2];
    for (int i = 0; i < 2; ++i) {
        const std::string data = mixed(i ? 16 << 20 : 1 << 20, 3);
        io::buffer in(bytes(data)), msg;
        pgp::encrypt_options o;
        o.armor = false;
        ASSERT_TRUE(pgp::encrypt_stream(in, msg, certs_of(k.public_certificate()), o));
        io::buffer again(msg.data());
        auto keys = keys_of(k);
        memory_meter m;
        ASSERT_TRUE(pgp::decrypt_stream(again, io::discard, keys));
        m.stop();
        peak[i] = m.peak_bytes();
    }
    EXPECT_LT(peak[1], 1024u * 1024) << peak[0];
    EXPECT_LT(peak[1], peak[0] + 16 * 1024) << peak[0];
}

// sq's compressed messages (SEIPD v2 to a v6 key; ZIP, ZLIB, BZip2) read as
// a stream and whole: the data sq was given
TEST(OpenPgp, CompressedMessagesOfSqStreamed) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    Sq sq;
    auto k = key();
    sq.put("cert.asc", text(k.public_certificate().to_armor()));
    for (size_t n : {size_t(0), size_t(1), size_t(70000), size_t(3) << 20}) {
        const std::string data = mixed(n, uint32_t(n + 1));
        sq.put("m.txt", data);
        for (const char* comp : {"zip", "zlib", "bzip2"}) {
            int rc = 0;
            auto so = sq.run(std::string("encrypt --for-file cert.asc --without-signature --compression ") + comp + " --output c.pgp m.txt", &rc);
            ASSERT_EQ(rc, 0) << so;
            const std::string msg = sq.file("c.pgp");
            io::buffer in(bytes(msg)), out;
            auto d = pgp::decrypt_stream(in, out, keys_of(k));
            ASSERT_TRUE(d) << comp << " " << n << ": " << d.error().message().as_string_view();
            EXPECT_TRUE(out_of(out) == data) << comp << " " << n;
            auto whole = pgp::decrypt(bytes(msg), keys_of(k));
            ASSERT_TRUE(whole) << comp << " " << n << ": " << whole.error().message().as_string_view();
            EXPECT_TRUE(text(whole->data) == data) << comp << " " << n;
        }
    }
}

// What held the plaintext lets it go zeroed: sq's messages compressed by
// each algorithm, decrypted as a stream and whole, leave none of it in
// managed memory and free no plain block holding it. The plaintext never
// passes through this process's heap otherwise (written to sq's file from
// the stack: a block the test let go unzeroed could come back to the call,
// its old bytes past what the call writes). a1ccf6fec: ZIP and ZLIB found
// in managed memory (compress's output, its grown blocks unzeroed)
TEST(OpenPgp, PlaintextOfCompressedMessagesLeftNowhere) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    Sq sq;
    auto k = key();
    sq.put("cert.asc", text(k.public_certificate().to_armor()));
    static constexpr char mark[] = "Kq7vT2pX9wLc4RzN8mBf3HsY6dJgA1eU";   // in the plaintext every 4 KiB
    {
        const int fd = ::open(sq.path("m.txt").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        ASSERT_GE(fd, 0);
        char block[4096];
        for (int b = 0; b < 160; ++b) {   // 640 KiB
            for (size_t i = 0; i < sizeof block; ++i) {
                block[i] = char('a' + (i * 7 + size_t(b)) % 26);
            }
            std::memcpy(block + 100, mark, sizeof mark - 1);
            ASSERT_EQ(::write(fd, block, sizeof block), ssize_t(sizeof block));
        }
        ::close(fd);
    }
    const auto keys = keys_of(k);
    for (const char* comp : {"zip", "zlib", "bzip2"}) {
        int rc = 0;
        auto so = sq.run(std::string("encrypt --for-file cert.asc --without-signature --compression ") + comp + " --output c.pgp m.txt", &rc);
        ASSERT_EQ(rc, 0) << so;
        const std::string msg = sq.file("c.pgp");
        std::vector<managed_scan::bytes_t> patterns = {managed_scan::bytes_t(mark, mark + sizeof mark - 1)};
        ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << comp << ": the plaintext in managed memory before the call";
        for (bool whole : {false, true}) {
            io::buffer in(bytes(msg));
            crypto_test::begin_freed_watch(mark, sizeof mark - 1);
            const size_t found = managed_scan::found_after(patterns, [&] {
                if (whole) {
                    auto d = pgp::decrypt(bytes(msg), keys);
                    ASSERT_TRUE(d) << d.error().message().as_string_view();
                    EXPECT_EQ(d->data.size(), size_t(160) * 4096);
                } else {
                    EXPECT_TRUE(pgp::decrypt_stream(in, io::discard, keys));
                }
            });
            const size_t freed = crypto_test::end_freed_watch();
            EXPECT_EQ(found, 0u) << comp << (whole ? " whole" : " stream");
            EXPECT_EQ(freed, 0u) << comp << (whole ? " whole" : " stream");
        }
    }
}

// The plaintext of a signed message, encrypted and decrypted here, left in
// no block freed during the call (openpgp.md: every block that held it on
// the way zeroed): the signature's hash state took the plaintext and went
// back to the allocator unzeroed, and the packets' buffer grew past the
// literal packet already in it, freeing the block that held it (module
// review C1, D6: 2 blocks each way). A mark of 32 bytes in every 32 of 6400
TEST(OpenPgp, PlaintextOfSignedMessagesLeftNowhere) {
    static constexpr char mark[] = "THE-PLAINTEXT-OF-THE-PROBE-01234";
    std::string plain;
    for (int i = 0; i < 200; ++i) {
        plain.append(mark, sizeof mark - 1);
    }
    auto k = key();
    const auto to = certs_of(k.public_certificate());
    const auto ks = keys_of(k);
    for (bool armor : {false, true}) {
        pgp::encrypt_options o;
        o.armor = armor;
        crypto_test::begin_freed_watch(mark, sizeof mark - 1);
        auto m = pgp::encrypt(bytes(plain), to, k, o);
        EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "encrypt, armor " << armor;
        ASSERT_TRUE(m) << m.error().message().as_string_view();
        crypto_test::begin_freed_watch(mark, sizeof mark - 1);
        {
            auto d = pgp::decrypt(span<const byte>(m->data(), m->size()), ks, to);
            ASSERT_TRUE(d) << d.error().message().as_string_view();
            ASSERT_EQ(d->signatures.size(), 1u);
            EXPECT_TRUE(d->signatures[0].valid);
            // compared where it lies: a copy the test made and let go would count
            ASSERT_EQ(d->data.size(), plain.size());
            EXPECT_EQ(std::memcmp(d->data.as_span().data(), plain.data(), plain.size()), 0);
        }
        EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "decrypt, armor " << armor;
    }
}

// --- the rules of the reader ------------------------------------------------------------

TEST(OpenPgp, BindingsExpiryAndRevocation) {
    auto k = key();
    auto cert = k.public_certificate();
    EXPECT_TRUE(cert.usable_for_encryption(time::now()));
    auto raw = cert.to_bytes();
    // the last signature (the subkey's binding): one byte of its material changed
    auto bad = raw;
    bad[bad.size() - 3] ^= byte(1);
    auto broken = pgp::certificate::parse(bad);
    ASSERT_TRUE(broken) << broken.error().message().as_string_view();
    EXPECT_FALSE(broken->usable_for_encryption(time::now()));
    ASSERT_FALSE(broken->problems().empty());
    EXPECT_NE(text(broken->problems()[0]).find("binding"), std::string::npos) << text(broken->problems()[0]);
    EXPECT_EQ(pgp::encrypt(bytes(std::string("x")), certs_of(*broken)).error().code(), crypto::errc::invalid_key);
    // an expiry: usable before it, not after
    pgp::key_options o;
    o.user_ids = {string("Exp <e@example.org>")};
    o.expires_in = std::chrono::hours(24);
    auto e = pgp::secret_key::generate(o).public_certificate();
    ASSERT_TRUE(e.expires().has_value());
    EXPECT_EQ(e.expires()->unix_seconds() - e.created().unix_seconds(), 86400);
    EXPECT_TRUE(e.usable_for_encryption(time::now()));
    EXPECT_FALSE(e.usable_for_encryption(time::datetime::from_unix(time::now().unix_seconds() + 2 * 86400)));
    EXPECT_FALSE(e.usable_for_signing(time::datetime::from_unix(time::now().unix_seconds() + 2 * 86400)));
    // revoked by sq: read as revoked, nothing written to it
    if (have_sq()) {
        Sq sq;
        sq.put("key.asc", text(k.to_armor()));
        int rc = 0;
        auto out = sq.run("key revoke --cert-file key.asc --reason retired --message gone --output revoked.asc", &rc);
        ASSERT_EQ(rc, 0) << out;
        auto rev = pgp::certificate::parse(bytes(sq.file("revoked.asc")));
        ASSERT_TRUE(rev) << rev.error().message().as_string_view();
        EXPECT_TRUE(rev->revoked());
        EXPECT_FALSE(rev->usable_for_encryption(time::now()));
        EXPECT_EQ(pgp::encrypt(bytes(std::string("x")), certs_of(*rev)).error().code(), crypto::errc::invalid_key);
        // a signature it made before: reported as made by a revoked key
        auto sig = pgp::sign(bytes(std::string("d")), k);
        auto v = pgp::verify(bytes(std::string("d")), sig, certs_of(*rev));
        ASSERT_EQ(v.size(), 1u);
        EXPECT_FALSE(v[0].valid);
        EXPECT_EQ(text(v[0].reason), "revoked key");
    }
}

TEST(OpenPgp, TwoRecipientsAndTheWrongKey) {
    auto a = key("A <a@example.org>"), b = key("B <b@example.org>", pgp::key_options::suite::curve448), c = key("C <c@example.org>");
    vector<pgp::certificate> to;
    to.push_back(a.public_certificate());
    to.push_back(b.public_certificate());
    auto m = pgp::encrypt(bytes(std::string("to both")), to);
    ASSERT_TRUE(m);
    EXPECT_EQ(text(pgp::decrypt(*m, keys_of(a))->data), "to both");
    EXPECT_EQ(text(pgp::decrypt(*m, keys_of(b))->data), "to both");
    EXPECT_EQ(pgp::decrypt(*m, keys_of(c)).error().code(), crypto::errc::invalid_key);
    EXPECT_EQ(pgp::encrypt(bytes(std::string("x")), vector<pgp::certificate>()).error().code(), crypto::errc::invalid_key);
    // the file name kept, and none by default
    pgp::encrypt_options o;
    o.file_name = string("notes.txt");
    auto named = pgp::decrypt(*pgp::encrypt(bytes(std::string("n")), certs_of(a.public_certificate()), o), keys_of(a));
    EXPECT_EQ(text(named->file_name), "notes.txt");
    EXPECT_EQ(text(pgp::decrypt(*m, keys_of(a))->file_name), "");
}

TEST(OpenPgp, EveryCutAndEveryByte) {
    auto k = key();
    pgp::encrypt_options o;
    o.armor = false;
    auto m = pgp::encrypt(bytes(std::string("a message to cut")), certs_of(k.public_certificate()), k, o);
    ASSERT_TRUE(m);
    const auto keys = keys_of(k);
    for (size_t n = 0; n < m->size(); ++n) {
        auto cut = pgp::decrypt(span<const byte>(m->data(), n), keys);
        EXPECT_FALSE(cut) << n;
        io::buffer in(span<const byte>(m->data(), n)), out;
        EXPECT_FALSE(pgp::decrypt_stream(in, out, keys)) << n;
    }
    for (size_t i = 0; i < m->size(); ++i) {
        auto changed = *m;
        changed[i] ^= byte(0x40);
        auto r = pgp::decrypt(changed, keys);
        // a change in the session key packet or the encrypted data: refused;
        // nothing changed opens to other data
        EXPECT_TRUE(!r || text(r->data) == "a message to cut") << i;
    }
    // a certificate cut anywhere: an error or a certificate, never a crash
    auto cert = k.public_certificate().to_bytes();
    for (size_t n = 0; n < cert.size(); ++n) {
        (void)pgp::certificate::parse(span<const byte>(cert.data(), n));
    }
    // garbage and empty input
    EXPECT_FALSE(pgp::certificate::parse(slice<const byte>()));
    EXPECT_FALSE(pgp::certificate::parse(bytes(std::string("not a key"))));
    EXPECT_FALSE(pgp::secret_key::parse(slice<const byte>()));
    EXPECT_FALSE(pgp::decrypt(slice<const byte>(), keys));
    EXPECT_FALSE(pgp::decrypt_with_password(slice<const byte>(), bytes(std::string("p"))));
    EXPECT_TRUE(signed_message(slice<const byte>(), certs_of(k.public_certificate()))[0].reason.size() > 0);
}

TEST(OpenPgp, TheLegacyRefusals) {
    auto k = key();
    // SED (tag 9): data without integrity
    std::vector<uint8_t> sed = {0xc9, 0x05, 1, 2, 3, 4, 5};
    for (const auto& m : {sed, std::vector<uint8_t>{0xc1, 0x0a, 3, 1, 2, 3, 4, 5, 6, 7, 8, 25, 0xc9, 0x02, 1, 2}}) {
        auto r = pgp::decrypt(bytes(m), keys_of(k));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), crypto::errc::unsupported);
        EXPECT_NE(std::string(r.error().message().as_string_view()).find("SED"), std::string::npos);
        io::buffer in(bytes(m)), out;
        auto rs = pgp::decrypt_stream(in, out, keys_of(k));
        ASSERT_FALSE(rs);
    }
    // a v3 signature: reported, never valid
    std::vector<uint8_t> v3sig = {0xc2, 0x13, 3, 5, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 27, 8, 0, 0};
    auto v = pgp::verify(bytes(std::string("x")), bytes(v3sig), certs_of(k.public_certificate()));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_FALSE(v[0].valid);
    EXPECT_EQ(text(v[0].reason), "v3 signature");
    // a v3 key: unsupported
    std::vector<uint8_t> v3key = {0xc6, 0x08, 3, 0, 0, 0, 0, 0, 0, 1};
    EXPECT_EQ(pgp::certificate::parse(bytes(v3key)).error().code(), crypto::errc::unsupported);
    // a partial length under 512 bytes: refused
    std::vector<uint8_t> small_part = {0xcb, 0xe1, 'b', 0, 0x00};
    EXPECT_EQ(pgp::certificate::parse(bytes(small_part)).error().code(), crypto::errc::malformed);
}

TEST(OpenPgp, ArmorWithAndWithoutCrc) {
    auto k = key();
    auto m = pgp::encrypt(bytes(std::string("armored")), certs_of(k.public_certificate()));
    ASSERT_TRUE(m);
    std::string t = text(*m);
    EXPECT_EQ(t.find("\n="), std::string::npos);   // no CRC written
    // a CRC line (any: not checked, §6.1), a Comment header, CRLF line endings
    auto end = t.find("-----END");
    std::string with = t.substr(0, end) + "=AAAA\n" + t.substr(end);
    with.insert(with.find('\n') + 1, "Comment: hello\n");
    std::string crlf;
    for (char c : with) {
        if (c == '\n') {
            crlf += '\r';
        }
        crlf += c;
    }
    for (const auto& variant : {with, crlf}) {
        auto d = pgp::decrypt(bytes(variant), keys_of(k));
        ASSERT_TRUE(d) << d.error().message().as_string_view();
        EXPECT_EQ(text(d->data), "armored");
        io::buffer in(bytes(variant)), out;
        ASSERT_TRUE(pgp::decrypt_stream(in, out, keys_of(k)));
        EXPECT_EQ(out_of(out), "armored");
    }
}

TEST(OpenPgp, CleartextDashEscaping) {
    auto k = key();
    const std::string doc = "-----BEGIN not armor\n- a dash\nplain   \n\nlast";
    pgp::sign_options o;
    o.as = pgp::sign_options::form::cleartext;
    auto c = pgp::sign(bytes(doc), k, o);
    const std::string t = text(c);
    EXPECT_NE(t.find("- -----BEGIN not armor"), std::string::npos) << t;
    EXPECT_NE(t.find("- - a dash"), std::string::npos) << t;
    auto v = signed_message(c, certs_of(k.public_certificate()));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(v[0].valid) << text(v[0].reason);
    // the text given back is what is signed: dash-escapes undone, line-end
    // white space dropped, lines joined by CRLF
    auto m = pgp::verify_message(c, certs_of(k.public_certificate()));
    ASSERT_TRUE(m);
    EXPECT_EQ(text(m->data), "-----BEGIN not armor\r\n- a dash\r\nplain\r\n\r\nlast");
    // the text changed (a word, not trailing white space): not valid
    std::string changed = t;
    changed.replace(changed.find("plain"), 5, "plane");
    auto w = signed_message(bytes(changed), certs_of(k.public_certificate()));
    ASSERT_EQ(w.size(), 1u);
    EXPECT_FALSE(w[0].valid);
    // lines ending in CRs (a lone CR inside a line kept): the same both ways
    const std::string crs = "a\r\r\r\nb\rc\r\n\r\n";
    auto cr = pgp::sign(bytes(crs), k, o);
    auto vcr = signed_message(cr, certs_of(k.public_certificate()));
    ASSERT_EQ(vcr.size(), 1u);
    EXPECT_TRUE(vcr[0].valid) << text(vcr[0].reason);
    // trailing white space is not signed (§7.2)
    std::string spaced = t;
    spaced.replace(spaced.find("plain   "), 8, "plain");
    auto x = signed_message(bytes(spaced), certs_of(k.public_certificate()));
    ASSERT_EQ(x.size(), 1u);
    EXPECT_TRUE(x[0].valid);
}

TEST(OpenPgp, KeyringOfManyCertificates) {
    std::string ring;
    std::vector<std::string> fps;
    for (int i = 0; i < 5; ++i) {
        auto c = key().public_certificate();
        fps.push_back(text(c.fingerprint()));
        ring += text(c.to_bytes());
    }
    auto all = pgp::certificate::parse_all(bytes(ring));
    ASSERT_TRUE(all);
    ASSERT_EQ(all->size(), 5u);
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(text((*all)[size_t(i)].fingerprint()), fps[size_t(i)]);
    }
    EXPECT_EQ(pgp::certificate::parse(bytes(ring)).error().code(), crypto::errc::malformed);   // more than one
}

TEST(OpenPgp, KeyringMemoryPerCertificate) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    const std::string one = text(key().public_certificate().to_bytes());
    // the managed part (tests_crypto has an operator new of its own, so the
    // meter counts only managed memory here): a handle and its state's
    // object per certificate, the result's vector doubling, and since DESIGN
    // 920 the state's own containers too: the primary key's and the
    // subkey's body (their fingerprints in place, their material read
    // from the body), the user ID, each signature's packet, the vectors
    // of the subkeys, the user IDs and the signatures, each in a block of
    // its size class: 12 blocks, the state among them, 1628.5 B measured a
    // certificate of an Ed25519 key, an X25519 subkey and a user ID; the
    // bound a quarter above it
    EXPECT_MEMORY_LINEAR([&](size_t n) {
                             std::string r;
                             for (size_t i = 0; i < n; ++i) {
                                 r += one;
                             }
                             return r;
                         },
                         [](const std::string& r) { return pgp::certificate::parse_all(bytes(r))->size(); },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 2048, .allocated_per_unit = 2048,
                                                   .which = memory_linearity::memory::managed});
}

// A certificate keeps its packets in managed memory (DESIGN 920), so that a
// certificate let go of is counted by the collector's trigger until its
// sweep: the plain memory a certificate of an Ed25519 key, an X25519 subkey
// and a user ID keeps, held (on the base, 89c774d75, its keys' material,
// packets, user IDs and subkeys std containers: 1 296 B, and 1 424 B a
// secret key), and a secret key's, whose
// plain bytes are its secrets' alone, in storage their holder zeroes (RULES
// 3.17: measured 128 B, the two keys' secret parts)
TEST(OpenPgp, ACertificateKeepsItsPacketsInManagedMemory) {
    const std::string one = text(key().public_certificate().to_bytes());
    EXPECT_LT(plain_bytes_per_object("certificate", 50, [&](size_t) { return pgp::certificate::parse(bytes(one)).value(); }), 64.0);
    pgp::secret_key k = key("Sec <sec@example.org>");
    const std::string armored = text(k.to_armor());
    EXPECT_LT(plain_bytes_per_object("secret key", 20, [&](size_t) { return pgp::secret_key::parse(bytes(armored)).value(); }), 256.0);
}

namespace {
    // A writer that keeps the size of each write: where a stream's writes
    // end in what it writes
    struct WriteSizes {
    public:
        using families = sgcl::families<io::family::writer>;

        std::vector<size_t> sizes;
        std::string bytes;   // plain: a test's

        expected<size_t, io::error> write(span<const byte> d) {
            sizes.push_back(d.size());
            bytes.append(reinterpret_cast<const char*>(d.data()), d.size());
            return d.size();
        }
    };

    // A writer that takes `limit` bytes and then fails for good: the write
    // that would pass the limit keeps the bytes up to it and returns an
    // error that counts them (op "cut out"); every write after it is
    // counted and fails
    struct CutOut {
    public:
        using families = sgcl::families<io::family::writer>;

        explicit CutOut(size_t limit) noexcept
        : limit(limit) {
        }

        size_t limit;
        bool failed = false;
        size_t writes_after = 0;
        std::string taken;   // plain: a test's

        expected<size_t, io::error> write(span<const byte> d) {
            if (failed) {
                ++writes_after;
                return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), string("cut out")));
            }
            const size_t k = std::min(d.size(), limit - taken.size());
            taken.append(reinterpret_cast<const char*>(d.data()), k);
            if (k < d.size()) {
                failed = true;
                return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), string("cut out"), string(), k));
            }
            return d.size();
        }
    };

    // Where to cut a stream whose writes had these sizes: at the end of
    // each write, one byte before and after it, and inside each (its
    // middle): every chunk's boundary and the inside of a chunk. A stream
    // of many writes (armor) is cut at every write's end among its first and
    // last eight, and at a sample of the rest
    std::vector<size_t> cuts_of(const std::vector<size_t>& sizes) {
        std::vector<size_t> ends;
        size_t at = 0;
        for (size_t s : sizes) {
            ends.push_back(at + s);
            at += s;
        }
        std::vector<size_t> out = {0, 1};
        for (size_t i = 0; i < ends.size(); ++i) {
            if (ends.size() > 40 && i >= 8 && i + 8 < ends.size() && i % (ends.size() / 16) != 0) {
                continue;
            }
            const size_t begin = i == 0 ? 0 : ends[i - 1];
            for (size_t c : {ends[i] - 1, ends[i], ends[i] + 1, begin + sizes[i] / 2}) {
                if (c < at) {
                    out.push_back(c);
                }
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }
}

// encrypt_stream over an out that fails after its first bytes, cut at every
// chunk's boundary, beside it and inside a chunk, binary and armored: the
// call returns out's error, the first one, and writes nothing after it;
// what lies in out is no message, to decrypt and decrypt_stream here and to
// sq ("What out has is a whole message only when the call succeeds",
// openpgp-encrypt_stream.md; the last chunk and the final tag of SEIPD v2,
// RFC 9580 5.13.2, are what a cut stream lacks)
TEST(OpenPgp, AStreamWhoseOutFailsLeavesNoMessage) {
#if defined(_WIN32)
    GTEST_SKIP() << "sq runs through tests/common/capped_run.h, POSIX only";
#else
    auto k = key();
    const std::string data = mixed(3 * 65536 + 1000, 1597);
    std::unique_ptr<Sq> sq;
    if (have_sq()) {
        sq = std::make_unique<Sq>();
        sq->put("key.asc", text(k.to_armor()));
    }
    size_t cuts = 0, sq_runs = 0, dropped = 0;
    for (bool armor : {false, true}) {
        pgp::encrypt_options o;
        o.armor = armor;
        sgcl::tracked_ptr<WriteSizes> sizes = make_tracked<WriteSizes>();
        {
            io::buffer in(bytes(data));
            ASSERT_TRUE(pgp::encrypt_stream(in, io::writer(sizes), certs_of(k.public_certificate()), o));
        }
        for (size_t c : cuts_of(sizes->sizes)) {
            sgcl::tracked_ptr<CutOut> out = make_tracked<CutOut>(c);
            io::buffer in(bytes(data));
            auto r = pgp::encrypt_stream(in, io::writer(out), certs_of(k.public_certificate()), o);
            ASSERT_FALSE(r) << c;
            EXPECT_EQ(r.error().code(), std::make_error_code(std::errc::broken_pipe)) << c;
            EXPECT_EQ(text(r.error().op()), "cut out") << c << ": not out's error";
            EXPECT_EQ(out->writes_after, 0u) << c << ": written after the first error";
            ASSERT_EQ(out->taken.size(), c);
            ++cuts;
            const std::string where = std::to_string(c) + " of " + std::to_string(sizes->bytes.size()) + (armor ? " armored" : "") +
                                      ", the whole stream's last 200 bytes:\n" + sizes->bytes.substr(sizes->bytes.size() - std::min<size_t>(200, sizes->bytes.size()));
            // the armor whole but the line feed after its tail line: the
            // message is all there, and every reader takes it (sq too)
            const bool only_the_last_feed = armor && c + 1 == sizes->bytes.size();
            auto whole = pgp::decrypt(bytes(out->taken), keys_of(k));
            EXPECT_EQ(bool(whole), only_the_last_feed) << where;
            io::buffer min(bytes(out->taken)), mout;
            auto streamed = pgp::decrypt_stream(min, mout, keys_of(k));
            EXPECT_EQ(bool(streamed), only_the_last_feed) << where << "\ndecrypt_stream wrote " << mout.size() << " bytes of " << data.size()
                                                         << (out_of(mout) == data ? ", the data whole" : ", not the data");
            if (only_the_last_feed) {
                EXPECT_TRUE(out_of(mout) == data);
            }
            if (sq) {
                sq->put("cut.pgp", out->taken);
                auto d = sgcl_test::run_capped("sq --home='" + sq->path("home").string() + "' --cert-store=none --key-store=none --overwrite "
                                                   "decrypt --recipient-file key.asc --output cut.out cut.pgp",
                                               60, {.dir = sq->dir.path(), .merge_err = true});
                ++sq_runs;
                if (d.capped) {
                    ++dropped;
                    continue;
                }
                EXPECT_EQ(d.status == 0, only_the_last_feed) << c << (armor ? " armored" : "") << ": sq's verdict\n" << d.out;
            }
        }
    }
    std::printf("[ cut encrypt_stream ] %zu cuts, %zu read by sq, %zu dropped queries\n", cuts, sq_runs, dropped);
    EXPECT_EQ(dropped, 0u) << "sq past its cap of 60 s";
#endif
}

// decrypt_stream reads the armor to its tail line as decrypt does (RFC 9580
// 6.2: the armor ends with its tail line; a CRC line, 6.1, comes before it):
// a message whose tail line is missing, cut, or not right after the CRC line
// is refused by both, with decrypt's reason; the tail line without the line
// feed after it is taken by both. encrypt_stream writes no CRC line (RFC
// 9580 6.1: an armored message of a v2 SEIPD packet "MUST NOT contain a
// CRC24 footer"); the cases with one put it in, as an older writer does
TEST(OpenPgp, DecryptStreamRequiresTheTailLine) {
    auto k = key();
    const std::string data = mixed(70000, 1597);
    pgp::encrypt_options o;
    o.armor = true;
    io::buffer in(bytes(data)), out;
    ASSERT_TRUE(pgp::encrypt_stream(in, out, certs_of(k.public_certificate()), o));
    const std::string whole = out_of(out);
    const std::string tail = "-----END PGP MESSAGE-----\n";
    ASSERT_TRUE(whole.ends_with(tail)) << whole.substr(whole.size() - 60);
    const std::string body = whole.substr(0, whole.size() - tail.size());   // to the last data line's feed
    struct Case {
        std::string text;
        bool taken;
    };
    const Case cases[] = {
        {whole, true},
        {whole.substr(0, whole.size() - 1), true},                // no line feed after the tail line
        {whole.substr(0, whole.size() - 1) + "\r\n", true},       // a CR before it
        {body, false},                                              // no tail line
        {body.substr(0, body.size() - 1), false},                   // nor the feed before it
        {body + "-----END PGP", false},                             // the tail line cut
        {body + "\n" + tail, true},                                 // an empty line before it: no data
        {body + "=AAAA\n" + tail, true},                            // a CRC line before it, not checked
        {body + "=AAAA\n", false},                                  // a CRC line and no tail line
        {body + "=AAAA\n\n" + tail, false},                         // a line between the CRC line and the tail line
        {body + "=AAAA\nxyz\n" + tail, false},
    };
    for (const Case& c : cases) {
        const std::string where = c.text.substr(c.text.size() > 80 ? c.text.size() - 80 : 0);
        auto d = pgp::decrypt(bytes(c.text), keys_of(k));
        io::buffer min(bytes(c.text)), mout;
        auto s = pgp::decrypt_stream(min, mout, keys_of(k));
        EXPECT_EQ(bool(d), c.taken) << where;
        EXPECT_EQ(bool(s), c.taken) << where;
        if (c.taken) {
            EXPECT_TRUE(out_of(mout) == data) << where;
        } else if (!d && !s) {
            EXPECT_EQ(std::string(d.error().message().as_string_view()).find("armor without its end line") != std::string::npos,
                      std::string(s.error().message().as_string_view()).find("armor without its end line") != std::string::npos)
                << where << "\ndecrypt: " << d.error().message().as_string_view() << "\ndecrypt_stream: " << s.error().message().as_string_view();
        }
    }
}

namespace {
    // An armored message of encrypt_stream without its tail line, and the
    // data: its last data line ends with the base64 padding "==" (padded) or
    // with no padding at all, the data's size chosen so
    struct Armored {
        std::string body;
        std::string data;
    };

    Armored armored_body(const pgp::secret_key& k, bool padded = true) {
        for (size_t n = 70000; n < 70006; ++n) {
            Armored p;
            p.data = mixed(n, 1597);
            pgp::encrypt_options o;
            o.armor = true;
            io::buffer in(bytes(p.data)), out;
            EXPECT_TRUE(pgp::encrypt_stream(in, out, certs_of(k.public_certificate()), o));
            const std::string whole = out_of(out);
            const std::string tail = "-----END PGP MESSAGE-----\n";
            EXPECT_TRUE(whole.ends_with(tail));
            p.body = whole.substr(0, whole.size() - tail.size());
            if (padded ? p.body.ends_with("==\n") : !p.body.ends_with("=\n")) {
                return p;
            }
        }
        ADD_FAILURE() << "no size of 70000 to 70005 bytes gave a " << (padded ? "padded" : "unpadded") << " last line";
        return {};
    }
}

// decrypt and decrypt_stream over 25 forms of an armor's end (the review of
// package 1597, its probe's 24 and another label after a CRC line) and two
// of its head, on a body whose last group is padded and on one with no
// padding, held equal on each but two:
// both take the message, with its data whole, or both refuse it. The
// verdicts from RFC 9580 6 (on disk): the base64 is wrapped in lines and "an
// OpenPGP implementation MUST ignore all whitespace" (so blank lines, a line
// of spaces and white space after a line carry nothing; lines end in LF or
// CR LF); 6.1, the checksum "MUST appear on the next line after the
// base64-encoded data", '=' and four characters (a line of five '=' reads
// as one), the tail after it; 6.2.1 and 6.2.3, the tail line is the header
// line with END for BEGIN (another label, a line cut after its prefix or
// one without its dashes is no tail line: the review's finding 1), "MUST
// start at the beginning of a line" (a tail with a leading space is none),
// and what follows the armor is not read. After the data's padding comes
// nothing but a CRC line or the tail line: base64 after it ("AAAA", the
// form on which the two differed) is data that is not base64 (RFC 4648 3.3:
// padding ends the data). The head: a header line without its dashes is
// none; white space before it is skipped, as both entries tell armor from
// binary data by the first characters that are not white space. One form
// is marked `agree` alone: a CRC line of three characters, which both
// refuse as data that is not base64 while 6.1 says an implementation "MUST
// NOT reject an OpenPGP object when the CRC24 footer is ... malformed" (the
// review's O7, on the later list). Two forms are apart on the body without
// padding, an older difference on the coordinator's later list: after the
// message's packets a base64 group "AAAA" or a line of four '=', which
// decrypt refuses, while the stream reads on to the tail line and drops what
// decodes there; asserted as they stand, so that a cure shows
TEST(OpenPgp, DecryptAndDecryptStreamTakeTheSameArmorEndings) {
    auto k = key();
    auto check = [&](bool padded) {
        const Armored p = armored_body(k, padded);
        ASSERT_FALSE(p.body.empty());
        const std::string tail = "-----END PGP MESSAGE-----\n";
        const std::string whole = p.body + tail;
        std::string crlf;
        for (char ch : whole) {
            if (ch == '\n') {
                crlf += '\r';
            }
            crlf += ch;
        }
        // apart: on the body without padding decrypt refuses and the stream
        // takes the message, the older difference named above
        enum Verdict { taken, refused, agree, apart };
        struct Case {
            const char* name;
            std::string text;
            Verdict v;
        };
        const Case cases[] = {
            {"whole", whole, taken},
            {"CRLF everywhere", crlf, taken},
            {"tail with trailing spaces and tab", p.body + "-----END PGP MESSAGE----- \t\n", taken},
            {"text after the tail line", whole + "garbage after\n", taken},
            {"tail label of another kind", p.body + "-----END PGP SIGNATURE-----\n", refused},
            {"tail cut after its prefix", p.body + "-----END PGP M", refused},
            {"tail without its dashes", p.body + "-----END PGP MESSAGE\n", refused},
            {"tail label of another kind after a CRC line", p.body + "=AAAA\n-----END PGP SIGNATURE-----\n", refused},
            {"tail with a leading space", p.body + " -----END PGP MESSAGE-----\n", refused},
            {"two blank lines before the tail", p.body + "\n\n" + tail, taken},
            {"a blank line with spaces before the tail", p.body + "   \n" + tail, taken},
            {"CRC, then the tail", p.body + "=AAAA\n" + tail, taken},
            {"CRC with trailing space", p.body + "=AAAA \n" + tail, taken},
            {"CRC with a leading space", p.body + " =AAAA\n" + tail, refused},
            {"blank line, CRC, tail", p.body + "\n=AAAA\n" + tail, taken},
            {"CRC, blank line, tail", p.body + "=AAAA\n\n" + tail, refused},
            {"CRC of 3 characters", p.body + "=AAA\n" + tail, agree},
            {"a base64 group after the data", p.body + "AAAA\n" + tail, padded ? refused : apart},
            {"a line of four = after the data", p.body + "====\n" + tail, padded ? refused : apart},
            {"a line of five = after the data", p.body + "=====\n" + tail, taken},
            {"a line of a dash after the data", p.body + "-\n" + tail, refused},
            {"a header-like line after the data", p.body + "Comment: x\n" + tail, refused},
            {"a second armor after the tail", whole + whole, taken},
            {"no tail", p.body, refused},
            {"two tails", p.body + tail + tail, taken},
            {"head line after spaces and a tab", " \t " + whole, taken},
            {"head line without its dashes", "-----BEGIN PGP MESSAGE\n" + whole.substr(whole.find('\n') + 1), refused},
        };
        size_t aside = 0;
        for (const Case& c : cases) {
            auto d = pgp::decrypt(bytes(c.text), keys_of(k));
            io::buffer min(bytes(c.text)), mout;
            auto s = pgp::decrypt_stream(min, mout, keys_of(k));
            const std::string why = std::string(padded ? "padded body: " : "unpadded body: ") + c.name + (d ? "" : "\ndecrypt: " + std::string(d.error().message().as_string_view())) +
                                    (s ? "" : "\ndecrypt_stream: " + std::string(s.error().message().as_string_view()));
            if (c.v == apart) {
                EXPECT_FALSE(d) << why;
                EXPECT_TRUE(s) << why;
                ++aside;
                continue;
            }
            EXPECT_EQ(bool(d), bool(s)) << why;
            if (c.v != agree) {
                EXPECT_EQ(bool(d), c.v == taken) << why;
                EXPECT_EQ(bool(s), c.v == taken) << why;
            }
            if (d) {
                EXPECT_TRUE(text(d->data) == p.data) << why;
            }
            if (s) {
                EXPECT_TRUE(out_of(mout) == p.data) << why;
            }
        }
        EXPECT_EQ(aside, padded ? 0u : 2u);
        // The padding inside the data: a padded group, then more data lines,
        // refused by both (RFC 4648 3.3)
        const size_t second = p.body.find('\n', p.body.find("\n\n") + 2) + 1;   // after the first data line
        ASSERT_NE(second, std::string::npos);
        const std::string inside = p.body.substr(0, second) + "AA==\n" + p.body.substr(second) + tail;
        auto d = pgp::decrypt(bytes(inside), keys_of(k));
        io::buffer min(bytes(inside)), mout;
        auto s = pgp::decrypt_stream(min, mout, keys_of(k));
        EXPECT_FALSE(d);
        EXPECT_FALSE(s);
    };
    check(true);
    check(false);
}

namespace {
    // A text handed out `step` bytes a read (the last read fewer)
    struct Chunked {
    public:
        using families = sgcl::families<io::family::reader>;

        Chunked(const std::string& text, size_t step)
        : text(text), step(step) {
        }

        std::string text;   // plain: a test's
        size_t step;
        size_t at = 0;

        expected<size_t, io::error> read(span<byte> b) {
            const size_t n = std::min({b.size(), step, text.size() - at});
            std::copy_n(reinterpret_cast<const byte*>(text.data()) + at, n, b.data());
            at += n;
            return n;
        }
    };
}

// decrypt_stream decodes a run of base64 whole groups at a time straight into
// its output, the characters of a group a read's end cuts carried to the
// next read: the streamed data is held equal to the message's data, which
// decrypt (the text in one piece) gives too, over reads of every length 1 to
// 9 (a group cut at each of its places), around a line's 65 characters,
// around the 16 KiB block the stream reads, and of the whole text; on the
// armor as encrypt_stream writes it, with CR LF, with a space after every
// fifth character of a data line (RFC 9580 6: white space MUST be ignored)
// and with the data in one line; for a body whose last group is padded and
// for one with no padding
TEST(OpenPgp, DecryptStreamTakesEveryChunking) {
    auto k = key();
    auto check = [&](bool padded) {
        const Armored p = armored_body(k, padded);
        ASSERT_FALSE(p.body.empty());
        const auto keys = keys_of(k);
        const std::string tail = "-----END PGP MESSAGE-----\n";
        const size_t data_at = p.body.find("\n\n");
        ASSERT_NE(data_at, std::string::npos);
        const std::string head = p.body.substr(0, data_at + 2), lines = p.body.substr(data_at + 2);
        std::string crlf, spaced = head, one = head;
        for (char ch : p.body + tail) {
            if (ch == '\n') {
                crlf += '\r';
            }
            crlf += ch;
        }
        for (size_t at = 0, end; (end = lines.find('\n', at)) != std::string::npos; at = end + 1) {
            const std::string l = lines.substr(at, end - at);
            for (size_t i = 0; i < l.size(); ++i) {
                if (i != 0 && i % 5 == 0 && l.find('=') == std::string::npos) {
                    spaced += ' ';
                }
                spaced += l[i];
            }
            spaced += '\n';
            one += !l.empty() && l[0] == '=' ? "\n" + l : l;   // a CRC line stays on its own
        }
        spaced += tail;
        one += "\n" + tail;
        size_t forms = 0;
        for (const std::string& armor : {p.body + tail, crlf, spaced, one}) {
            auto whole = pgp::decrypt(bytes(armor), keys);
            ASSERT_TRUE(whole) << padded << " " << forms << " " << whole.error().message().as_string_view();
            EXPECT_TRUE(text(whole->data) == p.data) << padded << " " << forms;
            std::vector<size_t> steps = {1, 2, 3, 4, 5, 6, 7, 8, 9, 63, 64, 65, 66, 67, 16383, 16384, 16385, armor.size()};
            for (size_t step : steps) {
                auto r = sgcl::tracked_ptr<Chunked>(make_tracked<Chunked>(armor, step));
                io::buffer out;
                auto s = pgp::decrypt_stream(io::reader(r), out, keys);
                ASSERT_TRUE(s) << padded << " " << forms << " " << step << " " << s.error().message().as_string_view();
                EXPECT_TRUE(out_of(out) == p.data) << padded << " " << forms << " " << step;
            }
            ++forms;
        }
        EXPECT_EQ(forms, 4u);
    };
    check(true);
    check(false);
}

namespace {
    // An armored message's body, then a line of `size` bytes that starts
    // with `first` (no base64 character), then the tail line: made as it is
    // read, never held whole (the review of package 1597, D2)
    struct LongLine {
    public:
        using families = sgcl::families<io::family::reader>;

        LongLine(const std::string& head, char first, size_t size)
        : head(head), first(first), size(size) {
        }

        std::string head;   // plain: a test's
        char first;
        size_t size;
        size_t at = 0;
        std::string tail = "\n-----END PGP MESSAGE-----\n";   // plain: a test's

        expected<size_t, io::error> read(span<byte> b) {
            size_t n = 0;
            const size_t total = head.size() + size + tail.size();
            while (n < b.size() && at < total) {
                char c;
                if (at < head.size()) {
                    c = head[at];
                } else if (at < head.size() + size) {
                    c = at == head.size() ? first : 'A';
                } else {
                    c = tail[at - head.size() - size];
                }
                b[n++] = byte(c);
                ++at;
            }
            return n;
        }
    };
}

// decrypt_stream holds one block of the armor, whatever a line's length: a
// line after the message's data (armor_end reads it) that does not go
// straight through as base64 is refused past 4 KiB, never held whole. Units
// of 16 KiB of the line, 1 MiB against 4 MiB: the unmanaged bytes a unit
// adds to the call's peak and to what it allocates, through own_new_probe
// (this program replaces operator new), in every build; managed memory
// through EXPECT_MEMORY_LINEAR in Debug, where the engine counts it. The
// bound: 64 bytes a unit (none is expected). Before the bound the line was
// held whole, more than a byte per byte of it (the review's probe: a line of
// 256 MiB took the peak from 19 MB to 672 MB). A line of white space and
// base64 (first ' ') goes straight through, never held, and is refused at
// its end as data after the message's padding
TEST(OpenPgp, DecryptStreamHoldsNoLongArmorLine) {
    auto k = key();
    const Armored p = armored_body(k);
    ASSERT_FALSE(p.body.empty());
    const auto keys = keys_of(k);
    auto gen_of = [&](char first) {
        return [&p, first](size_t units) {
            return sgcl::tracked_ptr<LongLine>(make_tracked<LongLine>(p.body, first, units * 16 * 1024));
        };
    };
    auto f = [&](const sgcl::tracked_ptr<LongLine>& r) {
        r->at = 0;
        auto s = pgp::decrypt_stream(io::reader(r), io::discard, keys);
        EXPECT_FALSE(s) << r->first;
        if (!s) {
            EXPECT_EQ(s.error().code(), make_error_code(crypto::errc::malformed)) << r->first;
        }
    };
    for (char first : {'=', '!', ' '}) {
        auto gen = gen_of(first);
        auto measure = [&](size_t units) {
            const auto input = gen(units);
            f(input);
            own_new_probe::meter m;
            f(input);
            m.stop();
            return std::pair<double, double>(double(m.peak_bytes()), double(m.allocated_bytes()));
        };
        const auto at_n = measure(64), at_4n = measure(256);
        const double peak = (at_4n.first - at_n.first) / (3 * 64.0), allocated = (at_4n.second - at_n.second) / (3 * 64.0);
        std::printf("[ long armor line '%c' ] per 16 KiB of the line: peak %.1f B, allocated %.1f B\n", first, peak, allocated);
        EXPECT_LE(peak, 64.0) << first << ": unmanaged peak bytes a unit";
        EXPECT_LE(allocated, 64.0) << first << ": unmanaged bytes allocated a unit";
    }
    for (char first : {'=', '!', ' '}) {   // skipped in Release, where managed memory is not counted
        EXPECT_MEMORY_LINEAR(gen_of(first), f, memory_linearity::Options{.n = 64, .peak_per_unit = 64, .allocated_per_unit = 64, .repeats = 2,
                                                                         .which = memory_linearity::memory::managed});
    }
}
