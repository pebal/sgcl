//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/mlkem_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/keccak.h>
#include <sgcl/crypto/detail/mlkem_core.h>
#include <sgcl/crypto/detail/mlkem_poly.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail::mlkem {
    void sha3_256(uint8_t out[32], const uint8_t* a, size_t na, const uint8_t* b, size_t nb) noexcept {
        KeccakSponge<136> s;
        s.init();
        s.absorb(a, na);
        if (nb) {
            s.absorb(b, nb);
        }
        s.pad(0x06);
        s.squeeze(out, 32);
        secure_zero_object(s);
    }

    void sha3_512(uint8_t out[64], const uint8_t* a, size_t na, const uint8_t* b, size_t nb) noexcept {
        KeccakSponge<72> s;
        s.init();
        s.absorb(a, na);
        if (nb) {
            s.absorb(b, nb);
        }
        s.pad(0x06);
        s.squeeze(out, 64);
        secure_zero_object(s);
    }

    void shake256(uint8_t* out, size_t n, const uint8_t* a, size_t na, const uint8_t* b, size_t nb) noexcept {
        KeccakSponge<136> s;
        s.init();
        s.absorb(a, na);
        if (nb) {
            s.absorb(b, nb);
        }
        s.pad(0x1F);
        s.squeeze(out, n);
        secure_zero_object(s);
    }

    namespace {
        // SampleNTT's start: SHAKE128 over ρ‖j‖i, padded, its permutation
        // left to the caller
        void sample_start(KeccakSponge<168>& s, const uint8_t rho[32], uint8_t j, uint8_t i) noexcept {
            s.init();
            s.absorb(rho, 32);
            const uint8_t ji[2] = {j, i};
            s.absorb(ji, 2);
            s.pad_bits(0x1F);
        }

        // The candidates of one block of 168 bytes (56 triples) taken into a
        // from coefficient n on; the count reached
        size_t sample_block(Poly& a, size_t n, const uint8_t* block) noexcept {
            if (n + 112 <= N) {
                // room for all 112 candidates: each written where the next
                // one goes and counted when it is below q, no branch on it
                for (size_t at = 0; at < 168; at += 3) {
                    const uint16_t d1 = uint16_t(block[at] | (uint16_t(block[at + 1] & 0x0F) << 8));
                    const uint16_t d2 = uint16_t((block[at + 1] >> 4) | (uint16_t(block[at + 2]) << 4));
                    a[n] = d1;
                    n += d1 < Q;
                    a[n] = d2;
                    n += d2 < Q;
                }
                return n;
            }
            for (size_t at = 0; at < 168 && n < N; at += 3) {
                const uint16_t d1 = uint16_t(block[at] | (uint16_t(block[at + 1] & 0x0F) << 8));
                const uint16_t d2 = uint16_t((block[at + 1] >> 4) | (uint16_t(block[at + 2]) << 4));
                if (d1 < Q) {
                    a[n++] = d1;
                }
                if (d2 < Q && n < N) {
                    a[n++] = d2;
                }
            }
            return n;
        }
    }

    void sample_ntt(Poly& a, const uint8_t rho[32], uint8_t j, uint8_t i) noexcept {
        KeccakSponge<168> s;
        sample_start(s, rho, j, i);
        s.pos = 168;                        // the first squeeze permutes
        uint8_t block[168];
        size_t n = 0;
        while (n < N) {
            s.squeeze(block, sizeof block);
            n = sample_block(a, n, block);
        }
    }

    void sample_ntt_many(Poly* const* out, const uint8_t* j, const uint8_t* i, size_t count, const uint8_t rho[32]) noexcept {
        KeccakSponge<168> s[4];
        uint8_t blocks[4][168];
        size_t n[4];
        for (size_t k = 0; k < count; ++k) {
            sample_start(s[k], rho, j[k], i[k]);
            s[k].pos = 168;                 // the first squeeze permutes
            n[k] = 0;
        }
        for (;;) {
            // the sponges whose polynomials are not full, a block each
            KeccakSponge<168>* active[4];
            unsigned char* to[4];
            size_t which[4], m = 0;
            for (size_t k = 0; k < count; ++k) {
                if (n[k] < N) {
                    active[m] = &s[k];
                    to[m] = blocks[k];
                    which[m++] = k;
                }
            }
            if (m == 0) {
                return;
            }
            KeccakSponge<168>::squeeze_n(active, to, m, 168);
            for (size_t a = 0; a < m; ++a) {
                n[which[a]] = sample_block(*out[which[a]], n[which[a]], blocks[which[a]]);
            }
        }
    }
}
