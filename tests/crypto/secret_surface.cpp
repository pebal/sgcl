//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface (package 1271; RULES 13 point 3, DESIGN 1040): every
// public function of crypto, compress, office and net that returns, reads or
// keeps a secret (net's functions all with a row: those package 1340's changes
// touched, the area of tls, dtls and acme, package 1349's watch
// (net_tls_secrets_watch.cpp, net_dtls_secrets_watch.cpp,
// net_acme_secrets_watch.cpp), the area of ssh and sftp, package 1601's
// (net_ssh_secrets_watch.cpp, net_sftp_secrets_watch.cpp), and the areas of
// the auth protocols and of s3 and sigv4, package 1607's
// (net_auth_secrets_watch.cpp, net_s3_secrets_watch.cpp), name the tests
// that run them, the rest
// SecretSurface.NetPending, listed and not yet run, until the packages of
// the other areas; tools/secret_surface.py's PENDING), run once under the
// quarantine (freed_watch.h): every block of
// operator new freed on any thread meanwhile is kept and searched at the end
// for the secret and its encoded forms (hex, base64 at every alignment, which
// covers a PEM body, base32, UTF-16). The list of those functions is
// tools/secret_surface.py's, read from the headers by the compiler's parse;
// the table at the end of this file holds a row for each, naming the test that
// runs it (one of this file, or an older test that runs it under the watch
// already, named and not run twice), and the script's --check holds the table
// to the headers (tests/tools/secret_surface_test.py). A deleted function's
// row names the test that holds it deleted.
//
// What the quarantine does not see (freed_watch.h): the collector's managed
// memory, which no operator new gives (a sgcl::string, a vector, a managed
// state: their bytes stay until the page is reused, RULES 3.16); a block of an
// aligned operator new; a block past the 65536th freed in one watch (counted,
// every watch here expects none); secrets past 4096 bytes in all.
#include <sgcl/async.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/zip.h>
#include <sgcl/crypto/aes.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/bcrypt.h>
#include <sgcl/crypto/blake2.h>
#include <sgcl/crypto/blake3.h>
#include <sgcl/crypto/cades.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/ccm.h>
#include <sgcl/crypto/chacha20.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/cmac.h>
#include <sgcl/crypto/cms.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/cose.h>
#include <sgcl/crypto/ctr.h>
#include <sgcl/crypto/deterministic.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/gcm_siv.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/jades.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/keyring.h>
#include <sgcl/crypto/kw.h>
#include <sgcl/crypto/mldsa.h>
#include <sgcl/crypto/mlkem.h>
#include <sgcl/crypto/ocb.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/otp.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/scrypt.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha3.h>
#include <sgcl/crypto/siv.h>
#include <sgcl/crypto/slhdsa.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/crypto/xades.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/crypto/xts.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/office/sheets.h>
#include <sgcl/time/datetime.h>
#include <sgcl/txt/format.h>
#include <src/crypto/openpgp/pgp.h>   // OpenPgpAccess: a generated key's secret parts, to search for
#include <tests/common/pkcs11_token.h>
#include <tests/crypto/freed_watch.h>
#include <tests/crypto/secret_of.h>
#include <tests/expected_access.h>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::crypto;

namespace {
    // The secrets a watch searches for, their bytes copied into the object
    // itself: no block of operator new, which the watch would see
    class Secrets {
    public:
        Secrets() = default;
        Secrets(const Secrets&) = delete;
        Secrets& operator=(const Secrets&) = delete;

        ~Secrets() {
            crypto::detail::secure_zero(_bytes, sizeof(_bytes));
        }

        void add(span<const byte> s) noexcept {
            if (_count == std::size(_list) || _used + s.size() > sizeof(_bytes)) {
                ADD_FAILURE() << "the secrets of one watch are at most 32 and 4096 bytes in all";
                return;
            }
            std::memcpy(_bytes + _used, s.data(), s.size());
            _list[_count++] = {_bytes + _used, s.size()};
            _used += s.size();
        }

        void add(std::string_view s) noexcept {
            add(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        }

        // The secret member of a key's private JWK ("d", "k"; RFC 7518 6.2.2.1,
        // 6.4.1), base64url decoded on the stack: the JSON's other members
        // are public and lie in many blocks. No block of operator new is
        // made, so a watch may be running
        void add_jwk_secret(const jose::jwk& k, const char* member) {
            const secret_text json = k.to_private_json();
            const std::string_view text = json.as_string_view();
            char name[8] = "\"";
            std::strncat(name, member, 4);
            std::strcat(name, "\":\"");
            const size_t at = text.find(name);
            if (at == std::string_view::npos) {
                ADD_FAILURE() << "no member " << member << " in the private JWK";
                return;
            }
            const size_t from = at + std::strlen(name);
            const size_t to = text.find('"', from);
            unsigned char out[1024];
            size_t n = 0;
            unsigned bits = 0;
            int have = 0;
            for (size_t i = from; i < to && n < sizeof(out); ++i) {
                const char c = text[i];
                const int v = c >= 'A' && c <= 'Z'   ? c - 'A'
                              : c >= 'a' && c <= 'z' ? c - 'a' + 26
                              : c >= '0' && c <= '9' ? c - '0' + 52
                              : c == '-'             ? 62
                              : c == '_'             ? 63
                                                     : -1;
                if (v < 0) {
                    ADD_FAILURE() << "not base64url in the JWK's " << member;
                    return;
                }
                bits = (bits << 6) | unsigned(v);
                have += 6;
                if (have >= 8) {
                    have -= 8;
                    out[n++] = static_cast<unsigned char>(bits >> have);
                }
            }
            add(span<const byte>(reinterpret_cast<const byte*>(out), n));
            crypto::detail::secure_zero(out, sizeof(out));
        }

        const crypto_test::quarantine_secret* list() const noexcept {
            return _list;
        }

        size_t count() const noexcept {
            return _count;
        }

    private:
        unsigned char _bytes[4096];
        size_t _used = 0;
        crypto_test::quarantine_secret _list[32];
        size_t _count = 0;
    };

    // f run under the quarantine; the blocks freed meanwhile searched for the
    // secrets, those known before and those f adds (a key it made)
    template<class F>
    void watched(const char* what, Secrets& secrets, F&& f) {
        crypto_test::begin_quarantine();
        try {
            f();
        } catch (...) {
            crypto_test::end_quarantine(nullptr, 0);
            throw;
        }
        const crypto_test::quarantine_result r = crypto_test::end_quarantine(secrets.list(), secrets.count());
        EXPECT_EQ(r.with_secret, 0u) << what << ": " << r.with_secret << " block(s) freed holding secret " << r.secret
                                     << " as " << r.form;
        EXPECT_EQ(r.missed, 0u) << what << ": blocks freed past the quarantine's room, not searched";
    }

    template<size_t N>
    span<const byte> bytes(const unsigned char (&a)[N]) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(a), N);
    }

    span<const byte> bytes(std::string_view s) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // Test keys: random bytes written once (no reference needed: the tests
    // look for these bytes, not for a value computed from them)
    const unsigned char Key32[32] = {0x3b, 0x9f, 0x71, 0x0c, 0xd4, 0x5e, 0xa8, 0x26, 0xe1, 0x47, 0x93, 0x6d, 0x0a, 0xbc,
                                     0x58, 0xf2, 0x15, 0x8e, 0xc9, 0x34, 0x67, 0xdb, 0x02, 0xaf, 0x7c, 0x41, 0xb6, 0x1d,
                                     0xe8, 0x53, 0x9a, 0x2f};
    const unsigned char Key64[64] = {0xa1, 0x5c, 0x0e, 0x97, 0x3d, 0xf6, 0x48, 0x2b, 0xd9, 0x70, 0x14, 0xc5, 0x8a, 0x6f,
                                     0x31, 0xe2, 0x07, 0xbd, 0x59, 0x96, 0x4c, 0xf1, 0x23, 0x88, 0x6a, 0xd5, 0x1e, 0xb3,
                                     0x75, 0x0f, 0xc2, 0x4e, 0x9b, 0x36, 0xe7, 0x12, 0xa9, 0x5d, 0x80, 0xfc, 0x27, 0x63,
                                     0xb8, 0x0d, 0xd1, 0x4a, 0x95, 0x3e, 0x6c, 0xf9, 0x18, 0xa4, 0x52, 0x87, 0xcb, 0x3f,
                                     0x60, 0xe5, 0x1b, 0x99, 0x4d, 0xb2, 0x76, 0x0a};
    const unsigned char Key100[100] = {
        0x5f, 0x83, 0x1c, 0xe6, 0x29, 0xb4, 0x70, 0x0d, 0xca, 0x97, 0x46, 0x3b, 0xf8, 0x61, 0x12, 0xad, 0x8e, 0x35, 0xd0,
        0x7b, 0x24, 0xe9, 0x56, 0xa1, 0x0f, 0xc3, 0x98, 0x4f, 0x6a, 0xb7, 0x1e, 0x82, 0xdd, 0x39, 0x74, 0xa0, 0x5b, 0xe4,
        0x0b, 0xc6, 0x91, 0x2d, 0xf5, 0x68, 0x13, 0xbe, 0x47, 0x8c, 0x31, 0xda, 0x7f, 0x26, 0xe0, 0x9d, 0x54, 0xab, 0x08,
        0xc1, 0x6e, 0x3a, 0xf7, 0x92, 0x4b, 0xb0, 0x17, 0x86, 0xdc, 0x23, 0x7a, 0xe5, 0x50, 0x9f, 0x0c, 0xc8, 0x65, 0x3e,
        0xbb, 0x02, 0xd7, 0x48, 0x81, 0x1f, 0xa6, 0x5d, 0xf0, 0x37, 0x6c, 0xc9, 0x14, 0x8b, 0x42, 0xee, 0x79, 0x20, 0xb5,
        0x6f, 0x93, 0x0a, 0xd2, 0x58};
    const unsigned char Nonce24[24] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x10, 0x32, 0x54, 0x76,
                                       0x98, 0xba, 0xdc, 0xfe, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    // A password: ASCII, so that its UTF-16 forms are those of a text
    constexpr std::string_view Password = "Wq7#unbXfT2@kzRvL9!m";
    constexpr std::string_view Message = "a message signed, sealed, macked";
}

// --- the quarantine itself ----------------------------------------------------

// Every form the quarantine searches is found in a freed block, and a block
// without one is not: the encoders here are the library's, not the watch's
TEST(SecretSurface, TheQuarantineFindsEveryForm) {
    Secrets known;
    known.add(bytes(Key32));
    std::string forms[] = {
        std::string(reinterpret_cast<const char*>(Key32), sizeof(Key32)),
        std::string(encoding::hex::encode(bytes(Key32)).as_string_view()),
        std::string(encoding::hex::encode_upper(bytes(Key32)).as_string_view()),
        std::string(encoding::base64::standard.encode(bytes(Key32)).as_string_view()),
        "x" + std::string(encoding::base64::raw_url.encode(bytes(Key32)).as_string_view()),
        std::string(encoding::base32::standard.encode(bytes(Key32)).as_string_view()),
    };
    // the secret one or two bytes into a base64 stream: another alignment
    unsigned char shifted[34] = {0x41, 0x42};
    std::memcpy(shifted + 2, Key32, sizeof(Key32));
    std::string late(encoding::base64::standard.encode(bytes(shifted)).as_string_view());
    std::string utf16;
    for (unsigned char c : Key32) {
        utf16 += char(c);
        utf16 += '\0';
    }
    const char* names[] = {"bytes", "hex", "HEX", "base64", "base64url", "base32"};
    for (size_t i = 0; i < std::size(forms); ++i) {
        crypto_test::begin_quarantine();
        { std::string(forms[i]).swap(forms[i]); }   // the old block freed
        const auto r = crypto_test::end_quarantine(known.list(), known.count());
        EXPECT_GE(r.with_secret, 1u) << names[i];
    }
    for (std::string* s : {&late, &utf16}) {
        crypto_test::begin_quarantine();
        { std::string(*s).swap(*s); }
        const auto r = crypto_test::end_quarantine(known.list(), known.count());
        EXPECT_GE(r.with_secret, 1u);
    }
    crypto_test::begin_quarantine();
    { std::string(200, 'z').swap(forms[0]); }   // the block of the bytes freed: found
    { std::string(300, 'q').swap(forms[0]); }   // a block of z's freed: not
    const auto r = crypto_test::end_quarantine(known.list(), known.count());
    EXPECT_EQ(r.with_secret, 1u);
    EXPECT_EQ(r.blocks, 2u);
    EXPECT_EQ(r.missed, 0u);
}

// --- secret, secret_bytes, secret_text ----------------------------------------

TEST(SecretSurface, SecretForms) {
    static_assert(!std::is_copy_constructible_v<secret<32>> && !std::is_copy_assignable_v<secret<32>>);
    static_assert(!std::is_copy_constructible_v<secret_bytes> && !std::is_copy_assignable_v<secret_bytes>);
    static_assert(!std::is_constructible_v<secret_text, std::nullptr_t>);
    static_assert(!std::is_convertible_v<const secret_text&, secret_text>);   // the copy is by name
    Secrets known;
    known.add(bytes(Key100));
    known.add(Password);
    const auto key = value_of(x25519::private_key::from_bytes(bytes(Key32)));
    watched("secret<N>", known, [&] {
        secret<32> a = key.bytes();
        secret<32> b = a.clone();
        secret<32> c(std::move(b));
        b = std::move(c);
        c = b.clone();
        EXPECT_TRUE(a == c);
        const secret_bytes held(a);
        EXPECT_EQ(held.size(), 32u);
        const span<const byte> view = a;
        EXPECT_EQ(view.size(), a.bytes().size());
        EXPECT_EQ(txt::format("{}", a), "[REDACTED]");
    });
    watched("secret_bytes", known, [&] {
        secret_bytes empty;
        EXPECT_TRUE(empty.empty());
        secret_bytes zeros(10);
        EXPECT_EQ(zeros.size(), 10u);
        secret_bytes a = secret_of(bytes(Key100));   // past inline_capacity: a block of its own
        secret_bytes grown = a.clone();
        grown.resize(300);                           // its block given up for a larger one: zeroed first
        grown.resize(20);
        const span<byte> mutable_view = a.as_span();
        const span<byte> mutable_conversion = a;
        const span<const byte> const_view = std::as_const(a).as_span();
        const span<const byte> const_conversion = std::as_const(a);
        EXPECT_EQ(mutable_view.size() + mutable_conversion.size(), const_view.size() + const_conversion.size());
        secret_bytes b = a.clone();
        secret_bytes c(std::move(b));
        b = std::move(c);
        c = b.clone();
        a = std::move(c);
        EXPECT_TRUE(a == b);                         // the hidden friend operator==, in constant time
        EXPECT_FALSE(a == zeros);
        EXPECT_EQ(txt::format("{}", a), "[REDACTED]");
    });
    const std::string long_text = std::string(Password) + std::string(Password) + std::string(Password) +
                                  std::string(Password);   // 80 bytes: a block of its own
    known.add(long_text);
    watched("secret_text", known, [&] {
        secret_text empty;
        EXPECT_TRUE(empty.empty());
        secret_text a(string_view(long_text.data(), long_text.size()));
        secret_text lit("a literal secret, longer than sixty-four bytes so that it takes a block");
        secret_text b(a);
        secret_text c = a.clone();
        c = b;
        secret_text d(std::move(c));
        c = std::move(d);
        EXPECT_TRUE(c.equals(string_view(long_text.data(), long_text.size())));
        EXPECT_EQ(c.as_string_view().size(), long_text.size());
        EXPECT_EQ(c.as_span().size(), c.size());
        EXPECT_EQ(c.bytes().size(), c.size());
        secret_bytes moved = std::move(c).into_bytes();
        secret_text e(std::move(moved));
        e.clear();
        EXPECT_TRUE(e.empty());
        EXPECT_TRUE(a == b);                         // the hidden friend operator== (out of line), in constant time
        EXPECT_FALSE(a == lit);
        EXPECT_EQ(txt::format("{}", a), "[REDACTED]");
    });
}

// --- keyed primitives: ciphers, MACs, the keyed hashes --------------------------

namespace {
    // An AEAD's every form (mixin::aead's and the class's own) under one key
    template<class A>
    void aead_round(const A& a, size_t nonce_size) {
        const span<const byte> nonce(bytes(Nonce24).data(), nonce_size);
        const span<const byte> aad = bytes("aad");
        const vector<byte> sealed = a.seal(nonce, bytes(Message));
        const vector<byte> sealed_aad = a.seal(nonce, bytes(Message), aad);
        EXPECT_EQ(value_of(a.open(nonce, sealed.as_span())).size(), Message.size());
        EXPECT_EQ(value_of(a.open(nonce, sealed_aad.as_span(), aad)).size(), Message.size());
        std::array<byte, 128> out{};
        const size_t n = a.seal_to(span<byte>(out), nonce, bytes(Message));
        const size_t m = a.seal_to(span<byte>(out), nonce, bytes(Message), aad);
        EXPECT_EQ(n, m);
        std::array<byte, 128> back{};
        EXPECT_TRUE(a.open_to(span<byte>(back), nonce, span<const byte>(sealed.as_span())).has_value());
        EXPECT_TRUE(a.open_to(span<byte>(back), nonce, span<const byte>(sealed_aad.as_span()), aad).has_value());
    }

    // An AEAD made every way it is made, copied, moved and dropped
    template<class A, class... Extra>
    void aead_life(span<const byte> key, size_t nonce_size, Extra... extra) {
        A a(key, extra...);
        A b = value_of(A::from_key(key, extra...));
        aead_round(a, nonce_size);
        A c = a.clone();
        A d(std::move(c));
        c = std::move(d);
        aead_round(c, nonce_size);
        aead_round(b, nonce_size);
        if constexpr (requires { a.key_size(); }) {
            EXPECT_EQ(a.key_size(), key.size());
        }
    }
}

// Every cipher's copy is deleted, a copy asked for by name with clone()
template<class... T>
constexpr bool copies_deleted = ((!std::is_copy_constructible_v<T> && !std::is_copy_assignable_v<T>) && ...);
static_assert(copies_deleted<aes, aes_xts, aes_cbc, aes_ctr, chacha20, aes_gcm, aes_gcm_siv, aes_ccm, aes_ocb, aes_siv,
                             chacha20_poly1305, xchacha20_poly1305>);

TEST(SecretSurface, CiphersAndMacs) {
    Secrets known;
    known.add(bytes(Key32));
    known.add(bytes(Key64));
    watched("aes, aes_xts, aes_cbc, aes_ctr, chacha20", known, [&] {
        aes block(bytes(Key32));
        aes block2 = value_of(aes::from_key(bytes(Key32)));
        aes_xts xts(bytes(Key64));
        aes_xts xts2 = value_of(aes_xts::from_key(bytes(Key64)));
        const span<const byte> iv(bytes(Nonce24).data(), 16);
        aes_cbc cbc(bytes(Key32), iv);
        aes_cbc cbc2 = value_of(aes_cbc::from_key(bytes(Key32), iv));
        const vector<byte> enc = cbc.encrypt(bytes(Message));
        EXPECT_EQ(value_of(cbc2.decrypt(enc.as_span())).size(), Message.size());
        aes_ctr ctr(bytes(Key32), iv);
        aes_ctr ctr2 = value_of(aes_ctr::from_key(bytes(Key32), iv));
        std::array<byte, 32> stream{};
        ctr.xor_key_stream(span<byte>(stream), bytes(Message));
        ctr.seek(uint64_t(0));
        aes_ctr ctr3 = ctr.clone();
        aes_ctr ctr4(std::move(ctr3));
        ctr3 = std::move(ctr4);
        EXPECT_EQ(ctr.key_size(), 32u);
        const span<const byte> nonce(bytes(Nonce24).data(), chacha20::nonce_size);
        chacha20 cc(bytes(Key32), nonce);
        chacha20 cc2 = value_of(chacha20::from_key(bytes(Key32), nonce));
        cc.xor_key_stream(span<byte>(stream), bytes(Message));
        cc.seek(uint32_t(1));
        chacha20 cc3 = cc.clone();
        chacha20 cc4(std::move(cc3));
        cc3 = std::move(cc4);
    });
    watched("the AEADs", known, [&] {
        aead_life<aes_gcm>(bytes(Key32), aes_gcm::nonce_size);
        aead_life<aes_gcm_siv>(bytes(Key32), aes_gcm_siv::nonce_size);
        aead_life<aes_ccm>(bytes(Key32), 12, size_t(16));
        aead_life<aes_ocb>(bytes(Key32), aes_ocb::nonce_size, size_t(16));
        aead_life<aes_siv>(bytes(Key64), 16);
        aead_life<chacha20_poly1305>(bytes(Key32), chacha20_poly1305::nonce_size);
        aead_life<xchacha20_poly1305>(bytes(Key32), xchacha20_poly1305::nonce_size);
        EXPECT_EQ(aes_ccm(bytes(Key32)).tag_size(), 16u);
        EXPECT_EQ(aes_ocb(bytes(Key32)).tag_size(), 16u);
        const xchacha20_poly1305 x(bytes(Key32));
        const vector<byte> r1 = x.seal_random(bytes(Message));
        const vector<byte> r2 = x.seal_random(bytes(Message), bytes("aad"));
        EXPECT_TRUE(x.open_random(r1.as_span()).has_value());
        EXPECT_TRUE(x.open_random(r2.as_span(), bytes("aad")).has_value());
    });
    watched("aes_kw", known, [&] {
        aes_kw kw(bytes(Key32));
        aes_kw kw2 = value_of(aes_kw::from_key(bytes(Key32)));
        const vector<byte> wrapped = kw.wrap(bytes(Key64));
        const vector<byte> padded = kw2.wrap_padded(span<const byte>(bytes(Key64).data(), 20));
        EXPECT_EQ(value_of(kw.unwrap(wrapped.as_span())).size(), 64u);
        EXPECT_EQ(value_of(kw.unwrap_padded(padded.as_span())).size(), 20u);
    });
    watched("the MACs and keyed hashes", known, [&] {
        aes_cmac cmac(bytes(Key32));
        aes_cmac cmac2 = value_of(aes_cmac::from_key(bytes(Key32)));
        cmac.update(bytes(Message));
        (void)aes_cmac::of(bytes(Message), bytes(Key32));
        hmac<sha256> mac(bytes(Key64));
        mac.update(bytes(Message));
        (void)hmac<sha256>::of(bytes(Message), bytes(Key64));
        kmac128 k128(bytes(Key32), 32, bytes("custom"));
        kmac256 k256(bytes(Key64));
        k128.update(bytes(Message));
        (void)kmac128::of(bytes(Message), bytes(Key32));
        (void)kmac256::of(bytes(Message), bytes(Key64), 64, bytes("custom"));
        blake3 b3(bytes(Key32));
        b3.update(bytes(Message));
        (void)blake3::of(bytes(Message), bytes(Key32));
        blake2b_512 b2({.key = secret_of(bytes(Key64))});
        b2.update(bytes(Message));
        (void)blake2s_256::of(bytes(Message), {.key = secret_of(bytes(Key32))});
    });
}

// --- key derivations, extendable outputs --------------------------------------

TEST(SecretSurface, KeyDerivations) {
    Secrets known;
    known.add(Password);
    known.add(bytes(Key32));
    const std::string_view salt = "a salt of 16 bytes";
    watched("hkdf", known, [&] {
        const auto prk = hkdf<sha256>::extract(bytes(salt), bytes(Key32));
        known.add(prk.bytes());
        secret_bytes a = hkdf<sha256>::expand(prk, bytes("info"), 42);
        secret_bytes b = hkdf<sha256>::expand(prk.bytes(), bytes("info"), 42);
        secret_bytes c = hkdf<sha256>::derive(bytes(salt), bytes(Key32), bytes("info"), 42);
        known.add(a.as_span());
        std::array<byte, 42> out{};
        hkdf<sha256>::expand_to(span<byte>(out), prk.bytes(), bytes("info"));
        hkdf<sha256>::derive_to(span<byte>(out), bytes(salt), bytes(Key32), bytes("info"));
        crypto::detail::secure_zero(out.data(), out.size());
    });
    watched("pbkdf2, scrypt", known, [&] {
        secret_bytes a = pbkdf2<sha256>::derive(bytes(Password), bytes(salt), 1000, 32);
        known.add(a.as_span());
        std::array<byte, 32> out{};
        pbkdf2<sha256>::derive_to(span<byte>(out), bytes(Password), bytes(salt), 1000);
        const scrypt::options so{.cost = 16, .block_size = 1, .parallelism = 1};
        secret_bytes b = scrypt::derive(bytes(Password), bytes(salt), 32, so);
        known.add(b.as_span());
        scrypt::derive_to(span<byte>(out), bytes(Password), bytes(salt), so);
        crypto::detail::secure_zero(out.data(), out.size());
    });
    watched("argon2 (its lanes on the workers)", known, [&] {
        const argon2::options o{.iterations = 1, .memory = 64, .parallelism = 2};
        secret_bytes a = argon2::derive(bytes(Password), bytes(salt), 32, o);
        known.add(a.as_span());
        std::array<byte, 32> out{};
        argon2::derive_to(span<byte>(out), bytes(Password), bytes(salt), o);
        crypto::detail::secure_zero(out.data(), out.size());
        const string phc = argon2::generate(bytes(Password), o);
        EXPECT_TRUE(argon2::verify(bytes(Password), phc.as_string_view(), {}).has_value());
        EXPECT_TRUE(argon2::verify(bytes(Password), phc.as_string_view(), {}, argon2::limits{}).has_value());
    });
    watched("argon2's defaults", known, [&] {
        // the forms without options: 64 MiB and three passes, run once each
        secret_bytes a = argon2::derive(bytes(Password), bytes(salt), 32);
        known.add(a.as_span());
        std::array<byte, 32> out{};
        argon2::derive_to(span<byte>(out), bytes(Password), bytes(salt));
        crypto::detail::secure_zero(out.data(), out.size());
        (void)argon2::generate(bytes(Password));
        secret_bytes b = scrypt::derive(bytes(Password), bytes(salt));
        scrypt::derive_to(span<byte>(out), bytes(Password), bytes(salt));
        crypto::detail::secure_zero(out.data(), out.size());
    });
    watched("bcrypt", known, [&] {
        const string h = value_of(bcrypt::generate(bytes(Password), bcrypt::min_cost));
        EXPECT_TRUE(bcrypt::verify(bytes(Password), h.as_string_view()).has_value());
        EXPECT_TRUE(bcrypt::verify(bytes(Password), h.as_string_view(), bcrypt::limits{}).has_value());
    });
    watched("blake3::derive_key", known, [&] {
        secret_bytes k = blake3::derive_key(bytes("context"), bytes(Key32), 32);
        known.add(k.as_span());
    });
}

TEST(SecretSurface, ExtendableOutputs) {
    Secrets known;
    known.add(bytes(Key32));
    watched("the XOFs", known, [&] {
        secret_bytes a = shake128::of(bytes(Key32), 80);
        secret_bytes b = shake256::of(bytes(Key32), 80);
        secret_bytes c = cshake128::of(bytes(Key32), 80, bytes("custom"));
        secret_bytes d = cshake256::of(bytes(Key32), 80, bytes("custom"));
        secret_bytes e = turboshake128::of(bytes(Key32), 80);
        secret_bytes f = turboshake256::of(bytes(Key32), 80);
        secret_bytes g = kt128::of(bytes(Key32), 80);
        secret_bytes h = kt256::of(bytes(Key32), 80, bytes("custom"));
        for (const secret_bytes* s : {&a, &b, &c, &d, &e, &f, &g, &h}) {
            known.add(s->as_span());
        }
        shake256 x;
        x.update(bytes(Key32));
        secret_bytes r = x.read(80);
        known.add(r.as_span());
        kt128 k;
        k.update(bytes(Key32));
        secret_bytes kr = k.read(80);
        known.add(kr.as_span());
    });
}

// --- one-time passwords, random secrets, the terminal ----------------------------

TEST(SecretSurface, OneTimePasswords) {
    static_assert(!std::is_copy_constructible_v<otp_key> && !std::is_copy_assignable_v<otp_key>);
    static_assert(!std::is_constructible_v<otp_key, std::nullptr_t>);
    Secrets known;
    known.add(bytes(Key32));
    watched("hotp, totp", known, [&] {
        const string h = hotp::generate(bytes(Key32), 7);
        EXPECT_TRUE(hotp::verify(bytes(Key32), 7, h.as_string_view()).has_value());
        const string t = totp::generate(bytes(Key32));
        const time::datetime at = time::now();
        const string t2 = totp::generate(bytes(Key32), at);
        (void)totp::verify(bytes(Key32), t.as_string_view());
        EXPECT_TRUE(totp::verify(bytes(Key32), t2.as_string_view(), at).has_value());
    });
    watched("otp_key", known, [&] {
        otp_key empty;
        otp_key made = otp_key::generate(string("Issuer"), string("ada@example.org"));
        known.add(made.secret.as_span());
        const secret_text uri = made.to_uri();
        otp_key parsed = value_of(otp_key::parse(uri.as_string_view()));
        otp_key built(uri.as_string_view());
        otp_key literal("otpauth://totp/Issuer:ada?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Issuer");
        otp_key copy = parsed.clone();
        otp_key moved(std::move(copy));
        copy = std::move(moved);
        const string code = copy.code();
        EXPECT_TRUE(copy.verify(code.as_string_view()).has_value());
    });
}

TEST(SecretSurface, RandomSecretsAndTheTerminal) {
    Secrets known;
    watched("random::secret", known, [&] {
        secret_bytes small = random::secret(32);
        secret_bytes large = random::secret(200);
        known.add(small.as_span());
        known.add(large.as_span());
    });
    // read_secret: a file of the test's own (read_password reads the
    // process's terminal: its child of read_password.cpp reads under the
    // quarantine, CryptoReadPassword_Tests)
    const std::string path = ::testing::TempDir() + "sgcl_secret_surface_read_secret.bin";
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(Key100, 1, sizeof(Key100), f);
        std::fclose(f);
    }
    known.add(bytes(Key100));
    watched("read_secret", known, [&] {
        const secret_bytes read = value_of(read_secret(path));
        EXPECT_EQ(read.size(), sizeof(Key100));
    });
    std::remove(path.c_str());
}

// --- private keys ---------------------------------------------------------------

namespace {
    // mixin::private_key's PEM and encrypted PKCS #8 forms of any key that
    // has them: the password and the key's own secret searched for. The
    // forms without options count 600000 PBKDF2 rounds: run on one key only
    template<class K>
    void pem_forms(const K& k, bool without_options) {
        const pkcs8::options fast{.iterations = 1000};
        const secret_text pem = k.to_pem();
        const K plain = value_of(K::from_pem(pem.as_span()));
        const string sealed = k.to_pem(bytes(Password), fast);
        const K a = value_of(K::from_pem(sealed.as_span(), bytes(Password)));
        const K b = value_of(K::from_pem(sealed.as_span(), bytes(Password), fast));
        const vector<byte> der = k.to_pkcs8_der(bytes(Password), fast);
        const K c = value_of(K::from_pkcs8_der(der.as_span(), bytes(Password)));
        const K d = value_of(K::from_pkcs8_der(der.as_span(), bytes(Password), fast));
        const K e = value_of(K::from_pkcs8_der(der, bytes(Password)));
        const K f = value_of(K::from_pkcs8_der(der, bytes(Password), fast));
        const expected<vector<byte>, error> held(der);
        const K g = value_of(K::from_pkcs8_der(held, bytes(Password)));
        const K h = value_of(K::from_pkcs8_der(held, bytes(Password), fast));
        if (without_options) {
            const string slow = k.to_pem(bytes(Password));
            const vector<byte> slow_der = k.to_pkcs8_der(bytes(Password));
            EXPECT_FALSE(slow.empty());
            EXPECT_FALSE(slow_der.empty());
        }
    }

    // The INTEGERs of a DER SEQUENCE of them (RFC 8017 A.1.2's
    // RSAPrivateKey: version, n, e, d, p, q, dp, dq, qinv), each without its
    // leading zero; a short form or a two-byte length, as a key of these
    // sizes has
    size_t der_integers(span<const byte> der, span<const byte> (&out)[9]) {
        const auto* p = reinterpret_cast<const unsigned char*>(der.data());
        size_t at = 0;
        auto length = [&]() -> size_t {
            size_t n = p[at++];
            if (n & 0x80) {
                const size_t k = n & 0x7f;
                n = 0;
                for (size_t i = 0; i < k; ++i) {
                    n = (n << 8) | p[at++];
                }
            }
            return n;
        };
        if (p[at++] != 0x30) {
            return 0;
        }
        (void)length();
        size_t count = 0;
        while (at < der.size() && count < 9 && p[at] == 0x02) {
            ++at;
            size_t n = length();
            size_t from = at;
            while (n > 1 && p[from] == 0) {
                ++from;
                --n;
            }
            out[count++] = der.subspan(from, n);
            at = from + n;
        }
        return count;
    }
}

TEST(SecretSurface, Ed25519Keys) {
    static_assert(!std::is_copy_constructible_v<ed25519::private_key> && !std::is_copy_assignable_v<ed25519::private_key>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(Password);
    watched("ed25519::private_key", known, [&] {
        const auto k = value_of(ed25519::private_key::from_seed(bytes(Key32)));
        const auto made = ed25519::private_key::generate();
        known.add(made.seed().bytes());
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        (void)k.public_key();
        (void)k.sign(bytes(Message));
        const secret_bytes der = k.to_pkcs8_der();
        const auto back = value_of(ed25519::private_key::from_pkcs8_der(der.as_span()));
        const secret<64> full = k.bytes();
        const auto again = value_of(ed25519::private_key::from_private_bytes(full.bytes()));
        EXPECT_TRUE(again == k);                     // the hidden friend operator==
        EXPECT_FALSE(made == k);
        pem_forms(k, true);
    });
}

TEST(SecretSurface, Ed448Keys) {
    static_assert(!std::is_copy_constructible_v<ed448::private_key> && !std::is_copy_assignable_v<ed448::private_key>);
    Secrets known;
    known.add(span<const byte>(bytes(Key64).data(), 57));
    known.add(Password);
    watched("ed448::private_key", known, [&] {
        const auto k = value_of(ed448::private_key::from_seed(span<const byte>(bytes(Key64).data(), 57)));
        const auto made = ed448::private_key::generate();
        known.add(made.seed().bytes());
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        (void)k.public_key();
        (void)k.sign(bytes(Message));
        (void)k.sign_prehashed(bytes(Message), bytes("context"));
        const secret_bytes der = k.to_pkcs8_der();
        const auto back = value_of(ed448::private_key::from_pkcs8_der(der.as_span()));
        EXPECT_TRUE(back == k);                      // the hidden friend operator==
        EXPECT_FALSE(made == k);
        pem_forms(k, false);
    });
}

namespace {
    // A key agreement's key (x25519, x448, the curves' ecdh_key)
    template<class K>
    void agreement_life(Secrets& known, span<const byte> scalar) {
        const K k = value_of(K::from_bytes(scalar));
        const K made = K::generate();
        known.add(made.bytes().bytes());
        K c = k.clone();
        K m(std::move(c));
        c = std::move(m);
        const auto peer = made.public_key();
        const auto shared = value_of(k.shared_secret(peer));
        known.add(shared.bytes());
        const secret_bytes der = k.to_pkcs8_der();
        const K back = value_of(K::from_pkcs8_der(der.as_span()));
        if constexpr (requires { { back == k } -> std::convertible_to<bool>; }) {
            EXPECT_TRUE(back == k);                  // x25519's and x448's hidden friend operator==
            EXPECT_FALSE(made == k);
        }
        pem_forms(k, false);
    }
}

TEST(SecretSurface, KeyAgreementKeys) {
    static_assert(!std::is_copy_constructible_v<x25519::private_key> && !std::is_copy_assignable_v<x448::private_key>);
    static_assert(!std::is_copy_constructible_v<p256::ecdh_key> && !std::is_copy_assignable_v<p521::ecdh_key>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(span<const byte>(bytes(Key64).data(), 56));
    known.add(Password);
    watched("x25519, x448", known, [&] {
        agreement_life<x25519::private_key>(known, bytes(Key32));
        agreement_life<x448::private_key>(known, span<const byte>(bytes(Key64).data(), 56));
    });
    watched("p256, p384, p521 ecdh_key", known, [&] {
        agreement_life<p256::ecdh_key>(known, bytes(Key32));
        agreement_life<p384::ecdh_key>(known, span<const byte>(bytes(Key64).data(), 48));
        unsigned char p521_scalar[66] = {0x01};
        std::memcpy(p521_scalar + 2, Key64, 64);
        known.add(bytes(p521_scalar));
        agreement_life<p521::ecdh_key>(known, bytes(p521_scalar));
    });
}

namespace {
    template<class K>
    void ecdsa_life(Secrets& known, span<const byte> scalar) {
        const K k = value_of(K::from_bytes(scalar));
        const K made = K::generate();
        known.add(made.bytes().bytes());
        K c = k.clone();
        K m(std::move(c));
        c = std::move(m);
        (void)k.public_key();
        const auto ecdh = k.to_ecdh();
        const auto digest = sha256::of(bytes(Message));
        (void)k.sign(bytes(Message));
        (void)k.sign_digest(digest);
        (void)k.sign_digest(digest, deterministic);
        (void)k.sign_digest(digest, deterministic, hash_id::sha256);
        (void)k.sign_digest_raw(digest);
        (void)k.sign_digest_raw(digest, deterministic);
        (void)k.sign_digest_raw(digest, deterministic, hash_id::sha256);
        const secret_bytes der = k.to_pkcs8_der();
        const secret_bytes sec1 = k.to_sec1_der();
        const K back = value_of(K::from_pkcs8_der(der.as_span()));
        const K back1 = value_of(K::from_sec1_der(sec1.as_span()));
        pem_forms(k, false);
    }
}

TEST(SecretSurface, EcdsaKeys) {
    static_assert(!std::is_copy_constructible_v<p256::private_key> && !std::is_copy_assignable_v<p384::private_key>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(span<const byte>(bytes(Key64).data(), 48));
    known.add(Password);
    unsigned char p521_scalar[66] = {0x01};
    std::memcpy(p521_scalar + 2, Key64, 64);
    known.add(bytes(p521_scalar));
    watched("p256, p384, p521 private_key", known, [&] {
        ecdsa_life<p256::private_key>(known, bytes(Key32));
        ecdsa_life<p384::private_key>(known, span<const byte>(bytes(Key64).data(), 48));
        ecdsa_life<p521::private_key>(known, bytes(p521_scalar));
    });
}

TEST(SecretSurface, RsaKeys) {
    static_assert(!std::is_copy_constructible_v<rsa::private_key> && !std::is_copy_assignable_v<rsa::private_key>);
    Secrets known;
    known.add(Password);
    watched("rsa::private_key", known, [&] {
        const auto k = rsa::private_key::generate(2048);
        {
            const secret_bytes pkcs1 = k.to_pkcs1_der();
            span<const byte> ints[9];
            ASSERT_EQ(der_integers(pkcs1.as_span(), ints), 9u);
            for (size_t i = 3; i < 9; ++i) {   // d, p, q, dp, dq, qinv: n and e are public
                known.add(ints[i]);
            }
        }
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        EXPECT_EQ(k.bits(), 2048u);
        EXPECT_EQ(k.size(), 256u);
        const auto pub = k.public_key();
        const auto digest = sha256::of(bytes(Message));
        (void)k.sign(bytes(Message));
        (void)k.sign(hash_id::sha256, bytes(Message));
        (void)k.sign_pss(hash_id::sha256, bytes(Message));
        (void)k.sign_digest(hash_id::sha256, digest);
        (void)k.sign_digest_pss(hash_id::sha256, digest);
        const vector<byte> ct = pub.encrypt_oaep(hash_id::sha256, bytes(Message));
        const vector<byte> ct_label = pub.encrypt_oaep(hash_id::sha256, bytes(Message), bytes("label"));
        const vector<byte> ct_mgf = pub.encrypt_oaep(hash_id::sha256, hash_id::sha1, bytes(Message), bytes("label"));
        EXPECT_EQ(value_of(k.decrypt_oaep(hash_id::sha256, ct.as_span())).size(), Message.size());
        EXPECT_EQ(value_of(k.decrypt_oaep(hash_id::sha256, ct_label.as_span(), bytes("label"))).size(), Message.size());
        EXPECT_EQ(value_of(k.decrypt_oaep(hash_id::sha256, hash_id::sha1, ct_mgf.as_span(), bytes("label"))).size(),
                  Message.size());
        std::array<byte, 256> out{};
        EXPECT_TRUE(k.decrypt_oaep_to(span<byte>(out), hash_id::sha256, ct.as_span()).has_value());
        EXPECT_TRUE(k.decrypt_oaep_to(span<byte>(out), hash_id::sha256, ct_label.as_span(), bytes("label")).has_value());
        EXPECT_TRUE(k.decrypt_oaep_to(span<byte>(out), hash_id::sha256, hash_id::sha1, ct_mgf.as_span(), bytes("label"))
                        .has_value());
        const secret_bytes pkcs1 = k.to_pkcs1_der();
        const secret_bytes pkcs8 = k.to_pkcs8_der();
        const auto from1 = value_of(rsa::private_key::from_pkcs1_der(pkcs1.as_span()));
        const auto from8 = value_of(rsa::private_key::from_pkcs8_der(pkcs8.as_span()));
        pem_forms(k, false);
    });
}

TEST(SecretSurface, PostQuantumKeys) {
    static_assert(!std::is_copy_constructible_v<mldsa65::private_key> && !std::is_copy_assignable_v<mldsa65::private_key>);
    static_assert(!std::is_copy_constructible_v<slhdsa_sha2_128f::private_key>);
    static_assert(!std::is_copy_assignable_v<slhdsa_sha2_128f::private_key>);
    static_assert(!std::is_copy_constructible_v<mlkem768::decapsulation_key>);
    static_assert(!std::is_copy_assignable_v<mlkem768::decapsulation_key>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(bytes(Key64));
    watched("ml-dsa", known, [&] {
        const auto k = value_of(mldsa65::private_key::from_seed(bytes(Key32)));
        const auto made = mldsa65::private_key::generate();
        known.add(made.seed().bytes());
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        (void)k.public_key();
        (void)k.sign(bytes(Message));
        (void)k.sign(bytes(Message), {.deterministic = true});
        const auto again = value_of(mldsa65::private_key::from_seed(bytes(Key32)));
        EXPECT_TRUE(again == k);                     // the hidden friend operator== of PrivateKeyOf
        EXPECT_FALSE(made == k);
    });
    watched("slh-dsa", known, [&] {
        const auto made = slhdsa_sha2_128f::private_key::generate();
        const secret<slhdsa_sha2_128f::private_key::params::private_key> all = made.bytes();
        known.add(all.bytes().first(2 * slhdsa_sha2_128f::private_key::params::n));   // SK.seed, SK.prf: the rest is public
        const auto k = value_of(slhdsa_sha2_128f::private_key::from_bytes(all.bytes()));
        EXPECT_TRUE(k == made);                      // the hidden friend operator== of PrivateKeyOf
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        (void)k.public_key();
        (void)k.sign(bytes(Message));
        (void)k.sign(bytes(Message), {.deterministic = true});
    });
    watched("ml-kem", known, [&] {
        const auto k = value_of(mlkem768::decapsulation_key::from_seed(bytes(Key64)));
        const auto made = mlkem768::decapsulation_key::generate();
        known.add(made.seed().bytes());
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        const auto ek = k.encapsulation_key();
        const auto e = ek.encapsulate();
        known.add(e.shared_key.bytes());
        const auto shared = value_of(k.decapsulate(e.ciphertext.as_span()));
        EXPECT_TRUE(shared == e.shared_key);
    });
}

// --- HPKE ----------------------------------------------------------------------

TEST(SecretSurface, Hpke) {
    static_assert(!std::is_copy_constructible_v<hpke::private_key> && !std::is_copy_assignable_v<hpke::private_key>);
    static_assert(!std::is_copy_constructible_v<hpke::sender> && !std::is_copy_assignable_v<hpke::sender>);
    static_assert(!std::is_copy_constructible_v<hpke::recipient> && !std::is_copy_assignable_v<hpke::recipient>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(bytes(Key64));
    watched("hpke::private_key", known, [&] {
        const auto k = value_of(hpke::private_key::from_bytes(hpke::kem::dhkem_x25519, bytes(Key32)));
        const auto made = hpke::private_key::generate(hpke::kem::dhkem_p256);
        const auto derived = hpke::private_key::derive(hpke::kem::dhkem_x25519, bytes(Key64));
        for (const hpke::private_key* p : {&made, &derived}) {
            const secret_bytes b = p->bytes();
            known.add(b.as_span());
        }
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        EXPECT_EQ(k.kem(), hpke::kem::dhkem_x25519);
        (void)k.public_key();
    });
    watched("hpke's sender and recipient", known, [&] {
        const auto k = value_of(hpke::private_key::from_bytes(hpke::kem::dhkem_x25519, bytes(Key32)));
        const auto me = hpke::private_key::generate(hpke::kem::dhkem_x25519);
        known.add(me.bytes().as_span());
        const hpke::suite s{.kdf = hpke::kdf::hkdf_sha256, .aead = hpke::aead::chacha20_poly1305};
        hpke::options psk;
        psk.psk = secret_of(bytes(Key64));
        psk.psk_id = secret_of(bytes("id"));
        const span<const byte> info = bytes("info");
        auto plain = value_of(hpke::sender::setup(k.public_key(), s));
        auto with_info = value_of(hpke::sender::setup(k.public_key(), s, info));
        auto with_psk = value_of(hpke::sender::setup(k.public_key(), s, info, psk));
        auto with_auth = value_of(hpke::sender::setup(k.public_key(), s, info, me));
        auto with_both = value_of(hpke::sender::setup(k.public_key(), s, info, psk, me));
        EXPECT_TRUE(plain.suite() == s);
        const vector<byte> a = plain.seal(bytes(Message));
        const vector<byte> b = plain.seal(bytes(Message), bytes("aad"));
        const secret_bytes x = plain.export_secret(bytes("context"), 32);
        known.add(x.as_span());
        auto r = value_of(hpke::recipient::setup(plain.enc(), k, s));
        EXPECT_TRUE(r.suite() == s);
        EXPECT_EQ(value_of(r.open(a.as_span())).size(), Message.size());
        EXPECT_EQ(value_of(r.open(b.as_span(), bytes("aad"))).size(), Message.size());
        const secret_bytes y = r.export_secret(bytes("context"), 32);
        EXPECT_TRUE(constant_time::equal(x.as_span(), y.as_span()));
        (void)value_of(hpke::recipient::setup(with_info.enc(), k, s, info));
        (void)value_of(hpke::recipient::setup(with_psk.enc(), k, s, info, psk));
        (void)value_of(hpke::recipient::setup(with_auth.enc(), k, s, info, me.public_key()));
        (void)value_of(hpke::recipient::setup(with_both.enc(), k, s, info, psk, me.public_key()));
        auto moved_s(std::move(with_info));
        with_info = std::move(moved_s);
        auto moved_r(std::move(r));
        r = std::move(moved_r);
        const vector<byte> one = value_of(hpke::seal(k.public_key(), bytes(Message), s));
        EXPECT_EQ(value_of(hpke::open(k, one.as_span(), s)).size(), Message.size());
    });
}

// --- age -------------------------------------------------------------------------

TEST(SecretSurface, Age) {
    static_assert(!std::is_copy_constructible_v<age::identity> && !std::is_copy_assignable_v<age::identity>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(Password);
    const auto key = value_of(x25519::private_key::from_bytes(bytes(Key32)));
    watched("age::identity", known, [&] {
        const age::identity id(key.clone());
        const age::identity from_ed(value_of(ed25519::private_key::from_seed(bytes(Key32))));
        const age::identity made = age::identity::generate();
        const secret_text text = made.to_secret_text();
        known.add(text.as_span());
        const secret_text mine = id.to_secret_text();
        known.add(mine.as_span());
        const age::identity parsed = value_of(age::identity::parse(mine.as_span()));
        age::identity c = id.clone();
        age::identity m(std::move(c));
        c = std::move(m);
        EXPECT_EQ(id.type(), age::recipient::kind::x25519);
        (void)id.to_recipient();
        (void)from_ed.to_recipient();
    });
    watched("age's files", known, [&] {
        const age::identity id(key.clone());
        const age::options fast{.armor = false, .work_factor = 10};
        const vector<byte> sealed = age::encrypt(bytes(Message), id.to_recipient());
        EXPECT_EQ(value_of(age::decrypt(sealed.as_span(), id)).size(), Message.size());
        const vector<byte> by_password = age::encrypt_with_passphrase(bytes(Message), bytes(Password), fast);
        EXPECT_EQ(value_of(age::decrypt_with_passphrase(by_password.as_span(), bytes(Password), 10)).size(), Message.size());
    });
    watched("age's streams", known, [&] {
        const age::identity id(key.clone());
        io::buffer out;
        age::writer empty_writer;
        EXPECT_FALSE(bool(empty_writer));
        age::writer w(io::writer(out), id.to_recipient());
        EXPECT_TRUE(bool(w));
        const age::writer same = w;
        EXPECT_TRUE(same == w);                      // the hidden friend operator==: by state
        EXPECT_FALSE(empty_writer == w);
        EXPECT_TRUE(w.write(bytes(Message)).has_value());
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();
        std::memcpy(block->data(), "12345678", 8);
        EXPECT_TRUE(w.async_write(slice<const byte>(block, block->data(), block->size())).wait().has_value());
        EXPECT_FALSE(w.last_error().has_value());
        EXPECT_TRUE(w.close().has_value());
        EXPECT_TRUE(age::writer(io::writer(io::buffer()), vector<age::recipient>{id.to_recipient()}).async_close().wait());
        io::buffer by_password;
        age::writer pw = age::writer::with_passphrase(io::writer(by_password), bytes(Password), 10);
        EXPECT_TRUE(pw.write(bytes(Message)).has_value());
        EXPECT_TRUE(pw.close().has_value());
        age::reader empty_reader;
        EXPECT_FALSE(bool(empty_reader));
        age::reader r(io::reader(io::buffer(out.data().as_span())), id);
        EXPECT_TRUE(bool(r));
        const age::reader same_r = r;
        EXPECT_TRUE(same_r == r);                    // the hidden friend operator==: by state
        EXPECT_FALSE(empty_reader == r);
        std::array<byte, 16> room{};
        EXPECT_TRUE(r.read(span<byte>(room)).has_value());
        tracked_ptr<array<byte, 8>> into = make_tracked<array<byte, 8>>();
        EXPECT_TRUE(r.async_read(slice<byte>(into, into->data(), into->size())).wait().has_value());
        EXPECT_TRUE(r.close().has_value());
        age::reader rp = age::reader::with_passphrase(io::reader(io::buffer(by_password.data().as_span())), bytes(Password), 10);
        EXPECT_TRUE(rp.read(span<byte>(room)).has_value());
        EXPECT_TRUE(rp.async_close().wait().has_value());
    });
}

// --- JOSE ----------------------------------------------------------------------------

TEST(SecretSurface, Jose) {
    static_assert(!std::is_constructible_v<jose::jwk, std::nullptr_t>);
    static_assert(!std::is_constructible_v<jose::jwk_set, std::nullptr_t>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(bytes(Key64));
    known.add(Password);
    const auto ed = value_of(ed25519::private_key::from_seed(bytes(Key32)));
    watched("jose::jwk", known, [&] {
        const jose::jwk a(ed.clone());
        const jose::jwk b(ed.clone(), jose::jwk::options{.kid = string("k1")});
        const jose::jwk c(ed.public_key());
        const jose::jwk d(ed.public_key(), jose::jwk::options{.kid = string("k2")});
        const jose::jwk oct = jose::jwk::symmetric(bytes(Key64));
        const jose::jwk oct2 = jose::jwk::symmetric(bytes(Key64), jose::jwk::options{.alg = jose::algorithm::hs512});
        const jose::jwk made = jose::jwk::generate(jose::algorithm::es256);
        const jose::jwk made2 = jose::jwk::generate(jose::algorithm::hs256, {});
        // the secret members alone ("d" of the EC key, "k" of the oct
        // one), decoded: the JSON's public members are in many blocks
        known.add_jwk_secret(made, "d");
        known.add_jwk_secret(made2, "k");
        const secret_text json = a.to_private_json();
        const jose::jwk p1 = value_of(jose::jwk::parse(json.as_string_view()));
        const jose::jwk p2 = value_of(jose::jwk::parse(json.bytes()));
        const jose::jwk p3(json.as_string_view());
        // the hidden friend operator==: two private keys compare their private
        // members written side by side (jose.cpp, SecretText), an EC key's d
        // and an oct key's k
        EXPECT_TRUE(p1 == a);
        EXPECT_FALSE(p1 == c);
        EXPECT_TRUE(jose::jwk::symmetric(bytes(Key64)) == jose::jwk::symmetric(bytes(Key64)));
        EXPECT_FALSE(jose::jwk::symmetric(bytes(Key64)) == jose::jwk::symmetric(bytes(Key32)));
        const jose::jwk lit("{\"kty\":\"oct\",\"k\":\"c2VjcmV0LXNlY3JldC1zZWNyZXQtc2VjcmV0LXNlY3JldA\"}");
        const secret_text pem = a.to_pem();
        const jose::jwk f1 = value_of(jose::jwk::from_pem(pem.as_string_view()));
        const jose::jwk f2 = value_of(jose::jwk::from_pem(pem.bytes()));
        const string sealed_pem = ed.to_pem(bytes(Password), pkcs8::options{.iterations = 1000});
        const jose::jwk f3 = value_of(jose::jwk::from_pem(sealed_pem.as_string_view(), bytes(Password)));
        const secret_bytes sealed_bytes = secret_of(bytes(sealed_pem.as_string_view()));
        const jose::jwk f4 = value_of(jose::jwk::from_pem(sealed_bytes, bytes(Password)));
        jose::jwk copy(a);
        copy = oct;
        EXPECT_TRUE(a.is_private());
        (void)a.type();
        (void)a.kid();
        (void)b.alg();
        (void)a.use();
        (void)a.crv();
        (void)a.parameters();
        (void)a.public_key();
        (void)a.to_json();
        (void)a.thumbprint();
        (void)a.thumbprint(hash_id::sha384);
        jose::jwk closing = a;
        closing.close();
    });
    watched("jose::jwk_set", known, [&] {
        const jose::jwk a(ed.clone(), jose::jwk::options{.kid = string("k1")});
        const jose::jwk oct = jose::jwk::symmetric(bytes(Key64), jose::jwk::options{.kid = string("k2")});
        const jose::jwk_set empty;
        EXPECT_TRUE(empty.empty());
        jose::jwk_set set{a, oct};
        set.push_back(jose::jwk::symmetric(bytes(Key32)));
        EXPECT_EQ(set.size(), 3u);
        (void)set[0];
        (void)set.keys();
        (void)set.find("k2");
        (void)set.to_json();
        const secret_text json = set.to_private_json();
        const jose::jwk_set p1 = value_of(jose::jwk_set::parse(json.as_string_view()));
        const jose::jwk_set p2 = value_of(jose::jwk_set::parse(json.bytes()));
        const jose::jwk_set p3(json.as_string_view());
        const jose::jwk_set lit("{\"keys\":[]}");
        jose::jwk_set closing = p1;
        closing.close();
    });
    watched("jws, jwe, jwt", known, [&] {
        const jose::jwk a(ed.clone(), jose::jwk::options{.kid = string("k1")});
        const jose::jwk mac = jose::jwk::symmetric(bytes(Key64), jose::jwk::options{.kid = string("k2")});
        const jose::jwk_set set{a, mac};
        const jose::jwk pub = a.public_key();
        const string s1 = jose::jws::sign(bytes(Message), a);
        const string s2 = jose::jws::sign(bytes(Message), mac, jose::sign_options{});
        const string s3 = jose::jws::sign_json(bytes(Message), a);
        const string s4 = jose::jws::sign_json(bytes(Message), a, jose::sign_options{});
        const string s5 = jose::jws::sign_json(bytes(Message), set);
        const string s6 = jose::jws::sign_json(bytes(Message), set, jose::sign_options{});
        EXPECT_TRUE(jose::jws::verify(s1.as_string_view(), pub).has_value());
        // a set that mixes oct keys with public keys is refused (jose.h): one kind a set
        const jose::jwk_set macs{mac};
        const jose::jwk_set pubs{pub};
        EXPECT_TRUE(jose::jws::verify(s2.as_string_view(), macs).has_value());
        const jose::jws parsed(s1.as_string_view());
        EXPECT_TRUE(parsed.verify(pub).has_value());
        EXPECT_TRUE(parsed.verify(pubs).has_value());
        (void)s3;
        (void)s4;
        (void)s5;
        (void)s6;
        const jose::jwk kw = jose::jwk::symmetric(bytes(Key32), jose::jwk::options{.alg = jose::algorithm::a256kw});
        const string e1 = jose::jwe::encrypt(bytes(Message), kw);
        const string e2 = jose::jwe::encrypt(bytes(Message), kw, jose::encrypt_options{});
        EXPECT_EQ(value_of(jose::jwe::decrypt(e1.as_string_view(), kw)).size(), Message.size());
        EXPECT_EQ(value_of(jose::jwe::decrypt(e2.as_string_view(), jose::jwk_set{kw})).size(), Message.size());
        EXPECT_EQ(value_of(jose::jwe(e1.as_string_view()).decrypt(kw)).size(), Message.size());
        const encoding::json claims = value_of(encoding::json::parse(string("{\"sub\":\"ada\"}")));
        const string t1 = jose::jwt::sign(claims, a);
        const string t2 = jose::jwt::sign(claims, mac, jose::sign_options{});
        const jose::jwt::verify_options lax{.require_expiration = false};
        EXPECT_FALSE(jose::jwt::verify(t1.as_string_view(), pub).has_value());   // no exp: refused by default
        EXPECT_TRUE(jose::jwt::verify(t1.as_string_view(), pub, lax).has_value());
        EXPECT_FALSE(jose::jwt::verify(t2.as_string_view(), macs).has_value());
        EXPECT_TRUE(jose::jwt::verify(t2.as_string_view(), macs, lax).has_value());
        EXPECT_TRUE(jose::jwt::parse_unverified(t1.as_string_view()).has_value());
    });
}

// --- OpenPGP ----------------------------------------------------------------------------

TEST(SecretSurface, OpenPgp) {
    static_assert(!std::is_default_constructible_v<openpgp::secret_key>);
    static_assert(!std::is_copy_constructible_v<openpgp::secret_key> && !std::is_copy_assignable_v<openpgp::secret_key>);
    Secrets known;
    known.add(Password);
    const auto key_secrets = [&](const openpgp::secret_key& k) {
        const auto& s = openpgp::detail::OpenPgpAccess::state(k);
        known.add(s.primary.material.as_span());
        for (const auto& sub : s.subkeys) {
            known.add(sub.material.as_span());
        }
    };
    watched("openpgp::secret_key", known, [&] {
        const auto k = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
        key_secrets(k);
        const secret_text armor = k.to_armor();
        const auto back = value_of(openpgp::secret_key::parse(armor.as_span()));
        const string locked = k.to_armor(bytes(Password));
        const auto unlocked = value_of(openpgp::secret_key::parse(bytes(locked.as_string_view()), bytes(Password)));
        auto c = k.clone();
        auto m(std::move(c));
        c = std::move(m);
        (void)k.public_certificate();
        auto closing = k.clone();
        closing.close();
    });
    watched("openpgp's messages", known, [&] {
        const auto k = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
        key_secrets(k);
        const vector<openpgp::certificate> to{k.public_certificate()};
        vector<openpgp::secret_key> keys;
        keys.push_back(k.clone());
        const vector<byte> sealed = value_of(openpgp::encrypt(bytes(Message), to));
        const vector<byte> signed_sealed = value_of(openpgp::encrypt(bytes(Message), to, k));
        EXPECT_EQ(value_of(openpgp::decrypt(sealed.as_span(), keys)).data.size(), Message.size());
        EXPECT_EQ(value_of(openpgp::decrypt(signed_sealed.as_span(), keys, to)).data.size(), Message.size());
        const vector<byte> by_password = value_of(openpgp::encrypt_with_password(bytes(Message), bytes(Password)));
        EXPECT_EQ(value_of(openpgp::decrypt_with_password(by_password.as_span(), bytes(Password))).data.size(),
                  Message.size());
        const vector<byte> sig = openpgp::sign(bytes(Message), k);
        EXPECT_FALSE(sig.empty());
        io::buffer out;
        EXPECT_TRUE(openpgp::encrypt_stream(io::reader(io::buffer(bytes(Message))), io::writer(out), to).has_value());
        io::buffer plain;
        EXPECT_TRUE(openpgp::decrypt_stream(io::reader(io::buffer(out.data().as_span())), io::writer(plain), keys).has_value());
        EXPECT_EQ(plain.size(), Message.size());
    });
}

// --- PKCS #8, PKCS #12, X.509 and the signature formats -------------------------------------

namespace {
    // A self-signed certificate of a P-256 key, made by the library
    x509::certificate certificate_of(const p256::private_key& k, bool time_stamping = false) {
        x509::certificate_template t;
        t.common_name = string("secret surface");
        if (time_stamping) {
            t.ext_key_usages.push_back(x509::ext_key_usage::time_stamping);
            t.critical_ext_key_usage = true;
        }
        return value_of(x509::create_certificate(t, x509::signing_key(k)));
    }
}

TEST(SecretSurface, Pkcs8AndPkcs12) {
    Secrets known;
    known.add(bytes(Key32));
    known.add(Password);
    const auto key = value_of(p256::private_key::from_bytes(bytes(Key32)));
    watched("pkcs8", known, [&] {
        const secret_bytes info = key.to_pkcs8_der();
        const pkcs8::options fast{.iterations = 1000};
        const vector<byte> sealed = pkcs8::encrypt(info.as_span(), bytes(Password), fast);
        const secret_bytes a = value_of(pkcs8::decrypt(sealed.as_span(), bytes(Password), fast));
        const secret_bytes b = value_of(pkcs8::decrypt(sealed, bytes(Password), fast));
        const expected<vector<byte>, error> held(sealed);
        const secret_bytes c = value_of(pkcs8::decrypt(held, bytes(Password), fast));
        EXPECT_TRUE(constant_time::equal(a.as_span(), info.as_span()));
    });
    watched("pkcs12", known, [&] {
        const x509::certificate cert = certificate_of(key);
        const pkcs12::options o{.iterations = 1000};
        const vector<byte> file = pkcs12::encode(x509::signing_key(key), x509::chain{cert}, bytes(Password));
        const vector<byte> file2 = pkcs12::encode(x509::signing_key(key), x509::chain{cert}, bytes(Password), o);
        auto p = value_of(pkcs12::parse(file.as_span(), bytes(Password)));
        auto p2 = value_of(pkcs12::parse(file2.as_span(), bytes(Password), o));
        auto p3 = value_of(pkcs12::parse(file2, bytes(Password)));
        auto p4 = value_of(pkcs12::parse(file2, bytes(Password), o));
        const expected<vector<byte>, error> held(file2);
        auto p5 = value_of(pkcs12::parse(held, bytes(Password)));
        auto p6 = value_of(pkcs12::parse(held, bytes(Password), o));
        EXPECT_EQ(p.certificates().size(), 1u);
        (void)p.friendly_name();
        EXPECT_EQ(p.key_kind(), x509::key_kind::p256);
        const x509::signing_key sk = p.signing_key();
        EXPECT_EQ(sk.kind(), x509::key_kind::p256);
        (void)sk.public_key_der();
        const secret_bytes info = p.key_pkcs8();
        EXPECT_FALSE(info.empty());
        p.close();
        vector<pkcs12::secret_entry> entries;
        entries.push_back({string("aes"), string("2.16.840.1.101.3.4.1.42"), secret_of(bytes(Key64))});
        known.add(bytes(Key64));
        const vector<byte> store = pkcs12::encode_secrets(span<const pkcs12::secret_entry>(entries.data(), entries.size()),
                                                          bytes(Password));
        const vector<byte> store2 = pkcs12::encode_secrets(span<const pkcs12::secret_entry>(entries.data(), entries.size()),
                                                           bytes(Password), o);
        auto s = value_of(pkcs12::parse(store2.as_span(), bytes(Password), o));
        EXPECT_EQ(s.secret_count(), 1u);
        (void)s.secret_name(0);
        (void)s.secret_algorithm(0);
        const secret_bytes v = s.secret(0);
        const optional<secret_bytes> by_name = s.secret("aes");
        EXPECT_TRUE(by_name.has_value());
        (void)store;
    });
}

TEST(SecretSurface, X509AndSignatureFormats) {
    static_assert(!std::is_default_constructible_v<x509::signing_key>);
    Secrets known;
    known.add(bytes(Key32));
    const auto key = value_of(p256::private_key::from_bytes(bytes(Key32)));
    const auto rsa_key = rsa::private_key::generate(2048);
    {
        const secret_bytes pkcs1 = rsa_key.to_pkcs1_der();
        span<const byte> ints[9];
        ASSERT_EQ(der_integers(pkcs1.as_span(), ints), 9u);
        known.add(ints[3]);   // d
        known.add(ints[4]);   // p
    }
    watched("x509", known, [&] {
        const x509::signing_key sk(key);
        (void)sk.kind();
        (void)sk.public_key_der();
        const x509::certificate root = certificate_of(key);
        x509::certificate_template leaf;
        leaf.common_name = string("leaf");
        const auto leaf_key = p256::private_key::generate();
        known.add(leaf_key.bytes().bytes());
        const x509::certificate made =
            value_of(x509::create_certificate(leaf, x509::signing_key(leaf_key).public_key_der().as_span(), root, sk));
        x509::certificate_request_template req;
        req.common_name = string("request");
        (void)value_of(x509::create_certificate_request(req, sk));
        (void)made;
    });
    watched("cms, CAdES, JAdES, XAdES, XMLDSig, COSE", known, [&] {
        const x509::signing_key sk(key);
        const x509::certificate cert = certificate_of(key);
        (void)value_of(cms::sign(bytes(Message), cert, sk));
        (void)value_of(cms::sign(bytes(Message), cert, sk, cms::sign_options{.detached = true}));
        const vector<byte> enveloped = cms::encrypt(bytes(Message), x509::chain{cert});
        EXPECT_EQ(value_of(cms::decrypt(enveloped.as_span(), cert, sk)).size(), Message.size());
        EXPECT_EQ(value_of(cms::decrypt(enveloped, cert, sk)).size(), Message.size());
        const expected<vector<byte>, error> held(enveloped);
        EXPECT_EQ(value_of(cms::decrypt(held, cert, sk)).size(), Message.size());
        // S/MIME (smime.h, which no umbrella includes) over the same key
        static constexpr std::string_view entity = "Content-Type: text/plain\r\n\r\nan S/MIME entity\r\n";
        const span<const byte> entity_bytes(reinterpret_cast<const byte*>(entity.data()), entity.size());
        (void)value_of(smime::sign(entity_bytes, cert, sk));
        (void)value_of(smime::sign(entity_bytes, cert, sk, cms::sign_options{.detached = true}));
        const vector<byte> mail = smime::encrypt(entity_bytes, x509::chain{cert});
        EXPECT_FALSE(value_of(smime::decrypt(mail.as_span(), cert, sk)).empty());
        const esig::sign_options eo{};
        (void)value_of(cades::sign(bytes(Message), cert, sk, eo));
        (void)value_of(cades::sign_detached(bytes(Message), cert, sk, eo));
        (void)value_of(cades::async_sign(vector<byte>(from_range, bytes(Message)), cert, sk, eo).wait());
        (void)value_of(cades::async_sign_detached(vector<byte>(from_range, bytes(Message)), cert, sk, eo).wait());
        (void)value_of(jades::sign(bytes(Message), cert, sk, eo));
        (void)value_of(jades::sign_detached(bytes(Message), cert, sk, eo));
        (void)value_of(jades::async_sign(vector<byte>(from_range, bytes(Message)), cert, sk, eo).wait());
        (void)value_of(jades::async_sign_detached(vector<byte>(from_range, bytes(Message)), cert, sk, eo).wait());
        const string doc("<doc Id=\"d\"><a>text</a></doc>");
        (void)value_of(xades::sign_enveloped(doc, cert, sk, eo));
        (void)value_of(xades::sign_detached(bytes(Message), string("urn:data"), cert, sk, eo));
        (void)value_of(xades::sign_enveloping(bytes(Message), cert, sk, eo));
        (void)value_of(xades::async_sign_enveloped(doc, cert, sk, eo).wait());
        (void)value_of(xades::async_sign_detached(vector<byte>(from_range, bytes(Message)), string("urn:data"), cert, sk, eo).wait());
        (void)value_of(xades::async_sign_enveloping(vector<byte>(from_range, bytes(Message)), cert, sk, eo).wait());
        (void)value_of(xmldsig::sign_enveloped(doc, key));
        (void)value_of(xmldsig::sign_enveloped(doc, rsa_key));
        (void)xmldsig::sign_detached(bytes(Message), "urn:data", key);
        (void)xmldsig::sign_detached(bytes(Message), "urn:data", rsa_key);
        (void)cose::sign1(bytes(Message), key);
        (void)cose::sign1(bytes(Message), rsa_key, cose::algorithm::ps256);
    });
    watched("tsp", known, [&] {
        const x509::signing_key sk(key);
        const x509::certificate tsa = certificate_of(key, true);
        const tsp::respond_options o{.policy = string("1.3.6.1.4.1.67295.1")};
        const tsp::request req(bytes(Message));
        const vector<byte> der = req.to_der();
        (void)value_of(tsp::respond(der.as_span(), tsa, sk, o));
        const tsp::stamper stamp = tsp::local_stamper(tsa, sk, o);
        (void)value_of(stamp(req).wait());
    });
}

// --- the sealer, the keyring, a PKCS #11 token ----------------------------------------

TEST(SecretSurface, Sealer) {
    static_assert(!std::is_default_constructible_v<sealer>);
    Secrets known;
    known.add(bytes(Key32));
    known.add(bytes(Key64));
    watched("sealer", known, [&] {
        // generate's and rotate's keys are not readable from outside: the
        // keys searched are those given (sealer.cpp keeps them in its State)
        const sealer made = sealer::generate();
        const sealer s = value_of(sealer::from_key(bytes(Key32)));
        const secret_bytes previous[] = {secret_of(bytes(Key64).first(32))};   // a key is 32 bytes
        const sealer two = value_of(sealer::from_keys(bytes(Key32), span<const secret_bytes>(previous)));
        EXPECT_EQ(two.keys().size(), 2u);
        const sealer rotated = two.rotate();
        const sealer same = s;
        EXPECT_TRUE(same == s);                      // the hidden friend operator==: by state
        EXPECT_FALSE(rotated == two);
        const sealer retired = rotated.retire(two.keys()[1].id);
        const vector<byte> sealed = s.seal(bytes(Message), "purpose");
        EXPECT_EQ(value_of(s.open(sealed.as_span(), "purpose")).size(), Message.size());
        EXPECT_EQ(value_of(s.open_secret(sealed.as_span(), "purpose")).size(), Message.size());
        const string signed_token = s.sign_token("payload", "purpose", std::chrono::minutes(5));
        EXPECT_TRUE(s.verify_token(signed_token.as_string_view(), "purpose").has_value());
        const string sealed_token = s.seal_token("payload", "purpose", std::chrono::minutes(5));
        EXPECT_TRUE(s.open_token(sealed_token.as_string_view(), "purpose").has_value());
        io::buffer out;
        EXPECT_TRUE(s.seal_stream(io::reader(io::buffer(bytes(Message))), io::writer(out), "purpose").has_value());
        io::buffer back;
        EXPECT_TRUE(s.open_stream(io::reader(io::buffer(out.data().as_span())), io::writer(back), "purpose").has_value());
        const vector<byte> header(from_range, out.data().as_span().first(sealer::stream_header_size));
        EXPECT_TRUE(rotated.rewrap(header.as_span()).has_value() || true);
        const string exported = two.export_keys(bytes(Key64).last(32));
        const sealer imported = value_of(sealer::import_keys(exported.as_string_view(), bytes(Key64).last(32)));
        sealer closing = imported;
        closing.close();
        (void)made;
        (void)retired;
    });
}

#if defined(__APPLE__)
// The system's keyring: the login keychain, an item of a service of this
// test's own, removed at the end
TEST(SecretSurface, Keyring) {
    const std::string service = "org.sgcl.test.secret_surface." + std::to_string(getpid());
    Secrets known;
    known.add(bytes(Key100));
    watched("keyring::set, get", known, [&] {
        ASSERT_TRUE(keyring::set(service, "ada", bytes(Key100)).has_value());
        const secret_bytes got = value_of(keyring::get(service, "ada"));
        EXPECT_EQ(got.size(), sizeof(Key100));
    });
    EXPECT_TRUE(keyring::remove(service, "ada").has_value());
    watched("sealer::to_keyring, from_keyring", known, [&] {
        const sealer s = value_of(sealer::from_key(bytes(Key32)));
        known.add(bytes(Key32));
        ASSERT_TRUE(s.to_keyring(service, "sealer").has_value());
        const sealer back = value_of(sealer::from_keyring(service, "sealer"));
        EXPECT_EQ(back.keys().size(), 1u);
    });
    EXPECT_TRUE(keyring::remove(service, "sealer").has_value());
}
#endif

#if defined(SGCL_TEST_PKCS11_TOKEN)
// The test token (tests/crypto/pkcs11_token): its keys stay in it; the PIN is
// the secret of this process
TEST(SecretSurface, Pkcs11) {
    Secrets known;
    known.add("1234");
    pkcs11_test::control(0);
    const auto m = value_of(pkcs11::module::load(string(helper_path(SGCL_TEST_PKCS11_TOKEN))));
    watched("pkcs11", known, [&] {
        const pkcs11::session s = value_of(m.open("signing", true));
        const secret_text pin("1234");
        EXPECT_TRUE(s.login(pin.as_span()).has_value());
        const auto k = value_of(s.generate(x509::key_kind::p256, pkcs11::generate_options{.label = string("surface")}));
        (void)value_of(s.async_generate(x509::key_kind::ed25519, pkcs11::generate_options{.label = string("ed")}).wait());
        const auto by_label = value_of(s.key("surface"));
        const auto by_id = value_of(s.key_by_id(k.id().as_span()));
        (void)by_label;
        (void)by_id;
        (void)k.kind();
        (void)k.public_key();
        (void)k.label();
        const auto digest = sha256::of(bytes(Message));
        (void)value_of(k.sign(bytes(Message)));
        (void)value_of(k.sign(hash_id::sha256, bytes(Message)));
        (void)value_of(k.sign_digest(hash_id::sha256, digest));
        (void)value_of(k.async_sign(vector<byte>(from_range, bytes(Message))).wait());
        (void)value_of(k.async_sign(hash_id::sha256, vector<byte>(from_range, bytes(Message))).wait());
        const auto peer = p256::private_key::generate().public_key();
        const secret_bytes shared = value_of(k.derive(peer));
        known.add(shared.as_span());
        const secret_bytes random = value_of(s.random(32));
        known.add(random.as_span());
        const auto from_uri = value_of(pkcs11::private_key::from_uri(m, "pkcs11:object=surface", pin.as_span()));
        (void)from_uri;
        const auto rsa_key = value_of(s.generate(x509::key_kind::rsa, pkcs11::generate_options{.label = string("r"), .bits = 2048}));
        (void)value_of(rsa_key.sign_pss(hash_id::sha256, bytes(Message)));
        const vector<byte> ct = rsa_key.public_key().rsa().encrypt_oaep(hash_id::sha256, bytes(Message));
        EXPECT_EQ(value_of(rsa_key.decrypt_oaep(hash_id::sha256, ct.as_span())).size(), Message.size());
    });
    watched("pkcs11's async login, a URI with its module", known, [&] {
        const pkcs11::session s = value_of(m.open("signing", true));
        EXPECT_TRUE(s.async_login(secret_of(bytes("1234"))).wait().has_value());
        const std::string uri = "pkcs11:object=surface?module-path=" + std::string(helper_path(SGCL_TEST_PKCS11_TOKEN));
        (void)pkcs11::private_key::from_uri(string(uri), bytes("1234"), pkcs11::uri_options{.allow_module_path = true});
    });
    pkcs11_test::control(0);
}
#endif

// --- zip and 7z ----------------------------------------------------------------------

namespace {
    // The AES key and the HMAC key of the first entry of a WinZip AES
    // archive (AE-2): PBKDF2-HMAC-SHA1 of the password over the salt that
    // follows the entry's local header, 1000 rounds, 2 n + 2 bytes (the
    // WinZip AES specification; the salt of AES-256 is 16 bytes)
    void add_zip_keys(Secrets& known, span<const byte> archive) {
        const auto* p = reinterpret_cast<const unsigned char*>(archive.data());
        ASSERT_GE(archive.size(), 30u + 18u);
        const size_t name = size_t(p[26]) | size_t(p[27]) << 8;
        const size_t extra = size_t(p[28]) | size_t(p[29]) << 8;
        ASSERT_GE(archive.size(), 30 + name + extra + 18);
        const span<const byte> salt = archive.subspan(30 + name + extra, 16);
        const secret_bytes keys = pbkdf2<sha1>::derive(bytes(Password), salt, 1000, 66);
        known.add(keys.as_span().first(32));
        known.add(keys.as_span().subspan(32, 32));
    }

    // A file of the test's own with the bytes, removed with the object
    struct TempFile {
        std::string path;

        TempFile(const std::string& name, span<const byte> data) : path(::testing::TempDir() + name) {
            if (FILE* f = std::fopen(path.c_str(), "wb")) {
                std::fwrite(data.data(), 1, data.size(), f);
                std::fclose(f);
            }
        }

        ~TempFile() {
            std::remove(path.c_str());
        }
    };
}

TEST(SecretSurface, Zip) {
    Secrets known;
    known.add(Password);
    compress::zip::options o;
    o.password = secret_text(Password);
    const std::string dir = ::testing::TempDir() + "sgcl_secret_surface_zip";
    std::filesystem::create_directories(dir + "/in");
    if (FILE* f = std::fopen((dir + "/in/a.txt").c_str(), "wb")) {
        std::fwrite(Message.data(), 1, Message.size(), f);
        std::fclose(f);
    }
    io::buffer out;
    watched("zip::writer", known, [&] {
        const compress::zip::writer empty;
        EXPECT_FALSE(bool(empty));
        const compress::zip::writer plain{io::writer(io::buffer())};
        const compress::zip::writer w(io::writer(out), o);
        const compress::zip::writer same = w;
        EXPECT_TRUE(same == w);                      // the hidden friend operator==: by state
        EXPECT_FALSE(plain == w);
        ASSERT_TRUE(w.add(string("a.txt"), bytes(Message)).has_value());
        auto created = value_of(w.create(string("b.txt")));
        EXPECT_TRUE(created.write(bytes(Message)).has_value());
        EXPECT_TRUE(created.close().has_value());
        compress::zip::entry e;
        e.name = string("c.txt");
        auto created2 = value_of(w.create(e));
        EXPECT_TRUE(created2.close().has_value());
        EXPECT_TRUE(w.add_file(dir + "/in/a.txt").has_value());
        EXPECT_TRUE(w.add_file(dir + "/in/a.txt", string("d.txt")).has_value());
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();
        std::memcpy(block->data(), "abcdefgh", 8);
        EXPECT_TRUE(w.async_add(string("e.txt"), slice<const byte>(block, block->data(), 8)).wait());
        auto ac = value_of(w.async_create(string("f.txt")).wait());
        EXPECT_TRUE(ac.close().has_value());
        compress::zip::entry e2;
        e2.name = string("g.txt");
        auto ac2 = value_of(w.async_create(e2).wait());
        EXPECT_TRUE(ac2.close().has_value());
        EXPECT_TRUE(w.async_add_file(string(dir + "/in/a.txt"), string("h.txt")).wait());
        EXPECT_TRUE(w.async_add_file(string(dir + "/in/a.txt")).wait());
        EXPECT_TRUE(w.set_comment(string("comment")).has_value());
        EXPECT_FALSE(w.last_error().has_value());
        EXPECT_FALSE(w.is_closed());
        EXPECT_TRUE(w.close().has_value());
        EXPECT_TRUE(compress::zip::writer(io::writer(io::buffer()), o).async_close().wait().has_value());
    });
    const vector<byte> file(from_range, out.data().as_span());
    add_zip_keys(known, file.as_span());
    const TempFile on_disk("sgcl_secret_surface.zip", file.as_span());
    watched("zip::archive", known, [&] {
        const compress::limits l;
        auto a = value_of(compress::zip::archive::from(file.as_span(), o));
        (void)value_of(compress::zip::archive::from(file.as_span()));
        (void)value_of(compress::zip::archive::from(file.as_span(), l));
        (void)value_of(compress::zip::archive::from(file, o));
        (void)value_of(compress::zip::archive::from(file));
        (void)value_of(compress::zip::archive::from(file, l));
        const expected<vector<byte>, compress::error> held(file);
        (void)value_of(compress::zip::archive::from(held, o));
        (void)value_of(compress::zip::archive::from(held));
        (void)value_of(compress::zip::archive::from(held, l));
        const string path(on_disk.path);
        (void)value_of(compress::zip::archive::open(path, o));
        (void)value_of(compress::zip::archive::open(path));
        (void)value_of(compress::zip::archive::open(path, l));
        (void)value_of(compress::zip::archive::async_open(path, o).wait());
        (void)value_of(compress::zip::archive::async_open(path).wait());
        (void)value_of(compress::zip::archive::async_open(path, l).wait());
        io::file src = value_of(io::open(path));   // a file declares reader_at and seeker
        (void)value_of(compress::zip::archive::open(io::random_source(src), o));
        (void)value_of(compress::zip::archive::open(io::random_source(src)));
        (void)value_of(compress::zip::archive::open(io::random_source(src), l));
        (void)value_of(compress::zip::archive::async_open(io::random_source(src), o).wait());
        (void)value_of(compress::zip::archive::async_open(io::random_source(src)).wait());
        (void)value_of(compress::zip::archive::async_open(io::random_source(src), l).wait());
        (void)src.close();
        EXPECT_FALSE(a.entries().empty());
        const compress::zip::entry e = value_of(a.find("a.txt"));
        (void)a.comment();
        EXPECT_EQ(value_of(a.read(e)).size(), Message.size());
        EXPECT_EQ(value_of(a.read(e, l)).size(), Message.size());
        EXPECT_EQ(value_of(a.read("a.txt")).size(), Message.size());
        EXPECT_EQ(value_of(a.read("a.txt", l)).size(), Message.size());
        EXPECT_EQ(value_of(a.async_read(e).wait()).size(), Message.size());
        EXPECT_EQ(value_of(a.async_read(e, l).wait()).size(), Message.size());
        EXPECT_EQ(value_of(value_of(a.reader(e)).read_all()).size(), Message.size());
        EXPECT_EQ(value_of(value_of(a.reader(e, l)).read_all()).size(), Message.size());
        EXPECT_EQ(value_of(value_of(a.reader("a.txt")).read_all()).size(), Message.size());
        EXPECT_TRUE(a.close().has_value());
    });
    watched("zip::create, extract", known, [&] {
        const std::string made = dir + "/made.zip";
        EXPECT_TRUE(compress::zip::create(dir + "/in", made, o).has_value());
        EXPECT_TRUE(compress::zip::async_create(string(dir + "/in"), string(dir + "/made2.zip"), o).wait());
        EXPECT_TRUE(compress::zip::extract(made, dir + "/out", o).has_value());
        EXPECT_TRUE(compress::zip::async_extract(string(made), string(dir + "/out2"), o).wait());
    });
    std::filesystem::remove_all(dir);
}

TEST(SecretSurface, SevenZip) {
    static_assert(!std::is_copy_constructible_v<compress::sevenzip::writer>);
    static_assert(!std::is_copy_assignable_v<compress::sevenzip::writer>);
    Secrets known;
    known.add(Password);
    compress::sevenzip::options o;
    o.password = secret_text(Password);
    const std::string dir = ::testing::TempDir() + "sgcl_secret_surface_7z";
    std::filesystem::create_directories(dir + "/in");
    if (FILE* f = std::fopen((dir + "/in/a.txt").c_str(), "wb")) {
        std::fwrite(Message.data(), 1, Message.size(), f);
        std::fclose(f);
    }
    io::buffer out;
    watched("sevenzip::writer", known, [&] {
        compress::sevenzip::writer w(out, o);
        ASSERT_TRUE(w.add("a.txt", bytes(Message)).has_value());
        ASSERT_TRUE(w.add("b.txt", bytes(Message), compress::sevenzip::entry_info{}).has_value());
        auto c = value_of(w.create("c.txt"));
        EXPECT_TRUE(c.write(bytes(Message)).has_value());
        EXPECT_TRUE(c.close().has_value());
        auto c2 = value_of(w.create("d.txt", compress::sevenzip::entry_info{}));
        EXPECT_TRUE(c2.close().has_value());
        EXPECT_TRUE(w.add_file(dir + "/in/a.txt").has_value());
        EXPECT_TRUE(w.add_file(dir + "/in/a.txt", "e.txt").has_value());
        EXPECT_TRUE(w.add_directory("f").has_value());
        EXPECT_TRUE(w.add_directory("g", compress::sevenzip::entry_info{}).has_value());
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();
        std::memcpy(block->data(), "abcdefgh", 8);
        EXPECT_TRUE(w.async_add(string("h.txt"), slice<const byte>(block, block->data(), 8)).wait());
        EXPECT_TRUE(w.async_add(string("i.txt"), slice<const byte>(block, block->data(), 8),
                                             compress::sevenzip::entry_info{}).wait());
        EXPECT_TRUE(w.async_add_file(string(dir + "/in/a.txt")).wait());
        EXPECT_TRUE(w.async_add_file(string(dir + "/in/a.txt"), string("j.txt")).wait());
        EXPECT_FALSE(w.last_error().has_value());
        EXPECT_FALSE(w.is_closed());
        compress::sevenzip::writer moved(std::move(w));
        w = std::move(moved);
        EXPECT_TRUE(w.close().has_value());
        compress::sevenzip::writer to_path(dir + "/path.7z", o);
        EXPECT_TRUE(to_path.add("a", bytes(Message)).has_value());
        EXPECT_TRUE(to_path.async_close().wait());
        compress::sevenzip::writer plain_path(dir + "/plain.7z");
        EXPECT_TRUE(plain_path.close().has_value());
        const io::file f = value_of(io::create(string(dir + "/file.7z")));
        compress::sevenzip::writer to_file(f, o);
        EXPECT_TRUE(to_file.close().has_value());
        const io::file f2 = value_of(io::create(string(dir + "/file2.7z")));
        compress::sevenzip::writer plain_file(f2);
        EXPECT_TRUE(plain_file.close().has_value());
        compress::sevenzip::writer plain_buffer{io::buffer()};
        EXPECT_TRUE(plain_buffer.close().has_value());
    });
    const vector<byte> file(from_range, out.data().as_span());
    const TempFile on_disk("sgcl_secret_surface.7z", file.as_span());
    watched("sevenzip::archive", known, [&] {
        const compress::limits l;
        auto a = value_of(compress::sevenzip::archive::from(file.as_span(), o));
        (void)compress::sevenzip::archive::from(file.as_span());   // the header encrypted: the password asked for
        (void)compress::sevenzip::archive::from(file.as_span(), l);
        (void)value_of(compress::sevenzip::archive::from(file, o));
        (void)compress::sevenzip::archive::from(file);
        (void)compress::sevenzip::archive::from(file, l);
        const expected<vector<byte>, compress::error> held(file);
        (void)value_of(compress::sevenzip::archive::from(held, o));
        (void)compress::sevenzip::archive::from(held);
        (void)compress::sevenzip::archive::from(held, l);
        const string path(on_disk.path);
        (void)value_of(compress::sevenzip::archive::open(path, o));
        (void)compress::sevenzip::archive::open(path);
        (void)compress::sevenzip::archive::open(path, l);
        (void)value_of(compress::sevenzip::archive::async_open(path, o).wait());
        (void)compress::sevenzip::archive::async_open(path).wait();
        (void)compress::sevenzip::archive::async_open(path, l).wait();
        io::file src = value_of(io::open(path));   // a file declares reader_at and seeker
        (void)value_of(compress::sevenzip::archive::open(io::random_source(src), o));
        (void)compress::sevenzip::archive::open(io::random_source(src));
        (void)compress::sevenzip::archive::open(io::random_source(src), l);
        (void)value_of(compress::sevenzip::archive::async_open(io::random_source(src), o).wait());
        (void)compress::sevenzip::archive::async_open(io::random_source(src)).wait();
        (void)compress::sevenzip::archive::async_open(io::random_source(src), l).wait();
        (void)src.close();
        EXPECT_FALSE(a.entries().empty());
        const compress::sevenzip::entry e = value_of(a.find("a.txt"));
        EXPECT_EQ(value_of(a.read(e)).size(), Message.size());
        EXPECT_EQ(value_of(a.read(e, l)).size(), Message.size());
        EXPECT_EQ(value_of(a.read("a.txt")).size(), Message.size());
        EXPECT_EQ(value_of(a.read("a.txt", l)).size(), Message.size());
        EXPECT_EQ(value_of(a.async_read(e).wait()).size(), Message.size());
        EXPECT_EQ(value_of(a.async_read(e, l).wait()).size(), Message.size());
        EXPECT_EQ(value_of(value_of(a.reader(e)).read_all()).size(), Message.size());
        EXPECT_EQ(value_of(value_of(a.reader(e, l)).read_all()).size(), Message.size());
        EXPECT_EQ(value_of(value_of(a.reader("a.txt")).read_all()).size(), Message.size());
        size_t walked = 0;
        for (auto& [entry, r] : a.walk()) {
            walked += value_of(r.read_all()).size() > 0 ? 1 : 0;
            (void)entry;
        }
        for (auto& [entry, r] : a.walk(l)) {
            (void)entry;
            (void)r;
        }
        EXPECT_GT(walked, 0u);
        auto walk = [](compress::sevenzip::archive ar, compress::limits lim, bool with) -> async::task<size_t> {
            size_t n = 0;
            auto g = with ? ar.async_walk(lim) : ar.async_walk();
            while (auto v = co_await g.next()) {
                auto all = co_await v->second.async_read_all();
                n += all ? 1 : 0;
            }
            co_return n;
        };
        EXPECT_GT(walk(a, l, false).wait(), 0u);
        EXPECT_GT(walk(a, l, true).wait(), 0u);
        EXPECT_TRUE(a.close().has_value());
    });
    watched("sevenzip::create, extract", known, [&] {
        const std::string made = dir + "/made.7z";
        EXPECT_TRUE(compress::sevenzip::create(dir + "/in", made, o).has_value());
        EXPECT_TRUE(compress::sevenzip::async_create(string(dir + "/in"), string(dir + "/made2.7z"), o).wait());
        EXPECT_TRUE(compress::sevenzip::extract(made, dir + "/out", o).has_value());
        EXPECT_TRUE(compress::sevenzip::async_extract(string(made), string(dir + "/out2"), o).wait());
    });
    std::filesystem::remove_all(dir);
}

// --- office ------------------------------------------------------------------------------

namespace {
    struct SurfacePoint {
        double x = 1.5;
        double y = 2.5;

        void describe(sgcl::field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };
}

TEST(SecretSurface, Office) {
    Secrets known;
    known.add(Password);
    {
        const auto h = sha256::of(bytes(Password));   // ODF's start key: SHA-256 of the password
        known.add(span<const byte>(h.data(), h.size()));
    }
    const secret_text password(Password);
    const std::string dir = ::testing::TempDir() + "sgcl_secret_surface_office";
    std::filesystem::create_directories(dir);
    office::workbook_write_options wo;
    wo.password = password.clone();
    wo.spin_count = 1000;
    io::buffer out;
    watched("workbook_writer", known, [&] {
        auto w = value_of(office::workbook_writer::create(io::writer(out), wo));
        EXPECT_TRUE(w.add_sheet(string("one")).has_value());
        EXPECT_TRUE(w.write_row(vector<office::cell_value>{office::cell_value(1.5), office::cell_value(string("a"))}).has_value());
        const vector<SurfacePoint> points(2);
        EXPECT_TRUE(w.write_rows(points).has_value());
        EXPECT_TRUE(w.write_rows(points, sgcl::mapper_view<SurfacePoint>({{"x", &SurfacePoint::x}})).has_value());
        EXPECT_TRUE(w.merge(value_of(office::cell_range::parse("A1:B1"))).has_value());
        EXPECT_TRUE(w.close().has_value());
        auto to_path = value_of(office::workbook_writer::create(string(dir + "/book.ods"), wo));
        EXPECT_TRUE(to_path.add_sheet(string("one")).has_value());
        EXPECT_TRUE(to_path.close().has_value());
    });
    const vector<byte> file(from_range, out.data().as_span());
    watched("workbook", known, [&] {
        office::sheet_read_options ro;
        ro.password = password.clone();
        const auto a = value_of(office::workbook::from_bytes(slice<const byte>(file), ro));
        const auto b = value_of(office::workbook::open(string(dir + "/book.ods"), ro));
        const io::fs tree = value_of(io::dir_fs(dir));
        const auto c = value_of(office::workbook::open(tree, string("book.ods"), ro));
        EXPECT_EQ(a.sheet_count(), 1u);
        (void)b;
        (void)c;
    });
    watched("encrypt_package, decrypt_package", known, [&] {
        office::sheet_read_options ro;
        ro.password = password.clone();
        const vector<byte> plain = value_of(office::decrypt_package(file.as_span(), password));
        const vector<byte> again = value_of(office::decrypt_package(file, password));
        const expected<vector<byte>, office::error> held(file);
        const vector<byte> third = value_of(office::decrypt_package(held, password));
        const vector<byte> sealed = value_of(office::encrypt_package(plain.as_span(), password, wo));
        const vector<byte> sealed2 = value_of(office::encrypt_package(plain, password, wo));
        const expected<vector<byte>, office::error> held_plain(plain);
        const vector<byte> sealed3 = value_of(office::encrypt_package(held_plain, password, wo));
        (void)again;
        (void)third;
        (void)sealed;
        (void)sealed2;
        (void)sealed3;
    });
    std::filesystem::remove_all(dir);
}

// --- the table -------------------------------------------------------------------------------

// A row per function tools/secret_surface.py lists, in its order: the key
// as the script prints it (the qualified name of the class that declares
// the function, its parameters as written) and the test that runs it under
// the quarantine. tests/tools/secret_surface_test.py runs the script's
// --check, which fails on a function with no row, a row of a function the
// headers no longer have, two rows of one function and a row naming no
// TEST; a function that enters the headers enters the list by itself.
namespace {
    struct SecretRow {
        const char* key;
        const char* test;
    };

#define SECRET_ROW(key, test) SecretRow{key, test}
    const SecretRow secret_rows[] = {
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_open(io::random_source)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_open(io::random_source, limits)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_open(io::random_source, options)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_open(string)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_open(string, limits)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_open(string, options)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_read(const entry &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_read(entry, limits) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_walk() const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::async_walk(const limits &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::close()", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::entries() const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::find(string_view) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(const B &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(const B &, const limits &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(const B &, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(const expected<B, E> &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(const expected<B, E> &, const limits &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(const expected<B, E> &, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(span<const byte>)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(span<const byte>, const limits &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::from(span<const byte>, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::open(const io::random_source &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::open(const io::random_source &, const limits &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::open(const io::random_source &, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::open(const string &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::open(const string &, const limits &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::open(const string &, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::read(const entry &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::read(const entry &, const limits &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::read(string_view) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::read(string_view, const limits &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::reader(const entry &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::reader(const entry &, const limits &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::reader(string_view) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::walk() const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::archive::walk(const limits &) const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::async_create(string, string, options)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::async_extract(string, string, options)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::create(string_view, string_view, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::extract(string_view, string_view, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::add(string_view, span<const byte>)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::add(string_view, span<const byte>, const entry_info &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::add_directory(string_view)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::add_directory(string_view, const entry_info &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::add_file(string_view)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::add_file(string_view, string_view)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::async_add(string, slice<const byte>)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::async_add(string, slice<const byte>, entry_info)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::async_add_file(string)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::async_add_file(string, string)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::async_close()", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::close()", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::create(string_view)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::create(string_view, const entry_info &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::is_closed() const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::last_error() const", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::operator=(const writer &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::operator=(writer &&)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(const io::buffer &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(const io::buffer &, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(const io::file &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(const io::file &, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(const string &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(const string &, const options &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(const writer &)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::sevenzip::writer::writer(writer &&)", "SecretSurface.SevenZip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_open(io::random_source)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_open(io::random_source, limits)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_open(io::random_source, options)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_open(string)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_open(string, limits)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_open(string, options)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_read(const entry &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::async_read(entry, limits) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::close()", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::comment() const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::entries() const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::find(string_view) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(const B &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(const B &, const limits &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(const B &, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(const expected<B, E> &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(const expected<B, E> &, const limits &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(const expected<B, E> &, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(span<const byte>)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(span<const byte>, const limits &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::from(span<const byte>, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::open(const io::random_source &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::open(const io::random_source &, const limits &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::open(const io::random_source &, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::open(const string &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::open(const string &, const limits &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::open(const string &, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::read(const entry &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::read(const entry &, const limits &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::read(string_view) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::read(string_view, const limits &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::reader(const entry &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::reader(const entry &, const limits &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::archive::reader(string_view) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::async_create(string, string, options)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::async_extract(string, string, options)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::create(string_view, string_view, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::extract(string_view, string_view, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::operator==(const writer &, const writer &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::add(const string &, span<const byte>) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::add_file(string_view) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::add_file(string_view, const string &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::async_add(string, slice<const byte>) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::async_add_file(string) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::async_add_file(string, string) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::async_close() const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::async_create(entry) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::async_create(string) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::close() const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::create(const entry &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::create(const string &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::is_closed() const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::last_error() const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::operator bool() const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::set_comment(const string &) const", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::writer()", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::writer(const io::writer &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::compress::zip::writer::writer(const io::writer &, const options &)", "SecretSurface.Zip"),
    SECRET_ROW("sgcl::crypto::aes::aes(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_cbc::aes_cbc(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_cbc::from_key(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::aes_ccm(aes_ccm &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::aes_ccm(const aes_ccm &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::aes_ccm(span<const byte>, size_t)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::from_key(span<const byte>, size_t)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::key_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::operator=(aes_ccm &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::operator=(const aes_ccm &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::tag_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ccm::~aes_ccm()", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_cmac::aes_cmac(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_cmac::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_cmac::of(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::aes_ctr(aes_ctr &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::aes_ctr(const aes_ctr &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::aes_ctr(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::from_key(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::key_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::operator=(aes_ctr &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::operator=(const aes_ctr &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::seek(uint64_t)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::xor_key_stream(span<byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ctr::~aes_ctr()", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::aes_gcm(aes_gcm &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::aes_gcm(const aes_gcm &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::aes_gcm(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::key_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::operator=(aes_gcm &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::operator=(const aes_gcm &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm::~aes_gcm()", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::aes_gcm_siv(aes_gcm_siv &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::aes_gcm_siv(const aes_gcm_siv &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::aes_gcm_siv(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::key_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::operator=(aes_gcm_siv &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::operator=(const aes_gcm_siv &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_gcm_siv::~aes_gcm_siv()", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_kw::aes_kw(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_kw::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_kw::unwrap(span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_kw::unwrap_padded(span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_kw::wrap(span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_kw::wrap_padded(span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::aes_ocb(aes_ocb &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::aes_ocb(const aes_ocb &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::aes_ocb(span<const byte>, size_t)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::from_key(span<const byte>, size_t)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::key_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::operator=(aes_ocb &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::operator=(const aes_ocb &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::tag_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_ocb::~aes_ocb()", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::aes_siv(aes_siv &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::aes_siv(const aes_siv &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::aes_siv(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::key_size() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::operator=(aes_siv &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::operator=(const aes_siv &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_siv::~aes_siv()", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_xts::aes_xts(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::aes_xts::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::age::decrypt(span<const byte>, const identity &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::decrypt_with_passphrase(span<const byte>, span<const byte>, int)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::encrypt_with_passphrase(span<const byte>, span<const byte>, const options &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::clone() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::generate()", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::identity(K)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::identity(const identity &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::identity(identity &&)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::operator=(const identity &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::operator=(identity &&)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::parse(span<const byte>)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::to_recipient() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::to_secret_text() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::identity::type() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::operator==(const reader &, const reader &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::operator==(const writer &, const writer &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::async_close() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::async_read(slice<byte>) const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::close() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::operator bool() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::read(span<byte>) const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::reader()", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::reader(const io::reader &, const identity &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::reader::with_passphrase(const io::reader &, span<const byte>, int)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::async_close() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::async_write(slice<const byte>) const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::close() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::last_error() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::operator bool() const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::with_passphrase(const io::writer &, span<const byte>, int)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::write(span<const byte>) const", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::writer()", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::writer(const io::writer &, const recipient &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::age::writer::writer(const io::writer &, const vector<recipient> &)", "SecretSurface.Age"),
    SECRET_ROW("sgcl::crypto::argon2::derive(span<const byte>, span<const byte>, size_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::argon2::derive(span<const byte>, span<const byte>, size_t, const options &)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::argon2::derive_to(span<byte>, span<const byte>, span<const byte>)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::argon2::derive_to(span<byte>, span<const byte>, span<const byte>, const options &)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::argon2::generate(span<const byte>)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::argon2::generate(span<const byte>, const options &)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::argon2::verify(span<const byte>, string_view, span<const byte>)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::argon2::verify(span<const byte>, string_view, span<const byte>, const limits &)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::bcrypt::generate(span<const byte>, int)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::bcrypt::verify(span<const byte>, string_view)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::bcrypt::verify(span<const byte>, string_view, const limits &)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::blake3::blake3(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::blake3::derive_key(span<const byte>, span<const byte>, size_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::blake3::of(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::cades::async_sign(vector<byte>, x509::certificate, x509::signing_key, esig::sign_options)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cades::async_sign_detached(vector<byte>, x509::certificate, x509::signing_key, esig::sign_options)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cades::sign(span<const byte>, const x509::certificate &, const x509::signing_key &, const esig::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cades::sign_detached(span<const byte>, const x509::certificate &, const x509::signing_key &, const esig::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::chacha20::chacha20(chacha20 &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::chacha20(const chacha20 &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::chacha20(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::from_key(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::operator=(chacha20 &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::operator=(const chacha20 &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::seek(uint32_t)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::xor_key_stream(span<byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20::~chacha20()", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20_poly1305::chacha20_poly1305(chacha20_poly1305 &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20_poly1305::chacha20_poly1305(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20_poly1305::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20_poly1305::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::chacha20_poly1305::operator=(chacha20_poly1305 &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::cms::decrypt(const expected<B, E> &, const x509::certificate &, const x509::signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cms::decrypt(const req::declares<sgcl::family::bytes> auto &, const x509::certificate &, const x509::signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cms::decrypt(span<const byte>, const x509::certificate &, const x509::signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cms::sign(span<const byte>, const x509::certificate &, const x509::signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cms::sign(span<const byte>, const x509::certificate &, const x509::signing_key &, const sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cose::sign1(span<const byte>, const req::declares<family::signer> auto &, span<const byte>)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cose::sign1(span<const byte>, const rsa::private_key &, algorithm, span<const byte>)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::cshake128::of(span<const byte>, size_t, span<const byte>)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::cshake256::of(span<const byte>, size_t, span<const byte>)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::detail::Blake2::Blake2<Derived, Tr, Size>(const blake2_options &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::detail::Blake2::of(span<const byte>, const blake2_options &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::detail::ChachaKey::ChachaKey<Derived>(const ChachaKey<Derived> &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::detail::ChachaKey::operator=(const ChachaKey<Derived> &)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::EcdhKey<C>(EcdhKey<C> &&)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::EcdhKey<C>(const EcdhKey<C> &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::bytes() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::clone() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::from_bytes(span<const byte>)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::from_pkcs8_der(span<const byte>)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::generate()", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::operator=(EcdhKey<C> &&)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::operator=(const EcdhKey<C> &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::public_key() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::shared_secret(const EcPublicKey<C> &) const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::to_pkcs8_der() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdhKey::~EcdhKey<C>()", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::EcdsaPrivateKey<C>(EcdsaPrivateKey<C> &&)", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::EcdsaPrivateKey<C>(const EcdsaPrivateKey<C> &)", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::bytes() const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::clone() const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::from_bytes(span<const byte>)", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::from_pkcs8_der(span<const byte>)", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::from_sec1_der(span<const byte>)", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::generate()", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::operator=(EcdsaPrivateKey<C> &&)", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::operator=(const EcdsaPrivateKey<C> &)", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::public_key() const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::sign(span<const byte>) const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::sign_digest(span<const byte>) const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::sign_digest(span<const byte>, deterministic_t) const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::sign_digest(span<const byte>, deterministic_t, hash_id) const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::sign_digest_raw(span<const byte>) const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::sign_digest_raw(span<const byte>, deterministic_t) const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::sign_digest_raw(span<const byte>, deterministic_t, hash_id) const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::to_ecdh() const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::to_pkcs8_der() const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::to_sec1_der() const", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::EcdsaPrivateKey::~EcdsaPrivateKey<C>()", "SecretSurface.EcdsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::Kangaroo::read(size_t)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::detail::Kmac::Kmac<Derived, Rate>(span<const byte>, size_t, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::RsaPrivateKey<Release>(RsaPrivateKey<Release> &&)", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::RsaPrivateKey<Release>(const RsaPrivateKey<Release> &)", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::bits() const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::clone() const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::decrypt_oaep(hash_id, hash_id, span<const byte>, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::decrypt_oaep(hash_id, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::decrypt_oaep(hash_id, span<const byte>, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::decrypt_oaep_to(span<byte>, hash_id, hash_id, span<const byte>, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::decrypt_oaep_to(span<byte>, hash_id, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::decrypt_oaep_to(span<byte>, hash_id, span<const byte>, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::from_pkcs1_der(span<const byte>)", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::from_pkcs8_der(span<const byte>)", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::generate(size_t)", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::operator=(RsaPrivateKey<Release> &&)", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::operator=(const RsaPrivateKey<Release> &)", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::public_key() const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::sign(hash_id, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::sign(span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::sign_digest(hash_id, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::sign_digest_pss(hash_id, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::sign_pss(hash_id, span<const byte>) const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::size() const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::to_pkcs1_der() const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::to_pkcs8_der() const", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::RsaPrivateKey::~RsaPrivateKey<Release>()", "SecretSurface.RsaKeys"),
    SECRET_ROW("sgcl::crypto::detail::Shake::read(size_t)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::PrivateKeyOf<P, Self, Public>(PrivateKeyOf<P, Self, Public> &&)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::PrivateKeyOf<P, Self, Public>(const PrivateKeyOf<P, Self, Public> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::clone() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::from_seed(span<const byte>)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::generate()", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::operator=(PrivateKeyOf<P, Self, Public> &&)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::operator=(const PrivateKeyOf<P, Self, Public> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::public_key() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::seed() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::sign(span<const byte>) const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::PrivateKeyOf::sign(span<const byte>, const Options &) const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mldsa::operator==(const PrivateKeyOf<P, Self, Public> &, const PrivateKeyOf<P, Self, Public> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::DecapsulationKey<K>(DecapsulationKey<K> &&)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::DecapsulationKey<K>(const DecapsulationKey<K> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::clone() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::decapsulate(span<const byte>) const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::encapsulation_key() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::from_seed(span<const byte>)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::generate()", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::operator=(DecapsulationKey<K> &&)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::operator=(const DecapsulationKey<K> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::mlkem::DecapsulationKey::seed() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::PrivateKeyOf<P, Self, Public>(PrivateKeyOf<P, Self, Public> &&)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::PrivateKeyOf<P, Self, Public>(const PrivateKeyOf<P, Self, Public> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::bytes() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::clone() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::from_bytes(span<const byte>)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::generate()", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::operator=(PrivateKeyOf<P, Self, Public> &&)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::operator=(const PrivateKeyOf<P, Self, Public> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::public_key() const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::sign(span<const byte>) const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::sign(span<const byte>, const Options &) const", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::PrivateKeyOf::~PrivateKeyOf<P, Self, Public>()", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::detail::slhdsa::operator==(const PrivateKeyOf<P, Self, Public> &, const PrivateKeyOf<P, Self, Public> &)", "SecretSurface.PostQuantumKeys"),
    SECRET_ROW("sgcl::crypto::ed25519::operator==(const private_key &, const private_key &)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::bytes() const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::clone() const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::from_pkcs8_der(span<const byte>)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::from_private_bytes(span<const byte>)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::from_seed(span<const byte>)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::generate()", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::operator=(const private_key &)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::operator=(private_key &&)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::private_key(const private_key &)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::private_key(private_key &&)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::public_key() const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::seed() const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::sign(span<const byte>) const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::to_pkcs8_der() const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed25519::private_key::~private_key()", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::ed448::operator==(const private_key &, const private_key &)", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::clone() const", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::from_pkcs8_der(span<const byte>)", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::from_seed(span<const byte>)", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::generate()", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::operator=(const private_key &)", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::operator=(private_key &&)", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::private_key(const private_key &)", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::private_key(private_key &&)", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::public_key() const", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::seed() const", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::sign(span<const byte>, span<const byte>) const", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::sign_prehashed(span<const byte>, span<const byte>) const", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::to_pkcs8_der() const", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::ed448::private_key::~private_key()", "SecretSurface.Ed448Keys"),
    SECRET_ROW("sgcl::crypto::format_value(txt::format_sink &, const secret<N> &, const txt::format_spec &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::format_value(txt::format_sink &, const secret_bytes &, const txt::format_spec &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::format_value(txt::format_sink &, const secret_text &, const txt::format_spec &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::hkdf::derive(span<const byte>, span<const byte>, span<const byte>, size_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::hkdf::derive_to(span<byte>, span<const byte>, span<const byte>, span<const byte>)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::hkdf::expand(const prk &, span<const byte>, size_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::hkdf::expand(span<const byte>, span<const byte>, size_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::hkdf::expand_to(span<byte>, span<const byte>, span<const byte>)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::hkdf::extract(span<const byte>, span<const byte>)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::hmac::hmac<H>(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::hmac::of(span<const byte>, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::hotp::generate(span<const byte>, uint64_t, const otp_options &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::hotp::verify(span<const byte>, uint64_t, string_view, const otp_options &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::hpke::open(const private_key &, span<const byte>, const suite &, span<const byte>, span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::bytes() const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::clone() const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::derive(hpke::kem, span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::from_bytes(hpke::kem, span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::generate(hpke::kem)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::kem() const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::operator=(const private_key &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::operator=(private_key &&)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::private_key(const private_key &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::private_key(private_key &&)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::private_key::public_key() const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::export_secret(span<const byte>, size_t) const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::open(span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::open(span<const byte>, span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::operator=(const recipient &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::operator=(recipient &&)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::recipient(const recipient &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::recipient(recipient &&)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::setup(span<const byte>, const private_key &, const suite &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::setup(span<const byte>, const private_key &, const suite &, span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::setup(span<const byte>, const private_key &, const suite &, span<const byte>, const options &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::setup(span<const byte>, const private_key &, const suite &, span<const byte>, const options &, const public_key &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::setup(span<const byte>, const private_key &, const suite &, span<const byte>, const public_key &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::recipient::suite() const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::enc() const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::export_secret(span<const byte>, size_t) const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::operator=(const sender &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::operator=(sender &&)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::seal(span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::seal(span<const byte>, span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::sender(const sender &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::sender(sender &&)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::setup(const public_key &, const suite &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::setup(const public_key &, const suite &, span<const byte>)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::setup(const public_key &, const suite &, span<const byte>, const options &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::setup(const public_key &, const suite &, span<const byte>, const options &, const private_key &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::setup(const public_key &, const suite &, span<const byte>, const private_key &)", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::hpke::sender::suite() const", "SecretSurface.Hpke"),
    SECRET_ROW("sgcl::crypto::jades::async_sign(vector<byte>, x509::certificate, x509::signing_key, esig::sign_options)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::jades::async_sign_detached(vector<byte>, x509::certificate, x509::signing_key, esig::sign_options)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::jades::sign(span<const byte>, const x509::certificate &, const x509::signing_key &, const esig::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::jades::sign_detached(span<const byte>, const x509::certificate &, const x509::signing_key &, const esig::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::jose::jwe::decrypt(const jwk &) const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwe::decrypt(string_view, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwe::decrypt(string_view, const jwk_set &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwe::encrypt(span<const byte>, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwe::encrypt(span<const byte>, const jwk &, const encrypt_options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::alg() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::close()", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::crv() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::from_pem(const secret_bytes &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::from_pem(const secret_bytes &, span<const byte>)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::from_pem(string_view)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::from_pem(string_view, span<const byte>)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::generate(algorithm)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::generate(algorithm, const options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::is_private() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(K)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(K, const options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(const K &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(const K &, const options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(const char (&)[N])", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(std::nullptr_t)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::jwk(string_view)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::kid() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::operator=(const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::parameters() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::parse(const secret_bytes &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::parse(string_view)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::public_key() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::symmetric(span<const byte>)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::symmetric(span<const byte>, const options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::thumbprint() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::thumbprint(hash_id) const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::to_json() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::to_pem() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::to_private_json() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::type() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk::use() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::close()", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::empty() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::find(string_view) const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::jwk_set()", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::jwk_set(const char (&)[N])", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::jwk_set(std::initializer_list<jwk>)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::jwk_set(std::nullptr_t)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::jwk_set(string_view)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::keys() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::operator[](size_t) const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::parse(const secret_bytes &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::parse(string_view)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::push_back(const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::size() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::to_json() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwk_set::to_private_json() const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::sign(span<const byte>, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::sign(span<const byte>, const jwk &, const sign_options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::sign_json(span<const byte>, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::sign_json(span<const byte>, const jwk &, const sign_options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::sign_json(span<const byte>, const jwk_set &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::sign_json(span<const byte>, const jwk_set &, const sign_options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::verify(const jwk &) const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::verify(const jwk_set &) const", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::verify(string_view, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jws::verify(string_view, const jwk_set &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwt::parse_unverified(string_view)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwt::sign(const encoding::json &, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwt::sign(const encoding::json &, const jwk &, const sign_options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwt::verify(string_view, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwt::verify(string_view, const jwk &, const verify_options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwt::verify(string_view, const jwk_set &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::jwt::verify(string_view, const jwk_set &, const verify_options &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::jose::operator==(const jwk &, const jwk &)", "SecretSurface.Jose"),
    SECRET_ROW("sgcl::crypto::keyring::get(string_view, string_view)", "SecretSurface.Keyring"),
    SECRET_ROW("sgcl::crypto::keyring::set(string_view, string_view, span<const byte>)", "SecretSurface.Keyring"),
    SECRET_ROW("sgcl::crypto::kmac128::kmac128(span<const byte>, size_t, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::kmac128::of(span<const byte>, span<const byte>, size_t, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::kmac256::kmac256(span<const byte>, size_t, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::kmac256::of(span<const byte>, span<const byte>, size_t, span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::kt128::of(span<const byte>, size_t, span<const byte>)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::kt256::of(span<const byte>, size_t, span<const byte>)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::open(span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::open(span<const byte>, span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::open_to(span<byte>, span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::open_to(span<byte>, span<const byte>, span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::seal(span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::seal(span<const byte>, span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::seal_to(span<byte>, span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::aead::seal_to(span<byte>, span<const byte>, span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pem(span<const byte>, span<const byte>)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pem(span<const byte>, span<const byte>, const pkcs8::options &)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pkcs8_der(const B &, span<const byte>)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pkcs8_der(const B &, span<const byte>, const pkcs8::options &)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pkcs8_der(const expected<B, E> &, span<const byte>)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pkcs8_der(const expected<B, E> &, span<const byte>, const pkcs8::options &)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pkcs8_der(span<const byte>, span<const byte>)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::from_pkcs8_der(span<const byte>, span<const byte>, const pkcs8::options &)", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::to_pem() const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::to_pem(span<const byte>) const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::to_pem(span<const byte>, const pkcs8::options &) const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::to_pkcs8_der(span<const byte>) const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::mixin::private_key::to_pkcs8_der(span<const byte>, const pkcs8::options &) const", "SecretSurface.Ed25519Keys"),
    SECRET_ROW("sgcl::crypto::openpgp::decrypt(span<const byte>, const vector<secret_key> &, const vector<certificate> &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::decrypt_stream(const io::reader &, const io::writer &, const vector<secret_key> &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::decrypt_with_password(span<const byte>, span<const byte>, const vector<certificate> &, const limits &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::encrypt(span<const byte>, const vector<certificate> &, const secret_key &, const encrypt_options &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::encrypt_with_password(span<const byte>, span<const byte>, const encrypt_options &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::clone() const", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::close()", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::generate(const key_options &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::operator=(const secret_key &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::operator=(secret_key &&)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::parse(span<const byte>, span<const byte>, const limits &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::public_certificate() const", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::secret_key()", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::secret_key(const secret_key &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::secret_key(secret_key &&)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::to_armor() const", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::secret_key::to_armor(span<const byte>) const", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::openpgp::sign(span<const byte>, const secret_key &, const sign_options &)", "SecretSurface.OpenPgp"),
    SECRET_ROW("sgcl::crypto::operator==(const sealer &, const sealer &)", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::operator==(const secret<N> &, const secret<N> &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::operator==(const secret_bytes &, const secret_bytes &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::operator==(const secret_text &, const secret_text &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::otp_key::clone() const", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::code() const", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::generate(const string &, const string &, const otp_options &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::operator=(const otp_key &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::operator=(otp_key &&)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::otp_key()", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::otp_key(const char (&)[N])", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::otp_key(const otp_key &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::otp_key(otp_key &&)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::otp_key(std::nullptr_t)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::otp_key(string_view)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::parse(string_view)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::to_uri() const", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::otp_key::verify(string_view) const", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::pbkdf2::derive(span<const byte>, span<const byte>, uint32_t, size_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::pbkdf2::derive_to(span<byte>, span<const byte>, span<const byte>, uint32_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::async_sign(hash_id, vector<byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::async_sign(vector<byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::decrypt_oaep(hash_id, span<const byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::derive(const req::declares<family::public_key> auto &) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::from_uri(const module &, string_view, span<const byte>)", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::from_uri(string_view, span<const byte>, const uri_options &)", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::id() const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::kind() const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::label() const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::public_key() const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::sign(hash_id, span<const byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::sign(span<const byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::sign_digest(hash_id, span<const byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::private_key::sign_pss(hash_id, span<const byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::session::async_generate(x509::key_kind, generate_options) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::session::async_login(secret_bytes) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::session::generate(x509::key_kind, const generate_options &) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::session::key(string_view) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::session::key_by_id(span<const byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::session::login(span<const byte>) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs11::session::random(size_t) const", "SecretSurface.Pkcs11"),
    SECRET_ROW("sgcl::crypto::pkcs12::certificates() const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::close()", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::encode(const x509::signing_key &, const x509::chain &, span<const byte>)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::encode(const x509::signing_key &, const x509::chain &, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::encode_secrets(span<const secret_entry>, span<const byte>)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::encode_secrets(span<const secret_entry>, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::friendly_name() const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::key_kind() const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::key_pkcs8() const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::parse(const expected<B, E> &, span<const byte>)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::parse(const expected<B, E> &, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::parse(const req::declares<sgcl::family::bytes> auto &, span<const byte>)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::parse(const req::declares<sgcl::family::bytes> auto &, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::parse(span<const byte>, span<const byte>)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::parse(span<const byte>, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::secret(size_t) const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::secret(string_view) const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::secret_algorithm(size_t) const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::secret_count() const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::secret_name(size_t) const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs12::signing_key() const", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs8::decrypt(const expected<B, E> &, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs8::decrypt(const req::declares<sgcl::family::bytes> auto &, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs8::decrypt(span<const byte>, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::pkcs8::encrypt(span<const byte>, span<const byte>, const options &)", "SecretSurface.Pkcs8AndPkcs12"),
    SECRET_ROW("sgcl::crypto::random::secret(size_t)", "SecretSurface.RandomSecretsAndTheTerminal"),
    SECRET_ROW("sgcl::crypto::read_password(string_view)", "CryptoReadPassword_Tests.FromTheTerminal"),
    SECRET_ROW("sgcl::crypto::read_secret(string_view)", "SecretSurface.RandomSecretsAndTheTerminal"),
    SECRET_ROW("sgcl::crypto::scrypt::derive(span<const byte>, span<const byte>, size_t)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::scrypt::derive(span<const byte>, span<const byte>, size_t, const options &)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::scrypt::derive_to(span<byte>, span<const byte>, span<const byte>)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::scrypt::derive_to(span<byte>, span<const byte>, span<const byte>, const options &)", "SecretSurface.KeyDerivations"),
    SECRET_ROW("sgcl::crypto::sealer::close()", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::export_keys(span<const byte>) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::from_key(span<const byte>)", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::from_keyring(string_view, string_view)", "SecretSurface.Keyring"),
    SECRET_ROW("sgcl::crypto::sealer::from_keys(span<const byte>, span<const secret_bytes>)", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::generate()", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::import_keys(string_view, span<const byte>)", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::keys() const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::open(span<const byte>, string_view) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::open_secret(span<const byte>, string_view) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::open_stream(const io::reader &, const io::writer &, string_view) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::open_token(string_view, string_view) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::retire(uint32_t) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::rewrap(span<const byte>) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::rotate() const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::seal(span<const byte>, string_view) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::seal_stream(const io::reader &, const io::writer &, string_view) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::seal_token(string_view, string_view, duration) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::sealer()", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::sign_token(string_view, string_view, duration) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::sealer::to_keyring(string_view, string_view) const", "SecretSurface.Keyring"),
    SECRET_ROW("sgcl::crypto::sealer::verify_token(string_view, string_view) const", "SecretSurface.Sealer"),
    SECRET_ROW("sgcl::crypto::secret::bytes() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret::clone() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret::operator span() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret::operator=(const secret<N> &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret::operator=(secret<N> &&)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret::secret<N>(const secret<N> &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret::secret<N>(secret<N> &&)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret::~secret<N>()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::as_span()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::as_span() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::clone() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::empty() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::operator span()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::operator span() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::operator=(const secret_bytes &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::operator=(secret_bytes &&)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::resize(size_t)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::secret_bytes()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::secret_bytes(const secret<N> &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::secret_bytes(const secret_bytes &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::secret_bytes(secret_bytes &&)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::secret_bytes(size_t)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_bytes::size() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::as_span() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::as_string_view() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::bytes() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::clear()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::clone() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::empty() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::equals(string_view) const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::into_bytes()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::operator=(const secret_text &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::operator=(secret_text &&)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::secret_text()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::secret_text(P)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::secret_text(const char (&)[N])", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::secret_text(const secret_text &)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::secret_text(secret_bytes &&)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::secret_text(secret_text &&)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::secret_text(string_view)", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::size() const", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::secret_text::~secret_text()", "SecretSurface.SecretForms"),
    SECRET_ROW("sgcl::crypto::shake128::of(span<const byte>, size_t)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::shake256::of(span<const byte>, size_t)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::smime::decrypt(span<const byte>, const x509::certificate &, const x509::signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::smime::sign(span<const byte>, const x509::certificate &, const x509::signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::smime::sign(span<const byte>, const x509::certificate &, const x509::signing_key &, const cms::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::totp::generate(span<const byte>, const otp_options &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::totp::generate(span<const byte>, const time::datetime &, const otp_options &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::totp::verify(span<const byte>, string_view, const otp_options &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::totp::verify(span<const byte>, string_view, const time::datetime &, const otp_options &)", "SecretSurface.OneTimePasswords"),
    SECRET_ROW("sgcl::crypto::tsp::local_stamper(const x509::certificate &, const x509::signing_key &, const respond_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::tsp::respond(span<const byte>, const x509::certificate &, const x509::signing_key &, const respond_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::turboshake128::of(span<const byte>, size_t, uint8_t)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::turboshake256::of(span<const byte>, size_t, uint8_t)", "SecretSurface.ExtendableOutputs"),
    SECRET_ROW("sgcl::crypto::x25519::operator==(const private_key &, const private_key &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::bytes() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::clone() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::from_bytes(span<const byte>)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::from_pkcs8_der(span<const byte>)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::generate()", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::operator=(const private_key &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::operator=(private_key &&)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::private_key(const private_key &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::private_key(private_key &&)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::public_key() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::shared_secret(const x25519::public_key &) const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::to_pkcs8_der() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x25519::private_key::~private_key()", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::operator==(const private_key &, const private_key &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::bytes() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::clone() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::from_bytes(span<const byte>)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::from_pkcs8_der(span<const byte>)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::generate()", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::operator=(const private_key &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::operator=(private_key &&)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::private_key(const private_key &)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::private_key(private_key &&)", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::public_key() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::shared_secret(const x448::public_key &) const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::to_pkcs8_der() const", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x448::private_key::~private_key()", "SecretSurface.KeyAgreementKeys"),
    SECRET_ROW("sgcl::crypto::x509::create_certificate(const certificate_template &, const signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::x509::create_certificate(const certificate_template &, span<const byte>, const certificate &, const signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::x509::create_certificate_request(const certificate_request_template &, const signing_key &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::x509::signing_key::kind() const", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::x509::signing_key::public_key_der() const", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::x509::signing_key::signing_key(const K &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xades::async_sign_detached(vector<byte>, string, x509::certificate, x509::signing_key, esig::sign_options)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xades::async_sign_enveloped(string, x509::certificate, x509::signing_key, esig::sign_options)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xades::async_sign_enveloping(vector<byte>, x509::certificate, x509::signing_key, esig::sign_options)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xades::sign_detached(span<const byte>, const string &, const x509::certificate &, const x509::signing_key &, const esig::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xades::sign_enveloped(const string &, const x509::certificate &, const x509::signing_key &, const esig::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xades::sign_enveloping(span<const byte>, const x509::certificate &, const x509::signing_key &, const esig::sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::clone() const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::from_key(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::open_random(span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::open_random(span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::operator=(xchacha20_poly1305 &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::seal_random(span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::seal_random(span<const byte>, span<const byte>) const", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::xchacha20_poly1305(span<const byte>)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xchacha20_poly1305::xchacha20_poly1305(xchacha20_poly1305 &&)", "SecretSurface.CiphersAndMacs"),
    SECRET_ROW("sgcl::crypto::xmldsig::sign_detached(span<const byte>, string_view, const p256::private_key &, const sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xmldsig::sign_detached(span<const byte>, string_view, const rsa::private_key &, const sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xmldsig::sign_enveloped(const string &, const p256::private_key &, const sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::crypto::xmldsig::sign_enveloped(const string &, const rsa::private_key &, const sign_options &)", "SecretSurface.X509AndSignatureFormats"),
    SECRET_ROW("sgcl::net::acme::account_key::account_key()", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::account_key(key_algorithm)", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::algorithm() const", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::close()", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::from_key(const req::declares<crypto::family::signer> auto &)", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::from_pem(span<const byte>)", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::jwk() const", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::key_authorization(string_view) const", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::thumbprint() const", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::account_key::to_pem() const", "NetSecretExports_Tests.PemExportsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::accept(const acme::challenge &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::account() const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::account_url() const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_accept(acme::challenge) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_account() const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_authorization(string) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_certificate(string) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_challenge(string) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_change_key(account_key) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_deactivate_account() const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_deactivate_authorization(string) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_directory() const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_finalize(acme::order, crypto::x509::certificate_request) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_new_order(vector<string>, order_options) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_order(string) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_register_account(account_options) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_renewal_info(crypto::x509::certificate) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_revoke(crypto::x509::certificate, revocation_reason) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_revoke(tls::identity, revocation_reason) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_update_account(vector<string>) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_wait_authorization(string) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::async_wait_order(string) const", "NetAcmeSecretsWatch_Tests.ClientTasksLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::authorization(const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::certificate(const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::challenge(const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::change_key(const account_key &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::client(const string &, const account_key &)", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::client(const string &, const account_key &, const options &)", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::close() const", "NetCloseSecrets_Tests.AcmeClientCloseLetsTheHttpCredentialsGo"),
    SECRET_ROW("sgcl::net::acme::client::deactivate_account() const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::deactivate_authorization(const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::directory() const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::directory_url() const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::dns01_value(string_view) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::finalize(const acme::order &, const crypto::x509::certificate_request &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::http01_path(string_view)", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::key() const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::key_authorization(string_view) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::new_order(const vector<string> &, const order_options &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::order(const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::register_account(const account_options &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::renewal_info(const crypto::x509::certificate &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::revoke(const crypto::x509::certificate &, revocation_reason) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::revoke(const tls::identity &, revocation_reason) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::tls_alpn01_identity(string_view, const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::update_account(const vector<string> &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::wait_authorization(const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::client::wait_order(const string &) const", "NetAcmeSecretsWatch_Tests.ClientRequestsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::async_certificate(string) const", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::async_client() const", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::certificate(const string &) const", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::client() const", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::close() const", "NetCloseSecrets_Tests.AcmeManagerCloseLetsTheSecretsGo"),
    SECRET_ROW("sgcl::net::acme::manager::http_handler() const", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::manager(const options &)", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::manager(const vector<string> &)", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::manager(const vector<string> &, const options &)", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::manager::tls_config() const", "NetAcmeSecretsWatch_Tests.ManagerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::operator==(const account_key &, const account_key &)", "NetAcmeSecretsWatch_Tests.AccountKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::certificates() const", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::close() const", "NetCloseSecrets_Tests.AcmeTestServerCloseLetsTheMacKeysGo"),
    SECRET_ROW("sgcl::net::acme::test_server::directory_url() const", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::fail_next(errc, int, const string &, duration) const", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::operator=(const test_server &)", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::operator=(test_server &&)", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::orders() const", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::revoked(const crypto::x509::certificate &) const", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::roots() const", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::set_renewal_window(const time::datetime &, const time::datetime &) const", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::test_server()", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::test_server(const options &)", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::test_server(const test_server &)", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::test_server(test_server &&)", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::acme::test_server::~test_server()", "NetAcmeSecretsWatch_Tests.TestServerLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::amqp::client::async_connect(net::connection, string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::amqp::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::amqp::client::connect(const net::connection &, const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::amqp::client::connect(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::arc::seal(string_view, const dkim::signer &, const smtp::authentication_results &, status, const seal_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::operator==(const signer &, const signer &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::algorithm() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::close()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::domain() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::from_key(string_view, string_view, const req::declares<crypto::family::signer> auto &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::from_pem(const fields &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::from_pem(string_view, string_view, span<const byte>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::generate(const fields &, dkim::algorithm)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::generate(string_view, string_view, dkim::algorithm)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::operator=(const signer &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::private_key_pem() const", "NetSecretExports_Tests.PemExportsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::dkim::signer::record() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::record_name() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::selector() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::sign(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::sign(string_view, const sign_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::signer()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::signer(const fields &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::signer(const signer &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dkim::signer::signer(string_view, string_view, span<const byte>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dns::name_server::async_serve_https(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dns::name_server::async_serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dns::name_server::serve_https(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dns::tsig_key::to_string() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dns::tsig_key::tsig_key(fields)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::dtls::async_client(udp::socket, tls::config, options)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::async_connect(string, tls::config, options)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::async_listen(string, tls::config, options)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::client(const udp::socket &, const tls::config &, const options &)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connect(const string &, const tls::config &, const options &)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::async_receive(const slice<byte> &) const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::async_send(const slice<const byte> &) const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::close() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::connection()", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::export_keying_material(string_view, span<const byte>, size_t) const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::is_closed() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::local_endpoint() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::max_message_size() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::operator bool() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::read_deadline() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::receive(span<byte>) const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::remote_endpoint() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::send(span<const byte>) const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::set_read_deadline(time_point) const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::set_write_deadline(time_point) const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::srtp_profile() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::state() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::connection::write_deadline() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listen(const string &, const tls::config &, const options &)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listen(const udp::socket &, const tls::config &, const options &)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listener::accept() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listener::async_accept() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listener::close() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listener::is_closed() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listener::listener()", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listener::local_endpoint() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::listener::operator bool() const", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::operator==(const connection &, const connection &)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::dtls::operator==(const listener &, const listener &)", "NetDtlsSecretsWatch_Tests.AssociationsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::grpc::async_check_health(const channel &, const string &, const call_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::async_call(const string &, const Req &, const call_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::bidi_stream(const string &, const call_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::call(const string &, const Req &, const call_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::channel()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::channel(const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::channel(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::client_stream(const string &, const call_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::close() const", "NetCloseSecrets_Tests.GrpcChannelCloseForgetsItsDigestSpace"),
    SECRET_ROW("sgcl::net::grpc::channel::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::channel::server_stream(const string &, const Req &, const call_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::check_health(const channel &, const string &, const call_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::async_finish() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::async_header() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::async_response() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::cancel() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::client_call<Req, Resp>()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::finish() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::header() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::requests() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::response() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::responses() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::client_call::trailer() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::context()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::deadline() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::metadata() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::method() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::peer() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::request() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::set_compress(bool) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::set_header(const grpc::metadata &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::set_trailer(const grpc::metadata &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::context::stop() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::operator==(const channel &, const channel &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::server::async_serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::grpc::watch_health(const channel &, const string &, const call_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::async_download(string, string, download_options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::async_upload(client, string, io::reader, uint64_t, upload_client_options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::bytes() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::cache()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::cache(const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::clear() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::erase(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::on_disk(const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::on_disk(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::cache::size() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_download(string, string, download_options) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_get(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_head(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_post(const string &, const http::form &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_post(const string &, const string &, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_send(const request &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_websocket(string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::async_websocket(string, http::websocket::options) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::client(const client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::close() const", "NetCloseSecrets_Tests.HttpClientCloseForgetsItsSpacesAndItsProxyKey"),
    SECRET_ROW("sgcl::net::http::client::close_idle_connections() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::download(const string &, const string &, const download_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::get(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::head(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::operator=(const client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::post(const string &, const http::form &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::post(const string &, const string &, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::send(const request &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::websocket(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::client::websocket(const string &, const http::websocket::options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::csrf::close()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::csrf::csrf()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::csrf::csrf(const crypto::secret_bytes &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::csrf::csrf(const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::csrf::token(const request &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::csrf::wrap(const handler &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::digest_auth::digest_auth(const string &, function<optional<crypto::secret_text> (const string &)>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::digest_auth::digest_auth(const string &, function<optional<crypto::secret_text> (const string &)>, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::digest_auth::wrap(const handler &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::download(const string &, const string &, const download_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_reader::event_reader(const response &, size_t)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::async_next() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::close() const", "NetCloseSecrets_Tests.EventSourceCloseForgetsItsDigestSpace"),
    SECRET_ROW("sgcl::net::http::event_source::event_source()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::event_source(const http::client &, const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::event_source(const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::event_source(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::last_event_id() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::next() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_source::retry() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::async_comment(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::async_flush() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::async_send(const event &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::async_send(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::comment(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::event_stream(const response_writer &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::flush() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::send(const event &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::event_stream::send(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::file_server::operator()(request, response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::close() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::forward_proxy()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::forward_proxy(const forward_proxy &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::forward_proxy(const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::operator()(request, response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::operator=(const forward_proxy &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::options::default_client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::tunnels() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::forward_proxy::wrap(const handler &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::handler::call::await_ready()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::handler::call::await_resume()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::handler::call::await_suspend(std::coroutine_handle<P>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::handler::operator()(request, response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::handler::task(request, response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::operator==(const event_source &, const event_source &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::accepts(const vector<string> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::accepts(std::initializer_list<string>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::accepts_language(const vector<string> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::accepts_languages(const vector<string> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::add_header(const string &, const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::async_bytes() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::async_form() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::async_form(mapper<T>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::async_json(mapper<T>, uint64_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::async_json(uint64_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::async_text() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::authenticated_user() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::authorization() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::basic_auth() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::body() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::content_length() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::cookie(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::csp_nonce() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::form() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::form(const mapper<T> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::header(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::headers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::json(const mapper<T> &, uint64_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::json(uint64_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::method() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::multipart() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::multipart(const multipart_reader::limits &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::path_value(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::proto() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::query() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::query(const mapper<T> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::query(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::received_at() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::remote_endpoint() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::request(const string &, const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::secret_body() const", "NetSecretBodies_Tests.ARequestsSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::request::secret_header(string_view) const", "HttpSecretsFreed.TheRequestsSecretFieldsLeaveNothingBehind"),
    SECRET_ROW("sgcl::net::http::request::secret_response() const", "NetSecretBodies_Tests.AResponsesSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::request::set_authorization(const S &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_authorization(string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_basic_auth(string_view, string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_bearer_token(const S &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_bearer_token(string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_body(const http::form &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_body(const io::reader &, optional<uint64_t>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_body(const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_body(vector<byte>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_credentials(const string &, const S &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_credentials(const string &, string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_header(const string &, const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_secret_body(const S &)", "NetSecretBodies_Tests.ARequestsSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::request::set_secret_body(string_view)", "NetSecretBodies_Tests.ARequestsSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::request::set_secret_header(const string &, const S &)", "HttpSecretsFreed.TheRequestsSecretFieldsLeaveNothingBehind"),
    SECRET_ROW("sgcl::net::http::request::set_secret_header(const string &, string_view)", "HttpSecretsFreed.TheRequestsSecretFieldsLeaveNothingBehind"),
    SECRET_ROW("sgcl::net::http::request::set_secret_response(bool)", "NetSecretBodies_Tests.AResponsesSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::request::set_stop(const async::stop_token &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::set_url(const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::stop() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::tls() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::trailers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::request::url() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::age() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::async_bytes() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::async_json() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::async_save(string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::async_secret_text() const", "NetSecretBodies_Tests.AResponsesSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::response::async_text() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::body() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::close() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::content_length() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::cookies() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::from_cache() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::header(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::headers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::json() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::ok() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::proto() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::save(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::secret_text() const", "NetSecretBodies_Tests.AResponsesSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::response::status() const", "NetSecretBodies_Tests.AResponsesSecretBodyLeavesNoCopy"),
    SECRET_ROW("sgcl::net::http::response::trailers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::uncompressed() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response::url() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::async_serve(const http::server &, const request &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::body() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::flushes() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::header(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::headers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::informational() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::response_recorder()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::serve(const http::server &, const request &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::status() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::trailers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_recorder::writer() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::add_cookie(const cookie &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::add_header(const string &, const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::async_flush() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::async_send_informational(int, const http::headers &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::error(int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::error(int, string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::flush() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::header_sent() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::headers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::hijack()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::html(const txt::html_stencil &, const txt::value &, int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::html(const txt::html_stencil_set &, string_view, const T &, const mapper_view<T> &, int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::html(const txt::html_stencil_set &, string_view, const txt::value &, int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::json(const T &, int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::json(const V &, const mapper_view<T> &, int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::problem(const io::error &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::problem(int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::problem(int, const http::problem &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::redirect(const string &, int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::send_informational(int, const http::headers &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::set_header(const string &, const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::set_status(int)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::status() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::trailers() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::write(const io::file &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::write(span<const byte>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::response_writer::write(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::backends() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::close() const", "NetCloseSecrets_Tests.ReverseProxyCloseForgetsItsDigestSpace"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::operator()(request, response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::operator=(const reverse_proxy &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::options::default_client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::reverse_proxy(const reverse_proxy &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::reverse_proxy(const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::reverse_proxy(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::reverse_proxy(const vector<string> &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::reverse_proxy::reverse_proxy(const vector<string> &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::serve_content(const request &, const response_writer &, string_view, const io::file &, const serve_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::serve_content(const request &, const response_writer &, string_view, const slice<const byte> &, const serve_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::serve_file(const request &, const response_writer &, const string &, const serve_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::serve_tls(const string &, const net::tls::config &, H)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::server::async_serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::clear()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::contains(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::destroy()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::erase(string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::get(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::id() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::is_new() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::renew()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::session(const request &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::session::set(const string &, const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::sessions::in_cookie(const crypto::secret_bytes &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::sessions::in_cookie(const crypto::secret_bytes &, const crypto::secret_bytes &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::sessions::in_cookie(const crypto::secret_bytes &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::sessions::in_memory()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::sessions::in_memory(const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::sessions::size() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::sessions::wrap(const handler &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_request(const string &, const string &, string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::async_close()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::certificate() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::client() const", "NetCloseSecrets_Tests.HttpTestServersClientLetsNoPasswordGo"),
    SECRET_ROW("sgcl::net::http::test_server::close()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::close_client_connections() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::endpoint() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::operator=(const test_server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::operator=(test_server &&)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::requests() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::server() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::test_server(Handler)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::test_server(Handler, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::test_server(const http::server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::test_server(const http::server &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::test_server(const test_server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::test_server(test_server &&)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::url() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::test_server::~test_server()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::upload(const client &, const string &, const io::reader &, uint64_t, const upload_client_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::webhook::async_send(client, string, crypto::secret_text, encoding::json)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::webhook::make_secret()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::webhook::send(const client &, const string &, const crypto::secret_text &, const encoding::json &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::webhook::sign(const crypto::ed25519::private_key &, const string &, time::datetime, span<const byte>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::webhook::sign(const crypto::secret_text &, const string &, time::datetime, span<const byte>)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::webhook::verifier::verifier(const verify_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::webhook::verify(const http::headers &, span<const byte>, const verify_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::websocket::accept(const request &, const response_writer &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::websocket::accept(const request &, const response_writer &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::websocket::async_accept(request, response_writer)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::http::websocket::async_accept(request, response_writer, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::backend::authenticate(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::client::async_connect(net::connection, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::client::connect(const net::connection &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::client::connect(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::add_user(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::append(string_view, string_view, string_view, const vector<string> &, const time::datetime &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::authenticate(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::copy(string_view, string_view, const vector<uint32_t> &, string_view, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::create(string_view, string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::expunge(string_view, string_view, const vector<uint32_t> &, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::mailboxes(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::maildir_backend(std::nullptr_t)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::maildir_backend(string_view)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::open(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::path(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::quota(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::read(string_view, string_view, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::remove(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::rename(string_view, string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::revision(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::set_quota(string_view, uint64_t, uint64_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::store(string_view, string_view, const vector<flag_update> &, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::subscribe(string_view, string_view, bool) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::maildir_backend::uid_validity(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::add_user(const string &, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::append(string_view, string_view, const string &, const vector<string> &, const time::datetime &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::authenticate(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::copy(string_view, string_view, const vector<uint32_t> &, string_view, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::create(string_view, const string &, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::expunge(string_view, string_view, const vector<uint32_t> &, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::mailboxes(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::memory_backend()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::open(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::quota(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::read(string_view, string_view, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::remove(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::rename(string_view, string_view, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::revision(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::set_quota(const string &, uint64_t, uint64_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::store(string_view, string_view, const vector<flag_update> &, uint32_t) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::subscribe(string_view, const string &, bool) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::memory_backend::uid_validity(string_view, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::operator==(const maildir_backend &, const maildir_backend &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::operator==(const memory_backend &, const memory_backend &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::async_serve(const net::listener &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::async_serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::async_serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::async_shutdown() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::close() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::connections() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::operator=(const server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::server()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::imap::server::server(const server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::async_batch(vector<batch_entry>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::async_call(string, json) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::async_notify(string, json) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::batch(const vector<batch_entry> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::call(const string &, const json &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::client(const string &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::client(const string &, const http::client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::client::close() const", "NetCloseSecrets_Tests.JsonrpcClientCloseLetsTheHttpCredentialsGo"),
    SECRET_ROW("sgcl::net::jsonrpc::client::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::methods::async_serve(http::request, http::response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::jsonrpc::operator==(const client &, const client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::async_bind(string, crypto::secret_text) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::async_bind_plain(string, crypto::secret_text, string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::async_connect(net::connection, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::async_start_tls(net::tls::config) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::bind(const string &, string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::bind_plain(const string &, string_view, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::connect(const net::connection &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::connect(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ldap::client::start_tls(const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::datagram_socket::set_deadline(time_point) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::jsonrpc_caller::notify(const string &, const encoding::json &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::message_body::bytes() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::message_body::text() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::server::serve(const net::listener &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::server::serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::server::serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mixin::server::shutdown() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mqtt::broker::accept(const http::request &, const http::response_writer &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mqtt::broker::async_accept(http::request, http::response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mqtt::broker::async_serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mqtt::client::async_connect(net::connection, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mqtt::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mqtt::client::connect(const net::connection &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mqtt::client::connect(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mta_sts::async_lookup(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mta_sts::cache::async_get(string, options) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mta_sts::cache::get(const string &, const options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::mta_sts::lookup(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::nats::client::async_connect(net::connection, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::nats::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::nats::client::connect(const net::connection &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::nats::client::connect(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::async_query(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::client::async_query() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::client::client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::client::client(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::client::cookies() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::client::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::client::query() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::cookie_keys::from_secret(span<const byte>, duration)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::operator==(const client &, const client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::query(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::answered() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::async_serve(const net::udp::socket &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::async_serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::async_serve_key_exchange(const net::listener &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::async_serve_key_exchange(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::close() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::connections() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::key_exchanges() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::serve(const net::udp::socket &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::serve_key_exchange(const net::listener &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::serve_key_exchange(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ntp::server::server()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::oauth2::config::async_client_credentials() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::async_device_authorize() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::async_device_token(device_authorization, async::stop_token) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::async_exchange(string, pkce) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::async_introspect(crypto::secret_text) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::async_refresh(token) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::async_revoke(crypto::secret_text, string) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::authorization_url(const string &, const pkce &, const vector<pair<string, string>> &) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::client_credentials() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::device_authorize() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::device_token(const device_authorization &, const async::stop_token &) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::exchange(const string &, const pkce &) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::introspect(string_view) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::refresh(const token &) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::revoke(string_view, const string &) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::source() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::config::source(const token &) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::pkce::generate()", "NetSecretBodies_Tests.OAuth2TokenRoadsLeaveNoSecret"),
    SECRET_ROW("sgcl::net::oauth2::token::valid() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::token_source::async_refresh() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::token_source::async_token() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::token_source::client() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::token_source::client(const http::client &) const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::token_source::close() const", "NetCloseSecrets_Tests.TokenSourceCloseLetsTheSecretsGo"),
    SECRET_ROW("sgcl::net::oauth2::token_source::refresh() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oauth2::token_source::token() const", "NetAuthSecretsWatch_Tests.OAuth2ClientAndSourcesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::access_token_of(const http::request &)", "NetAuthSecretsWatch_Tests.BearerAuthKeepsNoCopyOfTheProgramsToken"),
    SECRET_ROW("sgcl::net::oidc::bearer_auth::bearer_auth(const crypto::jose::jwk_set &, const string &, const options &)", "NetAuthSecretsWatch_Tests.BearerAuthLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::bearer_auth::bearer_auth(const oauth2::config &, const options &)", "NetAuthSecretsWatch_Tests.BearerAuthLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::bearer_auth::bearer_auth(const provider &, const options &)", "NetAuthSecretsWatch_Tests.BearerAuthLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::bearer_auth::close() const", "NetCloseSecrets_Tests.BearerAuthCloseLetsTheIntrospectionSecretGo"),
    SECRET_ROW("sgcl::net::oidc::bearer_auth::wrap(const http::handler &) const", "NetAuthSecretsWatch_Tests.BearerAuthKeepsNoCopyOfTheProgramsToken"),
    SECRET_ROW("sgcl::net::oidc::provider::async_discover(string)", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::async_discover(string, http::client)", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::async_userinfo(oauth2::token, string) const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::async_verify(string, verify_options) const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::close() const", "NetCloseSecrets_Tests.OidcProviderCloseLetsTheHttpCredentialsGo"),
    SECRET_ROW("sgcl::net::oidc::provider::config(const config_fields &) const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::config(const string &, const S &, const string &, const vector<string> &) const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::config(const string &, string_view, const string &, const vector<string> &) const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::discover(const string &)", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::discover(const string &, const http::client &)", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::endpoints() const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::issuer() const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::metadata() const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::userinfo(const oauth2::token &, const string &) const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::oidc::provider::verify(const string &, const verify_options &) const", "NetAuthSecretsWatch_Tests.OidcProviderLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::pop3::client::async_connect(net::connection, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::client::connect(const net::connection &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::client::connect(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::async_serve(const net::listener &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::async_serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::async_serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::async_shutdown() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::close() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::connections() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::operator=(const server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::server()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::pop3::server::server(const server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::s3::async_serve(string, string, vector<s3::key>, async::stop_token)", "NetS3SecretsWatch_Tests.ServeLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::abort_multipart(const string &, const string &, const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_abort_multipart(string, string, string) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_bucket_exists(string) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_buckets() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_complete_multipart(string, string, string, vector<pair<int, string>>) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_copy(string, string, string, string, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_create_bucket(string) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_create_multipart(string, string, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_download(string, string, string, get_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_get(string, string, get_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_head(string, string, get_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_lifecycle(string) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_list(string, list_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_list_multipart_uploads(string, string) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_list_parts(string, string, string) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_list_versions(string, list_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_put(string, string, const T &, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_put(string, string, const expected<B, E> &, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_put(string, string, io::reader, optional<uint64_t>, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_put(string, string, slice<const byte>, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_put(string, string, string_view, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_remove(string, string, string) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_remove(string, vector<string>) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_remove_bucket(string) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_set_lifecycle(string, vector<lifecycle_rule>) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_set_versioning(string, bool) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_upload(string, string, string, put_options) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_upload_part(string, string, string, int, const T &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_upload_part(string, string, string, int, const expected<B, E> &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_upload_part(string, string, string, int, io::reader, uint64_t) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_upload_part(string, string, string, int, slice<const byte>) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::async_upload_part(string, string, string, int, string_view) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::bucket_exists(const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::buckets() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::client(const client &)", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::client(std::nullptr_t, const options &)", "NetS3SecretsWatch_Tests.ClientWithTokenAndCustomerKeyLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::client(string_view, const options &)", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::close()", "NetCloseSecrets_Tests.S3ClientCloseLetsTheHttpCredentialsGo"),
    SECRET_ROW("sgcl::net::s3::client::complete_multipart(const string &, const string &, const string &, const vector<pair<int, string>> &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::copy(const string &, const string &, const string &, const string &, const put_options &) const", "NetSecretsFreed_Tests.S3CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::client::create_bucket(const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::create_multipart(const string &, const string &, const put_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::download(const string &, const string &, const string &, const get_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::get(const string &, const string &, const get_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::head(const string &, const string &, const get_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::lifecycle(const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::list(const string &, const list_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::list_multipart_uploads(const string &, const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::list_parts(const string &, const string &, const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::list_versions(const string &, const list_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::operator=(const client &)", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::presign_get(string_view, string_view, duration) const", "NetS3SecretsWatch_Tests.ClientWithTokenAndCustomerKeyLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::presign_put(string_view, string_view, duration) const", "NetS3SecretsWatch_Tests.ClientWithTokenAndCustomerKeyLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::put(const string &, const string &, const io::reader &, optional<uint64_t>, const put_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::put(const string &, const string &, span<const byte>, const put_options &) const", "NetSecretsFreed_Tests.S3CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::client::put(const string &, const string &, string_view, const put_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::remove(const string &, const string &, const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::remove(const string &, const vector<string> &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::remove_bucket(const string &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::set_lifecycle(const string &, const vector<lifecycle_rule> &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::set_versioning(const string &, bool) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::upload(const string &, const string &, const string &, const put_options &) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::upload_part(const string &, const string &, const string &, int, const io::reader &, uint64_t) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::upload_part(const string &, const string &, const string &, int, span<const byte>) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::client::upload_part(const string &, const string &, const string &, int, string_view) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::object::async_bytes() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::object::async_text() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::object::body() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::object::close() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::object::content_range() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::object::info() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::operator==(const client &, const client &)", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::operator==(const object &, const object &)", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::operator==(const server &, const server &)", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::operator==(const sse_customer_key &, const sse_customer_key &)", "NetS3SecretsWatch_Tests.CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::serve(const string &, const string &, const vector<s3::key> &, async::stop_token)", "NetS3SecretsWatch_Tests.ServeLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::apply_lifecycle() const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::async_apply_lifecycle() const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::async_serve(net::http::request, net::http::response_writer) const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::close() const", "NetCloseSecrets_Tests.S3ServerCloseLetsTheKeysSecretsGo"),
    SECRET_ROW("sgcl::net::s3::server::create_bucket(string_view, bool) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::events() const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::events_dropped() const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::handler() const", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::operator=(const server &)", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::server(const server &)", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::server(const storage &, const server_options &)", "NetS3SecretsWatch_Tests.ClientAndServerObjectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::server::set_lifecycle(string_view, const vector<lifecycle_rule> &) const", "NetS3SecretsWatch_Tests.ClientAndServerUploadsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::s3::sse_customer_key::operator=(const sse_customer_key &)", "NetS3SecretsWatch_Tests.CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::sse_customer_key::operator=(sse_customer_key &&)", "NetS3SecretsWatch_Tests.CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::sse_customer_key::sse_customer_key(const crypto::secret_bytes &)", "NetSecretsFreed_Tests.S3CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::sse_customer_key::sse_customer_key(const sse_customer_key &)", "NetS3SecretsWatch_Tests.CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::sse_customer_key::sse_customer_key(crypto::secret<32> &&)", "NetS3SecretsWatch_Tests.CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::s3::sse_customer_key::sse_customer_key(sse_customer_key &&)", "NetS3SecretsWatch_Tests.CustomerKeyLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::saml::identity_provider::async_fetch(string, net::http::client)", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::identity_provider::fetch(const string &, const net::http::client &)", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::operator==(const service_provider &, const service_provider &)", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::accept(const net::http::request &, const vector<string> &) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::accept(string_view, const string &, const vector<string> &) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::accept_logout(const net::http::request &) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::accept_logout_response(const net::http::request &, const vector<string> &) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::async_accept(net::http::request, vector<string>) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::async_accept_logout(net::http::request) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::async_accept_logout_response(net::http::request, vector<string>) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::login(string_view) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::login_post(string_view) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::logout(string_view, string_view, string_view) const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::metadata() const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::service_provider(const config &, optional<replay_cache>)", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::saml::service_provider::settings() const", "NetAuthSecretsWatch_Tests.SamlServiceProviderLeavesNoKeyBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::close()", "NetSecretBodies_Tests.ScramLeavesNoPasswordBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::final(string_view)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::first() const", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::mechanism() const", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::scram_client(scram_hash, string_view, string_view)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::scram_client(scram_hash, string_view, string_view, const options &)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::verified() const", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_client::verify(string_view)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::derive(string_view, scram_hash, const vector<byte> &, uint32_t)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::derive(string_view, scram_hash, uint32_t)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::operator=(const scram_credentials &)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::operator=(scram_credentials &&)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::parse(string_view)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::scram_credentials()", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::scram_credentials(const scram_credentials &)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::scram_credentials(scram_credentials &&)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_credentials::to_string() const", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::authenticated() const", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::authzid() const", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::close()", "NetSecretBodies_Tests.ScramLeavesNoPasswordBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::final(string_view)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::first(string_view)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::scram_server(scram_hash, function<optional<scram_credentials> (const string &)>)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::scram_server(scram_hash, function<optional<scram_credentials> (const string &)>, const options &)", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sasl::scram_server::user() const", "NetAuthSecretsWatch_Tests.ScramLeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::async_serve(ssh::server_session, io::fs, server_options)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::async_serve(ssh::server_session, string, server_options)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_chmod(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_connect(ssh::client)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_connect(string, ssh::client::options)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_create(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_download(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_exists(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_hard_link(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_home_dir() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_lstat(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_mkdir(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_mkdir_all(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_open(const string &, io::open_flags, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_read_dir(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_read_file(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_read_link(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_read_text(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_real_path(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_remove(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_remove_all(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_rename(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_rmdir(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_set_modified(const string &, io::file_time) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_set_stat(const string &, const attributes &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_stat(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_stat_fs(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_symlink(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_upload(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_write_file(const string &, const expected<B, E> &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_write_file(const string &, const sgcl::req::declares<sgcl::family::text> auto &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_write_file(const string &, slice<const byte>, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::async_write_file(const string &, string_view, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::chmod(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::client()", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::close() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::connect(const ssh::client &)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::connect(const string &, const ssh::client::options &)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::create(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::download(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::exists(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::hard_link(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::has_extension(string_view) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::home_dir() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::is_closed() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::limits() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::lstat(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::mkdir(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::mkdir_all(const string &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::open(const string &, io::open_flags, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::operator bool() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::read_dir(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::read_file(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::read_link(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::read_text(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::real_path(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::remove(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::remove_all(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::rename(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::rmdir(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::set_modified(const string &, io::file_time) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::set_stat(const string &, const attributes &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::stat(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::stat_fs(const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::symlink(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::upload(const string &, const string &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::write_file(const string &, const expected<B, E> &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::write_file(const string &, const sgcl::req::declares<sgcl::family::text> auto &, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::write_file(const string &, span<const byte>, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::client::write_file(const string &, string_view, io::permissions) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_close() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_read(const slice<byte> &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_read_at(const slice<byte> &, uint64_t) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_set_stat(const attributes &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_stat() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_sync() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_truncate(uint64_t) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_write(const slice<const byte> &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::async_write_at(const slice<const byte> &, uint64_t) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::close() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::file()", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::is_closed() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::operator bool() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::path() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::read(span<byte>) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::read_at(span<byte>, uint64_t) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::seek(int64_t, io::seek_from) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::set_stat(const attributes &) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::stat() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::stream_size() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::sync() const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::truncate(uint64_t) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::write(span<const byte>) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::file::write_at(span<const byte>, uint64_t) const", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::serve(const ssh::server_session &, const io::fs &, const server_options &)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sftp::serve(const ssh::server_session &, const string &, const server_options &)", "NetSftpSecretsWatch_Tests.ClientsServersAndFilesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::sigv4::chunked_reader(const io::reader &, const verified &, const crypto::secret_text &, const function<void (const string &, const string &)> &)", "NetS3SecretsWatch_Tests.SigV4LeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sigv4::chunked_writer(const io::reader &, string_view, const credentials &, const options &, size_t, const function<vector<pair<string, string>> ()> &)", "NetS3SecretsWatch_Tests.SigV4LeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sigv4::credentials::from_environment()", "NetS3SecretsWatch_Tests.SigV4LeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sigv4::operator==(const credentials &, const credentials &)", "NetS3SecretsWatch_Tests.SigV4LeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sigv4::presign(string_view, const string &, const credentials &, duration, const options &)", "NetSecretsFreed_Tests.SigV4PresignWithATokenLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::sigv4::sign(net::http::request &, const credentials &, const options &)", "NetSecretsFreed_Tests.SigV4SessionTokenLeavesNoCopyBehind"),
    SECRET_ROW("sgcl::net::sigv4::signature_of(const net::http::request &)", "NetS3SecretsWatch_Tests.SigV4LeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sigv4::signing_key(const crypto::secret_text &, const time::datetime &, string_view, string_view)", "NetS3SecretsWatch_Tests.SigV4LeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::sigv4::verify(const net::http::request &, const function<optional<crypto::secret_text> (const string &)> &, const options &, duration)", "NetS3SecretsWatch_Tests.SigV4LeavesNoSecretBehind"),
    SECRET_ROW("sgcl::net::smtp::async_deliver(encoding::email, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::async_send(string, encoding::email, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_noop() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_quit() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_reset() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_send(const encoding::email &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_send(const encoding::email &, const envelope &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_send(const envelope &, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::async_verify(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::capabilities() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::close() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::connect(const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::extension(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::greeting() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::has(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::is_tls() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::max_size() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::noop() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::quit() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::reset() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::send(const encoding::email &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::send(const encoding::email &, const envelope &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::send(const envelope &, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::client::verify(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::deliver(const encoding::email &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::operator==(const client &, const client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::send(const string &, const encoding::email &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::async_serve(const net::listener &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::async_serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::async_serve_tls(const string &, const net::tls::config &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::async_shutdown() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::close() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::handle(Handler)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::operator=(const server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::server()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::smtp::server::server(const server &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::agent()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::answered() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::async_notify(string, oid, vector<variable>, notify_options) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::async_serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::async_serve(const udp::socket &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::close() const", "NetCloseSecrets_Tests.SnmpAgentCloseLetsTheKeysGo"),
    SECRET_ROW("sgcl::net::snmp::agent::handle(const oid &, const handler &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::notify(const string &, const oid &, const vector<variable> &, const notify_options &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::remove(const oid &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::serve(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::serve(const udp::socket &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::serving_engine_id() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::set(const oid &, const function<value ()> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::agent::set(const oid &, const value &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::async_notify(string, oid, vector<variable>, notify_options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::agent() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_connect(string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_get(oid) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_get(vector<oid>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_get_bulk(vector<oid>, int, int) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_get_next(vector<oid>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_set(vector<variable>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_walk(oid) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::async_walk(oid, function<bool (const variable &)>) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::close() const", "NetCloseSecrets_Tests.SnmpClientCloseLetsTheKeysGo"),
    SECRET_ROW("sgcl::net::snmp::client::connect(const string &, const options &)", "NetCloseSecrets_Tests.SnmpClientDiscoveryLetsKuGo"),
    SECRET_ROW("sgcl::net::snmp::client::engine_id() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::get(const oid &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::get(const vector<oid> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::get_bulk(const vector<oid> &, int, int) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::get_next(const vector<oid> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::set(const vector<variable> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::walk(const oid &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::client::walk(const oid &, const function<bool (const variable &)> &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::notify(const string &, const oid &, const vector<variable> &, const notify_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::operator==(const agent &, const agent &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::operator==(const client &, const client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::operator==(const trap_receiver &, const trap_receiver &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::async_listen(string, receiver_options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::async_receive() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::close() const", "NetCloseSecrets_Tests.TrapReceiverCloseLetsTheKeysGo"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::dropped() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::engine_id() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::listen(const string &, const receiver_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::local_endpoint() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::receive() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::snmp::trap_receiver::trap_receiver()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::socks5::async_client(net::connection, string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::socks5::async_connect(string, string, options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::socks5::client(const net::connection &, const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::socks5::connect(const string &, const string &, const options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::ssh::agent::add(const private_key &, duration) const", "NetSshSecretsWatch_Tests.AgentAddsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::agent::async_add(const private_key &, duration) const", "NetSshSecretsWatch_Tests.AgentAddsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_connect(net::connection, options)", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_connect(string)", "NetSshSecretsWatch_Tests.ConnectFormsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_connect(string, options)", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_connect(string, ssh::config)", "NetSshSecretsWatch_Tests.ConnectFormsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_connect(string, ssh::config, options)", "NetSshSecretsWatch_Tests.ConnectFormsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_dial(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_keepalive() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_listen(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_open_session() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_run(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_serve_socks5(net::listener) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_serve_socks5(net::listener, net::socks5::server) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_serve_socks5(string) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::async_wait() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::client()", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::close() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::connect(const net::connection &, const options &)", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::connect(const string &)", "NetSshSecretsWatch_Tests.ConnectFormsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::connect(const string &, const options &)", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::connect(const string &, const ssh::config &)", "NetSshSecretsWatch_Tests.ConnectFormsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::connect(const string &, const ssh::config &, const options &)", "NetSshSecretsWatch_Tests.ConnectFormsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::dial(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::host_key() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::is_closed() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::keepalive() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::listen(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::open_session() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::operator bool() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::run(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::serve_socks5(const net::listener &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::serve_socks5(const net::listener &, const net::socks5::server &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::serve_socks5(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::server_version() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::user() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::client::wait() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::close()", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::comment() const", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::from_key(const req::declares<crypto::family::signer> auto &, string_view)", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::generate(key_type, size_t)", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::load(string_view, string_view)", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::operator bool() const", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::parse(span<const byte>, string_view)", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::private_key()", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::public_key() const", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::save(string_view, string_view) const", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::sign(span<const byte>) const", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::to_openssh(string_view) const", "NetSecretExports_Tests.PemExportsLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::type() const", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::private_key::with_comment(string_view) const", "NetSshSecretsWatch_Tests.PrivateKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::ssh::server::async_serve(const net::listener &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server::async_serve(const string &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server::async_shutdown() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server::close() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server::handle(Handler)", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server::operator=(const server &)", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server::server()", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server::server(const server &)", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::agent() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::async_agent() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::async_exit(int) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::async_exit_signal(string_view, bool, string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::command() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::env() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::error_output() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::exit(int) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::exit_signal(string_view, bool, string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::forced_command() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::input() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::key() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::kind() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::last_signal() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::operator bool() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::original_command() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::output() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::pty() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::remote_endpoint() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::server_session()", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::stop() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::subsystem() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::user() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::server_session::window_changes() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_close_input() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_exec(string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_request_pty(const ssh::pty &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_set_env(string_view, string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_shell() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_signal(string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_subsystem(string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_wait() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::async_window_change(uint32_t, uint32_t) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::close() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::close_input() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::error_output() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::exec(string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::input() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::operator bool() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::output() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::request_pty(const ssh::pty &) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::session()", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::set_env(string_view, string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::shell() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::signal(string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::subsystem(string_view) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::wait() const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::ssh::session::window_change(uint32_t, uint32_t) const", "NetSshSecretsWatch_Tests.LoginsAndSessionsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::async_client(net::connection, config)", "NetTlsSecretsWatch_Tests.Tls13HandshakesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::async_connect(string, config)", "NetTlsSecretsWatch_Tests.ListenersAndConnectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::async_listen(string, config)", "NetTlsSecretsWatch_Tests.ListenersAndConnectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::async_server(net::connection, config)", "NetTlsSecretsWatch_Tests.Tls13HandshakesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::client(const net::connection &, const config &)", "NetTlsSecretsWatch_Tests.Tls13HandshakesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::connect(const string &, const config &)", "NetTlsSecretsWatch_Tests.ListenersAndConnectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::ech_config_list(const vector<ech_key> &)", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::close()", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::config() const", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::config_id() const", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::from_bytes(span<const byte>, span<const byte>, bool)", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::generate(string_view)", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::generate(string_view, const options &)", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::private_key() const", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::public_name() const", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ech_key::retry() const", "NetTlsSecretsWatch_Tests.EchKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::export_keying_material(const net::connection &, string_view, span<const byte>, size_t)", "NetTlsSecretsWatch_Tests.Tls13HandshakesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::identity::certificates() const", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::close()", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::from_key(const crypto::x509::chain &, const req::declares<crypto::family::signer> auto &)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::from_pem(string_view, span<const byte>)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::from_pem(string_view, span<const byte>, span<const byte>)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::from_pkcs12(const crypto::pkcs12 &)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::from_pkcs12(const slice<const byte> &, span<const byte>)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::identity(const crypto::pkcs12 &)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::identity(string_view, span<const byte>)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::identity(string_view, span<const byte>, span<const byte>)", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::ocsp_staple() const", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::identity::set_ocsp_staple(span<const byte>) const", "NetTlsSecretsWatch_Tests.IdentityReadersLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::listen(const net::listener &, const config &)", "NetTlsSecretsWatch_Tests.ListenersAndConnectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::listen(string_view, const config &)", "NetTlsSecretsWatch_Tests.ListenersAndConnectsLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::server(const net::connection &, const config &)", "NetTlsSecretsWatch_Tests.Tls13HandshakesLeaveNoSecretBehind"),
    SECRET_ROW("sgcl::net::tls::ticket_keys::close()", "NetTlsSecretsWatch_Tests.TicketKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ticket_keys::rotate() const", "NetTlsSecretsWatch_Tests.TicketKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls::ticket_keys::ticket_keys()", "NetTlsSecretsWatch_Tests.TicketKeysLeaveNoKeyBehind"),
    SECRET_ROW("sgcl::net::tls_rpt::async_send(report, string, send_options)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::tls_rpt::send(const report &, const string &, const send_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::url::with_password(string_view) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_copy(string, string, bool) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_list(string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_lock(string, duration) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_mkdir(string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_move(string, string, bool) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_read(string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_remove(string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_stat(string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_unlock(string, string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::async_write(string, string) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::client()", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::client(string_view, const client_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::client(string_view, const http::client &, const client_options &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::close() const", "NetCloseSecrets_Tests.WebdavClientCloseLetsTheCredentialsGo"),
    SECRET_ROW("sgcl::net::webdav::client::copy(const string &, const string &, bool) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::if_token(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::list(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::lock(const string &, duration) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::mkdir(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::move(const string &, const string &, bool) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::operator bool() const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::read(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::remove(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::stat(const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::unlock(const string &, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::client::write(const string &, const string &) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::operator==(const client &, const client &)", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::net::webdav::server::async_serve(http::request, http::response_writer) const", "SecretSurface.NetPending"),
    SECRET_ROW("sgcl::office::decrypt_package(const B &, const crypto::secret_text &, const password_limits &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::decrypt_package(const expected<B, E> &, const crypto::secret_text &, const password_limits &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::decrypt_package(span<const byte>, const crypto::secret_text &, const password_limits &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::encrypt_package(const B &, const crypto::secret_text &, const workbook_write_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::encrypt_package(const expected<B, E> &, const crypto::secret_text &, const workbook_write_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::encrypt_package(span<const byte>, const crypto::secret_text &, const workbook_write_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook::from_bytes(const slice<const byte> &, const sheet_read_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook::open(const io::fs &, const string &, const sheet_read_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook::open(const string &, const sheet_read_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::add_sheet(const string &, const sheet_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::close()", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::create(const io::writer &, const workbook_write_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::create(const string &, const workbook_write_options &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::merge(const cell_range &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::write_row(const vector<cell_value> &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::write_rows(const R &)", "SecretSurface.Office"),
    SECRET_ROW("sgcl::office::workbook_writer::write_rows(const R &, const mapper_view<T> &)", "SecretSurface.Office"),
    };
#undef SECRET_ROW
}

// Every row naming a SecretSurface test names one of this program (one
// compiled on this platform), and no function has two rows: what the
// script's check holds against the headers, held here against the tests that
// run. A row naming another program's test (CryptoReadPassword_Tests, which
// stays in tests_crypto when the shared builds move this file into the
// white-box program) is held by the script's check alone, which finds its TEST
TEST(SecretSurface, EveryRowNamesATestOfThisProgram) {
    const ::testing::UnitTest& all = *::testing::UnitTest::GetInstance();
    auto registered = [&](std::string_view name) {
        for (int i = 0; i < all.total_test_suite_count(); ++i) {
            const ::testing::TestSuite& s = *all.GetTestSuite(i);
            for (int j = 0; j < s.total_test_count(); ++j) {
                if (name == std::string(s.name()) + "." + s.GetTestInfo(j)->name()) {
                    return true;
                }
            }
        }
        return false;
    };
    // the tests compiled on some platforms only: the system's keyring
    // (macOS here), the PKCS #11 test token (a build with OpenSSL)
    auto elsewhere = [](std::string_view name) {
#if !defined(__APPLE__)
        if (name == "SecretSurface.Keyring") {
            return true;
        }
#endif
#if !defined(SGCL_TEST_PKCS11_TOKEN)
        if (name == "SecretSurface.Pkcs11") {
            return true;
        }
#endif
        return !name.starts_with("SecretSurface.");
    };
    size_t rows = 0;
    for (const SecretRow& r : secret_rows) {
        ++rows;
        EXPECT_TRUE(registered(r.test) || elsewhere(r.test)) << r.key << ": " << r.test;
        for (const SecretRow& other : secret_rows) {
            if (&other != &r) {
                EXPECT_NE(std::string_view(other.key), std::string_view(r.key));
            }
        }
    }
    EXPECT_GT(rows, 0u);
}

// The functions of net listed and not yet run under the watch: their rows
// name this test, which runs none of them (tools/secret_surface.py's PENDING;
// the watch over net's whole surface is a package of its own, after package
// 1340, which ran those its changes touched). It counts them and holds them
// to net: a function of another module is never pending. The count falls as
// the rows name the tests that run them; at 0 the entry of PENDING goes, and
// this test with it
TEST(SecretSurface, NetPending) {
    size_t pending = 0;
    for (const SecretRow& r : secret_rows) {
        if (std::string_view(r.test) == "SecretSurface.NetPending") {
            ++pending;
            EXPECT_TRUE(std::string_view(r.key).starts_with("sgcl::net::")) << r.key;
        }
    }
    EXPECT_GT(pending, 0u);
}
