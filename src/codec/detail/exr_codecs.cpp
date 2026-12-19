//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/exr_codecs.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/simd.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/hash/adler32.h>
#include <src/codec/detail/exr_codecs.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::codec::detail::openexr {
    void predict_and_split_portable(const uint8_t* raw, size_t n, uint8_t* out) noexcept {
        const size_t half = (n + 1) / 2;
        uint8_t* t1 = out;
        uint8_t* t2 = out + half;
        for (size_t i = 0; i + 1 < n; i += 2) {
            *t1++ = raw[i];
            *t2++ = raw[i + 1];
        }
        if (n & 1) {
            *t1 = raw[n - 1];
        }
        uint8_t prev = n ? out[0] : 0;
        for (size_t i = 1; i < n; ++i) {
            const uint8_t v = out[i];
            out[i] = uint8_t(int(v) - int(prev) + 128);
            prev = v;
        }
    }

    void unpredict_and_join_portable(uint8_t* tmp, size_t n, uint8_t* raw) noexcept {
        for (size_t i = 1; i < n; ++i) {
            tmp[i] = uint8_t(tmp[i - 1] + tmp[i] - 128);
        }
        const size_t half = (n + 1) / 2;
        const uint8_t* t1 = tmp;
        const uint8_t* t2 = tmp + half;
        for (size_t i = 0; i + 1 < n; i += 2) {
            raw[i] = *t1++;
            raw[i + 1] = *t2++;
        }
        if (n & 1) {
            raw[n - 1] = *t1;
        }
    }

#if (SGCL_CODEC_NEON)
    void predict_and_split(const uint8_t* raw, size_t n, uint8_t* out) noexcept {
        if (n < 64) {
            predict_and_split_portable(raw, n, out);
            return;
        }
        const size_t half = (n + 1) / 2, pairs = n / 2;
        uint8_t* t1 = out;
        uint8_t* t2 = out + half;
        size_t j = 0;
        for (; j + 16 <= pairs; j += 16) {
            const uint8x16x2_t v = vld2q_u8(raw + 2 * j);
            vst1q_u8(t1 + j, v.val[0]);
            vst1q_u8(t2 + j, v.val[1]);
        }
        for (; j < pairs; ++j) {
            t1[j] = raw[2 * j];
            t2[j] = raw[2 * j + 1];
        }
        if (n & 1) {
            t1[pairs] = raw[n - 1];
        }
        // from the end, so that each vector's byte before is still the split one
        const uint8x16_t bias = vdupq_n_u8(128);
        size_t i = n;
        while (i >= 17) {
            i -= 16;
            const uint8x16_t cur = vld1q_u8(out + i), prev = vld1q_u8(out + i - 1);
            vst1q_u8(out + i, vaddq_u8(vsubq_u8(cur, prev), bias));
        }
        for (size_t k = i; k-- > 1;) {
            out[k] = uint8_t(out[k] - out[k - 1] + 128);
        }
    }

    void unpredict_and_join(uint8_t* tmp, size_t n, uint8_t* raw) noexcept {
        if (n < 64) {
            unpredict_and_join_portable(tmp, n, raw);
            return;
        }
        const uint8x16_t bias = vdupq_n_u8(128), zero = vdupq_n_u8(0);
        uint8x16_t carry = vdupq_n_u8(tmp[0]);
        size_t i = 1;
        for (; i + 16 <= n; i += 16) {
            uint8x16_t v = vsubq_u8(vld1q_u8(tmp + i), bias);
            v = vaddq_u8(v, vextq_u8(zero, v, 15));
            v = vaddq_u8(v, vextq_u8(zero, v, 14));
            v = vaddq_u8(v, vextq_u8(zero, v, 12));
            v = vaddq_u8(v, vextq_u8(zero, v, 8));
            v = vaddq_u8(v, carry);
            vst1q_u8(tmp + i, v);
            carry = vdupq_laneq_u8(v, 15);
        }
        for (; i < n; ++i) {
            tmp[i] = uint8_t(tmp[i - 1] + tmp[i] - 128);
        }
        const size_t half = (n + 1) / 2, pairs = n / 2;
        const uint8_t* t1 = tmp;
        const uint8_t* t2 = tmp + half;
        size_t j = 0;
        for (; j + 16 <= pairs; j += 16) {
            uint8x16x2_t v;
            v.val[0] = vld1q_u8(t1 + j);
            v.val[1] = vld1q_u8(t2 + j);
            vst2q_u8(raw + 2 * j, v);
        }
        for (; j < pairs; ++j) {
            raw[2 * j] = t1[j];
            raw[2 * j + 1] = t2[j];
        }
        if (n & 1) {
            raw[n - 1] = t1[pairs];
        }
    }
#elif defined(SGCL_CODEC_SSE2)
    void predict_and_split(const uint8_t* raw, size_t n, uint8_t* out) noexcept {
        if (n < 64) {
            predict_and_split_portable(raw, n, out);
            return;
        }
        const size_t half = (n + 1) / 2, pairs = n / 2;
        uint8_t* t1 = out;
        uint8_t* t2 = out + half;
        const __m128i low = _mm_set1_epi16(0xff);
        size_t j = 0;
        for (; j + 16 <= pairs; j += 16) {
            // the even bytes of 32 the low ones of its words, the odd the high
            const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(raw + 2 * j));
            const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(raw + 2 * j + 16));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(t1 + j), _mm_packus_epi16(_mm_and_si128(a, low), _mm_and_si128(b, low)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(t2 + j), _mm_packus_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8)));
        }
        for (; j < pairs; ++j) {
            t1[j] = raw[2 * j];
            t2[j] = raw[2 * j + 1];
        }
        if (n & 1) {
            t1[pairs] = raw[n - 1];
        }
        // from the end, so that each vector's byte before is still the split one
        const __m128i bias = _mm_set1_epi8(int8_t(-128));
        size_t i = n;
        while (i >= 17) {
            i -= 16;
            const __m128i cur = _mm_loadu_si128(reinterpret_cast<const __m128i*>(out + i));
            const __m128i prev = _mm_loadu_si128(reinterpret_cast<const __m128i*>(out + i - 1));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), _mm_add_epi8(_mm_sub_epi8(cur, prev), bias));
        }
        for (size_t k = i; k-- > 1;) {
            out[k] = uint8_t(out[k] - out[k - 1] + 128);
        }
    }

    void unpredict_and_join(uint8_t* tmp, size_t n, uint8_t* raw) noexcept {
        if (n < 64) {
            unpredict_and_join_portable(tmp, n, raw);
            return;
        }
        const __m128i bias = _mm_set1_epi8(int8_t(-128));
        __m128i carry = _mm_set1_epi8(int8_t(tmp[0]));
        size_t i = 1;
        for (; i + 16 <= n; i += 16) {
            // a prefix sum in four shifts, plus the last sum of the vector before
            __m128i v = _mm_sub_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(tmp + i)), bias);
            v = _mm_add_epi8(v, _mm_slli_si128(v, 1));
            v = _mm_add_epi8(v, _mm_slli_si128(v, 2));
            v = _mm_add_epi8(v, _mm_slli_si128(v, 4));
            v = _mm_add_epi8(v, _mm_slli_si128(v, 8));
            v = _mm_add_epi8(v, carry);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(tmp + i), v);
            // byte 15 into every lane: its word, then that word's dword
            carry = _mm_shuffle_epi32(_mm_shufflehi_epi16(_mm_unpackhi_epi8(v, v), 0xFF), 0xFF);
        }
        for (; i < n; ++i) {
            tmp[i] = uint8_t(tmp[i - 1] + tmp[i] - 128);
        }
        const size_t half = (n + 1) / 2, pairs = n / 2;
        const uint8_t* t1 = tmp;
        const uint8_t* t2 = tmp + half;
        size_t j = 0;
        for (; j + 16 <= pairs; j += 16) {
            const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t1 + j));
            const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t2 + j));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(raw + 2 * j), _mm_unpacklo_epi8(a, b));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(raw + 2 * j + 16), _mm_unpackhi_epi8(a, b));
        }
        for (; j < pairs; ++j) {
            raw[2 * j] = t1[j];
            raw[2 * j + 1] = t2[j];
        }
        if (n & 1) {
            raw[n - 1] = t1[pairs];
        }
    }
#endif

    bool rle_decode(const uint8_t* in, size_t n, uint8_t* out, size_t size) noexcept {
        size_t o = 0;
        size_t i = 0;
        while (i < n) {
            const int count = int8_t(in[i++]);
            if (count < 0) {
                const size_t k = size_t(-count);
                if (k > n - i || k > size - o) {
                    return false;
                }
                sgcl::detail::copy_bytes(out + o, in + i, k);
                i += k;
                o += k;
            } else {
                const size_t k = size_t(count) + 1;
                if (i >= n || k > size - o) {
                    return false;
                }
                sgcl::detail::fill_bytes(out + o, in[i++], k);
                o += k;
            }
        }
        return o == size;
    }

    size_t rle_encode(const uint8_t* in, size_t n, uint8_t* out) noexcept {
        uint8_t* o = out;
        size_t start = 0;
        while (start < n) {
            size_t run = 1;
            while (start + run < n && in[start + run] == in[start] && run < 128) {
                ++run;
            }
            if (run >= 3) {
                *o++ = uint8_t(run - 1);
                *o++ = in[start];
                start += run;
                continue;
            }
            // a literal up to the next run of 3 or to 127 bytes
            size_t end = start;
            while (end < n && end - start < 127) {
                if (end + 2 < n && in[end] == in[end + 1] && in[end] == in[end + 2]) {
                    break;
                }
                ++end;
            }
            *o++ = uint8_t(-int(end - start));
            sgcl::detail::copy_bytes(o, in + start, end - start);
            o += end - start;
            start = end;
        }
        return size_t(o - out);
    }

    bool zlib_into(const uint8_t* in, size_t n, uint8_t* out, size_t size, compress::detail::InflateState& state) noexcept {
        if (n < 6 || (in[0] & 0x0f) != 8 || (in[0] >> 4) > 7 || ((uint32_t(in[0]) << 8 | in[1]) % 31) != 0 || (in[1] & 0x20)) {
            return false;
        }
        state.reset();
        const uint8_t* p = in + 2;
        size_t pos = 0;
        const auto status = compress::detail::inflate_blocks<false>(state, p, in + n, out, pos, size);
        if (status != compress::detail::InflateStatus::done || pos != size || size_t(in + n - p) < 4) {
            return false;
        }
        const uint32_t want = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        hash::adler32 a;
        a.update(span<const byte>(reinterpret_cast<const byte*>(out), size));
        return a.value() == want;
    }

    void huf_starts(const uint64_t (&count)[HufMaxLength + 1], uint64_t (&start)[HufMaxLength + 1]) noexcept {
        uint64_t c = 0;
        for (int l = HufMaxLength; l > 0; --l) {
            const uint64_t next = (c + count[l]) >> 1;
            start[l] = c;
            c = next;
        }
        start[0] = 0;
    }

    bool HufDecoder::build(const uint8_t*& p, const uint8_t* end, uint32_t im, uint32_t iM) {
        uint64_t bits = 0;
        int have = 0;
        const uint8_t* q = p;
        auto get = [&](int n, uint32_t& v) __attribute__((always_inline)) {
            if (have < n) {
                while (have <= 56 && q < end) {
                    bits = bits << 8 | *q++;
                    have += 8;
                }
                if (have < n) {
                    return false;
                }
            }
            have -= n;
            v = uint32_t(bits >> have) & ((1u << n) - 1);
            return true;
        };
        _symbols.clear();
        uint64_t count[HufMaxLength + 1] = {};
        for (uint32_t i = im; i <= iM; ++i) {
            uint32_t l;
            if (!get(6, l)) {
                return false;
            }
            if (l == uint32_t(LongZeroRun)) {
                uint32_t k;
                if (!get(8, k)) {
                    return false;
                }
                const uint32_t run = k + ShortestLongRun;
                if (i + run > iM + 1) {
                    return false;
                }
                i += run - 1;
            } else if (l >= uint32_t(ShortZeroRun)) {
                const uint32_t run = l - ShortZeroRun + 2;
                if (i + run > iM + 1) {
                    return false;
                }
                i += run - 1;
            } else if (l > 0) {
                _symbols.push_back(i << 6 | l);
                ++count[l];
            }
        }
        p = q - have / 8;   // the whole bytes read ahead given back: the bits start after the table's last byte
        huf_starts(count, _start);
        // the symbols of each length, in order: a counting sort
        size_t at = 0;
        for (int l = 0; l <= HufMaxLength; ++l) {
            _count[l] = count[l];
            _first[l] = at;
            at += size_t(count[l]);
        }
        _sorted.resize(at + 1);
        size_t place[HufMaxLength + 1];
        std::copy(_first, _first + HufMaxLength + 1, place);
        for (const uint32_t e : _symbols) {
            _sorted[place[e & 63]++] = e >> 6;
        }
        _table.assign(size_t(1) << TableBits, 0);
        for (int l = 1; l <= TableBits; ++l) {
            if (_start[l] + count[l] > (uint64_t(1) << l)) {
                return false;   // more codes than the length holds
            }
            for (uint64_t k = 0; k < count[l]; ++k) {
                const uint64_t code = _start[l] + k;
                const uint32_t entry = _sorted[_first[l] + k] << 6 | uint32_t(l);
                const uint64_t lo = code << (TableBits - l), hi = (code + 1) << (TableBits - l);
                std::fill(_table.data() + lo, _table.data() + hi, entry);
            }
        }
        return true;
    }

    bool HufDecoder::decode(const uint8_t* p, uint64_t nbits, uint32_t rlc, uint16_t* out, size_t nraw) noexcept {
        const uint8_t* const end = p + (nbits + 7) / 8;
        uint64_t bits = 0;   // the next bits, the first highest, have of them
        int have = 0;
        uint64_t left = nbits;   // the stream's bits not yet used
        size_t o = 0;
        const uint32_t* const table = _table.data();
        auto refill = [&]() __attribute__((always_inline)) noexcept {
            if (end - p >= 4) {
                bits = bits << 32 | uint64_t(p[0]) << 24 | uint64_t(p[1]) << 16 | uint64_t(p[2]) << 8 | p[3];
                p += 4;
                have += 32;
            } else {
                while (have <= 56 && p < end) {
                    bits = bits << 8 | *p++;
                    have += 8;
                }
            }
        };
        auto run_of = [&](int& h) __attribute__((always_inline)) noexcept {
            // the 8 bits of a run's count, after the run symbol
            const size_t run = size_t((bits >> (h - 8)) & 0xff);
            h -= 8;
            return run;
        };
        // the fast loop: while 12 bytes and more are unread (with the bits
        // held, more than any symbol and its run take), no end to watch
        // but the output's; the bits above `have` in the word are old
        // and every read masks them off
        const uint8_t* const start = p;
        if (nbits >= 8 * 12) {
            // a long stream: the table of pairs, two short codes at a look
            const bool pairs = nraw >= 4096;
            if (pairs) {
                _build_pairs(rlc);
            }
            const uint64_t* const pair = _pairs.data();
            const uint8_t* const fast_end = end - 12;
            while (p < fast_end) {
                if (have <= 32) {
                    bits = bits << 32 | uint64_t(p[0]) << 24 | uint64_t(p[1]) << 16 | uint64_t(p[2]) << 8 | p[3];
                    p += 4;
                    have += 32;
                }
                const size_t index = size_t((bits >> (have - TableBits)) & ((1u << TableBits) - 1));
                if (pairs) {
                    const uint64_t pe = pair[index];
                    if ((pe >> 41) == 2 && nraw - o >= 2) {
                        out[o] = uint16_t(pe);
                        out[o + 1] = uint16_t(pe >> 17);
                        o += 2;
                        have -= int((pe >> 34) & 127);
                        continue;
                    }
                }
                const uint32_t e = table[index];
                uint32_t sym;
                if (e != 0) [[likely]] {
                    sym = e >> 6;
                    have -= int(e & 63);
                } else {
                    // a long code: the bits held topped up a byte at a time
                    while (have <= 56) {
                        bits = bits << 8 | *p++;
                        have += 8;
                    }
                    int l = 0;
                    sym = 0;
                    for (int k = TableBits + 1; k <= HufMaxLength && k <= have; ++k) {
                        const uint64_t v = (bits >> (have - k)) & ((uint64_t(1) << k) - 1);
                        if (v >= _start[k] && v - _start[k] < _count[k]) {
                            sym = _sorted[_first[k] + size_t(v - _start[k])];
                            l = k;
                            break;
                        }
                    }
                    if (l == 0) {
                        return false;
                    }
                    have -= l;
                }
                if (sym == rlc) [[unlikely]] {
                    if (have < 8) {
                        bits = bits << 32 | uint64_t(p[0]) << 24 | uint64_t(p[1]) << 16 | uint64_t(p[2]) << 8 | p[3];
                        p += 4;
                        have += 32;
                    }
                    const size_t run = size_t((bits >> (have - 8)) & 0xff);
                    have -= 8;
                    if (o == 0 || run > nraw - o) {
                        return false;
                    }
                    const uint16_t v = out[o - 1];
                    for (size_t k = 0; k < run; ++k) {
                        out[o + k] = v;
                    }
                    o += run;
                } else {
                    if (o == nraw) [[unlikely]] {
                        return false;
                    }
                    out[o++] = uint16_t(sym);
                }
            }
            const uint64_t used = uint64_t(p - start) * 8 - uint64_t(have);
            if (used > nbits) {
                return false;
            }
            left = nbits - used;
            bits &= have ? (uint64_t(1) << have) - 1 : 0;
        }
        while (left > 0) {
            if (have <= 32) {
                refill();
            }
            const int avail = int(std::min<uint64_t>(uint64_t(have), left));   // the padding after nbits is not data
            uint32_t sym;
            int l;
            const uint64_t top = have >= TableBits ? bits >> (have - TableBits) : bits << (TableBits - have);
            const uint32_t e = table[size_t(top & ((1u << TableBits) - 1))];
            if (e != 0 && int(e & 63) <= avail) {
                sym = e >> 6;
                l = int(e & 63);
            } else {
                l = 0;
                sym = 0;
                for (int k = TableBits + 1; k <= HufMaxLength && k <= avail; ++k) {
                    const uint64_t v = (bits >> (have - k)) & ((uint64_t(1) << k) - 1);
                    if (v >= _start[k] && v - _start[k] < _count[k]) {
                        sym = _sorted[_first[k] + size_t(v - _start[k])];
                        l = k;
                        break;
                    }
                }
                if (l == 0) {
                    return false;
                }
            }
            have -= l;
            left -= uint64_t(l);
            if (sym == rlc) {
                if (have < 8) {
                    refill();
                }
                if (have < 8 || left < 8 || o == 0) {
                    return false;
                }
                const size_t run = run_of(have);
                left -= 8;
                if (run > nraw - o) {
                    return false;
                }
                const uint16_t v = out[o - 1];
                for (size_t k = 0; k < run; ++k) {
                    out[o + k] = v;
                }
                o += run;
            } else {
                if (o == nraw) {
                    return false;
                }
                out[o++] = uint16_t(sym);
            }
            bits &= have ? (uint64_t(1) << have) - 1 : 0;
        }
        return o == nraw;
    }

    void HufDecoder::_build_pairs(uint32_t rlc) {
        constexpr uint32_t mask = (1u << TableBits) - 1;
        _pairs.resize(size_t(1) << TableBits);
        for (uint32_t i = 0; i <= mask; ++i) {
            const uint32_t e1 = _table[i];
            uint64_t pe = 0;
            const uint32_t l1 = e1 & 63, s1 = e1 >> 6;
            if (e1 != 0 && s1 != rlc && l1 < uint32_t(TableBits)) {
                const uint32_t e2 = _table[(i << l1) & mask];
                const uint32_t l2 = e2 & 63, s2 = e2 >> 6;
                if (e2 != 0 && s2 != rlc && l1 + l2 <= uint32_t(TableBits)) {
                    pe = uint64_t(s1) | uint64_t(s2) << 17 | uint64_t(l1 + l2) << 34 | uint64_t(2) << 41;
                }
            }
            _pairs[i] = pe;
        }
    }

    bool huf_uncompress(const uint8_t* in, size_t n, uint16_t* out, size_t nraw, HufDecoder& d) {
        if (n == 0) {
            return nraw == 0;
        }
        if (n < 20) {
            return false;
        }
        const uint32_t im = le32(in), iM = le32(in + 4);
        const uint64_t nbits = le32(in + 12);
        if (im >= uint32_t(HufEncSize) || iM >= uint32_t(HufEncSize) || im > iM) {
            return false;
        }
        const uint8_t* p = in + 20;
        if (!d.build(p, in + n, im, iM)) {
            return false;
        }
        if (nbits > uint64_t(in + n - p) * 8) {
            return false;
        }
        return d.decode(p, nbits, iM, out, nraw);
    }

    bool huf_uncompress(const uint8_t* in, size_t n, uint16_t* out, size_t nraw) {
        HufDecoder d;
        return huf_uncompress(in, n, out, nraw, d);
    }

    void huf_lengths(HufEncodeState& st) {
        auto& freq = st.freq;
        auto& leaves = st.leaves;
        if (leaves.size() == 1) {
            st.len[leaves[0]] = 1;
            return;
        }
        for (;;) {
            std::sort(leaves.begin(), leaves.end(), [&](uint32_t a, uint32_t b) { return freq[a] < freq[b] || (freq[a] == freq[b] && a < b); });
            const size_t m = leaves.size();
            st.weight.resize(2 * m);
            st.parent.assign(2 * m, 0);
            st.depth.assign(2 * m, 0);
            for (size_t i = 0; i < m; ++i) {
                st.weight[i] = freq[leaves[i]];
            }
            size_t a = 0, b = m, made = m;
            auto least = [&]() {
                if (a < m && (b >= made || st.weight[a] <= st.weight[b])) {
                    return a++;
                }
                return b++;
            };
            while (made < 2 * m - 1) {
                const size_t x = least(), y = least();
                st.weight[made] = st.weight[x] + st.weight[y];
                st.parent[x] = st.parent[y] = uint32_t(made);
                ++made;
            }
            bool too_long = false;
            for (size_t i = made - 1; i-- > 0;) {
                st.depth[i] = uint8_t(std::min(255, st.depth[st.parent[i]] + 1));
            }
            for (size_t i = 0; i < m; ++i) {
                too_long |= st.depth[i] > HufMaxLength;
                st.len[leaves[i]] = st.depth[i];
            }
            if (!too_long) {
                return;
            }
            for (uint32_t l : leaves) {
                freq[l] = (freq[l] >> 1) | 1;
            }
        }
    }

    bool huf_compress(const uint16_t* raw, size_t nraw, std::vector<uint8_t>& out, HufEncodeState& st) {
        if (nraw == 0) {
            return true;
        }
        // the symbols used, as they first come, then in order: a block of
        // few symbols costs them, not the 65536 of the alphabet
        // the tables to the largest symbol and the run symbol after it
        // (zero past what they held: zero between blocks); past 8192
        // symbols (a wavelet's negative values come out near 65535) the
        // whole alphabet at once, not step by step with a copy each
        // (once the whole alphabet is there, no scan: a block's ~300k words
        // read once more for nothing; the scan a reduction that vectorizes)
        if (st.freq.size() < size_t(HufEncSize)) {
            uint16_t top = 0;
            for (size_t i = 0; i < nraw; ++i) {
                top = std::max(top, raw[i]);
            }
            const size_t most = size_t(top) + 2;
            if (st.freq.size() < most) {
                const size_t to = most > 8192 ? size_t(HufEncSize) : std::max(most, 2 * st.freq.size());
                st.freq.resize(to, 0);
                st.len.resize(to, 0);
                st.code.resize(to, 0);
            }
        }
        auto& freq = st.freq;
        st.leaves.clear();
        for (size_t i = 0; i < nraw; ++i) {
            if (freq[raw[i]]++ == 0) {
                st.leaves.push_back(raw[i]);
            }
        }
        std::sort(st.leaves.begin(), st.leaves.end());
        uint32_t im = st.leaves.front(), iM = st.leaves.back();
        ++iM;   // the run symbol, a frequency of 1
        freq[iM] = 1;
        st.leaves.push_back(iM);
        huf_lengths(st);
        const auto& len = st.len;
        uint64_t count[HufMaxLength + 1] = {};
        uint64_t bound = 0;   // the bits of the symbols without runs: no more than that is written
        for (uint32_t l : st.leaves) {
            ++count[len[l]];
        }
        for (size_t i = 0; i < nraw; ++i) {
            bound += len[raw[i]];
        }
        uint64_t start[HufMaxLength + 1];
        huf_starts(count, start);
        // the codes, the symbols in order within a length
        std::sort(st.leaves.begin(), st.leaves.end());
        for (uint32_t l : st.leaves) {
            st.code[l] = start[len[l]]++;
        }
        const size_t head = out.size();
        // 20 bytes of head, the table, the bits. The table: the symbols'
        // lengths in 6 bits from im to iM, a gap of zeros as runs of up to
        // 261 (6 and 8 bits) or 2..5 (6 bits); written leaf to leaf, so that
        // a block of few symbols spread wide costs its symbols and its gaps'
        // runs, not the width (the leaves are sorted above)
        const size_t leaves = st.leaves.size();
        const size_t table_bits = leaves * 6 + (size_t(iM - im + 1) / size_t(LongestLongRun) + leaves + 1) * 14;
        out.resize(head + 20 + (table_bits + 7) / 8 + 16 + size_t(bound / 8) + 16, 0);
        BitWriter table(out.data() + head + 20);
        uint32_t next = im;   // the first symbol not yet in the table
        for (uint32_t l : st.leaves) {
            uint32_t gap = l - next;
            while (gap > 0) {
                if (gap >= uint32_t(ShortestLongRun)) {
                    const uint32_t run = std::min(gap, uint32_t(LongestLongRun));
                    table.put(LongZeroRun, 6);
                    table.put(run - ShortestLongRun, 8);
                    gap -= run;
                } else if (gap >= 2) {
                    table.put(ShortZeroRun + gap - 2, 6);
                    gap = 0;
                } else {
                    table.put(0, 6);
                    gap = 0;
                }
            }
            table.put(len[l], 6);
            next = l + 1;
        }
        table.flush();
        const size_t table_bytes = table.size();
        BitWriter w(out.data() + head + 20 + table_bytes);
        const uint32_t rlc = iM;
        const auto& code = st.code;
        auto send = [&](uint32_t s, uint32_t run) {
            if (uint64_t(len[s]) + len[rlc] + 8 < uint64_t(len[s]) * run) {
                w.put(code[s], len[s]);
                w.put(code[rlc], len[rlc]);
                w.put(run, 8);
            } else {
                for (uint32_t k = 0; k <= run; ++k) {
                    w.put(code[s], len[s]);
                }
            }
        };
        uint32_t s = raw[0], run = 0;
        for (size_t i = 1; i < nraw; ++i) {
            if (raw[i] == s && run < 255) {
                ++run;
            } else {
                send(s, run);
                run = 0;
            }
            s = raw[i];
        }
        send(s, run);
        const uint64_t nbits = w.total();
        w.flush();
        const size_t bits_bytes = w.size();
        // the frequencies back to zero for the next block, the lengths too
        for (uint32_t l : st.leaves) {
            freq[l] = 0;
            st.len[l] = 0;
        }
        if (nbits > st.most_bits) {
            out.resize(head);
            return false;
        }
        out.resize(head + 20 + table_bytes + bits_bytes);
        put32(out.data() + head, im);
        put32(out.data() + head + 4, iM);
        put32(out.data() + head + 8, uint32_t(table_bytes));
        put32(out.data() + head + 12, uint32_t(nbits));
        put32(out.data() + head + 16, 0);
        return true;
    }

    void wav2_encode(uint16_t* in, size_t nx, size_t ox, size_t ny, size_t oy, uint16_t mx) noexcept {
        if (mx < (1 << 14)) {
            wav2_encode_of<true>(in, nx, ox, ny, oy);
        } else {
            wav2_encode_of<false>(in, nx, ox, ny, oy);
        }
    }

    void wav2_decode(uint16_t* in, size_t nx, size_t ox, size_t ny, size_t oy, uint16_t mx) noexcept {
        if (mx < (1 << 14)) {
            wav2_decode_of<true>(in, nx, ox, ny, oy);
        } else {
            wav2_decode_of<false>(in, nx, ox, ny, oy);
        }
    }

    size_t words_of(const std::vector<BlockChannel>& ch) noexcept {
        size_t n = 0;
        for (const auto& c : ch) {
            n += c.nx * c.ny * (type_size(c.type) / 2);
        }
        return n;
    }

    bool piz_decode(const uint8_t* in, size_t n, const std::vector<BlockChannel>& ch, uint16_t* words, size_t nwords, PizState& st,
                           bool lut_after) {
        if (n < 4) {
            return false;
        }
        const uint32_t lo = le16(in), hi = le16(in + 2);
        size_t at = 4;
        constexpr uint32_t BitmapSize = 8192;
        if (hi >= BitmapSize) {
            return false;
        }
        uint8_t* bitmap = st.bitmap.data();
        std::fill(bitmap, bitmap + BitmapSize, uint8_t(0));
        if (lo <= hi) {
            const size_t k = hi - lo + 1;
            if (k > n - at) {
                return false;
            }
            sgcl::detail::copy_bytes(bitmap + lo, in + at, k);
            at += k;
        }
        // the reverse table: index to value, zero is always there
        uint16_t* lut = st.lut.data();
        uint32_t k = 0;
        lut[k++] = 0;
        if (lo <= hi) {
            for (uint32_t byte = std::max<uint32_t>(lo, 0); byte <= hi; ++byte) {
                for (uint32_t bit = byte == 0 ? 1 : 0, b = bitmap[byte] >> bit; b; ++bit, b >>= 1) {
                    if (b & 1) {
                        lut[k++] = uint16_t(byte * 8 + bit);
                    }
                }
            }
        }
        const uint16_t max_value = uint16_t(k - 1);
        std::fill(lut + k, lut + std::max(k, st.used), uint16_t(0));
        st.used = k;
        if (n - at < 4) {
            return false;
        }
        const uint32_t length = le32(in + at);
        at += 4;
        if (length > n - at) {
            return false;
        }
        if (!huf_uncompress(in + at, length, words, nwords, st.huf)) {
            return false;
        }
        uint16_t* w = words;
        for (const auto& c : ch) {
            const size_t size = type_size(c.type) / 2;
            for (size_t j = 0; j < size; ++j) {
                wav2_decode(w + j, c.nx, size, c.ny, c.nx * size, max_value);
            }
            w += c.nx * c.ny * size;
        }
        if (!lut_after) {
            for (size_t i = 0; i < nwords; ++i) {
                words[i] = lut[words[i]];
            }
        }
        return true;
    }

    bool piz_encode(uint16_t* words, size_t nwords, const std::vector<BlockChannel>& ch, std::vector<uint8_t>& out, HufEncodeState& st) {
        constexpr uint32_t BitmapSize = 8192;
        const size_t start = out.size();
        st.bitmap.assign(BitmapSize, 0);
        uint8_t* bitmap = st.bitmap.data();
        for (size_t i = 0; i < nwords; ++i) {
            bitmap[words[i] >> 3] = uint8_t(bitmap[words[i] >> 3] | 1 << (words[i] & 7));
        }
        bitmap[0] &= uint8_t(~1);   // zero is not stored: it is always taken as present
        uint32_t lo = BitmapSize - 1, hi = 0;
        for (uint32_t i = 0; i < BitmapSize; ++i) {
            if (bitmap[i]) {
                lo = std::min(lo, i);
                hi = std::max(hi, i);
            }
        }
        uint32_t k = 0;
        // the values present lie below (hi + 1) · 8: the table past them unused
        const uint32_t top = lo <= hi ? (hi + 1) * 8 : 1;
        if (st.lut.size() < top) {
            st.lut.resize(top);
        }
        uint16_t* lut = st.lut.data();
        for (uint32_t i = 0; i < top; ++i) {
            lut[i] = (i == 0 || (bitmap[i >> 3] & (1 << (i & 7)))) ? uint16_t(k++) : 0;
        }
        const uint16_t max_value = uint16_t(k - 1);
        for (size_t i = 0; i < nwords; ++i) {
            words[i] = lut[words[i]];
        }
        uint8_t head[4];
        put16(head, lo);
        put16(head + 2, hi);
        out.insert(out.end(), head, head + 4);
        if (lo <= hi) {
            out.insert(out.end(), bitmap + lo, bitmap + hi + 1);
        }
        uint16_t* w = words;
        for (const auto& c : ch) {
            const size_t size = type_size(c.type) / 2;
            for (size_t j = 0; j < size; ++j) {
                wav2_encode(w + j, c.nx, size, c.ny, c.nx * size, max_value);
            }
            w += c.nx * c.ny * size;
        }
        const size_t length_at = out.size();
        out.resize(out.size() + 4);
        if (!huf_compress(words, nwords, out, st)) {
            out.resize(start);
            return false;
        }
        put32(out.data() + length_at, uint32_t(out.size() - length_at - 4));   // within 2^32: nBits is
        return true;
    }

    size_t pxr24_size(size_t lines, const std::vector<BlockChannel>& ch) noexcept {
        size_t n = 0;
        for (const auto& c : ch) {
            n += c.nx * c.ny * (c.type == 2 ? 3 : type_size(c.type));
        }
        (void)lines;
        return n;
    }

    size_t b44_pack(const uint16_t s[16], uint8_t b[14], bool flat_fields, bool exact_max) noexcept {
        uint16_t t[16];
        for (int i = 0; i < 16; ++i) {
            if ((s[i] & 0x7c00) == 0x7c00) {
                t[i] = 0x8000;
            } else if (s[i] & 0x8000) {
                t[i] = uint16_t(~s[i]);
            } else {
                t[i] = uint16_t(s[i] | 0x8000);
            }
        }
        uint16_t most = 0;
        for (int i = 0; i < 16; ++i) {
            most = std::max(most, t[i]);
        }
        int shift = -1, d[16], r[15], lo, hi;
        constexpr int Bias = 0x20;
        do {
            ++shift;
            for (int i = 0; i < 16; ++i) {
                d[i] = shift_and_round(most - t[i], shift);
            }
            r[0] = d[0] - d[4] + Bias;
            r[1] = d[4] - d[8] + Bias;
            r[2] = d[8] - d[12] + Bias;
            r[3] = d[0] - d[1] + Bias;
            r[4] = d[4] - d[5] + Bias;
            r[5] = d[8] - d[9] + Bias;
            r[6] = d[12] - d[13] + Bias;
            r[7] = d[1] - d[2] + Bias;
            r[8] = d[5] - d[6] + Bias;
            r[9] = d[9] - d[10] + Bias;
            r[10] = d[13] - d[14] + Bias;
            r[11] = d[2] - d[3] + Bias;
            r[12] = d[6] - d[7] + Bias;
            r[13] = d[10] - d[11] + Bias;
            r[14] = d[14] - d[15] + Bias;
            lo = hi = r[0];
            for (int i = 1; i < 15; ++i) {
                lo = std::min(lo, r[i]);
                hi = std::max(hi, r[i]);
            }
        } while (lo < 0 || hi > 0x3f);
        if (lo == Bias && hi == Bias && flat_fields) {
            b[0] = uint8_t(t[0] >> 8);
            b[1] = uint8_t(t[0]);
            b[2] = 0xfc;
            return 3;
        }
        if (exact_max) {
            t[0] = uint16_t(most - (d[0] << shift));
        }
        b[0] = uint8_t(t[0] >> 8);
        b[1] = uint8_t(t[0]);
        b[2] = uint8_t((shift << 2) | (r[0] >> 4));
        b[3] = uint8_t((r[0] << 4) | (r[1] >> 2));
        b[4] = uint8_t((r[1] << 6) | r[2]);
        b[5] = uint8_t((r[3] << 2) | (r[4] >> 4));
        b[6] = uint8_t((r[4] << 4) | (r[5] >> 2));
        b[7] = uint8_t((r[5] << 6) | r[6]);
        b[8] = uint8_t((r[7] << 2) | (r[8] >> 4));
        b[9] = uint8_t((r[8] << 4) | (r[9] >> 2));
        b[10] = uint8_t((r[9] << 6) | r[10]);
        b[11] = uint8_t((r[11] << 2) | (r[12] >> 4));
        b[12] = uint8_t((r[12] << 4) | (r[13] >> 2));
        b[13] = uint8_t((r[13] << 6) | r[14]);
        return 14;
    }

    void b44_unpack14(const uint8_t b[14], uint16_t s[16]) noexcept {
        // in 32 bits, the shift held under 32: a corrupt block decodes to
        // something, never to undefined behaviour
        const uint32_t shift = std::min<uint32_t>(b[2] >> 2, 31);
        const uint32_t bias = uint32_t(0x20) << shift;
        auto at = [&](uint32_t base, uint32_t r) { return uint16_t(base + (r << shift) - bias); };
        s[0] = uint16_t(b[0] << 8 | b[1]);
        s[4] = at(s[0], ((uint32_t(b[2]) << 4) | (b[3] >> 4)) & 0x3f);
        s[8] = at(s[4], ((uint32_t(b[3]) << 2) | (b[4] >> 6)) & 0x3f);
        s[12] = at(s[8], b[4] & 0x3f);
        s[1] = at(s[0], b[5] >> 2);
        s[5] = at(s[4], ((uint32_t(b[5]) << 4) | (b[6] >> 4)) & 0x3f);
        s[9] = at(s[8], ((uint32_t(b[6]) << 2) | (b[7] >> 6)) & 0x3f);
        s[13] = at(s[12], b[7] & 0x3f);
        s[2] = at(s[1], b[8] >> 2);
        s[6] = at(s[5], ((uint32_t(b[8]) << 4) | (b[9] >> 4)) & 0x3f);
        s[10] = at(s[9], ((uint32_t(b[9]) << 2) | (b[10] >> 6)) & 0x3f);
        s[14] = at(s[13], b[10] & 0x3f);
        s[3] = at(s[2], b[11] >> 2);
        s[7] = at(s[6], ((uint32_t(b[11]) << 4) | (b[12] >> 4)) & 0x3f);
        s[11] = at(s[10], ((uint32_t(b[12]) << 2) | (b[13] >> 6)) & 0x3f);
        s[15] = at(s[14], b[13] & 0x3f);
        for (int i = 0; i < 16; ++i) {
            s[i] = (s[i] & 0x8000) ? uint16_t(s[i] & 0x7fff) : uint16_t(~s[i]);
        }
    }

    void b44_unpack3(const uint8_t b[3], uint16_t s[16]) noexcept {
        uint16_t v = uint16_t(b[0] << 8 | b[1]);
        v = (v & 0x8000) ? uint16_t(v & 0x7fff) : uint16_t(~v);
        for (int i = 0; i < 16; ++i) {
            s[i] = v;
        }
    }

    bool b44_decode(const uint8_t* in, size_t n, const std::vector<BlockChannel>& ch, uint16_t* words) noexcept {
        uint16_t* w = words;
        for (const auto& c : ch) {
            const size_t count = c.nx * c.ny * (type_size(c.type) / 2);
            if (c.type != 1) {
                if (count * 2 > n) {
                    return false;
                }
                for (size_t i = 0; i < count; ++i) {
                    w[i] = le16(in + 2 * i);   // the file's bytes, as words
                }
                in += count * 2;
                n -= count * 2;
                w += count;
                continue;
            }
            for (size_t y = 0; y < c.ny; y += 4) {
                for (size_t x = 0; x < c.nx; x += 4) {
                    uint16_t s[16];
                    if (n < 3) {
                        return false;
                    }
                    // a flat block is told by its third byte as OpenEXR
                    // tells it: a shift of 13 or more (52 and up), which a
                    // 14-byte block cannot have; our encoder writes 0xfc
                    if (in[2] >= (13 << 2)) {
                        b44_unpack3(in, s);
                        in += 3;
                        n -= 3;
                    } else {
                        if (n < 14) {
                            return false;
                        }
                        b44_unpack14(in, s);
                        in += 14;
                        n -= 14;
                    }
                    const size_t cols = std::min<size_t>(4, c.nx - x), rows = std::min<size_t>(4, c.ny - y);
                    for (size_t r = 0; r < rows; ++r) {
                        for (size_t k = 0; k < cols; ++k) {
                            w[(y + r) * c.nx + x + k] = s[4 * r + k];
                        }
                    }
                }
            }
            w += count;
        }
        return true;
    }

    void b44_encode(const uint16_t* words, const std::vector<BlockChannel>& ch, bool flat_fields, std::vector<uint8_t>& out) {
        const uint16_t* w = words;
        for (const auto& c : ch) {
            const size_t count = c.nx * c.ny * (type_size(c.type) / 2);
            if (c.type != 1) {
                const size_t at = out.size();
                out.resize(at + count * 2);
                for (size_t i = 0; i < count; ++i) {
                    put16(out.data() + at + 2 * i, w[i]);
                }
                w += count;
                continue;
            }
            for (size_t y = 0; y < c.ny; y += 4) {
                for (size_t x = 0; x < c.nx; x += 4) {
                    uint16_t s[16];
                    for (size_t r = 0; r < 4; ++r) {
                        const size_t yy = std::min(y + r, c.ny - 1);
                        for (size_t k = 0; k < 4; ++k) {
                            s[4 * r + k] = w[yy * c.nx + std::min(x + k, c.nx - 1)];
                        }
                    }
                    uint8_t b[14];
                    const size_t m = b44_pack(s, b, flat_fields, true);
                    out.insert(out.end(), b, b + m);
                }
            }
            w += count;
        }
    }
}
