//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/byte_class.h>
#include <sgcl/core/detail/cpu.h>   // IWYU pragma: keep (needed by x86-64)
#include <sgcl/core/detail/os.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define SGCL_TEXT_NEON 1
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define SGCL_TEXT_SSE2 1
#endif
#if defined(SGCL_CPU_X86)
#include <immintrin.h>
#endif

// The byte scans of the library's text, sixteen bytes at a time: the
// shared kernels of every module that looks for the end of a run (a
// parser's plain text up to its next special byte, a line up to its end, a
// pattern's candidates). The instructions are the minimum of each family
// (NEON on arm64, SSE2 on x86-64, .agent/cpu-baseline.md), so nothing here
// is gated but the nibble lookup on x86 (pshufb is SSSE3: the `wide`
// gate). Every kernel keeps a plain byte loop for a target without either
// and for what is shorter than a block.
//
// A private header: the .cpp files of every module include it; the public
// headers reach the kernels they need through the out-of-line functions
// declared in sgcl/core/utf8.h.
namespace sgcl::inline v1::detail::text_simd {
#if defined(SGCL_TEXT_NEON) || defined(SGCL_TEXT_SSE2)
#define SGCL_TEXT_SIMD 1
    // The bits of a lane in a mask of sixteen lanes (Bytes16::mask): four
    // on NEON (shrn of the compare, the cheap way out of a vector), one on
    // SSE2 (pmovmskb)
#if defined(SGCL_TEXT_NEON)
    inline constexpr unsigned LaneBits = 4;
#else
    inline constexpr unsigned LaneBits = 1;
#endif

    // The lane of the lowest set lane of a non-zero mask
    SGCL_INLINE_HOT unsigned first_lane(uint64_t mask) noexcept {
        return unsigned(std::countr_zero(mask)) / LaneBits;
    }

    // Sixteen bytes and the compares of a scan: each compare gives 0xFF in
    // a lane that holds, 0 elsewhere
    struct Bytes16 {
#if defined(SGCL_TEXT_NEON)
        uint8x16_t v;

        SGCL_INLINE_HOT static Bytes16 load(const char* p) noexcept {
            return {vld1q_u8(reinterpret_cast<const uint8_t*>(p))};
        }
        SGCL_INLINE_HOT static Bytes16 splat(uint8_t c) noexcept {
            return {vdupq_n_u8(c)};
        }
        SGCL_INLINE_HOT Bytes16 eq(uint8_t c) const noexcept {
            return {vceqq_u8(v, vdupq_n_u8(c))};
        }
        // the lanes under c
        SGCL_INLINE_HOT Bytes16 below(uint8_t c) const noexcept {
            return {vcltq_u8(v, vdupq_n_u8(c))};
        }
        // the lanes of c and above
        SGCL_INLINE_HOT Bytes16 at_least(uint8_t c) const noexcept {
            return {vcgeq_u8(v, vdupq_n_u8(c))};
        }
        // the lanes from lo to hi, both included
        SGCL_INLINE_HOT Bytes16 in_range(uint8_t lo, uint8_t hi) const noexcept {
            return {vcleq_u8(vsubq_u8(v, vdupq_n_u8(lo)), vdupq_n_u8(uint8_t(hi - lo)))};
        }
        // the lanes of 0x80 and above
        SGCL_INLINE_HOT Bytes16 high() const noexcept {
            return {vreinterpretq_u8_s8(vshrq_n_s8(vreinterpretq_s8_u8(v), 7))};
        }
        // the lanes under c (1 to 0x7F) or of 0x80 and above, in one
        // signed compare: a control character or a byte of UTF-8
        SGCL_INLINE_HOT Bytes16 below_or_high(uint8_t c) const noexcept {
            return {vcltq_s8(vreinterpretq_s8_u8(v), vdupq_n_s8(int8_t(c)))};
        }
        SGCL_INLINE_HOT friend Bytes16 operator|(Bytes16 a, Bytes16 b) noexcept {
            return {vorrq_u8(a.v, b.v)};
        }
        SGCL_INLINE_HOT friend Bytes16 operator&(Bytes16 a, Bytes16 b) noexcept {
            return {vandq_u8(a.v, b.v)};
        }
        // the lanes of this not set in b
        SGCL_INLINE_HOT Bytes16 but_not(Bytes16 b) const noexcept {
            return {vbicq_u8(v, b.v)};
        }
        // LaneBits a lane, the lowest lane lowest; 0 when no lane is set
        SGCL_INLINE_HOT uint64_t mask() const noexcept {
            return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(v), 4)), 0);
        }
#else
        __m128i v;

        SGCL_INLINE_HOT static Bytes16 load(const char* p) noexcept {
            return {_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))};
        }
        SGCL_INLINE_HOT static Bytes16 splat(uint8_t c) noexcept {
            return {_mm_set1_epi8(char(c))};
        }
        SGCL_INLINE_HOT Bytes16 eq(uint8_t c) const noexcept {
            return {_mm_cmpeq_epi8(v, _mm_set1_epi8(char(c)))};
        }
        SGCL_INLINE_HOT Bytes16 below(uint8_t c) const noexcept {
            if (c == 0) {
                return {_mm_setzero_si128()};
            }
            return {_mm_cmpeq_epi8(_mm_min_epu8(v, _mm_set1_epi8(char(c - 1))), v)};
        }
        SGCL_INLINE_HOT Bytes16 at_least(uint8_t c) const noexcept {
            return {_mm_cmpeq_epi8(_mm_max_epu8(v, _mm_set1_epi8(char(c))), v)};
        }
        SGCL_INLINE_HOT Bytes16 in_range(uint8_t lo, uint8_t hi) const noexcept {
            __m128i d = _mm_sub_epi8(v, _mm_set1_epi8(char(lo)));
            return {_mm_cmpeq_epi8(_mm_min_epu8(d, _mm_set1_epi8(char(hi - lo))), d)};
        }
        SGCL_INLINE_HOT Bytes16 high() const noexcept {
            return {_mm_cmplt_epi8(v, _mm_setzero_si128())};
        }
        SGCL_INLINE_HOT Bytes16 below_or_high(uint8_t c) const noexcept {
            return {_mm_cmplt_epi8(v, _mm_set1_epi8(char(c)))};
        }
        SGCL_INLINE_HOT friend Bytes16 operator|(Bytes16 a, Bytes16 b) noexcept {
            return {_mm_or_si128(a.v, b.v)};
        }
        SGCL_INLINE_HOT friend Bytes16 operator&(Bytes16 a, Bytes16 b) noexcept {
            return {_mm_and_si128(a.v, b.v)};
        }
        SGCL_INLINE_HOT Bytes16 but_not(Bytes16 b) const noexcept {
            return {_mm_andnot_si128(b.v, v)};
        }
        SGCL_INLINE_HOT uint64_t mask() const noexcept {
            return uint64_t(unsigned(_mm_movemask_epi8(v)));
        }
#endif
    };

    // One bit a byte over 64 bytes (four masks of compares), the lowest
    // byte lowest. NEON has no pmovmskb: each lane keeps the bit of its
    // place in its group of eight, and three pairwise additions fold the
    // eight lanes of a group into one byte
    SGCL_INLINE_HOT uint64_t mask64(Bytes16 a, Bytes16 b, Bytes16 c, Bytes16 d) noexcept {
#if defined(SGCL_TEXT_NEON)
        const uint8x16_t weights = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        uint8x16_t ab = vpaddq_u8(vandq_u8(a.v, weights), vandq_u8(b.v, weights));
        uint8x16_t cd = vpaddq_u8(vandq_u8(c.v, weights), vandq_u8(d.v, weights));
        uint8x16_t abcd = vpaddq_u8(ab, cd);
        return vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(abcd, abcd)), 0);
#else
        return a.mask() | b.mask() << 16 | c.mask() << 32 | d.mask() << 48;
#endif
    }
#endif

    // The first byte at or after p for which `vector` (a Bytes16 of compares
    // over sixteen bytes) or `scalar` (one byte) holds; end when none. Both
    // must say the same of every byte. One block of sixteen first (a run is
    // often short), then four blocks a step, then one; the tail is the last
    // sixteen bytes of the text again, its lanes before p dropped, so a
    // scan of sixteen bytes or more never falls to the byte loop. A text
    // under sixteen bytes is read byte by byte
    template<class Vector, class Scalar>
    SGCL_INLINE_HOT const char* find_if(const char* p, const char* end, [[maybe_unused]] Vector vector,
                                        Scalar scalar) noexcept {
#if defined(SGCL_TEXT_SIMD)
        if (end - p >= 16) {
            if (uint64_t m = vector(Bytes16::load(p)).mask()) {
                return p + first_lane(m);
            }
            p += 16;
            while (end - p >= 64) {
                Bytes16 a = vector(Bytes16::load(p)), b = vector(Bytes16::load(p + 16));
                Bytes16 c = vector(Bytes16::load(p + 32)), d = vector(Bytes16::load(p + 48));
                if (((a | b) | (c | d)).mask()) {
                    if (uint64_t m = a.mask()) {
                        return p + first_lane(m);
                    }
                    if (uint64_t m = b.mask()) {
                        return p + 16 + first_lane(m);
                    }
                    if (uint64_t m = c.mask()) {
                        return p + 32 + first_lane(m);
                    }
                    return p + 48 + first_lane(d.mask());
                }
                p += 64;
            }
            while (end - p >= 16) {
                if (uint64_t m = vector(Bytes16::load(p)).mask()) {
                    return p + first_lane(m);
                }
                p += 16;
            }
            if (p == end) {
                return end;
            }
            const char* last = end - 16;   // inside the text: it was 16 bytes or more
            uint64_t m = vector(Bytes16::load(last)).mask() & (~uint64_t(0) << (LaneBits * size_t(p - last)));
            return m ? last + first_lane(m) : end;
        }
#endif
        while (p != end && !scalar(uint8_t(*p))) {
            ++p;
        }
        return p;
    }

    // The first byte of 0x80 and above; end when the bytes are ASCII
    SGCL_INLINE_HOT const char* find_non_ascii(const char* p, const char* end) noexcept {
#if defined(SGCL_TEXT_SIMD)
        return find_if(p, end, [](Bytes16 v) { return v.high(); }, [](uint8_t b) { return b >= 0x80; });
#else
        return find_if(p, end, nullptr, [](uint8_t b) { return b >= 0x80; });
#endif
    }

    // The first of up to six bytes (unused places repeat one of them): the
    // shape of most plain runs (HTML data up to & < NUL, an escape up to
    // its specials). Six compares a block; for larger sets, ByteClass
    template<size_t N>
    struct SmallSet {
        static_assert(N >= 1 && N <= 6);
        uint8_t bytes[N];

#if defined(SGCL_TEXT_SIMD)
        SGCL_INLINE_HOT Bytes16 match(Bytes16 v) const noexcept {
            Bytes16 m = v.eq(bytes[0]);
            for (size_t k = 1; k < N; ++k) {
                m = m | v.eq(bytes[k]);
            }
            return m;
        }
#endif
        SGCL_INLINE_HOT bool contains(uint8_t b) const noexcept {
            bool hit = false;
            for (size_t k = 0; k < N; ++k) {
                hit |= b == bytes[k];
            }
            return hit;
        }
    };

    template<class... C>
    SGCL_INLINE_HOT constexpr SmallSet<sizeof...(C)> small_set(C... c) noexcept {
        return {{uint8_t(c)...}};
    }

    template<size_t N>
    SGCL_INLINE_HOT const char* find_first_of(const char* p, const char* end, const SmallSet<N>& set) noexcept {
#if defined(SGCL_TEXT_SIMD)
        return find_if(p, end, [&](Bytes16 v) { return set.match(v); }, [&](uint8_t b) { return set.contains(b); });
#else
        return find_if(p, end, nullptr, [&](uint8_t b) { return set.contains(b); });
#endif
    }

    // How many bytes of the set lie in [p, end): the lines of a text
    // counted before its lines are taken (one reserve, not a growth a line)
    template<size_t N>
    SGCL_INLINE_HOT size_t count_of(const char* p, const char* end, const SmallSet<N>& set) noexcept {
        size_t count = 0;
#if defined(SGCL_TEXT_SIMD)
        while (end - p >= 64) {
            count += size_t(std::popcount(mask64(set.match(Bytes16::load(p)), set.match(Bytes16::load(p + 16)),
                                                 set.match(Bytes16::load(p + 32)), set.match(Bytes16::load(p + 48)))));
            p += 64;
        }
        while (end - p >= 16) {
            count += size_t(std::popcount(set.match(Bytes16::load(p)).mask())) / LaneBits;
            p += 16;
        }
#endif
        for (; p != end; ++p) {
            count += set.contains(uint8_t(*p));
        }
        return count;
    }

    // The end of a head of lines (HTTP/1, a mail header): the offset just
    // past the first empty line at or after `from` that an LF before it
    // begins (LF LF, LF CR LF), 0 when there is none. Sixteen places a step:
    // an LF with an LF after it, or CR LF; the loads of the two bytes after
    // a place stay inside the bytes
    SGCL_INLINE_HOT size_t find_blank_line(const char* p, size_t n, size_t from) noexcept {
        size_t i = from;
#if defined(SGCL_TEXT_SIMD)
        for (; i + 18 <= n; i += 16) {
            Bytes16 a = Bytes16::load(p + i), b = Bytes16::load(p + i + 1), c = Bytes16::load(p + i + 2);
            if (uint64_t m = (a.eq('\n') & (b.eq('\n') | (b.eq('\r') & c.eq('\n')))).mask()) {
                const size_t at = i + first_lane(m);
                return p[at + 1] == '\n' ? at + 2 : at + 3;
            }
        }
#endif
        for (; i < n; ++i) {
            if (p[i] != '\n') {
                continue;
            }
            if (i + 1 < n && p[i + 1] == '\n') {
                return i + 2;
            }
            if (i + 2 < n && p[i + 1] == '\r' && p[i + 2] == '\n') {
                return i + 3;
            }
        }
        return 0;
    }

    // A set of bytes of any size: ByteClass (sgcl/core/detail/byte_class.h)
    using sgcl::detail::ByteClass;
    using sgcl::detail::byte_class;

#if defined(SGCL_TEXT_NEON)
    // The lanes of v in the class: two table lookups and a test of their
    // common bits
    SGCL_INLINE_HOT Bytes16 in_class(Bytes16 v, uint8x16_t low, uint8x16_t high) noexcept {
        uint8x16_t l = vqtbl1q_u8(low, vandq_u8(v.v, vdupq_n_u8(15)));
        uint8x16_t h = vqtbl1q_u8(high, vshrq_n_u8(v.v, 4));
        return {vtstq_u8(l, h)};
    }
#endif

#if defined(SGCL_CPU_X86)
    // The x86 form of the class scan, behind the `wide` gate (pshufb is
    // SSSE3, the one feature of the gate it takes); the whole loop sits in
    // the target function. Defined in src/core/text_simd.cpp
    SGCL_API const char* find_in_nibbles_wide(const char* p, const char* end, const uint8_t* low,
                                              const uint8_t* high, const uint64_t* member) noexcept;

    // The validator's form behind the same gate (utf8_valid chooses it for 32
    // bytes and more); for the tests, which call it on any x86 with SSSE3
    SGCL_API bool utf8_valid_wide(const char* p, size_t n) noexcept;
#endif

    // The first byte of a set given as its nibble tables (exact: the set
    // fits them, ByteClass) and its member bits; end when none
    SGCL_INLINE_HOT const char* find_in_nibbles(const char* p, const char* end, [[maybe_unused]] const uint8_t* low,
                                                [[maybe_unused]] const uint8_t* high, const uint64_t* member,
                                                [[maybe_unused]] bool exact) noexcept {
#if defined(SGCL_TEXT_NEON)
        if (exact && end - p >= 16) {
            const uint8x16_t vlow = vld1q_u8(low), vhigh = vld1q_u8(high);
            return find_if(p, end, [&](Bytes16 v) { return in_class(v, vlow, vhigh); },
                           [&](uint8_t b) { return (member[b >> 6] >> (b & 63)) & 1; });
        }
#elif defined(SGCL_CPU_X86)
        if (exact && end - p >= 16 && cpu::wide()) {
            return find_in_nibbles_wide(p, end, low, high, member);
        }
#endif
        while (p != end && !((member[uint8_t(*p) >> 6] >> (uint8_t(*p) & 63)) & 1)) {
            ++p;
        }
        return p;
    }

    // The first byte of the class; end when none
    SGCL_INLINE_HOT const char* find_in_class(const char* p, const char* end, const ByteClass& c) noexcept {
        return find_in_nibbles(p, end, c.low, c.high, c.member, c.exact);
    }

    // The flagged bytes of a text one after another, from a mask of 64
    // bytes that lasts across the calls: the scan of a text of short lines
    // (a memchr per line pays a call and a setup for every few bytes). The
    // vector and scalar forms are those of find_if
    template<class Vector, class Scalar>
    class BlockScanner {
    public:
        SGCL_INLINE_HOT BlockScanner(const char* p, const char* end, Vector vector, Scalar scalar) noexcept
        : _block(p), _end(end), _vector(vector), _scalar(scalar) {
            _mask = _scan(p);
        }

        // The next flagged byte; end when none is left
        SGCL_INLINE_HOT const char* next() noexcept {
            while (!_mask) {
                if (size_t(_end - _block) <= 64) {
                    return _end;
                }
                _block += 64;
                _mask = _scan(_block);
            }
            const char* at = _block + std::countr_zero(_mask);
            _mask &= _mask - 1;
            return at;
        }

        // Go on from p (at or after the last byte returned): the flags
        // before it are dropped
        SGCL_INLINE_HOT void skip_to(const char* p) noexcept {
            if (size_t(p - _block) < 64) {
                _mask &= ~uint64_t(0) << size_t(p - _block);
            } else {
                _block = p;
                _mask = _scan(p);
            }
        }

    private:
        const char* _block;   // the first byte of the block the mask covers
        const char* _end;
        uint64_t _mask = 0;   // the flags of the block not returned yet
        [[no_unique_address]] Vector _vector;
        [[no_unique_address]] Scalar _scalar;

        SGCL_INLINE_HOT uint64_t _scan(const char* p) const noexcept {
            const size_t left = size_t(_end - p);
#if defined(SGCL_TEXT_SIMD)
            if (left >= 64) {
                return mask64(_vector(Bytes16::load(p)), _vector(Bytes16::load(p + 16)),
                              _vector(Bytes16::load(p + 32)), _vector(Bytes16::load(p + 48)));
            }
#endif
            uint64_t m = 0;
            for (size_t i = 0; i < left && i < 64; ++i) {
                m |= uint64_t(_scalar(uint8_t(p[i]))) << i;
            }
            return m;
        }
    };

    // A BlockScanner over the bytes of a small set: the lines of a text
    // (small_set('\n')), its lines with either ending (small_set('\n', '\r'))
    template<size_t N>
    SGCL_INLINE_HOT auto block_scanner(const char* p, const char* end, const SmallSet<N>& set) noexcept {
        auto scalar = [set](uint8_t b) { return set.contains(b); };
#if defined(SGCL_TEXT_SIMD)
        auto vector = [set](Bytes16 v) { return set.match(v); };
#else
        auto vector = nullptr;
#endif
        return BlockScanner<decltype(vector), decltype(scalar)>(p, end, vector, scalar);
    }

    // The patterns the substring filter takes: two bytes to this many.
    // Longer ones are a skip table's, whose steps grow with the pattern
    // and pass the sixteen positions of a block.
    inline constexpr size_t BlockPatternMax = 64;

    // The first occurrence of pattern (2 to BlockPatternMax bytes) in text
    // at or after `from`, sixteen starting positions a step: a position is a
    // candidate when the text holds the pattern's first byte there and its
    // last byte m - 1 further on; only candidates are compared whole. A
    // search with a skip table walks the text one dependent load after
    // another (byte, skip, next byte); this filter has no such chain.
    // Returns the position, or npos with `from` moved to the first position
    // not looked at: the tail, shorter than a block, is the caller's own
    // search's (its skip table, std::string_view::find)
    // The scan's loop starts a 64-byte line wherever the function is inlined:
    // a regex literal over 4 KB took 0.24 and 0.30 us in two builds of the
    // same instructions, the loop's head 16-byte aligned in one and across a
    // line in the other (DESIGN 672)
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::code_align)
#define SGCL_TEXT_SIMD_ALIGN_LOOP [[clang::code_align(64)]]
#endif
#endif
#ifndef SGCL_TEXT_SIMD_ALIGN_LOOP
#define SGCL_TEXT_SIMD_ALIGN_LOOP
#endif
    SGCL_INLINE_HOT size_t block_find(std::string_view text, std::string_view pattern, size_t& from) noexcept {
        const size_t m = pattern.size();
        const size_t n = text.size();
        size_t i = from;
#if defined(SGCL_TEXT_SIMD)
        if (m >= 2 && m <= BlockPatternMax && n >= m + 15 && i <= n - m - 15) {
            const char* t = text.data();
            const char* rest = pattern.data() + 1;
            const size_t inner = m - 2;
            const size_t end = n - m - 15;   // the last block start whose loads stay inside
            auto same = [&](size_t at) {
                size_t k = 0;
                while (k < inner && t[at + 1 + k] == rest[k]) {
                    ++k;
                }
                return k == inner;
            };
            const uint8_t first = uint8_t(pattern.front()), last = uint8_t(pattern.back());
#if defined(SGCL_TEXT_NEON)
            const uint8x16_t vfirst = vdupq_n_u8(first), vlast = vdupq_n_u8(last);
            const auto* u = reinterpret_cast<const uint8_t*>(t);
            while (i <= end) {
                // the scan holds no call, so its constants stay in registers; the
                // comparisons of the candidates come after it
                uint64_t mask = 0;
                SGCL_TEXT_SIMD_ALIGN_LOOP
                for (; i <= end; i += 16) {
                    uint8x16_t hit = vandq_u8(vceqq_u8(vld1q_u8(u + i), vfirst), vceqq_u8(vld1q_u8(u + i + m - 1), vlast));
                    mask = vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(hit), 4)), 0);
                    if (mask) {
                        break;
                    }
                }
                if (!mask) {
                    break;
                }
                mask &= 0x8888888888888888ull;
                while (mask) {
                    size_t at = i + (size_t(std::countr_zero(mask)) >> 2);
                    if (same(at)) {
                        return at;
                    }
                    mask &= mask - 1;
                }
                i += 16;
            }
#else
            const __m128i vfirst = _mm_set1_epi8(char(first)), vlast = _mm_set1_epi8(char(last));
            SGCL_TEXT_SIMD_ALIGN_LOOP
            for (; i <= end; i += 16) {
                __m128i a = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i)), vfirst);
                __m128i b = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i + m - 1)), vlast);
                unsigned mask = unsigned(_mm_movemask_epi8(_mm_and_si128(a, b)));
                while (mask) {
                    size_t at = i + size_t(std::countr_zero(mask));
                    if (same(at)) {
                        return at;
                    }
                    mask &= mask - 1;
                }
            }
#endif
        }
#endif
        from = i;
        return std::string_view::npos;
    }

    // Substring search: the block filter, then std::string_view::find for
    // the tail (and for a pattern of one byte or past BlockPatternMax)
    SGCL_INLINE_HOT size_t find(std::string_view text, std::string_view pattern, size_t from = 0) noexcept {
        if (pattern.size() < 2) {
            return text.find(pattern, from);
        }
        size_t at = block_find(text, pattern, from);
        return at != std::string_view::npos ? at : text.find(pattern, from);
    }
}
