//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/detail/simd.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// The compressions of OpenEXR, each over one block (a chunk of scanlines or a
// tile) in the layout of the file's uncompressed data: line after line, in
// each line the channels in their order, in each channel its samples,
// little-endian. Every function here works on whole buffers of known sizes.
namespace sgcl::inline v1::codec::detail::openexr {
    // A channel as a block sees it: its type (0 UINT, 1 HALF, 2 FLOAT), its
    // sampling, and its samples a line and lines in the block
    struct BlockChannel {
        int type;
        bool linear;
        int xs, ys;
        size_t nx;   // samples a line of the block
        size_t ny;   // lines of the block that hold samples of it
    };

    SGCL_INLINE_HOT constexpr size_t type_size(int type) noexcept {
        return type == 1 ? 2 : 4;
    }

    SGCL_INLINE_HOT uint16_t le16(const uint8_t* p) noexcept {
        return uint16_t(p[0] | p[1] << 8);
    }

    SGCL_INLINE_HOT uint32_t le32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    SGCL_INLINE_HOT void put16(uint8_t* p, uint32_t v) noexcept {
        p[0] = uint8_t(v);
        p[1] = uint8_t(v >> 8);
    }

    SGCL_INLINE_HOT void put32(uint8_t* p, uint32_t v) noexcept {
        p[0] = uint8_t(v);
        p[1] = uint8_t(v >> 8);
        p[2] = uint8_t(v >> 16);
        p[3] = uint8_t(v >> 24);
    }

    // --- ZIP and RLE's preparation: the bytes split into the even and the
    // odd ones, then each the difference from the one before, plus 128. The
    // plain loops, and NEON's beside them (the minimum of arm64, no gate):
    // the split and the join are its two-way loads and stores, the sums of
    // the way back a prefix sum in four shifts a vector, the carry from the
    // vector before; SSE2's (the minimum of x86-64) the same, the split by
    // masks and a pack of words, the join by unpacks
    SGCL_API void predict_and_split_portable(const uint8_t* raw, size_t n, uint8_t* out) noexcept;

    SGCL_API void unpredict_and_join_portable(uint8_t* tmp, size_t n, uint8_t* raw) noexcept;

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    SGCL_API void predict_and_split(const uint8_t* raw, size_t n, uint8_t* out) noexcept;

    SGCL_API void unpredict_and_join(uint8_t* tmp, size_t n, uint8_t* raw) noexcept;
#else
    SGCL_INLINE_HOT void predict_and_split(const uint8_t* raw, size_t n, uint8_t* out) noexcept {
        predict_and_split_portable(raw, n, out);
    }

    SGCL_INLINE_HOT void unpredict_and_join(uint8_t* tmp, size_t n, uint8_t* raw) noexcept {
        unpredict_and_join_portable(tmp, n, raw);
    }
#endif

    // --- RLE: a signed count byte; negative, that many literal bytes; else
    // the next byte count + 1 times
    SGCL_API bool rle_decode(const uint8_t* in, size_t n, uint8_t* out, size_t size) noexcept;

    // runs of 3 or more (to 128) as a run, the rest as literals of up to 127
    SGCL_API size_t rle_encode(const uint8_t* in, size_t n, uint8_t* out) noexcept;

    // --- zlib into a buffer of the size known: the stream whole, its
    // Adler-32 checked
    SGCL_API bool zlib_into(const uint8_t* in, size_t n, uint8_t* out, size_t size, compress::detail::InflateState& state) noexcept;

    // --- PIZ's Huffman code (OpenEXR's): 16-bit symbols and one more, the
    // run of the symbol before (8 bits of count after its code); the code
    // lengths (up to 58) packed in 6 bits each, runs of zero lengths in one
    // code (59..62 for 2..5, 63 and 8 bits for 6..261); codes assigned from
    // the longest length down, in the order of the symbols within a length
    inline constexpr int HufEncSize = (1 << 16) + 1;
    inline constexpr int HufMaxLength = 58;
    inline constexpr int ShortZeroRun = 59, LongZeroRun = 63, ShortestLongRun = 2 + LongZeroRun - ShortZeroRun, LongestLongRun = 255 + ShortestLongRun;

    // the start of each length's codes, from the count of each length
    SGCL_API void huf_starts(const uint64_t (&count)[HufMaxLength + 1], uint64_t (&start)[HufMaxLength + 1]) noexcept;

    // The decoder: lengths and codes of the symbols im..iM, a table of
    // 2^14 for codes up to 14 bits, the rest by length
    class HufDecoder {
    public:
        static constexpr int TableBits = 14;

        // from the packed table; false on a table that does not fit. The
        // lengths read 6 bits at a time from a 64-bit buffer; the symbols of
        // a nonzero length listed as they come (in order), so that the code
        // is made from them alone and not from the whole range
        SGCL_API bool build(const uint8_t*& p, const uint8_t* end, uint32_t im, uint32_t iM);

        // nraw symbols out of n bits at p, the run symbol rlc repeating the
        // one before; false on data that does not decode to exactly nraw.
        // A fast loop while 64 bits and more are left (no symbol can then
        // run past the data), the careful one for the end
        SGCL_API bool decode(const uint8_t* p, uint64_t nbits, uint32_t rlc, uint16_t* out, size_t nraw) noexcept;

    private:
        // For each 14 bits: the code at their top and, where another whole
        // code follows within them and neither is the run symbol, that one
        // too: the first symbol (17 bits), the second (17), the bits of
        // both (7), the count (2: else the plain table is read)
        SGCL_API void _build_pairs(uint32_t rlc);

        std::vector<uint64_t> _pairs;
        std::vector<uint32_t> _symbols;   // symbol << 6 | length, of the nonzero lengths
        std::vector<uint32_t> _sorted;
        std::vector<uint32_t> _table;
        uint64_t _start[HufMaxLength + 1] = {};
        uint64_t _count[HufMaxLength + 1] = {};
        size_t _first[HufMaxLength + 1] = {};
    };

    // hufUncompress's format: im, iM, the table's length, the bits, 0 (five
    // 32-bit words), the packed table, the bits
    SGCL_API bool huf_uncompress(const uint8_t* in, size_t n, uint16_t* out, size_t nraw, HufDecoder& d);

    SGCL_API bool huf_uncompress(const uint8_t* in, size_t n, uint16_t* out, size_t nraw);

    // What a PIZ encoding keeps from block to block: the frequencies (zero
    // between two blocks), the lengths and codes of the symbols used, sized
    // to the largest symbol a block has had (huf_compress: a block of small
    // values costs them; PIZ's wavelet makes values across the 16 bits, the
    // whole alphabet of 65537: 851 KB), and PIZ's bitmap and table of
    // values (piz_encode: made once a call, not a block: 136 KB a block
    // before, 363 MB for 1295 tiles of 2 x 2 in fuzzing's memory mode)
    struct HufEncodeState {
        std::vector<uint32_t> freq;
        std::vector<uint8_t> len;
        std::vector<uint64_t> code;
        std::vector<uint8_t> bitmap;
        std::vector<uint16_t> lut;
        std::vector<uint32_t> leaves;
        std::vector<uint64_t> weight;
        std::vector<uint32_t> parent;
        std::vector<uint8_t> depth;
        // the most bits a block's code may take: hufCompress's nBits is 32
        // bits (less in the tests)
        uint64_t most_bits = UINT32_MAX;
    };

    // The encoder's code lengths, of the symbols in `leaves` (those of a
    // nonzero frequency): Huffman's (two queues, the sorted leaves and the
    // merged nodes), each at most 58 bits; frequencies are taken down and
    // the code made again in the case where one would be longer
    SGCL_API void huf_lengths(HufEncodeState& st);

    // MSB-first bits into a buffer sized beforehand, a word at a time
    class BitWriter {
    public:
        SGCL_INLINE_HOT explicit BitWriter(uint8_t* out) noexcept
        : _out(out), _start(out) {
        }

        SGCL_INLINE_HOT void put(uint64_t v, int n) noexcept {
            // n <= 58; at most 7 bits held between two calls
            _bits = (_bits << n) | (v & ((uint64_t(1) << n) - 1));
            _count += n;
            while (_count >= 8) {
                _count -= 8;
                *_out++ = uint8_t(_bits >> _count);
            }
            _total += uint64_t(n);
        }

        SGCL_INLINE_HOT void flush() noexcept {
            if (_count > 0) {
                *_out++ = uint8_t(_bits << (8 - _count));
                _count = 0;
            }
        }

        SGCL_INLINE_HOT uint64_t total() const noexcept {
            return _total;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return size_t(_out - _start);
        }

    private:
        uint8_t* _out;
        uint8_t* _start;
        uint64_t _bits = 0;
        int _count = 0;
        uint64_t _total = 0;
    };

    // hufCompress's format of nraw symbols, appended to out; false (out as
    // it was) when the code takes more bits than nBits holds (st.most_bits),
    // which the caller stores some other way (the block raw)
    SGCL_API bool huf_compress(const uint16_t* raw, size_t nraw, std::vector<uint8_t>& out, HufEncodeState& st);

    inline bool huf_compress(const uint16_t* raw, size_t nraw, std::vector<uint8_t>& out) {
        HufEncodeState st;
        return huf_compress(raw, nraw, out, st);
    }

    // --- PIZ's wavelet: a Haar transform in two dimensions, level by level,
    // of 14-bit values (when the largest is below 2^14) or of 16-bit ones
    // modulo 2^16
    SGCL_INLINE_HOT void wenc14(uint16_t a, uint16_t b, uint16_t& l, uint16_t& h) noexcept {
        const int16_t as = int16_t(a), bs = int16_t(b);
        const int16_t ms = int16_t((as + bs) >> 1);
        const int16_t ds = int16_t(as - bs);
        l = uint16_t(ms);
        h = uint16_t(ds);
    }

    SGCL_INLINE_HOT void wdec14(uint16_t l, uint16_t h, uint16_t& a, uint16_t& b) noexcept {
        const int16_t ls = int16_t(l), hs = int16_t(h);
        const int hi = hs;
        const int ai = ls + (hi & 1) + (hi >> 1);
        const int16_t as = int16_t(ai);
        const int16_t bs = int16_t(ai - hi);
        a = uint16_t(as);
        b = uint16_t(bs);
    }

    inline constexpr int AOffset = 1 << 15, MOffset = 1 << 15, ModMask = (1 << 16) - 1;

    SGCL_INLINE_HOT void wenc16(uint16_t a, uint16_t b, uint16_t& l, uint16_t& h) noexcept {
        const int ao = (a + AOffset) & ModMask;
        int m = (ao + b) >> 1;
        int d = ao - b;
        if (d < 0) {
            m = (m + MOffset) & ModMask;
        }
        d &= ModMask;
        l = uint16_t(m);
        h = uint16_t(d);
    }

    SGCL_INLINE_HOT void wdec16(uint16_t l, uint16_t h, uint16_t& a, uint16_t& b) noexcept {
        const int m = l, d = h;
        const int bb = (m - (d >> 1)) & ModMask;
        const int aa = (d + bb - AOffset) & ModMask;
        b = uint16_t(bb);
        a = uint16_t(aa);
    }

    // The finest level of either way (p = 1: the 2 × 2 blocks of
    // neighbours, three quarters of the work) eight blocks at once for
    // channels of one word a sample (ox = 1): rows r0 and r1, the blocks'
    // two samples a row split into even and odd lanes. wenc14/wdec14 are
    // 16-bit lane arithmetic as they stand (a halving add; sums modulo
    // 2^16); wenc16/wdec16 add 2^15 as a flip of the top bit. Returns the
    // blocks done; the caller's loop does the rest
#if defined(SGCL_CODEC_NEON)
    namespace wav_vector {
        using V = uint16x8_t;

        SGCL_INLINE_HOT void enc14(V a, V b, V& l, V& h) noexcept {
            l = vreinterpretq_u16_s16(vhaddq_s16(vreinterpretq_s16_u16(a), vreinterpretq_s16_u16(b)));
            h = vsubq_u16(a, b);
        }

        SGCL_INLINE_HOT void dec14(V l, V h, V& a, V& b) noexcept {
            const int16x8_t hs = vreinterpretq_s16_u16(h);
            a = vaddq_u16(vaddq_u16(l, vandq_u16(h, vdupq_n_u16(1))), vreinterpretq_u16_s16(vshrq_n_s16(hs, 1)));
            b = vsubq_u16(a, h);
        }

        SGCL_INLINE_HOT void enc16(V a, V b, V& l, V& h) noexcept {
            const V top = vdupq_n_u16(0x8000);
            const V ao = veorq_u16(a, top);
            l = veorq_u16(vhaddq_u16(ao, b), vandq_u16(vcltq_u16(ao, b), top));
            h = vsubq_u16(ao, b);
        }

        SGCL_INLINE_HOT void dec16(V l, V h, V& a, V& b) noexcept {
            b = vsubq_u16(l, vshrq_n_u16(h, 1));
            a = veorq_u16(vaddq_u16(h, b), vdupq_n_u16(0x8000));
        }

        SGCL_INLINE_HOT void split(const uint16_t* p, V& even, V& odd) noexcept {
            const uint16x8x2_t v = vld2q_u16(p);
            even = v.val[0];
            odd = v.val[1];
        }

        SGCL_INLINE_HOT void join(uint16_t* p, V even, V odd) noexcept {
            vst2q_u16(p, (uint16x8x2_t{{even, odd}}));
        }
    }
#elif defined(SGCL_CODEC_SSE2)
    namespace wav_vector {
        using V = __m128i;

        SGCL_INLINE_HOT void enc14(V a, V b, V& l, V& h) noexcept {
            // floor((a + b) / 2) of signed words: the halves and the carry of both low bits
            l = _mm_add_epi16(_mm_add_epi16(_mm_srai_epi16(a, 1), _mm_srai_epi16(b, 1)), _mm_and_si128(_mm_and_si128(a, b), _mm_set1_epi16(1)));
            h = _mm_sub_epi16(a, b);
        }

        SGCL_INLINE_HOT void dec14(V l, V h, V& a, V& b) noexcept {
            a = _mm_add_epi16(_mm_add_epi16(l, _mm_and_si128(h, _mm_set1_epi16(1))), _mm_srai_epi16(h, 1));
            b = _mm_sub_epi16(a, h);
        }

        SGCL_INLINE_HOT void enc16(V a, V b, V& l, V& h) noexcept {
            const V top = _mm_set1_epi16(int16_t(0x8000));
            const V ao = _mm_xor_si128(a, top);
            // floor((ao + b) / 2) unsigned: PAVGW rounds up; ao < b unsigned is a < b ^ 2^15 signed
            const V m = _mm_sub_epi16(_mm_avg_epu16(ao, b), _mm_and_si128(_mm_xor_si128(ao, b), _mm_set1_epi16(1)));
            l = _mm_xor_si128(m, _mm_and_si128(_mm_cmplt_epi16(a, _mm_xor_si128(b, top)), top));
            h = _mm_sub_epi16(ao, b);
        }

        SGCL_INLINE_HOT void dec16(V l, V h, V& a, V& b) noexcept {
            b = _mm_sub_epi16(l, _mm_srli_epi16(h, 1));
            a = _mm_xor_si128(_mm_add_epi16(h, b), _mm_set1_epi16(int16_t(0x8000)));
        }

        SGCL_INLINE_HOT void split(const uint16_t* p, V& even, V& odd) noexcept {
            const V x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), y = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 8));
            even = _mm_packs_epi32(_mm_srai_epi32(_mm_slli_epi32(x, 16), 16), _mm_srai_epi32(_mm_slli_epi32(y, 16), 16));
            odd = _mm_packs_epi32(_mm_srai_epi32(x, 16), _mm_srai_epi32(y, 16));
        }

        SGCL_INLINE_HOT void join(uint16_t* p, V even, V odd) noexcept {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_unpacklo_epi16(even, odd));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(p + 8), _mm_unpackhi_epi16(even, odd));
        }
    }
#endif

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    template<bool W14, bool Encode>
    inline size_t wav_level1(uint16_t* r0, uint16_t* r1, size_t blocks) noexcept {
        using namespace wav_vector;
        size_t k = 0;
        for (; k + 8 <= blocks; k += 8) {
            V a, b, c, d;   // a b over c d, eight blocks
            split(r0 + 2 * k, a, b);
            split(r1 + 2 * k, c, d);
            V i00, i01, i10, i11;
            if constexpr (Encode) {
                if constexpr (W14) {
                    enc14(a, b, i00, i01);
                    enc14(c, d, i10, i11);
                    enc14(i00, i10, a, c);
                    enc14(i01, i11, b, d);
                } else {
                    enc16(a, b, i00, i01);
                    enc16(c, d, i10, i11);
                    enc16(i00, i10, a, c);
                    enc16(i01, i11, b, d);
                }
            } else {
                if constexpr (W14) {
                    dec14(a, c, i00, i10);
                    dec14(b, d, i01, i11);
                    dec14(i00, i01, a, b);
                    dec14(i10, i11, c, d);
                } else {
                    dec16(a, c, i00, i10);
                    dec16(b, d, i01, i11);
                    dec16(i00, i01, a, b);
                    dec16(i10, i11, c, d);
                }
            }
            join(r0 + 2 * k, a, b);
            join(r1 + 2 * k, c, d);
        }
        return k;
    }
#else
    template<bool W14, bool Encode>
    inline size_t wav_level1(uint16_t*, uint16_t*, size_t) noexcept {
        return 0;
    }
#endif

    template<bool W14>
    inline void wav2_encode_of(uint16_t* in, size_t nx, size_t ox, size_t ny, size_t oy) noexcept {
        const size_t n = std::min(nx, ny);
        size_t p = 1, p2 = 2;
        auto enc = [](uint16_t a, uint16_t b, uint16_t& l, uint16_t& h) {
            if constexpr (W14) {
                wenc14(a, b, l, h);
            } else {
                wenc16(a, b, l, h);
            }
        };
        while (p2 <= n) {
            uint16_t* py = in;
            uint16_t* ey = in + oy * (ny - p2);
            const size_t oy1 = oy * p, oy2 = oy * p2, ox1 = ox * p, ox2 = ox * p2;
            uint16_t i00, i01, i10, i11;
            for (; py <= ey; py += oy2) {
                uint16_t* px = py;
                uint16_t* ex = py + ox * (nx - p2);
                if (p == 1 && ox == 1) {
                    px += 2 * wav_level1<W14, true>(py, py + oy, nx / 2);
                }
                for (; px <= ex; px += ox2) {
                    uint16_t* p01 = px + ox1;
                    uint16_t* p10 = px + oy1;
                    uint16_t* p11 = p10 + ox1;
                    enc(*px, *p01, i00, i01);
                    enc(*p10, *p11, i10, i11);
                    enc(i00, i10, *px, *p10);
                    enc(i01, i11, *p01, *p11);
                }
                if (nx & p) {
                    uint16_t* p10 = px + oy1;
                    enc(*px, *p10, i00, *p10);
                    *px = i00;
                }
            }
            if (ny & p) {
                uint16_t* px = py;
                uint16_t* ex = py + ox * (nx - p2);
                for (; px <= ex; px += ox2) {
                    uint16_t* p01 = px + ox1;
                    enc(*px, *p01, i00, *p01);
                    *px = i00;
                }
            }
            p = p2;
            p2 <<= 1;
        }
    }

    template<bool W14>
    inline void wav2_decode_of(uint16_t* in, size_t nx, size_t ox, size_t ny, size_t oy) noexcept {
        const size_t n = std::min(nx, ny);
        size_t p = 1;
        while (p <= n) {
            p <<= 1;
        }
        p >>= 1;
        size_t p2 = p;
        p >>= 1;
        auto dec = [](uint16_t l, uint16_t h, uint16_t& a, uint16_t& b) {
            if constexpr (W14) {
                wdec14(l, h, a, b);
            } else {
                wdec16(l, h, a, b);
            }
        };
        while (p >= 1) {
            uint16_t* py = in;
            uint16_t* ey = in + oy * (ny - p2);
            const size_t oy1 = oy * p, oy2 = oy * p2, ox1 = ox * p, ox2 = ox * p2;
            uint16_t i00, i01, i10, i11;
            for (; py <= ey; py += oy2) {
                uint16_t* px = py;
                uint16_t* ex = py + ox * (nx - p2);
                if (p == 1 && ox == 1) {
                    px += 2 * wav_level1<W14, false>(py, py + oy, nx / 2);
                }
                for (; px <= ex; px += ox2) {
                    uint16_t* p01 = px + ox1;
                    uint16_t* p10 = px + oy1;
                    uint16_t* p11 = p10 + ox1;
                    dec(*px, *p10, i00, i10);
                    dec(*p01, *p11, i01, i11);
                    dec(i00, i01, *px, *p01);
                    dec(i10, i11, *p10, *p11);
                }
                if (nx & p) {
                    uint16_t* p10 = px + oy1;
                    dec(*px, *p10, i00, *p10);
                    *px = i00;
                }
            }
            if (ny & p) {
                uint16_t* px = py;
                uint16_t* ex = py + ox * (nx - p2);
                for (; px <= ex; px += ox2) {
                    uint16_t* p01 = px + ox1;
                    dec(*px, *p01, i00, *p01);
                    *px = i00;
                }
            }
            p2 = p;
            p >>= 1;
        }
    }

    // 14-bit arithmetic when the largest value is below 2^14
    SGCL_API void wav2_encode(uint16_t* in, size_t nx, size_t ox, size_t ny, size_t oy, uint16_t mx) noexcept;

    SGCL_API void wav2_decode(uint16_t* in, size_t nx, size_t ox, size_t ny, size_t oy, uint16_t mx) noexcept;

    // The block's samples moved between the file's layout (line by line,
    // the channels in each) and one of channel after channel (all of a
    // channel's lines together), as PIZ and B44 work on them, in 16-bit
    // words (a 32-bit sample two of them)
    SGCL_API size_t words_of(const std::vector<BlockChannel>& ch) noexcept;

    // `ys_of(y)` whether line y of the block (0-based from its first, the
    // block's first line at image line y0) holds channel c's samples
    template<class F>
    inline void to_channels(const uint8_t* raw, size_t lines, const std::vector<BlockChannel>& ch, int64_t y0, uint16_t* words, F&& sample_line) {
        std::vector<uint16_t*> at(ch.size());
        uint16_t* w = words;
        for (size_t c = 0; c < ch.size(); ++c) {
            at[c] = w;
            w += ch[c].nx * ch[c].ny * (type_size(ch[c].type) / 2);
        }
        for (size_t y = 0; y < lines; ++y) {
            for (size_t c = 0; c < ch.size(); ++c) {
                if (!sample_line(ch[c], y0 + int64_t(y))) {
                    continue;
                }
                const size_t n = ch[c].nx * (type_size(ch[c].type) / 2);
                for (size_t i = 0; i < n; ++i) {
                    at[c][i] = le16(raw + 2 * i);
                }
                raw += 2 * n;
                at[c] += n;
            }
        }
    }

    template<class F>
    inline void from_channels(const uint16_t* words, size_t lines, const std::vector<BlockChannel>& ch, int64_t y0, uint8_t* raw, F&& sample_line) {
        std::vector<const uint16_t*> at(ch.size());
        const uint16_t* w = words;
        for (size_t c = 0; c < ch.size(); ++c) {
            at[c] = w;
            w += ch[c].nx * ch[c].ny * (type_size(ch[c].type) / 2);
        }
        for (size_t y = 0; y < lines; ++y) {
            for (size_t c = 0; c < ch.size(); ++c) {
                if (!sample_line(ch[c], y0 + int64_t(y))) {
                    continue;
                }
                const size_t n = ch[c].nx * (type_size(ch[c].type) / 2);
                for (size_t i = 0; i < n; ++i) {
                    put16(raw + 2 * i, at[c][i]);
                }
                raw += 2 * n;
                at[c] += n;
            }
        }
    }

    // What a PIZ decoding keeps from block to block: the table of values
    // (its entries past the last block's count zero), the Huffman decoder's
    // buffers
    struct PizState {
        std::vector<uint16_t> lut = std::vector<uint16_t>(65536, 0);
        uint32_t used = 0;
        HufDecoder huf;
        std::vector<uint8_t> bitmap = std::vector<uint8_t>(8192, 0);
    };

    // PIZ of a block's words (channel after channel): the bitmap of the
    // values present, each value its index among them, the wavelet per
    // channel and word, the Huffman code
    // With `lut_after`, the words are left as indices and the caller puts
    // them through st.lut as it places them (one pass less over the block)
    SGCL_API bool piz_decode(const uint8_t* in, size_t n, const std::vector<BlockChannel>& ch, uint16_t* words, size_t nwords, PizState& st,
                           bool lut_after = false);

    // PIZ of a block's words, appended to out; false (out as it was) when
    // its Huffman code passes what hufCompress's nBits holds
    SGCL_API bool piz_encode(uint16_t* words, size_t nwords, const std::vector<BlockChannel>& ch, std::vector<uint8_t>& out, HufEncodeState& st);

    // --- PXR24: per line and channel, the samples' differences in byte
    // planes, a FLOAT rounded to 24 bits first; then zlib
    SGCL_INLINE_HOT uint32_t float_to_float24(uint32_t i) noexcept {
        const uint32_t s = i & 0x80000000u, e = i & 0x7f800000u;
        uint32_t m = i & 0x007fffffu, r;
        if (e == 0x7f800000u) {
            if (m) {
                m >>= 8;   // a NaN keeps its sign and the top of its mantissa, nonzero
                r = (e >> 8) | m | (m == 0);
            } else {
                r = e >> 8;   // an infinity
            }
        } else {
            r = ((e | m) + (m & 0x80)) >> 8;   // rounded to 15 bits of mantissa
            if (r >= 0x7f8000u) {
                r = (e | m) >> 8;   // what would round to an infinity is truncated
            }
        }
        return (s >> 8) | r;
    }

    // the planes of a block from its raw data; `lines` and the channels as
    // the block has them
    template<class F>
    inline void pxr24_planes(const uint8_t* raw, size_t lines, const std::vector<BlockChannel>& ch, int64_t y0, uint8_t* out, F&& sample_line) noexcept {
        for (size_t y = 0; y < lines; ++y) {
            for (const auto& c : ch) {
                if (!sample_line(c, y0 + int64_t(y))) {
                    continue;
                }
                const size_t n = c.nx;
                uint32_t prev = 0;
                if (c.type == 0) {
                    for (size_t j = 0; j < n; ++j) {
                        const uint32_t v = le32(raw + 4 * j), d = v - prev;
                        prev = v;
                        out[j] = uint8_t(d >> 24);
                        out[n + j] = uint8_t(d >> 16);
                        out[2 * n + j] = uint8_t(d >> 8);
                        out[3 * n + j] = uint8_t(d);
                    }
                    raw += 4 * n;
                    out += 4 * n;
                } else if (c.type == 1) {
                    for (size_t j = 0; j < n; ++j) {
                        const uint32_t v = le16(raw + 2 * j), d = v - prev;
                        prev = v;
                        out[j] = uint8_t(d >> 8);
                        out[n + j] = uint8_t(d);
                    }
                    raw += 2 * n;
                    out += 2 * n;
                } else {
                    for (size_t j = 0; j < n; ++j) {
                        const uint32_t v = float_to_float24(le32(raw + 4 * j)), d = v - prev;
                        prev = v;
                        out[j] = uint8_t(d >> 16);
                        out[n + j] = uint8_t(d >> 8);
                        out[2 * n + j] = uint8_t(d);
                    }
                    raw += 4 * n;
                    out += 3 * n;
                }
            }
        }
    }

    SGCL_API size_t pxr24_size(size_t lines, const std::vector<BlockChannel>& ch) noexcept;

    template<class F>
    inline void pxr24_unplanes(const uint8_t* in, size_t lines, const std::vector<BlockChannel>& ch, int64_t y0, uint8_t* raw, F&& sample_line) noexcept {
        for (size_t y = 0; y < lines; ++y) {
            for (const auto& c : ch) {
                if (!sample_line(c, y0 + int64_t(y))) {
                    continue;
                }
                const size_t n = c.nx;
                uint32_t v = 0;
                if (c.type == 0) {
                    for (size_t j = 0; j < n; ++j) {
                        v += uint32_t(in[j]) << 24 | uint32_t(in[n + j]) << 16 | uint32_t(in[2 * n + j]) << 8 | in[3 * n + j];
                        put32(raw + 4 * j, v);
                    }
                    in += 4 * n;
                    raw += 4 * n;
                } else if (c.type == 1) {
                    for (size_t j = 0; j < n; ++j) {
                        v += uint32_t(in[j]) << 8 | in[n + j];
                        put16(raw + 2 * j, v);
                    }
                    in += 2 * n;
                    raw += 2 * n;
                } else {
                    for (size_t j = 0; j < n; ++j) {
                        v += uint32_t(in[j]) << 24 | uint32_t(in[n + j]) << 16 | uint32_t(in[2 * n + j]) << 8;
                        put32(raw + 4 * j, v);
                    }
                    in += 3 * n;
                    raw += 4 * n;
                }
            }
        }
    }

    // --- B44: each 4 × 4 block of a HALF channel in 14 bytes (or 3 for a
    // flat one, B44A), a FLOAT or UINT channel as it is
    SGCL_INLINE_HOT int shift_and_round(int x, int shift) noexcept {
        x <<= 1;
        const int a = (1 << shift) - 1;
        shift += 1;
        const int b = (x >> shift) & 1;
        return (x + a + b) >> shift;
    }

    SGCL_API size_t b44_pack(const uint16_t s[16], uint8_t b[14], bool flat_fields, bool exact_max) noexcept;

    SGCL_API void b44_unpack14(const uint8_t b[14], uint16_t s[16]) noexcept;

    SGCL_API void b44_unpack3(const uint8_t b[3], uint16_t s[16]) noexcept;

    // a block's words (channel after channel) from B44 data; a HALF
    // channel's padding to whole 4 × 4 blocks dropped
    SGCL_API bool b44_decode(const uint8_t* in, size_t n, const std::vector<BlockChannel>& ch, uint16_t* words) noexcept;

    SGCL_API void b44_encode(const uint16_t* words, const std::vector<BlockChannel>& ch, bool flat_fields, std::vector<uint8_t>& out);
}
