//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The parts of crypto::openpgp no program on the machine writes: EAX (RFC
// 9580 lets a reader have it; sq writes OCB) against Wycheproof's
// aes_eax_test.json with 16-byte nonces, the size OpenPGP uses; and a
// SEIPD v1 message with a v3 PKESK to a v4 ECDH key on Curve25519Legacy
// (what GnuPG writes; gpg is not on this machine), built here from RFC
// 9580's text with OpenSSL's primitives (X25519, SHA-256, AES key wrap,
// AES-256-CFB, SHA-1) to the key sq made, then read by the library, whole
// and as a stream, and refused with one bit changed.
#include <sgcl/crypto.h>
#include <sgcl/compress.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <src/crypto/openpgp/pgp.h>
#include <tests/common/temp_dir.h>

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace sgcl;
namespace pgp = sgcl::crypto::openpgp;
using u8 = uint8_t;

namespace {
    std::vector<u8> unhex(const std::string& s) {
        std::vector<u8> out(s.size() / 2);
        for (size_t i = 0; i < out.size(); ++i) {
            out[i] = u8(std::stoi(s.substr(2 * i, 2), nullptr, 16));
        }
        return out;
    }

    std::string field(const encoding::json& j, const char* k) {
        return std::string(j[string(k)].as_string().as_string_view());
    }
}

TEST(OpenPgpLegacy, EaxAgainstWycheproof) {
    const char* home = std::getenv("HOME");
    std::ifstream in(std::filesystem::path(home ? home : "") / "Programming/oracles/wycheproof/testvectors_v1/aes_eax_test.json");
    if (!in) {
        GTEST_SKIP() << "aes_eax_test.json not on disk";
    }
    std::string t((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto doc = encoding::json::parse(string(t));
    ASSERT_TRUE(doc);
    size_t checked = 0;
    for (const auto& g : (*doc)["testGroups"].elements()) {
        if (g["ivSize"].as_int(0) != 128 || g["tagSize"].as_int(0) != 128) {
            continue;   // OpenPGP's EAX: a nonce of 16 bytes, a tag of 16
        }
        for (const auto& c : g["tests"].elements()) {
            auto key = unhex(field(c, "key")), iv = unhex(field(c, "iv")), aad = unhex(field(c, "aad")), msg = unhex(field(c, "msg"));
            auto ct = unhex(field(c, "ct")), tag = unhex(field(c, "tag"));
            const u8 cipher = key.size() == 16 ? 7 : key.size() == 24 ? 8 : 9;
            std::vector<u8> sealed = ct;
            sealed.insert(sealed.end(), tag.begin(), tag.end());
            std::vector<u8> out(msg.size() + 1);
            const bool ok = pgp::detail::aead_open(cipher, 1, key.data(), iv.data(), aad.data(), aad.size(), sealed.data(), sealed.size(), out.data());
            const bool valid = field(c, "result") == "valid";
            EXPECT_EQ(ok, valid) << field(c, "tcId");
            if (ok && valid) {
                out.resize(msg.size());
                EXPECT_EQ(out, msg) << field(c, "tcId");
                std::vector<u8> again(msg.size() + 16);
                pgp::detail::aead_seal(cipher, 1, key.data(), iv.data(), aad.data(), aad.size(), msg.data(), msg.size(), again.data());
                EXPECT_EQ(again, sealed) << field(c, "tcId");
            }
            ++checked;
        }
    }
    EXPECT_GT(checked, 30u);
}

namespace {
    std::string sq_run(const std::filesystem::path& dir, const std::string& args) {
        const std::string cmd = "cd '" + dir.string() + "' && sq --home='" + (dir / "home").string() + "' --cert-store=none --key-store=none --overwrite " + args + " 2>&1";
        std::string out;
        FILE* p = ::popen(cmd.c_str(), "r");
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) {
            out.append(buf, n);
        }
        ::pclose(p);
        return out;
    }

    void put_mpi(std::vector<u8>& out, const u8* p, size_t n) {
        while (n && *p == 0) {
            ++p;
            --n;
        }
        size_t bits = n ? 8 * (n - 1) : 0;
        for (u8 top = n ? p[0] : 0; top; top >>= 1) {
            ++bits;
        }
        out.push_back(u8(bits >> 8));
        out.push_back(u8(bits));
        out.insert(out.end(), p, p + n);
    }

    void packet(std::vector<u8>& out, u8 tag, const std::vector<u8>& body) {
        out.push_back(u8(0xc0 | tag));
        out.push_back(255);
        for (int i = 3; i >= 0; --i) {
            out.push_back(u8(body.size() >> (8 * i)));
        }
        out.insert(out.end(), body.begin(), body.end());
    }

    std::vector<u8> digest(const EVP_MD* md, const std::vector<u8>& data) {
        std::vector<u8> d(EVP_MD_size(md));
        unsigned n = 0;
        EVP_Digest(data.data(), data.size(), d.data(), &n, md, nullptr);
        return d;
    }
}

namespace {
    // A SEIPD v1 message with a v3 PKESK to a v4 ECDH key on
    // Curve25519Legacy (RFC 9580 §11.5, §5.13.1), built with OpenSSL's
    // primitives: the session key of the cipher given (7, 8, 9) padded by
    // PKCS #5 to `padded_to` bytes (§11.5: 40 hides the key's size), the
    // message a literal data packet
    std::vector<u8> v1_message(const pgp::detail::Component& sub, u8 cipher, size_t padded_to, const std::string& message) {
        // the ephemeral key and the shared point (OpenSSL's X25519)
        EVP_PKEY* eph = EVP_PKEY_Q_keygen(nullptr, nullptr, "X25519");
        u8 eph_pub[32];
        size_t n = 32;
        EVP_PKEY_get_raw_public_key(eph, eph_pub, &n);
        EVP_PKEY* peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, sub.key.native().data(), 32);
        EVP_PKEY_CTX* dc = EVP_PKEY_CTX_new(eph, nullptr);
        u8 z[32];
        n = 32;
        EVP_PKEY_derive_init(dc);
        EVP_PKEY_derive_set_peer(dc, peer);
        EVP_PKEY_derive(dc, z, &n);
        EVP_PKEY_CTX_free(dc);
        EVP_PKEY_free(peer);
        EVP_PKEY_free(eph);
        // RFC 9580 §11.5 (RFC 6637 §7): KEK = Hash(00000001 || Z || param)
        const EVP_MD* md = sub.key.kdf_hash == 8 ? EVP_sha256() : sub.key.kdf_hash == 9 ? EVP_sha384() : EVP_sha512();
        std::vector<u8> kdf = {0, 0, 0, 1};
        kdf.insert(kdf.end(), z, z + 32);
        kdf.push_back(u8(sub.key.oid().size()));
        kdf.insert(kdf.end(), sub.key.oid().begin(), sub.key.oid().end());
        kdf.insert(kdf.end(), {18, 3, 1, sub.key.kdf_hash, sub.key.kdf_cipher});
        const std::string sender = "Anonymous Sender    ";
        kdf.insert(kdf.end(), sender.begin(), sender.end());
        kdf.insert(kdf.end(), sub.key.fingerprint.begin(), sub.key.fingerprint.end());
        auto kek = digest(md, kdf);
        const size_t kek_size = sub.key.kdf_cipher == 7 ? 16 : sub.key.kdf_cipher == 8 ? 24 : 32;
        kek.resize(kek_size);
        // the session key, its checksum, PKCS #5 padding to padded_to
        const size_t ks = cipher == 7 ? 16 : cipher == 8 ? 24 : 32;
        std::vector<u8> session(ks);
        RAND_bytes(session.data(), int(ks));
        std::vector<u8> m = {cipher};
        m.insert(m.end(), session.begin(), session.end());
        unsigned sum = 0;
        for (u8 b : session) {
            sum += b;
        }
        m.push_back(u8(sum >> 8));
        m.push_back(u8(sum));
        const u8 pad = u8(padded_to - m.size());
        while (m.size() < padded_to) {
            m.push_back(pad);
        }
        std::vector<u8> wrapped(m.size() + 8);
        EVP_CIPHER_CTX* w = EVP_CIPHER_CTX_new();
        EVP_CIPHER_CTX_set_flags(w, EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
        const EVP_CIPHER* kw = kek_size == 16 ? EVP_aes_128_wrap() : kek_size == 24 ? EVP_aes_192_wrap() : EVP_aes_256_wrap();
        int len = 0;
        EVP_EncryptInit_ex(w, kw, nullptr, kek.data(), nullptr);
        EVP_EncryptUpdate(w, wrapped.data(), &len, m.data(), int(m.size()));
        EVP_CIPHER_CTX_free(w);
        // PKESK v3: the key id (the fingerprint's last 8 bytes), ECDH, the point, the wrapped key
        std::vector<u8> pkesk = {3};
        pkesk.insert(pkesk.end(), sub.key.fingerprint.end() - 8, sub.key.fingerprint.end());
        pkesk.push_back(18);
        std::vector<u8> point = {0x40};
        point.insert(point.end(), eph_pub, eph_pub + 32);
        put_mpi(pkesk, point.data(), point.size());
        pkesk.push_back(u8(wrapped.size()));
        pkesk.insert(pkesk.end(), wrapped.begin(), wrapped.end());
        // the plaintext: a random block, its last two bytes again, a literal packet, the MDC
        std::vector<u8> lit = {'b', 0, 0, 0, 0, 0};
        lit.insert(lit.end(), message.begin(), message.end());
        std::vector<u8> plain(16);
        RAND_bytes(plain.data(), 16);
        plain.push_back(plain[14]);
        plain.push_back(plain[15]);
        packet(plain, 11, lit);
        plain.push_back(0xd3);
        plain.push_back(0x14);
        auto mdc = digest(EVP_sha1(), plain);
        plain.insert(plain.end(), mdc.begin(), mdc.end());
        // AES-CFB, a zero IV
        std::vector<u8> ct(plain.size());
        EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
        const u8 iv[16] = {};
        EVP_EncryptInit_ex(c, cipher == 7 ? EVP_aes_128_cfb128() : cipher == 8 ? EVP_aes_192_cfb128() : EVP_aes_256_cfb128(), nullptr, session.data(), iv);
        EVP_EncryptUpdate(c, ct.data(), &len, plain.data(), int(plain.size()));
        EVP_CIPHER_CTX_free(c);
        std::vector<u8> seipd = {1};
        seipd.insert(seipd.end(), ct.begin(), ct.end());
        std::vector<u8> msg;
        packet(msg, 1, pkesk);
        packet(msg, 18, seipd);
        return msg;
    }

    // sq's v4 key of the RFC 4880 profile (an ECDH subkey on Curve25519Legacy)
    struct OldKey {
        sgcl_test::TempDir dir;
        optional<pgp::secret_key> key;
        const pgp::detail::Component* sub = nullptr;

        OldKey() {
            sq_run(dir.path(), "key generate --own-key --name Old --email old@example.org --profile rfc4880 --without-password --output old.key --rev-cert old.rev");
            std::ifstream f(dir.path() / "old.key", std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            auto k = pgp::secret_key::parse(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
            EXPECT_TRUE(k) << k.error().message().as_string_view();
            if (!k) {
                return;
            }
            key.emplace(std::move(*k));
            for (const auto& c : pgp::detail::OpenPgpAccess::state(*key).d.subkeys) {
                if (c.key.algorithm == 18) {
                    sub = &c;
                }
            }
        }
    };

    bool have_sq() {
        return std::system("command -v sq > /dev/null 2>&1") == 0;
    }
}

TEST(OpenPgpLegacy, SeipdV1ToAV4EcdhKey) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    OldKey old;
    ASSERT_TRUE(old.key && old.sub);
    ASSERT_EQ(int(old.sub->key.curve), int(pgp::detail::Curve::curve25519_legacy));
    const std::string message = "read from SEIPD v1";
    const auto msg = v1_message(*old.sub, 9, 40, message);
    vector<pgp::secret_key> keys;
    keys.push_back(old.key->clone());
    const span<const byte> view(reinterpret_cast<const byte*>(msg.data()), msg.size());
    auto d = pgp::decrypt(view, keys);
    ASSERT_TRUE(d) << d.error().message().as_string_view();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(d->data.as_span().data()), d->data.size()), message);
    io::buffer in(view), out;
    auto s = pgp::decrypt_stream(in, out, keys);
    ASSERT_TRUE(s) << s.error().path().as_string_view();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(out.data().data()), out.data().size()), message);
    // one bit of the ciphertext changed: the MDC refuses it
    // the MDC, the literal's end, the random prefix (the SEIPD's last 64
    // bytes: prefix 18, literal 2 + 6 + 18, MDC 22)
    for (size_t at : {msg.size() - 1, msg.size() - 30, msg.size() - 60}) {
        auto bad = msg;
        bad[at] ^= 1;
        const span<const byte> bv(reinterpret_cast<const byte*>(bad.data()), bad.size());
        auto r = pgp::decrypt(bv, keys);
        ASSERT_FALSE(r) << at;
        EXPECT_EQ(r.error().code(), crypto::errc::authentication) << at;
        io::buffer bin(bv), bout;
        EXPECT_FALSE(pgp::decrypt_stream(bin, bout, keys)) << at;
    }
}

// §11.5: the session key padded to 40 bytes whatever the cipher (21 bytes of
// padding for AES-128, 13 for AES-192), read as any PKCS #5 padding
TEST(OpenPgpLegacy, EcdhPaddingThatHidesTheKeySize) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    OldKey old;
    ASSERT_TRUE(old.key && old.sub);
    vector<pgp::secret_key> keys;
    keys.push_back(old.key->clone());
    for (u8 cipher : {u8(7), u8(8), u8(9)}) {
        const auto msg = v1_message(*old.sub, cipher, 40, "padded to 40");
        auto d = pgp::decrypt(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size()), keys);
        ASSERT_TRUE(d) << int(cipher) << ": " << d.error().message().as_string_view();   // before: refused (padding above 8)
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(d->data.as_span().data()), d->data.size()), "padded to 40");
    }
}

// RFC 9580 §13.7: a SEIPD v1 stream releases nothing before its MDC is
// checked: a bit flipped deep in a message of 200 000 bytes leaves the
// output empty
TEST(OpenPgpLegacy, SeipdV1StreamReleasesNothingBeforeTheMdc) {
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    OldKey old;
    ASSERT_TRUE(old.key && old.sub);
    vector<pgp::secret_key> keys;
    keys.push_back(old.key->clone());
    const std::string message(200000, 'm');
    auto msg = v1_message(*old.sub, 9, 40, message);
    {
        io::buffer in(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size())), out;
        ASSERT_TRUE(pgp::decrypt_stream(in, out, keys));
        EXPECT_EQ(out.data().size(), message.size());
    }
    msg[msg.size() - 50000] ^= 1;
    io::buffer in(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size())), out;
    auto r = pgp::decrypt_stream(in, out, keys);
    ASSERT_FALSE(r);
    EXPECT_EQ(out.data().size(), 0u);   // before: 196 578 bytes written, the changed one among them
}
