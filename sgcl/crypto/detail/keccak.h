//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

// Keccak-f[1600] and the sponge over it (FIPS 202): the permutation of the
// SHA-3 digests and of SHAKE, and its last 12 rounds, Keccak-p[1600, 12],
// TurboSHAKE's and KangarooTwelve's (RFC 9861). The state is 25 lanes of 64 bits, lane
// A[x + 5y]; the bytes of the state are the lanes' bytes little-endian,
// lane after lane. Two paths: plain C++, and on arm64 the SHA-3
// instructions of ARMv8.2 (EOR3 for the column sums of θ, RAX1 for its D,
// XAR for θ's XOR with ρ's rotation in one, BCAX for χ), each lane in a
// NEON register of its own, chosen by cpu.h. Independent states (the
// sponges ML-KEM, ML-DSA and SLH-DSA run side by side) go two at a time
// through the SHA-3 instructions and four at a time through AVX2. The round constants and the
// rotation offsets are computed here from the specification's own
// definitions (Algorithms 5 and 2), not typed in.
namespace sgcl::inline v1::crypto::detail {
    // rc(t) of Algorithm 5: the output bit of an LFSR of degree 8
    constexpr bool keccak_rc_bit(unsigned t) noexcept {
        unsigned r = 1;
        for (unsigned i = 1; i <= t % 255; ++i) {
            r <<= 1;
            if (r & 0x100) {
                r ^= 0x171;   // R[0], R[4], R[5], R[6] ^= R[8], and R[8] dropped
            }
        }
        return r & 1;
    }

    struct KeccakTables {
        uint64_t rc[24];
        unsigned rho[25];   // ρ's rotation of lane x + 5y
        unsigned pi[25];    // where π takes lane x + 5y: lane y + 5((2x + 3y) mod 5)

        constexpr KeccakTables() noexcept
        : rc{}, rho{}, pi{} {
            for (unsigned ir = 0; ir < 24; ++ir) {
                uint64_t c = 0;
                for (unsigned j = 0; j <= 6; ++j) {
                    if (keccak_rc_bit(j + 7 * ir)) {
                        c |= uint64_t(1) << ((1u << j) - 1);
                    }
                }
                rc[ir] = c;
            }
            unsigned x = 1, y = 0;
            for (unsigned t = 0; t < 24; ++t) {
                rho[x + 5 * y] = ((t + 1) * (t + 2) / 2) % 64;
                unsigned nx = y, ny = (2 * x + 3 * y) % 5;
                x = nx;
                y = ny;
            }
            for (unsigned i = 0; i < 25; ++i) {
                unsigned xi = i % 5, yi = i / 5;
                pi[i] = yi + 5 * ((2 * xi + 3 * yi) % 5);
            }
        }
    };

    inline constexpr KeccakTables keccak_tables;

    // Keccak-p[1600, Rounds]: the last Rounds of the 24 rounds of
    // Keccak-f[1600] (FIPS 202 §3.3), 12 for TurboSHAKE (RFC 9861)
    template<unsigned Rounds = 24>
    inline void keccak_permute_portable(uint64_t* a) noexcept {
        for (unsigned round = 24 - Rounds; round < 24; ++round) {
            uint64_t c[5], d[5], b[25];
            for (unsigned x = 0; x < 5; ++x) {
                c[x] = a[x] ^ a[x + 5] ^ a[x + 10] ^ a[x + 15] ^ a[x + 20];
            }
            for (unsigned x = 0; x < 5; ++x) {
                d[x] = c[(x + 4) % 5] ^ std::rotl(c[(x + 1) % 5], 1);
            }
            for (unsigned i = 0; i < 25; ++i) {
                b[keccak_tables.pi[i]] = std::rotl(a[i] ^ d[i % 5], int(keccak_tables.rho[i]));
            }
            for (unsigned y = 0; y < 25; y += 5) {
                for (unsigned x = 0; x < 5; ++x) {
                    a[y + x] = b[y + x] ^ (~b[y + (x + 1) % 5] & b[y + (x + 2) % 5]);
                }
            }
            a[0] ^= keccak_tables.rc[round];
        }
    }

    template<unsigned Rounds = 24>
    inline void keccak_absorb_portable(uint64_t* a, const unsigned char* p, size_t blocks, size_t rate) noexcept {
        for (; blocks != 0; --blocks, p += rate) {
            for (size_t i = 0; i < rate / 8; ++i) {
                a[i] ^= load_le64(p + 8 * i);
            }
            keccak_permute_portable<Rounds>(a);
        }
    }

#if defined(SGCL_CRYPTO_ARM64)
    // The rounds over lanes in registers (the low half of each; the high
    // half carries a copy and is never read, or a second state of its own:
    // keccak_absorb2_arm64). Every index below is a constant of the
    // unrolled fold, so the compiler keeps the 25 lanes in registers rather
    // than in an array.
    template<unsigned Rounds = 24>
    SGCL_INLINE_ARM64_SHA3
    inline void keccak_rounds_arm64(uint64x2_t (&v)[25]) noexcept {
        for (unsigned round = 24 - Rounds; round < 24; ++round) {
            uint64x2_t c[5], d[5], b[25];
            [&]<size_t... X>(std::index_sequence<X...>) SGCL_INLINE_ARM64_SHA3 {
                ((c[X] = veor3q_u64(veor3q_u64(v[X], v[X + 5], v[X + 10]), v[X + 15], v[X + 20])), ...);
                ((d[X] = vrax1q_u64(c[(X + 4) % 5], c[(X + 1) % 5])), ...);
            }(std::make_index_sequence<5>());
            // (the intrinsics are macros that a pack cannot expand through:
            // one lambda call per lane, each with its lane as a constant)
            [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
                // θ and ρ in one: (lane ^ D) rotated left by ρ is rotated right by 64 - ρ
                auto theta_rho = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                    b[keccak_tables.pi[L]] = vxarq_u64(v[L], d[L % 5], (64 - keccak_tables.rho[L]) % 64);
                };
                (theta_rho(std::integral_constant<size_t, I>()), ...);
                // χ: b ^ (~b[x + 1] & b[x + 2]) is BCAX(b, b[x + 2], b[x + 1])
                auto chi = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                    v[L] = vbcaxq_u64(b[L], b[L - L % 5 + (L % 5 + 2) % 5], b[L - L % 5 + (L % 5 + 1) % 5]);
                };
                (chi(std::integral_constant<size_t, I>()), ...);
            }(std::make_index_sequence<25>());
            v[0] = veorq_u64(v[0], vdupq_n_u64(keccak_tables.rc[round]));
        }
    }

    // Whole blocks of `Rate` bytes XORed into the state and permuted, the
    // state kept in registers from the first block to the last
    template<size_t Rate, unsigned Rounds = 24>
    SGCL_TARGET_ARM64_SHA3
    void keccak_absorb_arm64(uint64_t* a, const unsigned char* p, size_t blocks) noexcept {
        uint64x2_t v[25];
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            ((v[I] = vdupq_n_u64(a[I])), ...);
        }(std::make_index_sequence<25>());
        for (; blocks != 0; --blocks, p += Rate) {
            [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
                ((v[I] = veorq_u64(v[I], vdupq_n_u64(load_le64(p + 8 * I)))), ...);
            }(std::make_index_sequence<Rate / 8>());
            keccak_rounds_arm64<Rounds>(v);
        }
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            auto store = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                a[L] = vgetq_lane_u64(v[L], 0);
            };
            (store(std::integral_constant<size_t, I>()), ...);
        }(std::make_index_sequence<25>());
    }

    template<unsigned Rounds = 24>
    SGCL_TARGET_ARM64_SHA3
    inline void keccak_permute_arm64(uint64_t* a) noexcept {
        uint64x2_t v[25];
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            ((v[I] = vdupq_n_u64(a[I])), ...);
        }(std::make_index_sequence<25>());
        keccak_rounds_arm64<Rounds>(v);
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            auto store = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                a[L] = vgetq_lane_u64(v[L], 0);
            };
            (store(std::integral_constant<size_t, I>()), ...);
        }(std::make_index_sequence<25>());
    }

    // Two states at once, a in the low halves of the registers and b in
    // the high ones: the blocks of p absorbed into a and as many of q into
    // b, every instruction working on both (KangarooTwelve's leaves, which
    // are independent of one another)
    template<size_t Rate, unsigned Rounds = 24>
    SGCL_TARGET_ARM64_SHA3
    void keccak_absorb2_arm64(uint64_t* a, uint64_t* b, const unsigned char* p, const unsigned char* q, size_t blocks) noexcept {
        uint64x2_t v[25];
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            auto load = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                v[L] = vcombine_u64(vcreate_u64(a[L]), vcreate_u64(b[L]));
            };
            (load(std::integral_constant<size_t, I>()), ...);
        }(std::make_index_sequence<25>());
        for (; blocks != 0; --blocks, p += Rate, q += Rate) {
            [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
                auto take = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                    v[L] = veorq_u64(v[L], vcombine_u64(vcreate_u64(load_le64(p + 8 * L)), vcreate_u64(load_le64(q + 8 * L))));
                };
                (take(std::integral_constant<size_t, I>()), ...);
            }(std::make_index_sequence<Rate / 8>());
            keccak_rounds_arm64<Rounds>(v);
        }
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            auto store = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                a[L] = vgetq_lane_u64(v[L], 0);
                b[L] = vgetq_lane_u64(v[L], 1);
            };
            (store(std::integral_constant<size_t, I>()), ...);
        }(std::make_index_sequence<25>());
    }

    // Two states permuted at once, a in the low halves and b in the high
    // ones (the sponges that ML-KEM, ML-DSA and SLH-DSA run side by side)
    template<unsigned Rounds = 24>
    SGCL_TARGET_ARM64_SHA3
    inline void keccak_permute2_arm64(uint64_t* a, uint64_t* b) noexcept {
        uint64x2_t v[25];
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            auto load = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                v[L] = vcombine_u64(vcreate_u64(a[L]), vcreate_u64(b[L]));
            };
            (load(std::integral_constant<size_t, I>()), ...);
        }(std::make_index_sequence<25>());
        keccak_rounds_arm64<Rounds>(v);
        [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_ARM64_SHA3 {
            auto store = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_ARM64_SHA3 {
                a[L] = vgetq_lane_u64(v[L], 0);
                b[L] = vgetq_lane_u64(v[L], 1);
            };
            (store(std::integral_constant<size_t, I>()), ...);
        }(std::make_index_sequence<25>());
    }
#endif

    template<unsigned Rounds = 24>
    SGCL_INLINE_HOT void keccak_permute(uint64_t* a) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (sgcl::detail::cpu::sha3()) {
            keccak_permute_arm64<Rounds>(a);
            return;
        }
#endif
        keccak_permute_portable<Rounds>(a);
    }

    template<size_t Rate, unsigned Rounds = 24>
    SGCL_INLINE_HOT void keccak_absorb(uint64_t* a, const unsigned char* p, size_t blocks) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (sgcl::detail::cpu::sha3()) {
            keccak_absorb_arm64<Rate, Rounds>(a, p, blocks);
            return;
        }
#endif
        keccak_absorb_portable<Rounds>(a, p, blocks, Rate);
    }

#if defined(SGCL_CRYPTO_X86)
    // Four states at once on AVX2 (behind cpu::wide()): lane i of the four
    // in one 256-bit register, the rotations by shifts, χ by ANDN
    template<unsigned Rounds = 24>
    SGCL_TARGET_X86_WIDE
    void keccak_permute4_avx2(uint64_t* const* s) noexcept {
        __m256i v[25];
        for (unsigned i = 0; i < 25; ++i) {
            v[i] = _mm256_setr_epi64x(int64_t(s[0][i]), int64_t(s[1][i]), int64_t(s[2][i]), int64_t(s[3][i]));
        }
        for (unsigned round = 24 - Rounds; round < 24; ++round) {
            __m256i c[5], d[5], b[25];
            [&]<size_t... X>(std::index_sequence<X...>) SGCL_INLINE_X86_WIDE {
                ((c[X] = _mm256_xor_si256(_mm256_xor_si256(_mm256_xor_si256(v[X], v[X + 5]), _mm256_xor_si256(v[X + 10], v[X + 15])), v[X + 20])), ...);
                ((d[X] = _mm256_xor_si256(c[(X + 4) % 5], _mm256_or_si256(_mm256_slli_epi64(c[(X + 1) % 5], 1),
                                                                          _mm256_srli_epi64(c[(X + 1) % 5], 63)))), ...);
            }(std::make_index_sequence<5>());
            [&]<size_t... I>(std::index_sequence<I...>) SGCL_INLINE_X86_WIDE {
                auto theta_rho = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_X86_WIDE {
                    constexpr int r = int(keccak_tables.rho[L]);
                    const __m256i x = _mm256_xor_si256(v[L], d[L % 5]);
                    if constexpr (r == 0) {
                        b[keccak_tables.pi[L]] = x;
                    } else {
                        b[keccak_tables.pi[L]] = _mm256_or_si256(_mm256_slli_epi64(x, r), _mm256_srli_epi64(x, 64 - r));
                    }
                };
                (theta_rho(std::integral_constant<size_t, I>()), ...);
                auto chi = [&]<size_t L>(std::integral_constant<size_t, L>) SGCL_INLINE_X86_WIDE {
                    v[L] = _mm256_xor_si256(b[L], _mm256_andnot_si256(b[L - L % 5 + (L % 5 + 1) % 5], b[L - L % 5 + (L % 5 + 2) % 5]));
                };
                (chi(std::integral_constant<size_t, I>()), ...);
            }(std::make_index_sequence<25>());
            v[0] = _mm256_xor_si256(v[0], _mm256_set1_epi64x(int64_t(keccak_tables.rc[round])));
        }
        for (unsigned i = 0; i < 25; ++i) {
            alignas(32) uint64_t lanes[4];
            _mm256_store_si256(reinterpret_cast<__m256i*>(lanes), v[i]);
            s[0][i] = lanes[0];
            s[1][i] = lanes[1];
            s[2][i] = lanes[2];
            s[3][i] = lanes[3];
        }
    }
#endif

    // n independent states (n <= 4) permuted, as many at once as the
    // processor allows: two a pass with the SHA-3 instructions of arm64,
    // up to four a pass on AVX2, one after another elsewhere. Which states
    // go together depends only on n, never on their values.
    template<unsigned Rounds = 24>
    SGCL_INLINE_HOT void keccak_permute_n(uint64_t* const* s, size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (sgcl::detail::cpu::sha3()) {
            size_t i = 0;
            for (; i + 2 <= n; i += 2) {
                keccak_permute2_arm64<Rounds>(s[i], s[i + 1]);
            }
            if (i < n) {
                keccak_permute_arm64<Rounds>(s[i]);
            }
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (n >= 2 && sgcl::detail::cpu::wide()) {
            if (n == 4) {
                keccak_permute4_avx2<Rounds>(s);
            } else {
                uint64_t spare[25] = {};    // the lanes left over permute zeros
                uint64_t* const t[4] = {s[0], s[1], n > 2 ? s[2] : spare, spare};
                keccak_permute4_avx2<Rounds>(t);
            }
            return;
        }
#endif
        for (size_t i = 0; i < n; ++i) {
            keccak_permute_portable<Rounds>(s[i]);
        }
    }

    // Two of them (keccak_permute_n)
    template<unsigned Rounds = 24>
    SGCL_INLINE_HOT void keccak_permute2(uint64_t* a, uint64_t* b) noexcept {
        uint64_t* const s[2] = {a, b};
        keccak_permute_n<Rounds>(s, 2);
    }

    // Whole blocks of p into a and of q into b: two at once where the
    // processor has the SHA-3 instructions, one after the other elsewhere
    template<size_t Rate, unsigned Rounds = 24>
    SGCL_INLINE_HOT void keccak_absorb2(uint64_t* a, uint64_t* b, const unsigned char* p, const unsigned char* q, size_t blocks) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (sgcl::detail::cpu::sha3()) {
            keccak_absorb2_arm64<Rate, Rounds>(a, b, p, q, blocks);
            return;
        }
#endif
        keccak_absorb_portable<Rounds>(a, p, blocks, Rate);
        keccak_absorb_portable<Rounds>(b, q, blocks, Rate);
    }

    // The stack below a sponge's caller that the permutation's frames reach
    // and leave lanes of the state in, on both roads: the portable one
    // keeps its lanes and temporaries in its frame; arm64's SHA3 one
    // spills past the 32 vector registers (a round holds the 25 lanes,
    // their 5 column sums, 5 D and 25 B). Seen on arm64: lanes 1336 bytes
    // below a test's call on the portable road (KT256,
    // Crypto_SecretResidue.XofOneShotsLeaveNoOutput); a SHA-3 digest's
    // lanes 648 to 936 bytes below on the portable road and 56 to 608 on
    // the SHA3 road, in the frame that finished it
    // (Crypto_SecretResidue.FinishSecretLeavesNoDigest, before
    // secret_digest.h finished it in a frame of its own); all within the
    // 2048 cleared. 4096 elsewhere, unmeasured (DESIGN 1484)
#if defined(__aarch64__) || defined(_M_ARM64)
    inline constexpr size_t keccak_frames = 2048;
#else
    inline constexpr size_t keccak_frames = 4096;
#endif

    // The sponge of rate `Rate` bytes (capacity 200 - Rate): absorbing
    // until pad(), then squeezing. pos is the byte of the current block,
    // absorbed so far or squeezed so far.
    template<size_t Rate, unsigned Rounds = 24>
    struct KeccakSponge {
        static_assert(Rate % 8 == 0 && Rate < 200);
        static constexpr size_t rate = Rate;
        // the stack its permutation leaves lanes in (secret_digest.h)
        static constexpr size_t permutation_stack = keccak_frames;

        uint64_t a[25];
        uint32_t pos;

        SGCL_INLINE_HOT void init() noexcept {
            std::memset(a, 0, sizeof a);
            pos = 0;
        }

        // n bytes XORed into the state from byte `at` on (at + n <= Rate):
        // the bytes up to a lane's start one by one, whole lanes a word at
        // a time, the rest one by one (a short input's absorb and a
        // squeeze took about as long as the permutation byte by byte)
        void xor_in(size_t at, const unsigned char* p, size_t n) noexcept {
            for (; n != 0 && at % 8 != 0; --n, ++at, ++p) {
                a[at / 8] ^= uint64_t(*p) << (8 * (at % 8));
            }
            for (; n >= 8; n -= 8, at += 8, p += 8) {
                a[at / 8] ^= load_le64(p);
            }
            for (; n != 0; --n, ++at, ++p) {
                a[at / 8] ^= uint64_t(*p) << (8 * (at % 8));
            }
        }

        void absorb(const unsigned char* p, size_t n) noexcept {
            if (pos != 0) {
                size_t take = std::min(n, Rate - pos);
                xor_in(pos, p, take);
                pos += uint32_t(take);
                p += take;
                n -= take;
                if (pos < Rate) {
                    return;
                }
                keccak_permute<Rounds>(a);
                pos = 0;
            }
            if (n >= Rate) {
                keccak_absorb<Rate, Rounds>(a, p, n / Rate);
                p += n / Rate * Rate;
                n %= Rate;
            }
            if (n != 0) {
                xor_in(0, p, n);
                pos = uint32_t(n);
            }
        }

        // The domain bits and pad10*1 (the suffix 01 of SHA-3 makes the
        // first byte 0x06, the 1111 of SHAKE 0x1F), then the permutation:
        // the first block of output is ready at pos 0
        SGCL_INLINE_HOT void pad(unsigned char first) noexcept {
            pad_bits(first);
            keccak_permute<Rounds>(a);
            pos = 0;
        }

        // pad()'s bits alone, its permutation left to pad2()
        SGCL_INLINE_HOT void pad_bits(unsigned char first) noexcept {
            a[pos / 8] ^= uint64_t(first) << (8 * (pos % 8));
            a[(Rate - 1) / 8] ^= uint64_t(0x80) << (8 * ((Rate - 1) % 8));
        }

        void squeeze(unsigned char* out, size_t n) noexcept {
            while (n != 0) {
                if (pos == Rate) {
                    keccak_permute<Rounds>(a);
                    pos = 0;
                }
                size_t take = std::min(n, Rate - pos);
                n -= take;
                out = take_out(out, take);
            }
        }

        // take bytes of the current block from pos on (pos + take <= Rate)
        unsigned char* take_out(unsigned char* out, size_t take) noexcept {
            for (; take != 0 && pos % 8 != 0; --take, ++pos, ++out) {
                *out = static_cast<unsigned char>(a[pos / 8] >> (8 * (pos % 8)));
            }
            for (; take >= 8; take -= 8, pos += 8, out += 8) {
                store_le64(out, a[pos / 8]);
            }
            for (; take != 0; --take, ++pos, ++out) {
                *out = static_cast<unsigned char>(a[pos / 8] >> (8 * (pos % 8)));
            }
            return out;
        }

        // n bytes out of each of `count` sponges (count <= 4) squeezed as
        // far as one another (equal pos), their permutations together
        // (keccak_permute_n); out[i] advanced past its bytes
        static void squeeze_n(KeccakSponge* const* s, unsigned char** out, size_t count, size_t n) noexcept {
            uint64_t* states[4];
            for (size_t i = 0; i < count; ++i) {
                states[i] = s[i]->a;
            }
            while (n != 0) {
                if (s[0]->pos == Rate) {
                    keccak_permute_n<Rounds>(states, count);
                    for (size_t i = 0; i < count; ++i) {
                        s[i]->pos = 0;
                    }
                }
                const size_t take = std::min(n, Rate - s[0]->pos);
                n -= take;
                for (size_t i = 0; i < count; ++i) {
                    out[i] = s[i]->take_out(out[i], take);
                }
            }
        }
    };
}
