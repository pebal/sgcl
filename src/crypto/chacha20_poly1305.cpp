//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/chacha20_poly1305.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/detail/poly1305.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/poly1305_step.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto {
    namespace detail {
        void poly_padded(Poly1305& p, const unsigned char* d, size_t n) noexcept {
            const size_t whole = n / 16;
            p.blocks(d, whole, Poly1305::whole);
            if (n > whole * 16) {
                unsigned char last[16] = {};
                sgcl::detail::copy_bytes(last, d + whole * 16, n - whole * 16);
                p.blocks(last, 1, Poly1305::whole);
                secure_zero(last, sizeof last);
            }
        }

#if defined(SGCL_CRYPTO_NEON)
        namespace {
            // 512 bytes of ChaCha20 from counter (two groups of four blocks
            // in NEON registers, as chacha_xor_groups<2>) XORed into in, and
            // Poly1305 over the 32 whole blocks at mac in general registers
            // between the double rounds: three or four blocks a double round,
            // the integer units' work while the vector units are full (the
            // place of the ninth block of chacha_xor_nine)
            SGCL_INLINE_HOT void chacha_xor_eight_mac(const ChachaState& s, uint32_t counter, const unsigned char* in, unsigned char* out, uint64_t (&h)[3],
                                                      const unsigned char* mac, uint64_t r0, uint64_t r1, uint64_t s1) noexcept {
                uint32_t init[16];
                chacha_initial(s, counter, init);
                const uint32_t lanes[4] = {0, 1, 2, 3};
                const uint32x4_t c0 = vaddq_u32(vdupq_n_u32(counter), vld1q_u32(lanes));
                const uint32x4_t c1 = vaddq_u32(c0, vdupq_n_u32(4));
                uint32x4_t x[16], y[16];
                for (int i = 0; i < 16; ++i) {
                    x[i] = vdupq_n_u32(init[i]);
                    y[i] = x[i];
                }
                x[12] = c0;
                y[12] = c1;
                secure_zero(init, sizeof init);
                uint64_t h0 = h[0], h1 = h[1], h2 = h[2];
                for (int i = 0; i < 10; ++i) {
                    chacha_double_round_v(x);
                    poly_step::block(h0, h1, h2, mac, Poly1305::whole, r0, r1, s1);
                    poly_step::block(h0, h1, h2, mac + 16, Poly1305::whole, r0, r1, s1);
                    chacha_double_round_v(y);
                    poly_step::block(h0, h1, h2, mac + 32, Poly1305::whole, r0, r1, s1);
                    mac += 48;
                    if (i < 2) {
                        poly_step::block(h0, h1, h2, mac, Poly1305::whole, r0, r1, s1);
                        mac += 16;
                    }
                }
                h[0] = h0;
                h[1] = h1;
                h[2] = h2;
                chacha_add_initial(x, s, c0);
                chacha_store4(x, in, out);
                chacha_add_initial(y, s, c1);
                chacha_store4(y, in + 256, out + 256);
            }

            // From this many bytes past the first batch's 512 seal takes the
            // stitched steps
            constexpr size_t stitched_from = 512;
        }
#endif

        void chacha_poly_seal(const ChachaState& s, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) noexcept {
            Poly1305 p;
            unsigned char ks[576];
            const size_t first_room = chacha_poly_start(p, s, n, ks);
            poly_padded(p, aad, aad_size);
            const size_t first = n < first_room ? n : first_room;
            for (size_t i = 0; i < first; ++i) {
                out[i] = (unsigned char)(in[i] ^ ks[64 + i]);
            }
            secure_zero(ks, sizeof ks);
            if (first == n) {
                poly_padded(p, out, n);
            } else {
                // first is whole blocks here
                size_t done = first;
                uint32_t counter = uint32_t(1 + first_room / 64);
#if defined(SGCL_CRYPTO_NEON)
                if (first == 512 && n - done >= stitched_from) {
                    // Poly1305 one step behind the cipher: each step
                    // encrypts 512 bytes and authenticates the 512 before
                    size_t macked = 0;
                    uint64_t h[3] = {p.h0, p.h1, p.h2};
                    while (n - done >= 512) {
                        chacha_xor_eight_mac(s, counter, in + done, out + done, h, out + macked, p.r0, p.r1, p.s1);
                        counter += 8;
                        done += 512;
                        macked += 512;
                    }
                    p.h0 = h[0];
                    p.h1 = h[1];
                    p.h2 = h[2];
                    secure_zero_object(h);
                    chacha_xor(s, counter, in + done, out + done, n - done);
                    poly_padded(p, out + macked, n - macked);
                    poly_lengths(p, aad_size, n, out + n);
                    return;
                }
#endif
                p.blocks(out, first / 16, Poly1305::whole);
                constexpr size_t piece = 7 * 576;
                while (n - done >= piece) {
                    chacha_xor(s, counter, in + done, out + done, piece);
                    p.blocks(out + done, piece / 16, Poly1305::whole);
                    counter += piece / 64;
                    done += piece;
                }
                chacha_xor(s, counter, in + done, out + done, n - done);
                poly_padded(p, out + done, n - done);
            }
            poly_lengths(p, aad_size, n, out + n);
        }

        bool chacha_poly_open(const ChachaState& s, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) noexcept {
            Poly1305 p;
            unsigned char ks[576];
            const size_t first_room = chacha_poly_start(p, s, n, ks);
            poly_padded(p, aad, aad_size);
            poly_padded(p, in, n);
            unsigned char want[16];
            poly_lengths(p, aad_size, n, want);
            const bool ok = equal_bytes(want, tag, 16);
            secure_zero(want, sizeof want);
            if (!ok) {
                secure_zero(ks, sizeof ks);
                secure_zero(out, n);
                return false;
            }
            const size_t first = n < first_room ? n : first_room;
            for (size_t i = 0; i < first; ++i) {
                out[i] = (unsigned char)(in[i] ^ ks[64 + i]);
            }
            secure_zero(ks, sizeof ks);
            chacha_xor(s, uint32_t(1 + first_room / 64), in + first, out + first, n - first);
            return true;
        }

        void xchacha_state(ChachaState& s, const std::array<unsigned char, 32>& key, const unsigned char* nonce) noexcept {
            uint32_t sub[8];
            hchacha20(key.data(), nonce, sub);
            for (int i = 0; i < 8; ++i) {
                s.key[i] = sub[i];
            }
            secure_zero(sub, sizeof sub);
            s.nonce[0] = 0;
            s.nonce[1] = load_le32(nonce + 16);
            s.nonce[2] = load_le32(nonce + 20);
        }
    }

    auto xchacha20_poly1305::seal_random(span<const byte> plaintext, span<const byte> aad) const -> vector<byte> {
        _check();
        if (uint64_t(plaintext.size()) > max_plaintext_size) {
            throw length_error("sgcl::crypto::xchacha20_poly1305::seal_random: a plaintext longer than the cipher can seal under one nonce");
        }
        vector<byte> out(nonce_size + plaintext.size() + tag_size);
        unsigned char* o = detail::bytes(out.data());
        random::fill(out.as_slice().first(nonce_size));
        _seal(o, detail::bytes(plaintext.data()), plaintext.size(), detail::bytes(aad.data()), aad.size(), o + nonce_size);
        return out;
    }
}
