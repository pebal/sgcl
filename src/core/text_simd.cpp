//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The out-of-line text kernels: UTF-8 validation (utf8::valid and every
// module's check of text), the long ASCII runs of utf8::ascii_run, and the
// x86 nibble-class scan behind the `wide` gate (src/core/detail/text_simd.h)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/cpu.h>   // IWYU pragma: keep (needed by x86-64: the macros its #if lines test there)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/utf8.h>
#include <src/core/detail/text_simd.h>

#include <cstdint>
#include <cstring>
#include <typeinfo>

namespace sgcl::inline v1::detail {
    namespace {
        // UTF-8 validation by the method of J. Keiser and D. Lemire,
        // "Validating UTF-8 In Less Than One Instruction Per Byte"
        // (Software: Practice and Experience, 2021). Every error of UTF-8
        // shows in a pair of adjacent bytes — the byte before (prev) and the
        // byte itself (cur) — except a missing or extra third or fourth
        // byte, which shows in the bytes two and three back. A pair's errors
        // are classes, one bit each, every class a product of three
        // conditions: on the high nibble of prev, on its low nibble and on
        // the high nibble of cur. Three tables of sixteen, one per nibble,
        // hold for each nibble the classes it allows; a byte's three lookups
        // ANDed are its pair's errors. The tables below are built from the
        // classes' definitions.
        enum : uint8_t {
            TooShort = 1 << 0,       // a leading byte not followed by a continuation byte
            TooLong = 1 << 1,        // an ASCII byte followed by a continuation byte
            Overlong3 = 1 << 2,      // E0 followed by 80..9F
            TooLarge = 1 << 3,       // F4..FF followed by 90..BF (past U+10FFFF, or no leading byte)
            Surrogate = 1 << 4,      // ED followed by A0..BF
            Overlong2 = 1 << 5,      // C0 or C1 followed by a continuation byte
            Overlong4OrLarge = 1 << 6,   // F0 followed by 80..8F (overlong), F5..FF followed by 80..8F
            TwoContinuations = 1 << 7,   // a continuation byte after one: right only as the third or fourth byte
        };

        // A set of nibbles as sixteen bits
        constexpr uint16_t nibbles(unsigned lo, unsigned hi) noexcept {
            uint16_t s = 0;
            for (unsigned k = lo; k <= hi; ++k) {
                s = uint16_t(s | (1u << k));
            }
            return s;
        }

        struct PairClass {
            uint8_t bit;
            uint16_t prev_high, prev_low, cur_high;
        };

        constexpr uint16_t Any = 0xFFFF;
        constexpr uint16_t Continuation = nibbles(8, 11);
        constexpr PairClass PairClasses[] = {
            {TooShort, nibbles(12, 15), Any, uint16_t(nibbles(0, 7) | nibbles(12, 15))},
            {TooLong, nibbles(0, 7), Any, Continuation},
            {Overlong3, nibbles(14, 14), nibbles(0, 0), nibbles(8, 9)},
            {TooLarge, nibbles(15, 15), nibbles(4, 15), nibbles(9, 11)},
            {Surrogate, nibbles(14, 14), nibbles(13, 13), nibbles(10, 11)},
            {Overlong2, nibbles(12, 12), nibbles(0, 1), Continuation},
            {Overlong4OrLarge, nibbles(15, 15), uint16_t(nibbles(0, 0) | nibbles(5, 15)), nibbles(8, 8)},
            {TwoContinuations, Continuation, Any, Continuation},
        };

        struct PairTables {
            uint8_t prev_high[16] = {}, prev_low[16] = {}, cur_high[16] = {};
        };

        constexpr PairTables make_pair_tables() noexcept {
            PairTables t;
            for (const PairClass& c : PairClasses) {
                for (unsigned k = 0; k < 16; ++k) {
                    if (c.prev_high & (1u << k)) {
                        t.prev_high[k] |= c.bit;
                    }
                    if (c.prev_low & (1u << k)) {
                        t.prev_low[k] |= c.bit;
                    }
                    if (c.cur_high & (1u << k)) {
                        t.cur_high[k] |= c.bit;
                    }
                }
            }
            return t;
        }

        constexpr PairTables Tables = make_pair_tables();

        // The bytes a block ending in these lanes leaves unfinished: a lane
        // past its maximum in the last three (a leading byte of four in the
        // third last, of three or more in the second last, any leading
        // byte in the last)
        alignas(16) constexpr uint8_t IncompleteMax[16] = {
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0xEF, 0xDF, 0xBF,
        };

        // One sequence at p (its first byte 0x80 or above): its length, 0
        // when it is not well-formed or truncated. The byte loop of the
        // targets without a table lookup
        int scalar_sequence(const unsigned char* p, const unsigned char* end) noexcept {
            unsigned b0 = p[0];
            int n;
            unsigned lo = 0x80, hi = 0xBF;   // the range of the second byte
            if (b0 >= 0xC2 && b0 <= 0xDF) {
                n = 2;
            } else if (b0 >= 0xE0 && b0 <= 0xEF) {
                n = 3;
                lo = b0 == 0xE0 ? 0xA0 : 0x80;
                hi = b0 == 0xED ? 0x9F : 0xBF;
            } else if (b0 >= 0xF0 && b0 <= 0xF4) {
                n = 4;
                lo = b0 == 0xF0 ? 0x90 : 0x80;
                hi = b0 == 0xF4 ? 0x8F : 0xBF;
            } else {
                return 0;
            }
            if (end - p < n) {
                return 0;
            }
            if (p[1] < lo || p[1] > hi) {
                return 0;
            }
            for (int k = 2; k < n; ++k) {
                if ((p[k] & 0xC0) != 0x80) {
                    return 0;
                }
            }
            return n;
        }

        [[maybe_unused]] bool scalar_valid(const char* s, const char* e) noexcept {
            auto p = reinterpret_cast<const unsigned char*>(s);
            auto end = reinterpret_cast<const unsigned char*>(e);
            for (;;) {
                p = reinterpret_cast<const unsigned char*>(
                    text_simd::find_non_ascii(reinterpret_cast<const char*>(p), e));
                if (p == end) {
                    return true;
                }
                // the sequences up to the next ASCII byte
                while (p != end && *p >= 0x80) {
                    int n = scalar_sequence(p, end);
                    if (n == 0) {
                        return false;
                    }
                    p += n;
                }
            }
        }

#if defined(SGCL_TEXT_NEON)
        struct Utf8Neon {
            uint8x16_t prev_high, prev_low, cur_high, incomplete_max;
            uint8x16_t error, prev;   // prev: the block before, its last three bytes the context

            SGCL_ALWAYS_INLINE Utf8Neon() noexcept {
                prev_high = vld1q_u8(Tables.prev_high);
                prev_low = vld1q_u8(Tables.prev_low);
                cur_high = vld1q_u8(Tables.cur_high);
                incomplete_max = vld1q_u8(IncompleteMax);
                error = vdupq_n_u8(0);
                prev = vdupq_n_u8(0);
            }

            SGCL_ALWAYS_INLINE void step(uint8x16_t in) noexcept {
                uint8x16_t prev1 = vextq_u8(prev, in, 15);
                uint8x16_t pair = vandq_u8(vandq_u8(vqtbl1q_u8(prev_high, vshrq_n_u8(prev1, 4)),
                                                    vqtbl1q_u8(prev_low, vandq_u8(prev1, vdupq_n_u8(15)))),
                                           vqtbl1q_u8(cur_high, vshrq_n_u8(in, 4)));
                // a third or fourth byte expected: a leading byte of three or more two back, of four three back
                uint8x16_t must = vorrq_u8(vcgeq_u8(vextq_u8(prev, in, 14), vdupq_n_u8(0xE0)),
                                           vcgeq_u8(vextq_u8(prev, in, 13), vdupq_n_u8(0xF0)));
                error = vorrq_u8(error, veorq_u8(pair, vandq_u8(must, vdupq_n_u8(0x80))));
                prev = in;
            }

            // a sequence the last block began and did not finish
            SGCL_ALWAYS_INLINE uint8x16_t unfinished() const noexcept {
                return vqsubq_u8(prev, incomplete_max);
            }
        };

        bool neon_valid(const char* p, const char* end) noexcept {
            Utf8Neon u;
            const auto* b = reinterpret_cast<const uint8_t*>(p);
            const size_t n = size_t(end - p);
            size_t i = 0;
            for (; i + 64 <= n; i += 64) {
                uint8x16_t x0 = vld1q_u8(b + i), x1 = vld1q_u8(b + i + 16);
                uint8x16_t x2 = vld1q_u8(b + i + 32), x3 = vld1q_u8(b + i + 48);
                if (vmaxvq_u8(vorrq_u8(vorrq_u8(x0, x1), vorrq_u8(x2, x3))) < 0x80) {
                    // ASCII: only what the block before left unfinished is an error
                    u.error = vorrq_u8(u.error, u.unfinished());
                    u.prev = x3;
                    continue;
                }
                u.step(x0);
                u.step(x1);
                u.step(x2);
                u.step(x3);
            }
            for (; i + 16 <= n; i += 16) {
                u.step(vld1q_u8(b + i));
            }
            if (i < n) {
                // the last bytes padded with zeros: an ASCII byte after an unfinished sequence is an error
                uint8_t last[16] = {};
                copy_bytes(last, b + i, n - i);
                u.step(vld1q_u8(last));
            }
            u.error = vorrq_u8(u.error, u.unfinished());
            return vmaxvq_u8(u.error) == 0;
        }
#endif

#if defined(SGCL_CPU_X86)
        // The x86 forms behind the `wide` gate. They take SSSE3 alone of what
        // the gate promises (pshufb, palignr): sixteen bytes a step, the
        // form a machine without AVX2 (and Rosetta 2, the only x86 the tests
        // run on so far) can execute when a test calls it directly
#define SGCL_TEXT_SSSE3 __attribute__((target("ssse3")))
#define SGCL_TEXT_SSSE3_INLINE __attribute__((target("ssse3"), always_inline))

        struct Utf8Ssse3 {
            __m128i prev_high, prev_low, cur_high, incomplete_max;
            __m128i error, prev;   // prev: the block before, its last three bytes the context

            SGCL_TEXT_SSSE3_INLINE void init() noexcept {
                prev_high = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Tables.prev_high));
                prev_low = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Tables.prev_low));
                cur_high = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Tables.cur_high));
                incomplete_max = _mm_loadu_si128(reinterpret_cast<const __m128i*>(IncompleteMax));
                error = _mm_setzero_si128();
                prev = _mm_setzero_si128();
            }

            SGCL_TEXT_SSSE3_INLINE void step(__m128i in) noexcept {
                const __m128i nibble = _mm_set1_epi8(15);
                // the byte one, two and three back: the earlier ones from the block before
                __m128i prev1 = _mm_alignr_epi8(in, prev, 15);
                __m128i pair = _mm_and_si128(
                    _mm_and_si128(_mm_shuffle_epi8(prev_high, _mm_and_si128(_mm_srli_epi16(prev1, 4), nibble)),
                                  _mm_shuffle_epi8(prev_low, _mm_and_si128(prev1, nibble))),
                    _mm_shuffle_epi8(cur_high, _mm_and_si128(_mm_srli_epi16(in, 4), nibble)));
                // unsigned >= 0xE0 two back, >= 0xF0 three back: a saturated difference above zero
                __m128i must = _mm_or_si128(_mm_subs_epu8(_mm_alignr_epi8(in, prev, 14), _mm_set1_epi8(char(0xDF))),
                                            _mm_subs_epu8(_mm_alignr_epi8(in, prev, 13), _mm_set1_epi8(char(0xEF))));
                must = _mm_and_si128(_mm_cmpgt_epi8(must, _mm_setzero_si128()), _mm_set1_epi8(char(0x80)));
                error = _mm_or_si128(error, _mm_xor_si128(pair, must));
                prev = in;
            }

            SGCL_TEXT_SSSE3_INLINE __m128i unfinished() const noexcept {
                return _mm_subs_epu8(prev, incomplete_max);
            }
        };

        SGCL_TEXT_SSSE3 bool ssse3_valid(const char* p, const char* end) noexcept {
            Utf8Ssse3 u;
            u.init();
            auto load = [p](size_t at) SGCL_TEXT_SSSE3_INLINE {
                return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + at));
            };
            const size_t n = size_t(end - p);
            size_t i = 0;
            for (; i + 64 <= n; i += 64) {
                __m128i x0 = load(i), x1 = load(i + 16), x2 = load(i + 32), x3 = load(i + 48);
                if (!_mm_movemask_epi8(_mm_or_si128(_mm_or_si128(x0, x1), _mm_or_si128(x2, x3)))) {
                    // ASCII: only what the block before left unfinished is an error
                    u.error = _mm_or_si128(u.error, u.unfinished());
                    u.prev = x3;
                    continue;
                }
                u.step(x0);
                u.step(x1);
                u.step(x2);
                u.step(x3);
            }
            for (; i + 16 <= n; i += 16) {
                u.step(load(i));
            }
            if (i < n) {
                // the last bytes padded with zeros: an ASCII byte after an unfinished sequence is an error
                char last[16] = {};
                copy_bytes(last, p + i, n - i);
                u.step(_mm_loadu_si128(reinterpret_cast<const __m128i*>(last)));
            }
            u.error = _mm_or_si128(u.error, u.unfinished());
            return _mm_movemask_epi8(_mm_cmpeq_epi8(u.error, _mm_setzero_si128())) == 0xFFFF;
        }

        // The class's lanes of sixteen bytes at q, one bit a lane
        SGCL_TEXT_SSSE3_INLINE unsigned ssse3_class_hits(const char* q, __m128i low, __m128i high) noexcept {
            const __m128i nibble = _mm_set1_epi8(15);
            __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(q));
            __m128i l = _mm_shuffle_epi8(low, _mm_and_si128(v, nibble));
            __m128i h = _mm_shuffle_epi8(high, _mm_and_si128(_mm_srli_epi16(v, 4), nibble));
            __m128i none = _mm_cmpeq_epi8(_mm_and_si128(l, h), _mm_setzero_si128());
            return unsigned(_mm_movemask_epi8(none)) ^ 0xFFFFu;
        }

        SGCL_TEXT_SSSE3 const char* ssse3_find_in_nibbles(const char* p, const char* end, const uint8_t* low_table,
                                                         const uint8_t* high_table, const uint64_t* member) noexcept {
            const __m128i low = _mm_loadu_si128(reinterpret_cast<const __m128i*>(low_table));
            const __m128i high = _mm_loadu_si128(reinterpret_cast<const __m128i*>(high_table));
            const char* start = p;
            while (end - p >= 16) {
                if (unsigned m = ssse3_class_hits(p, low, high)) {
                    return p + std::countr_zero(m);
                }
                p += 16;
            }
            if (p == end) {
                return end;
            }
            if (end - start >= 16) {
                const char* last = end - 16;
                unsigned m = ssse3_class_hits(last, low, high) & (0xFFFFu << unsigned(p - last));
                return m ? last + std::countr_zero(m) : end;
            }
            while (p != end && !((member[uint8_t(*p) >> 6] >> (uint8_t(*p) & 63)) & 1)) {
                ++p;
            }
            return p;
        }
#endif
    }

    bool utf8_valid(const char* p, size_t n) noexcept {
        const char* end = p + n;
        // the ASCII before the first sequence, 64 bytes a step: the whole
        // of most text; the check starts at a sequence's first byte, with
        // nothing before it to carry
        p = text_simd::find_non_ascii(p, end);
        if (p == end) {
            return true;
        }
        n = size_t(end - p);
#if defined(SGCL_TEXT_NEON)
        return neon_valid(p, end);
#else
#if defined(SGCL_CPU_X86)
        if (n >= 32 && cpu::wide()) {
            return ssse3_valid(p, end);
        }
#endif
        return scalar_valid(p, end);
#endif
    }

    size_t ascii_prefix(const char* p, size_t n) noexcept {
        return size_t(text_simd::find_non_ascii(p, p + n) - p);
    }

    namespace {
        // A mark of internal linkage at p (os.h: same_type_by_name)
        bool internal_mark_at(const char* p) noexcept {
            return *p == '$' || (p[0] == 'L' && unsigned(p[1] - '0') < 10) || (p[0] == '_' && std::strncmp(p, "_GLOBAL__N", 10) == 0);
        }
    }

    // == first (the typeinfos of a default-visibility type, which libc++
    // compares by name itself), then the two names compared and the marks
    // looked for in one pass. NEON: 16 bytes of each name and the next of
    // the first per step (the byte after an L or an _), never past the end
    // of a 4 KB page (a load that would cross one goes byte by byte up to
    // it): the bytes past the terminator are read but not counted. Not
    // sanitized: those bytes lie past the name's object. Elsewhere strcmp,
    // then strchr and strstr (the C library's own vector loops). The
    // variants measured: DESIGN 589.
    SGCL_NO_SANITIZE bool same_type_by_name(const std::type_info& x, const std::type_info& y) noexcept {
        if (x == y) {
            return true;
        }
        const char* a = x.name();
        const char* b = y.name();
        if (*a == '*') {   // GCC's type local to its unit (equal names start alike, or differ and fail anyway)
            return false;
        }
#if defined(SGCL_BYTES_NEON)
        constexpr uintptr_t Page = 4096;
        auto nibbles = [](uint8x16_t m) noexcept {
            return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(m), 4)), 0);
        };
        auto room = [](const char* p, size_t n) noexcept {   // whether n bytes from p lie in p's page
            return (uintptr_t(p) & (Page - 1)) <= Page - n;
        };
        size_t i = 0;
        for (;;) {
            if (!room(a + i, 17) || !room(b + i, 16)) {
                for (;; ++i) {
                    if (a[i] != b[i]) {
                        return false;
                    }
                    if (a[i] == 0) {
                        return true;
                    }
                    if (internal_mark_at(a + i)) {
                        return false;
                    }
                    if (room(a + i + 1, 17) && room(b + i + 1, 16)) {
                        ++i;
                        break;
                    }
                }
                continue;
            }
            const char* pa = a + i;
            uint8x16_t va = vld1q_u8(reinterpret_cast<const uint8_t*>(pa));
            uint8x16_t vb = vld1q_u8(reinterpret_cast<const uint8_t*>(b + i));
            uint8x16_t vn = vld1q_u8(reinterpret_cast<const uint8_t*>(pa + 1));
            uint64_t stop = nibbles(vorrq_u8(vceqzq_u8(va), vmvnq_u8(vceqq_u8(va, vb))));
            uint8x16_t marks = vorrq_u8(vceqq_u8(va, vdupq_n_u8('$')),
                               vorrq_u8(vandq_u8(vceqq_u8(va, vdupq_n_u8('L')), vcltq_u8(vsubq_u8(vn, vdupq_n_u8('0')), vdupq_n_u8(10))),
                                        vandq_u8(vceqq_u8(va, vdupq_n_u8('_')), vceqq_u8(vn, vdupq_n_u8('G')))));
            uint64_t found = nibbles(marks);
            if (stop) {
                unsigned k = unsigned(__builtin_ctzll(stop)) / 4;
                if (pa[k] != b[i + k]) {
                    return false;
                }
                found &= (uint64_t(1) << (4 * k)) - 1;   // the terminator at k: the marks before it
            }
            while (found) {   // '$' and an L before a digit decide; an _G only with the rest of _GLOBAL__N
                unsigned k = unsigned(__builtin_ctzll(found)) / 4;
                if (internal_mark_at(pa + k)) {
                    return false;
                }
                found &= ~(uint64_t(0xF) << (4 * k));
            }
            if (stop) {
                return true;
            }
            i += 16;
        }
#else
        if (std::strcmp(a, b) != 0 || std::strchr(a, '$') || std::strstr(a, "_GLOBAL__N")) {
            return false;
        }
        for (const char* p = std::strchr(a, 'L'); p; p = std::strchr(p + 1, 'L')) {
            if (unsigned(p[1] - '0') < 10) {
                return false;
            }
        }
        return true;
#endif
    }
}

#if defined(SGCL_CPU_X86)
namespace sgcl::inline v1::detail::text_simd {
    const char* find_in_nibbles_wide(const char* p, const char* end, const uint8_t* low, const uint8_t* high,
                                     const uint64_t* member) noexcept {
        return ssse3_find_in_nibbles(p, end, low, high, member);
    }

    bool utf8_valid_wide(const char* p, size_t n) noexcept {
        return ssse3_valid(p, p + n);
    }
}
#endif
