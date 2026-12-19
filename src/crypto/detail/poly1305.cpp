//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/poly1305.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/detail/poly1305.h>
#include <sgcl/crypto/detail/words.h>   // IWYU pragma: keep (Wide and mul64 of the four-block path without NEON)
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/poly1305_step.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace sgcl::inline v1::crypto::detail {
    using namespace poly_step;

    namespace {
#if !defined(SGCL_CRYPTO_NEON)
        // Four blocks a step where no NEON path is (the portable build, x86-64
        // without AVX2, the few blocks AVX2 leaves): h' = (h + m1)·r^4 +
        // m2·r^3 + m3·r^2 + m4·r, one carry for four blocks and three of the
        // four products off the chain through h. The powers are not clamped,
        // so the numbers go in limbs of 44, 44 and 42 bits, where a product
        // at 2^132 comes back times 20 (2^130 ≡ 5) and three products of two
        // limbs sum within 128 bits
        namespace four {
            constexpr uint64_t mask44 = (uint64_t(1) << 44) - 1;
            constexpr uint64_t mask42 = (uint64_t(1) << 42) - 1;

            struct Limbs {
                uint64_t v0, v1, v2;
            };

            // a multiplier: its limbs, the upper two times 20
            struct Power {
                uint64_t v0, v1, v2, s1, s2;
            };

            // a column before its carries: a native 128-bit integer where
            // the compiler has one (an add and an add with carry), two
            // words otherwise
#if defined(__SIZEOF_INT128__)
            using Column = unsigned __int128;

            SGCL_INLINE_HOT void mac(Column& c, uint64_t a, uint64_t b) noexcept {
                c += Column(a) * b;
            }

            SGCL_INLINE_HOT uint64_t low(Column c) noexcept {
                return uint64_t(c);
            }

            SGCL_INLINE_HOT uint64_t shift(Column c, int n) noexcept {
                return uint64_t(c >> n);
            }

            SGCL_INLINE_HOT void add(Column& c, uint64_t v) noexcept {
                c += v;
            }
#else
            using Column = Wide;

            SGCL_INLINE_HOT void mac(Column& c, uint64_t a, uint64_t b) noexcept {
                add_wide(c, mul64(a, b));
            }

            SGCL_INLINE_HOT uint64_t low(Column c) noexcept {
                return c.lo;
            }

            SGCL_INLINE_HOT uint64_t shift(Column c, int n) noexcept {
                return shift_right(c, n);
            }

            SGCL_INLINE_HOT void add(Column& c, uint64_t v) noexcept {
                add_wide(c, {v, 0});
            }
#endif

            struct Product {
                Column d0, d1, d2;
            };

            SGCL_INLINE_HOT Power power(const Limbs& a) noexcept {
                return {a.v0, a.v1, a.v2, a.v1 * 20, a.v2 * 20};
            }

            SGCL_INLINE_HOT void mul_add(Product& p, const Limbs& a, const Power& b) noexcept {
                mac(p.d0, a.v0, b.v0);
                mac(p.d0, a.v1, b.s2);
                mac(p.d0, a.v2, b.s1);
                mac(p.d1, a.v0, b.v1);
                mac(p.d1, a.v1, b.v0);
                mac(p.d1, a.v2, b.s2);
                mac(p.d2, a.v0, b.v2);
                mac(p.d2, a.v1, b.v1);
                mac(p.d2, a.v2, b.v0);
            }

            // the columns carried into limbs, the excess of the top times 5
            // back at the bottom
            SGCL_INLINE_HOT Limbs carry(Product p) noexcept {
                Limbs a;
                uint64_t c = shift(p.d0, 44);
                a.v0 = low(p.d0) & mask44;
                add(p.d1, c);
                c = shift(p.d1, 44);
                a.v1 = low(p.d1) & mask44;
                add(p.d2, c);
                c = shift(p.d2, 42);
                a.v2 = low(p.d2) & mask42;
                a.v0 += c * 5;
                c = a.v0 >> 44;
                a.v0 &= mask44;
                a.v1 += c;
                return a;
            }

            // a block in limbs; top is the block's 2^128 as bit 40 of the
            // third limb
            SGCL_INLINE_HOT Limbs load(const unsigned char* p, uint64_t top) noexcept {
                const uint64_t t0 = load_le64(p), t1 = load_le64(p + 8);
                return {t0 & mask44, (t0 >> 44 | t1 << 20) & mask44, (t1 >> 24) | top};
            }

            // The whole groups of four of the n blocks; how many were taken.
            // The powers are made for the call (three products) and left in
            // registers and the compiler's slots of this frame, which the
            // caller wipes whole (four_frame below): no wipe of a named array
            // here, which would take its address and keep it in memory. Out
            // of line, so that those slots lie below Poly1305::blocks
            SGCL_NOINLINE size_t blocks(Poly1305& s, const unsigned char* p, size_t n, uint64_t high) noexcept {
                const size_t taken = n / 4 * 4;
                Power powers[4];
                const Limbs r = {s.r0 & mask44, (s.r0 >> 44 | s.r1 << 20) & mask44, s.r1 >> 24};
                powers[0] = power(r);
                for (int i = 1; i < 4; ++i) {
                    Product d = {};
                    mul_add(d, r, powers[i - 1]);
                    powers[i] = power(carry(d));
                }
                Limbs a = {s.h0 & mask44, (s.h0 >> 44 | s.h1 << 20) & mask44, s.h1 >> 24 | s.h2 << 40};
                const uint64_t top = high << 40;
                for (; n >= 4; n -= 4, p += 64) {
                    const Limbs m1 = load(p, top), m2 = load(p + 16, top), m3 = load(p + 32, top), m4 = load(p + 48, top);
                    Product d = {};
                    mul_add(d, m4, powers[0]);
                    mul_add(d, m3, powers[1]);
                    mul_add(d, m2, powers[2]);
                    mul_add(d, {a.v0 + m1.v0, a.v1 + m1.v1, a.v2 + m1.v2}, powers[3]);
                    a = carry(d);
                }
                // back to three words: v1 within its 44 bits, then the third
                // word what lies above 2^128 (below 8)
                const uint64_t c = a.v1 >> 44;
                a.v1 &= mask44;
                a.v2 += c;
                s.h0 = a.v0 | a.v1 << 44;
                s.h1 = a.v1 >> 20 | a.v2 << 24;
                s.h2 = a.v2 >> 40;
                return taken;
            }
        }

        // From this many blocks a call takes the four-block steps: below it
        // the powers' making, the conversions and the frame's wipe (about
        // 27 ns a call more than the scalar path's) cost more than the
        // steps save (3.5 ns a block against the scalar block's 4.8):
        // measured on an Apple M2 Ultra, portable build, the two equal at
        // about 20 blocks
        constexpr size_t four_from = 24;

        // Bytes below Poly1305::blocks that cover four::blocks' frame, wiped
        // after it (DESIGN 588, 753: no limb of r or its powers stays on the
        // stack; CryptoContract_Tests.ChachaPolyStackResidue in the portable
        // build; 448 bytes under Homebrew clang 23.1.2: the saved registers and the
        // spills of r, the powers and the columns)
        constexpr size_t four_frame = 512;
#endif

#if defined(SGCL_CRYPTO_NEON) || defined(SGCL_CRYPTO_X86)
        constexpr uint64_t mask26 = (uint64_t(1) << 26) - 1;

        // h as five limbs of 26 bits (the fifth takes what is above 2^104)
        SGCL_INLINE_HOT void to26(uint64_t h0, uint64_t h1, uint64_t h2, uint32_t* l) noexcept {
            l[0] = uint32_t(h0 & mask26);
            l[1] = uint32_t((h0 >> 26) & mask26);
            l[2] = uint32_t((h0 >> 52 | h1 << 12) & mask26);
            l[3] = uint32_t((h1 >> 14) & mask26);
            l[4] = uint32_t(h1 >> 40 | h2 << 24);
        }

        // Five limbs of 26 bits, each below 2^29, back to three words,
        // folded (the third at most 4)
        SGCL_INLINE_HOT void from26(uint64_t l0, uint64_t l1, uint64_t l2, uint64_t l3, uint64_t l4, uint64_t& h0, uint64_t& h1, uint64_t& h2) noexcept {
            uint64_t carry = 0;
            h0 = add_carry(l0 + (l1 << 26), l2 << 52, carry);
            h1 = add_carry((l2 >> 12) + (l3 << 14), l4 << 40, carry);
            h2 = (l4 >> 24) + carry;
            fold(h0, h1, h2);
        }

#if defined(SGCL_CRYPTO_X86)
        // r^1 ... r^8 in 26-bit limbs into s.lanes: [0] lane j r^(8 - j),
        // [1] lane j r^(4 - j). Once a message, at its first group (NEON:
        // make_powers_neon)
        void make_powers(Poly1305& s) noexcept {
            uint64_t a0 = s.r0, a1 = s.r1, a2 = 0;
            uint32_t l[5];
            for (int k = 1; k <= 8; ++k) {
                if (k > 1) {
                    multiply(a0, a1, a2, s.r0, s.r1, s.s1);
                    fold(a0, a1, a2);
                }
                to26(a0, a1, a2, l);
                const int set = k > 4 ? 0 : 1, lane = (k > 4 ? 8 : 4) - k;
                for (int i = 0; i < 5; ++i) {
                    s.lanes[set][i][lane] = l[i];
                }
            }
            secure_zero_object(l);
            s.powers_made = 1;
        }
#endif
#endif

#if defined(SGCL_CRYPTO_NEON)
        // NEON, eight blocks a step. Four lanes of 26-bit limbs, lane j
        // taking blocks j, j + 4, j + 8, ...: Horner's rule by r^4 in each
        // lane, two of its steps at once, h' = (h + m_a)·r^8 + m_b·r^4 (m_a
        // the step's blocks 0-3, m_b 4-7, one a lane), so that one carry
        // serves eight blocks and m_b's products stand off the chain through
        // h. The last step multiplies lane j by r^(8 - j) and r^(4 - j), and
        // the four lanes' sum is h after every block.
        //
        // A product of two numbers in limbs (a_i, r_i below 2^27, s_i = 5·r_i
        // below 2^30): column k = Σ a_i·r_(k - i) + Σ a_i·s_(k + 5 - i), each
        // term below 2^57, the ten terms of a step below 2^61. UMULL/UMLAL
        // make two lanes' 64-bit products of 32-bit limbs, the low and the
        // high pair apart; the multiplier a scalar (an element of a register:
        // r^8 and r^4 packed in three) or, at the last step, a vector.
        struct Columns {
            uint64x2_t lo[5], hi[5];
        };

        // r's limbs and multiples by 5 packed as elements: {r0, r1, r2, r3},
        // {r4, s1, s2, s3}, {s4, -, -, -}
        struct Packed {
            uint32x4_t a, b, c;
        };

        // the nine rows of a lane-by-lane power: r0 ... r4, s1 ... s4
        struct Rows {
            uint32x4_t v[9];
        };

        template<int L>
        SGCL_INLINE_HOT void mac(Columns& d, int k, uint32x4_t a, uint32x4_t r) noexcept {
            d.lo[k] = vmlal_laneq_u32(d.lo[k], vget_low_u32(a), r, L);
            d.hi[k] = vmlal_high_laneq_u32(d.hi[k], a, r, L);
        }

        SGCL_INLINE_HOT void mac(Columns& d, int k, uint32x4_t a, uint32x4_t r) noexcept {
            d.lo[k] = vmlal_u32(d.lo[k], vget_low_u32(a), vget_low_u32(r));
            d.hi[k] = vmlal_high_u32(d.hi[k], a, r);
        }

        // d += a·r, r one power for every lane
        SGCL_INLINE_HOT void mul_add(Columns& d, const uint32x4_t (&a)[5], const Packed& r) noexcept {
            mac<0>(d, 0, a[0], r.a); mac<0>(d, 0, a[1], r.c); mac<3>(d, 0, a[2], r.b); mac<2>(d, 0, a[3], r.b); mac<1>(d, 0, a[4], r.b);
            mac<1>(d, 1, a[0], r.a); mac<0>(d, 1, a[1], r.a); mac<0>(d, 1, a[2], r.c); mac<3>(d, 1, a[3], r.b); mac<2>(d, 1, a[4], r.b);
            mac<2>(d, 2, a[0], r.a); mac<1>(d, 2, a[1], r.a); mac<0>(d, 2, a[2], r.a); mac<0>(d, 2, a[3], r.c); mac<3>(d, 2, a[4], r.b);
            mac<3>(d, 3, a[0], r.a); mac<2>(d, 3, a[1], r.a); mac<1>(d, 3, a[2], r.a); mac<0>(d, 3, a[3], r.a); mac<0>(d, 3, a[4], r.c);
            mac<0>(d, 4, a[0], r.b); mac<3>(d, 4, a[1], r.a); mac<2>(d, 4, a[2], r.a); mac<1>(d, 4, a[3], r.a); mac<0>(d, 4, a[4], r.a);
        }

        // d += a·r, lane j by lane j's power
        SGCL_INLINE_HOT void mul_add(Columns& d, const uint32x4_t (&a)[5], const Rows& r) noexcept {
            const uint32x4_t* v = r.v;
            mac(d, 0, a[0], v[0]); mac(d, 0, a[1], v[8]); mac(d, 0, a[2], v[7]); mac(d, 0, a[3], v[6]); mac(d, 0, a[4], v[5]);
            mac(d, 1, a[0], v[1]); mac(d, 1, a[1], v[0]); mac(d, 1, a[2], v[8]); mac(d, 1, a[3], v[7]); mac(d, 1, a[4], v[6]);
            mac(d, 2, a[0], v[2]); mac(d, 2, a[1], v[1]); mac(d, 2, a[2], v[0]); mac(d, 2, a[3], v[8]); mac(d, 2, a[4], v[7]);
            mac(d, 3, a[0], v[3]); mac(d, 3, a[1], v[2]); mac(d, 3, a[2], v[1]); mac(d, 3, a[3], v[0]); mac(d, 3, a[4], v[8]);
            mac(d, 4, a[0], v[4]); mac(d, 4, a[1], v[3]); mac(d, 4, a[2], v[2]); mac(d, 4, a[3], v[1]); mac(d, 4, a[4], v[0]);
        }

        // The columns carried back to limbs of 26 bits (the second a little
        // over, below 2^26 + 2^11), the excess of the fifth back at the
        // first times 5; the low and the high pairs packed into four lanes
        SGCL_INLINE_HOT void carry(Columns& d, uint32x4_t (&a)[5]) noexcept {
            const uint64x2_t m = vdupq_n_u64(mask26);
            for (uint64x2_t* x : {d.lo, d.hi}) {
                x[1] = vsraq_n_u64(x[1], x[0], 26);
                x[2] = vsraq_n_u64(x[2], x[1], 26);
                x[3] = vsraq_n_u64(x[3], x[2], 26);
                x[4] = vsraq_n_u64(x[4], x[3], 26);
                const uint64x2_t c = vshrq_n_u64(x[4], 26);
                x[0] = vaddq_u64(vaddq_u64(vandq_u64(x[0], m), c), vshlq_n_u64(c, 2));
                x[1] = vsraq_n_u64(vandq_u64(x[1], m), x[0], 26);
            }
            const uint32x4_t m32 = vdupq_n_u32(uint32_t(mask26));
            const auto pack = [&](int k) SGCL_CRYPTO_LAMBDA_INLINE {
                return vuzp1q_u32(vreinterpretq_u32_u64(d.lo[k]), vreinterpretq_u32_u64(d.hi[k]));
            };
            a[0] = vandq_u32(pack(0), m32);
            a[1] = pack(1);
            a[2] = vandq_u32(pack(2), m32);
            a[3] = vandq_u32(pack(3), m32);
            a[4] = vandq_u32(pack(4), m32);
        }

        // Four whole blocks, block j in lane j, as five limbs of 26 bits,
        // 2^128 at bit 24 of the fifth (an immediate of ORR, no register):
        // LD4 gives word i of the four blocks in register i
        SGCL_INLINE_HOT void load4(const unsigned char* p, uint32x4_t (&m)[5]) noexcept {
            const uint32x4x4_t w = vld4q_u32(reinterpret_cast<const uint32_t*>(p));
            const uint32x4_t m26 = vdupq_n_u32(uint32_t(mask26));
            m[0] = vandq_u32(w.val[0], m26);
            m[1] = vandq_u32(vsliq_n_u32(vshrq_n_u32(w.val[0], 26), w.val[1], 6), m26);
            m[2] = vandq_u32(vsliq_n_u32(vshrq_n_u32(w.val[1], 20), w.val[2], 12), m26);
            m[3] = vandq_u32(vsliq_n_u32(vshrq_n_u32(w.val[2], 14), w.val[3], 18), m26);
            m[4] = vorrq_u32(vshrq_n_u32(w.val[3], 8), vdupq_n_u32(uint32_t(1) << 24));
        }

        SGCL_INLINE_HOT Rows rows(const uint32_t (&set)[5][4]) noexcept {
            Rows r;
            for (int i = 0; i < 5; ++i) {
                r.v[i] = vld1q_u32(set[i]);
            }
            for (int i = 1; i < 5; ++i) {
                r.v[4 + i] = vmulq_n_u32(r.v[i], 5);
            }
            return r;
        }

        // lane 0 of a set's rows (r^8, or r^4) packed as elements
        SGCL_INLINE_HOT Packed packed(const uint32_t (&set)[5][4]) noexcept {
            const uint32x4_t l0 = vld1q_u32(set[0]), l1 = vld1q_u32(set[1]), l2 = vld1q_u32(set[2]), l3 = vld1q_u32(set[3]), l4 = vld1q_u32(set[4]);
            const auto lane0s = [](uint32x4_t w, uint32x4_t x, uint32x4_t y, uint32x4_t z) SGCL_CRYPTO_LAMBDA_INLINE {
                return vreinterpretq_u32_u64(vzip1q_u64(vreinterpretq_u64_u32(vzip1q_u32(w, x)), vreinterpretq_u64_u32(vzip1q_u32(y, z))));
            };
            const uint32x4_t low = lane0s(l0, l1, l2, l3), high = lane0s(l1, l2, l3, l4);
            const uint32x4_t fives = vmulq_n_u32(high, 5);   // s1, s2, s3, s4
            Packed r = {low, vextq_u32(high, fives, 3), vextq_u32(fives, fives, 3)};
            // three registers as they are: seen through, the compiler takes
            // each element from the vectors they were made of, and keeps
            // those too (r^8's and r^4's rows: more registers than the step
            // has, and their spills)
            __asm__("" : "+w"(r.a), "+w"(r.b), "+w"(r.c));
            return r;
        }

        // The columns complete before their carry: otherwise the compiler
        // folds each column's carry into the next column's sum and its
        // products wait on the carry, one chain through the five columns
        SGCL_INLINE_HOT void settle(Columns& d) noexcept {
            __asm__("" : "+w"(d.lo[0]), "+w"(d.lo[1]), "+w"(d.lo[2]), "+w"(d.lo[3]), "+w"(d.lo[4]), "+w"(d.hi[0]), "+w"(d.hi[1]), "+w"(d.hi[2]),
                    "+w"(d.hi[3]), "+w"(d.hi[4]));
        }

        // a·r lane by lane, carried back to limbs
        SGCL_INLINE_HOT void times(uint32x4_t (&a)[5], const Rows& r) noexcept {
            Columns d = {};
            mul_add(d, a, r);
            settle(d);
            carry(d, a);
        }

        SGCL_INLINE_HOT Rows rows_of(const uint32x4_t (&v)[5]) noexcept {
            Rows r;
            for (int i = 0; i < 5; ++i) {
                r.v[i] = v[i];
            }
            for (int i = 1; i < 5; ++i) {
                r.v[4 + i] = vmulq_n_u32(v[i], 5);
            }
            return r;
        }

        // r^1 ... r^8 into s.lanes as make_powers: r^2, r^3, r^4 in general
        // registers (the scalar step's multiplication by r, whose latency is
        // the shorter), then {r^8, r^7, r^6, r^5} = r^4·{r^4, r^3, r^2, r}
        // in one product of four lanes, its limbs as the steps' carry leaves
        // them (the second a little over 2^26), which the step's bounds take
        void make_powers_neon(Poly1305& s) noexcept {
            uint64_t a0 = s.r0, a1 = s.r1, a2 = 0;
            uint32_t l[5];
            for (int k = 1; k <= 4; ++k) {
                if (k > 1) {
                    multiply(a0, a1, a2, s.r0, s.r1, s.s1);
                    fold(a0, a1, a2);
                }
                to26(a0, a1, a2, l);
                for (int i = 0; i < 5; ++i) {
                    s.lanes[1][i][4 - k] = l[i];
                }
            }
            secure_zero_object(l);
            uint32x4_t low[5], a[5];
            for (int i = 0; i < 5; ++i) {
                low[i] = vld1q_u32(s.lanes[1][i]);
                a[i] = vdupq_laneq_u32(low[i], 0);
            }
            times(a, rows_of(low));
            for (int i = 0; i < 5; ++i) {
                vst1q_u32(s.lanes[0][i], a[i]);
            }
            s.powers_made = 1;
        }

        // The whole groups of four of the n whole blocks (n at least 8),
        // eight a step; where they are an odd number of fours, the last
        // four go in a step of their own, h' = (h + m)·r^(4 - j) lane by
        // lane, after uniform steps of eight (so that the scalar path is
        // left at most three blocks). How many blocks were taken. Out of
        // line, so that its frame, where the compiler spills rows of the
        // powers, lies below the caller's, which wipes it (neon_frame)
        SGCL_NOINLINE size_t blocks_neon(Poly1305& s, const unsigned char* p, size_t n) noexcept {
            if (s.powers_made == 0) {
                make_powers_neon(s);
            }
            const size_t taken = n / 4 * 4;
            const bool four_last = taken % 8 != 0;
            const size_t uniform = taken / 8 - (four_last ? 0 : 1);
            uint32_t l[5];
            to26(s.h0, s.h1, s.h2, l);
            uint32x4_t a[5], m[5];
            for (int i = 0; i < 5; ++i) {
                a[i] = vsetq_lane_u32(l[i], vdupq_n_u32(0), 0);
            }
            secure_zero_object(l);
            {
                const Packed r8 = packed(s.lanes[0]), r4 = packed(s.lanes[1]);
                for (size_t g = 0; g < uniform; ++g, p += 128) {
                    Columns d = {};
                    load4(p + 64, m);
                    mul_add(d, m, r4);
                    load4(p, m);
                    for (int i = 0; i < 5; ++i) {
                        a[i] = vaddq_u32(a[i], m[i]);
                    }
                    mul_add(d, a, r8);
                    settle(d);
                    carry(d, a);
                }
            }
            Columns d = {};
            if (four_last) {
                load4(p, m);
                for (int i = 0; i < 5; ++i) {
                    a[i] = vaddq_u32(a[i], m[i]);
                }
                mul_add(d, a, rows(s.lanes[1]));
            } else {
                load4(p + 64, m);
                mul_add(d, m, rows(s.lanes[1]));
                load4(p, m);
                for (int i = 0; i < 5; ++i) {
                    a[i] = vaddq_u32(a[i], m[i]);
                }
                mul_add(d, a, rows(s.lanes[0]));
            }
            settle(d);
            carry(d, a);
            from26(vaddvq_u32(a[0]), vaddvq_u32(a[1]), vaddvq_u32(a[2]), vaddvq_u32(a[3]), vaddvq_u32(a[4]), s.h0, s.h1, s.h2);
            return taken;
        }

        // From this many blocks a call takes the NEON path: below it the
        // powers' making costs more than the vector steps save
        constexpr size_t neon_from = 16;

        // Bytes below Poly1305::blocks that cover blocks_neon's frame, with
        // make_powers_neon inlined in it (112 bytes under Homebrew clang
        // 23.1.2: the vector registers it saves and a few spills; an
        // earlier form of the step spilled rows of the powers into 288),
        // wiped once a call (DESIGN 588, 753: no row of the powers stays on
        // the stack; CryptoContract_Tests.ChachaPolyStackResidue)
        constexpr size_t neon_frame = 256;
#endif

#if defined(SGCL_CRYPTO_X86)
        struct Vec5 {
            __m256i v[5];
        };

        // a·b of four lanes, b's limbs r and their multiples by 5 s, the
        // columns carried back to 26 bits (the second a little over)
        SGCL_INLINE_X86_WIDE Vec5 mul(const Vec5& a, const Vec5& r, const Vec5& s) noexcept {
            const auto m = [](__m256i x, __m256i y) SGCL_INLINE_X86_WIDE { return _mm256_mul_epu32(x, y); };
            const auto add = [](__m256i x, __m256i y) SGCL_INLINE_X86_WIDE { return _mm256_add_epi64(x, y); };
            __m256i d0 = add(add(add(m(a.v[0], r.v[0]), m(a.v[1], s.v[4])), add(m(a.v[2], s.v[3]), m(a.v[3], s.v[2]))), m(a.v[4], s.v[1]));
            __m256i d1 = add(add(add(m(a.v[0], r.v[1]), m(a.v[1], r.v[0])), add(m(a.v[2], s.v[4]), m(a.v[3], s.v[3]))), m(a.v[4], s.v[2]));
            __m256i d2 = add(add(add(m(a.v[0], r.v[2]), m(a.v[1], r.v[1])), add(m(a.v[2], r.v[0]), m(a.v[3], s.v[4]))), m(a.v[4], s.v[3]));
            __m256i d3 = add(add(add(m(a.v[0], r.v[3]), m(a.v[1], r.v[2])), add(m(a.v[2], r.v[1]), m(a.v[3], r.v[0]))), m(a.v[4], s.v[4]));
            __m256i d4 = add(add(add(m(a.v[0], r.v[4]), m(a.v[1], r.v[3])), add(m(a.v[2], r.v[2]), m(a.v[3], r.v[1]))), m(a.v[4], r.v[0]));
            const __m256i mask = _mm256_set1_epi64x(int64_t(mask26));
            __m256i c = _mm256_srli_epi64(d0, 26);
            d0 = _mm256_and_si256(d0, mask);
            d1 = add(d1, c);
            c = _mm256_srli_epi64(d1, 26);
            d1 = _mm256_and_si256(d1, mask);
            d2 = add(d2, c);
            c = _mm256_srli_epi64(d2, 26);
            d2 = _mm256_and_si256(d2, mask);
            d3 = add(d3, c);
            c = _mm256_srli_epi64(d3, 26);
            d3 = _mm256_and_si256(d3, mask);
            d4 = add(d4, c);
            c = _mm256_srli_epi64(d4, 26);
            d4 = _mm256_and_si256(d4, mask);
            d0 = add(d0, add(c, _mm256_slli_epi64(c, 2)));   // c·5
            c = _mm256_srli_epi64(d0, 26);
            d0 = _mm256_and_si256(d0, mask);
            d1 = add(d1, c);
            return {{d0, d1, d2, d3, d4}};
        }

        // four blocks, one a lane, as five limbs of 26 bits with `top` (2^128
        // at bit 24 of the fifth, or 0)
        SGCL_INLINE_X86_WIDE Vec5 load4(const unsigned char* p, __m256i top) noexcept {
            const __m256i x = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
            const __m256i y = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + 32));
            // the low and the high words of blocks 0, 1, 2, 3 in lanes 0-3
            const __m256i t0 = _mm256_permute4x64_epi64(_mm256_unpacklo_epi64(x, y), _MM_SHUFFLE(3, 1, 2, 0));
            const __m256i t1 = _mm256_permute4x64_epi64(_mm256_unpackhi_epi64(x, y), _MM_SHUFFLE(3, 1, 2, 0));
            const __m256i mask = _mm256_set1_epi64x(int64_t(mask26));
            return {{_mm256_and_si256(t0, mask), _mm256_and_si256(_mm256_srli_epi64(t0, 26), mask),
                     _mm256_and_si256(_mm256_or_si256(_mm256_srli_epi64(t0, 52), _mm256_slli_epi64(t1, 12)), mask),
                     _mm256_and_si256(_mm256_srli_epi64(t1, 14), mask), _mm256_or_si256(_mm256_srli_epi64(t1, 40), top)}};
        }

        // Four lanes on AVX2 (behind cpu::wide()): the accumulator split in
        // four, lane j taking blocks j, j + 4, ...; each lane times r^4 a
        // step, the last step times r^4, r^3, r^2, r (lane by lane), and
        // the lanes summed back into h. Limbs of 26 bits, one 32 x 32 -> 64
        // product (VPMULUDQ) of four lanes at a time, the five limbs' 25
        // products a step; what was 2^130 comes back times 5. The whole
        // groups of four of the n blocks; how many were taken
        // Bytes below Poly1305::blocks wiped after blocks_avx2 (which a
        // function of another target cannot inline), as neon_frame; not
        // measured on this machine (x86-64 UNTESTED here)
        constexpr size_t avx2_frame = 512;

        SGCL_TARGET_X86_WIDE size_t blocks_avx2(Poly1305& st, const unsigned char* p, size_t n, uint64_t high) noexcept {
            if (st.powers_made == 0) {
                make_powers(st);
            }
            const size_t groups = n / 4;
            // set 1 of the lanes: r^4, r^3, r^2, r; r^4 in every lane apart
            Vec5 r4, s4, rl, sl;
            for (int i = 0; i < 5; ++i) {
                const uint32_t* row = st.lanes[1][i];
                rl.v[i] = _mm256_cvtepu32_epi64(_mm_loadu_si128(reinterpret_cast<const __m128i*>(row)));
                r4.v[i] = _mm256_set1_epi64x(int64_t(row[0]));
                sl.v[i] = _mm256_add_epi64(rl.v[i], _mm256_slli_epi64(rl.v[i], 2));
                s4.v[i] = _mm256_add_epi64(r4.v[i], _mm256_slli_epi64(r4.v[i], 2));
            }
            const __m256i top = _mm256_set1_epi64x(int64_t(high << 24));
            // h in lane 0, the other lanes 0
            uint32_t h26[5];
            to26(st.h0, st.h1, st.h2, h26);
            Vec5 a;
            for (int i = 0; i < 5; ++i) {
                a.v[i] = _mm256_setr_epi64x(int64_t(h26[i]), 0, 0, 0);
            }
            for (size_t g = 0; g < groups; ++g, p += 64) {
                const Vec5 m = load4(p, top);
                for (int i = 0; i < 5; ++i) {
                    a.v[i] = _mm256_add_epi64(a.v[i], m.v[i]);
                }
                a = g + 1 < groups ? mul(a, r4, s4) : mul(a, rl, sl);
            }
            // the lanes' sum (each limb below 2^27: no overflow), back to words
            alignas(32) uint64_t lanes[5][4];
            for (int i = 0; i < 5; ++i) {
                _mm256_store_si256(reinterpret_cast<__m256i*>(lanes[i]), a.v[i]);
            }
            from26(lanes[0][0] + lanes[0][1] + lanes[0][2] + lanes[0][3], lanes[1][0] + lanes[1][1] + lanes[1][2] + lanes[1][3],
                   lanes[2][0] + lanes[2][1] + lanes[2][2] + lanes[2][3], lanes[3][0] + lanes[3][1] + lanes[3][2] + lanes[3][3],
                   lanes[4][0] + lanes[4][1] + lanes[4][2] + lanes[4][3], st.h0, st.h1, st.h2);
            secure_zero_object(lanes);
            secure_zero_object(h26);
            secure_zero_object(r4);
            secure_zero_object(s4);
            secure_zero_object(rl);
            secure_zero_object(sl);
            secure_zero_object(a);
            return 4 * groups;
        }
#endif
    }

    void Poly1305::init(const unsigned char* key) noexcept {
        r0 = load_le64(key) & 0x0ffffffc0fffffffull;
        r1 = load_le64(key + 8) & 0x0ffffffc0ffffffcull;
        s1 = r1 + (r1 >> 2);
        h0 = h1 = h2 = 0;
        pad0 = load_le64(key + 16);
        pad1 = load_le64(key + 24);
        buffered = 0;
#if defined(SGCL_CRYPTO_LAYOUT_ARM64) || defined(SGCL_CRYPTO_LAYOUT_X86)
        powers_made = 0;
#endif
    }

    void Poly1305::blocks(const unsigned char* p, size_t n, uint64_t high) noexcept {
#if defined(SGCL_CRYPTO_NEON)
        if (n >= neon_from && high == whole) {
            const size_t done = blocks_neon(*this, p, n);
            secure_zero_stack<neon_frame>();
            p += 16 * done;
            n -= done;
        }
#else
#if defined(SGCL_CRYPTO_X86)
        if (n >= 16 && sgcl::detail::cpu::wide()) {
            const size_t done = blocks_avx2(*this, p, n, high);
            secure_zero_stack<avx2_frame>();
            p += 16 * done;
            n -= done;
        }
#endif
        if (n >= four_from) {
            const size_t done = four::blocks(*this, p, n, high);
            secure_zero_stack<four_frame>();
            p += 16 * done;
            n -= done;
        }
#endif
        scalar_blocks(*this, p, n, high);
    }

    void Poly1305::blocks_scalar(const unsigned char* p, size_t n, uint64_t high) noexcept {
        scalar_blocks(*this, p, n, high);
    }

    void Poly1305::update(const unsigned char* p, size_t n) noexcept {
        if (buffered > 0) {
            size_t take = 16 - buffered < n ? 16 - buffered : n;
            sgcl::detail::copy_bytes(buffer + buffered, p, take);
            buffered += take;
            p += take;
            n -= take;
            if (buffered < 16) {
                return;
            }
            scalar_blocks(*this, buffer, 1, whole);
            buffered = 0;
        }
        size_t full = n / 16;
        blocks(p, full, whole);
        p += full * 16;
        n -= full * 16;
        if (n > 0) {
            sgcl::detail::copy_bytes(buffer, p, n);
            buffered = n;
        }
    }

    void Poly1305::finish(unsigned char* tag) noexcept {
        if (buffered > 0) {
            // the short last block: its bytes, a 1, zeros; no 2^128
            buffer[buffered] = 1;
            for (size_t i = buffered + 1; i < 16; ++i) {
                buffer[i] = 0;
            }
            scalar_blocks(*this, buffer, 1, 0);
        }
        // h below 2^130 + 5 after the fold, so below 2p: h - p when h >= p.
        // g = h + 5; h >= p exactly when g reaches 2^130 (bit 2 of its
        // third word)
        uint64_t a0 = h0, a1 = h1, a2 = h2;
        fold(a0, a1, a2);
        uint64_t g0 = a0, g1 = a1, g2 = a2;
        add_low(g0, g1, g2, 5);
        const uint64_t use_g = uint64_t(0) - (g2 >> 2);   // all ones when h >= p
        a0 = (a0 & ~use_g) | (g0 & use_g);
        a1 = (a1 & ~use_g) | (g1 & use_g);
        // the tag: h + s modulo 2^128
        uint64_t carry = 0;
        store_le64(tag, add_carry(a0, pad0, carry));
        store_le64(tag + 8, add_carry(a1, pad1, carry));
        secure_zero_object(*this);
    }
}
