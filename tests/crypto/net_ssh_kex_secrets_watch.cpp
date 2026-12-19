//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The derivation of SSH's keys under the watch (package 1601; RULES 3.17,
// 3.6 b; net_secret_watch.h), white-box: detail::derive_key (RFC 4253 7.2)
// given a K of the test's own, as an X25519 exchange and a group-14
// exchange encode it (an mpint of 37 and of 261 bytes), and asked for an
// IV, a key and a MAC key, shorter than the hash, as long and longer (the
// key extended by a second hash). Neither K nor any derived key may lie in
// a block freed while it works, nor in managed memory: on be44ba6d6 the
// buffer of the hash's input grew with K in it, freeing a block that held
// K, and a key longer than the hash grew its own buffer, freeing its first
// hash-size bytes. The public roads (client and server, a re-keying) run
// in net_ssh_secrets_watch.cpp through the exchange's probe.
#include <src/net/ssh/detail/kex.h>
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>

using namespace sgcl;
using namespace secret_watch;
namespace d = sgcl::net::ssh::detail;

namespace {
    // A pattern of the test's own, its top bit set so that the mpint takes
    // a zero byte in front (the longest form K takes)
    void pattern(unsigned char* p, size_t n, unsigned seed) noexcept {
        uint32_t x = (0x9E3779B9u * (seed + 1)) ^ 0x4B455821u;   // "KEX!": bytes no other test makes (package 1618)
        for (size_t i = 0; i < n; ++i) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            p[i] = static_cast<unsigned char>(x);
        }
        p[0] |= 0x80;
    }

    // K as the exchange holds it: an mpint of the secret, written into a
    // buffer reserved at its size (no growth of the test's frees a piece)
    void mpint_of(const unsigned char* s, size_t n, d::SecretBuffer& out) {
        out.b.reserve(4 + 1 + n);
        d::Writer w(out.b);
        w.mpint(s, n);
    }

    struct Want {
        d::HashKind hash;
        char letter;
        size_t need;
    };

    // Shorter than the hash (a GCM IV, an AES-128 key), as long, and longer
    // (chacha20-poly1305's 64 bytes and hmac-sha2-512's under SHA-256)
    constexpr Want Wants[] = {
        {d::HashKind::sha256, 'A', 12},
        {d::HashKind::sha256, 'C', 16},
        {d::HashKind::sha256, 'C', 32},
        {d::HashKind::sha256, 'C', 64},
        {d::HashKind::sha256, 'E', 64},
        {d::HashKind::sha512, 'D', 32},
        {d::HashKind::sha512, 'F', 64},
        {d::HashKind::sha384, 'B', 16},
    };
}

// derive_key over K of both lengths and every length asked of it: K and the
// keys in no freed block and nowhere in managed memory
TEST(NetSshKexSecretsWatch_Tests, DerivedKeysLeaveNoSecretInAFreedBlock) {
    unsigned char x25519[32];
    unsigned char dh14[256];
    pattern(x25519, sizeof x25519, 1);
    pattern(dh14, sizeof dh14, 2);
    unsigned char h_bytes[64];
    pattern(h_bytes, sizeof h_bytes, 3);   // H and the session id: public, of the hash's size (up to SHA-512's)
    Known k;
    k.add("K x25519", x25519, sizeof x25519);
    k.add("K dh14", dh14, sizeof dh14);
    size_t derived = 0;
    const Outcome o = run(k, false, [&] {
        for (int which = 0; which < 2; ++which) {
            d::SecretBuffer kk;
            if (which == 0) {
                mpint_of(x25519, sizeof x25519, kk);
            } else {
                mpint_of(dh14, sizeof dh14, kk);
            }
            for (const Want& want : Wants) {
                const size_t hs = d::hash_size(want.hash);
                const d::Bytes h(h_bytes, h_bytes + hs);
                const d::Bytes session_id(h_bytes, h_bytes + hs);
                d::SecretBuffer out;
                d::derive_key(want.hash, kk.b, h, session_id, want.letter, want.need, out);
                EXPECT_EQ(out.b.size(), want.need);
                k.add("derived", out.b.data(), out.b.size());
                ++derived;
            }
        }
    });
    EXPECT_EQ(derived, 2 * std::size(Wants));
    EXPECT_EQ(k.parts_of("derived"), 16u);   // a shorter key of a letter is a prefix of a longer one, never equal to it
    expect_clean("ssh's derive_key", k, o);
    crypto::detail::secure_zero(x25519, sizeof x25519);
    crypto::detail::secure_zero(dh14, sizeof dh14);
}
