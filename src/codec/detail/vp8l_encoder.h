//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    // The bits of a VP8L bitstream, least significant first, into bytes
    class Vp8lBitWriter {
    public:
        std::vector<uint8_t> out;

        // n bits of v (n up to 32)
        SGCL_INLINE_HOT void put(uint32_t v, unsigned n) noexcept {
            _bits |= uint64_t(v) << _count;
            _count += n;
            if (_count >= 32) {
                const uint32_t w = uint32_t(_bits);
                const uint8_t b[4] = {uint8_t(w), uint8_t(w >> 8), uint8_t(w >> 16), uint8_t(w >> 24)};
                out.insert(out.end(), b, b + 4);
                _bits >>= 32;
                _count -= 32;
            }
        }

        // The last bits to a byte
        SGCL_API void finish() noexcept;

        // The bits written so far
        SGCL_INLINE_HOT uint64_t size() const noexcept {
            return uint64_t(out.size()) * 8 + _count;
        }

    private:
        uint64_t _bits = 0;
        unsigned _count = 0;
    };

    namespace vp8l {
        // log2 of n and n · log2(n), from a table for the small n met most
        inline float log2_of(uint32_t n) noexcept {
            struct Table {
                float v[4096];
                Table() noexcept {
                    v[0] = 0;
                    for (unsigned i = 1; i < 4096; ++i) {
                        v[i] = float(std::log2(double(i)));
                    }
                }
            };
            static const Table t;
            return n < 4096 ? t.v[n] : float(std::log2(double(n)));
        }

        SGCL_INLINE_HOT float nlog2(uint32_t n) noexcept {
            return float(n) * log2_of(n);
        }

        // The bits of the symbols counted in h[0..n) under their own best
        // code (Shannon's), plus a rough cost of the code itself
        // (a symbol of a prefix code takes a whole bit at least: a symbol
        // more likely than a half costs its count in bits)
        SGCL_API float entropy_bits(const uint32_t* h, unsigned n) noexcept;

        // The prefix code of a length (1..4096) or a distance code: the code,
        // its extra bits and their value
        SGCL_INLINE_HOT void prefix_of(uint32_t value, uint32_t& code, unsigned& extra, uint32_t& bits) noexcept {
            const uint32_t v = value - 1;
            if (v < 4) {
                code = v;
                extra = 0;
                bits = 0;
                return;
            }
            const unsigned high = 31u - unsigned(__builtin_clz(v));   // v >= 4: high >= 2
            const unsigned second = (v >> (high - 1)) & 1;
            extra = high - 1;
            code = 2 * high + second;
            bits = v & ((uint32_t(1) << extra) - 1);
        }

        // The cost in bits of a prefix value's extra bits
        SGCL_INLINE_HOT unsigned prefix_extra(uint32_t value) noexcept {
            const uint32_t v = value - 1;
            return v < 4 ? 0u : 30u - unsigned(__builtin_clz(v));
        }

        // A distance in pixels as the code VP8L writes: one of the 120
        // places near the pixel (1..120) when it is one, else distance + 120
        struct DistanceCodes {
            uint8_t code[16][17];   // [yi][xi + 8]: the code of (xi, yi) for yi < 16, 0 for none
            SGCL_API DistanceCodes() noexcept;
        };

        SGCL_API uint32_t distance_code(uint32_t distance, uint32_t xsize) noexcept;

        // The hash of the color cache
        SGCL_INLINE_HOT uint32_t cache_slot(uint32_t argb, unsigned bits) noexcept {
            return (0x1e35a7bdu * argb) >> (32 - bits);
        }
    }

    // A prefix code made for counted symbols: lengths of at most `limit`
    // bits (the Huffman lengths, the counts flattened until they fit), the
    // canonical codes of RFC 9649 as the decoder builds them, bits reversed
    // for writing least significant first
    struct Vp8lCode {
        std::vector<uint8_t> length;
        std::vector<uint16_t> code;

        SGCL_API void make(const uint32_t* counts, unsigned n, unsigned limit);

        // The symbols with a length: 0, 1 or more
        SGCL_INLINE_HOT unsigned used() const noexcept {
            unsigned k = 0;
            for (uint8_t l : length) {
                k += l != 0;
            }
            return k;
        }

    private:
        // Huffman's lengths of the counts; false when one passes limit
        SGCL_API bool _huffman(const uint32_t* counts, unsigned n, unsigned limit);

        SGCL_API void _canonical(unsigned n) noexcept;
    };

    // A symbol of an entropy-coded image: a literal pixel, a cache index or
    // a back reference
    struct Vp8lToken {
        uint32_t value;    // literal: ARGB; cache: the index; copy: the distance code
        uint16_t length;   // copy: the length (1..4096); 0: literal; 0xFFFF: cache
    };

    // The VP8L encoder (RFC 9649 §3): an image of ARGB words into a
    // bitstream, header and all. What it does by effort (0..100, cwebp's
    // -q of a lossless file):
    //   - an image of at most 256 colors: the color indexing transform, its
    //     palette sorted, the indices bundled 8, 4 or 2 to a pixel when the
    //     palette has at most 2, 4 or 16 entries;
    //   - any other: subtract green, the predictor transform (a mode per
    //     tile of 2^bits pixels a side, the one whose residuals cost least),
    //     the cross-color transform (multipliers per tile by least cost);
    //   - then the entropy-coded image: LZ77 over a hash chain of pairs of
    //     pixels (the chain as long as the effort asks), the pixel to the
    //     left and above tried first; the color cache of the size whose
    //     symbols cost least; Huffman codes of at most 15 bits, one group,
    //     or at the higher efforts groups per tile (the entropy image) made
    //     by merging tiles whose histograms cost least together.
    // The pixels go out exactly as given, the RGB of transparent ones too.
    class Vp8lEncoder {
    public:
        // The bitstream of w × h ARGB pixels (w, h up to 16384), its header
        // first; alpha says whether any pixel is not opaque
        // argb: the w x h words, taken as the encoder's own (transformed in
        // place, left changed): no copy of the image beside the caller's
        // (memory survey E12)
        SGCL_API void encode(std::vector<uint32_t>& argb, uint32_t w, uint32_t h, int effort, Vp8lBitWriter& b);

        // The pixels of an alpha plane (ALPH, RFC 9649 §2.7.1.6): the alpha
        // values in the green channel, no header
        SGCL_API void encode_alpha(const uint8_t* alpha, uint32_t w, uint32_t h, int effort, Vp8lBitWriter& b);

    private:
        // The transforms and the main image
        SGCL_API void _image(std::vector<uint32_t>& px, uint32_t w, uint32_t h, Vp8lBitWriter& b, bool main);

        // The colors of the image when there are at most 256, sorted
        SGCL_API static bool _palette(const uint32_t* px, size_t n, uint32_t* palette, unsigned& colors) noexcept;

        // The color indexing transform: the palette (deltas, as an image of
        // colors × 1), the pixels replaced by their indices, bundled; the
        // width of the packed image
        SGCL_API uint32_t _index(std::vector<uint32_t>& px, uint32_t w, uint32_t h, const uint32_t* palette, unsigned colors, Vp8lBitWriter& b);

        // The tile bits of a transform by the image and the effort
        SGCL_API unsigned _tile_bits(uint32_t w, uint32_t h, unsigned base) const noexcept;

        // What the residuals chosen so far are, channel by channel, as the
        // bits a byte of each channel would cost under their distribution:
        // the cost of a tile's choice measured against the code the whole
        // image will have rather than the tile's own
        struct Adaptive {
            uint32_t count[4][256];
            float cost[4][256];
            uint64_t total[4];

            SGCL_API Adaptive() noexcept;

            SGCL_API void refresh() noexcept;

            SGCL_INLINE_HOT float of(uint32_t r) const noexcept {
                return cost[0][r & 0xff] + cost[1][(r >> 8) & 0xff] + cost[2][(r >> 16) & 0xff] + cost[3][r >> 24];
            }

            SGCL_INLINE_HOT void add(uint32_t r) noexcept {
                ++count[0][r & 0xff];
                ++count[1][(r >> 8) & 0xff];
                ++count[2][(r >> 16) & 0xff];
                ++count[3][r >> 24];
                total[0] += 1;
                total[1] += 1;
                total[2] += 1;
                total[3] += 1;
            }
        };

        // The predictor transform: each tile's mode the one whose residuals
        // cost least under the residuals chosen so far (and a little more
        // for a mode other than its neighbors', which the mode image codes
        // cheaply); the residuals replace the pixels
        SGCL_API void _predict(std::vector<uint32_t>& px, uint32_t w, uint32_t h, Vp8lBitWriter& b);

        // The cross-color transform: per tile, green_to_red, green_to_blue
        // and red_to_blue whose channels cost least under what the tiles
        // before chose (the multipliers of the tile before and above tried
        // first, kept on a tie: the element image codes repeats cheaply)
        SGCL_API void _cross_color(std::vector<uint32_t>& px, uint32_t w, uint32_t h, Vp8lBitWriter& b);

        // The bits each symbol is expected to take: literals by channel,
        // the prefix codes of lengths and distances (their extra bits
        // apart), from a histogram, or flat before there is one
        struct SymbolCosts {
            float green[256], red[256], blue[256], alpha[256];
            float length[24], dist[40];
            float cache[2048];

            // a prefix code gives a symbol a whole bit at least, and none
            // when it is the code's only one
            SGCL_API static void from(const uint32_t* h, unsigned n, float* out) noexcept;

            // the costs of the symbols a histogram counted (the green
            // alphabet shared by the literals' green, the lengths and the
            // cache), with flat guesses for the copies it has none of
            template<class H>
            void of(const H& h, unsigned cache_bits) noexcept {
                from(h.red, 256, red);
                from(h.blue, 256, blue);
                from(h.alpha, 256, alpha);
                from(h.dist, 40, dist);
                const unsigned n = unsigned(h.green.size());
                std::vector<float> g(n);
                from(h.green.data(), n, g.data());
                for (unsigned i = 0; i < 256; ++i) {
                    green[i] = g[i];
                }
                uint32_t copies = 0, dists = 0;
                for (unsigned i = 0; i < 24; ++i) {
                    length[i] = g[256 + i];
                    copies += h.green[256 + i];
                }
                for (unsigned i = 0; i < 40; ++i) {
                    dists += h.dist[i];
                }
                if (copies == 0) {
                    for (unsigned i = 0; i < 24; ++i) {
                        length[i] = 4.0f + 0.25f * float(i);
                    }
                }
                if (dists == 0) {
                    for (unsigned i = 0; i < 40; ++i) {
                        dist[i] = 5.0f + 0.15f * float(i);
                    }
                }
                for (unsigned i = 0; i < (cache_bits ? 1u << cache_bits : 0u); ++i) {
                    cache[i] = g[280 + i];
                }
            }

            SGCL_INLINE_HOT float literal(uint32_t v) const noexcept {
                return green[(v >> 8) & 0xff] + red[(v >> 16) & 0xff] + blue[v & 0xff] + alpha[v >> 24];
            }

            SGCL_INLINE_HOT float copy(uint32_t len, uint32_t dcode) const noexcept {
                uint32_t code, bits;
                unsigned extra;
                vp8l::prefix_of(len, code, extra, bits);
                float c = length[code] + float(extra);
                vp8l::prefix_of(dcode, code, extra, bits);
                return c + dist[code] + float(extra);
            }
        };

        // LZ77 over the pixels, in two steps: the longest copy at each pixel
        // (_matches), found once; then the cheapest path over literals and
        // copies (_backward_refs), once or twice as the cache asks.
        //
        // The longest copy at each pixel and its distance code: from a hash
        // chain over pairs of pixels, the near places VP8L codes cheaply
        // tried first; inside a long copy the pixels after its first take
        // what is left of it
        struct Matches {
            std::vector<uint16_t> lens;
            std::vector<uint32_t> dists;   // their distance codes made where a cost asks (distance_code: no table of them, E12)
        };

        SGCL_API void _matches(const uint32_t* px, uint32_t xsize, uint32_t ysize, Matches& mt) const;

        // The tokens: the cheapest path over literals (or cache hits) and
        // copies of the lengths the effort allows, by the costs of the
        // symbols (taken from the pixels coded one by one first, from the
        // path found after); the cache applied
        SGCL_API void _backward_refs(const uint32_t* px, uint32_t xsize, uint32_t ysize, const Matches& mt, unsigned cache_bits, std::vector<Vp8lToken>& tokens) const;

        // The tokens with literals in the cache made cache indices
        SGCL_API static void _apply_cache(const uint32_t* px, std::vector<Vp8lToken>& tokens, unsigned bits);

        // The histograms of the five codes over tokens
        struct Histogram {
            std::vector<uint32_t> green;   // 256 + 24 + cache
            uint32_t red[256];
            uint32_t blue[256];
            uint32_t alpha[256];
            uint32_t dist[40];
            uint64_t extra = 0;   // the extra bits of lengths and distances

            SGCL_API explicit Histogram(unsigned cache_bits);

            SGCL_API void add(const Vp8lToken& t, uint32_t xsize) noexcept;

            float bits() const noexcept {
                return vp8l::entropy_bits(green.data(), unsigned(green.size())) + vp8l::entropy_bits(red, 256) + vp8l::entropy_bits(blue, 256) +
                       vp8l::entropy_bits(alpha, 256) + vp8l::entropy_bits(dist, 40) + float(extra);
            }

            void merge(const Histogram& o) noexcept {
                for (size_t i = 0; i < green.size(); ++i) {
                    green[i] += o.green[i];
                }
                for (unsigned i = 0; i < 256; ++i) {
                    red[i] += o.red[i];
                    blue[i] += o.blue[i];
                    alpha[i] += o.alpha[i];
                }
                for (unsigned i = 0; i < 40; ++i) {
                    dist[i] += o.dist[i];
                }
                extra += o.extra;
            }

            void clear() noexcept {
                std::fill(green.begin(), green.end(), 0u);
                std::memset(red, 0, sizeof(red));
                std::memset(blue, 0, sizeof(blue));
                std::memset(alpha, 0, sizeof(alpha));
                std::memset(dist, 0, sizeof(dist));
                extra = 0;
            }

            SGCL_API uint32_t symbols() const noexcept;
        };

        // The groups of codes of the main image (the entropy image, RFC 9649
        // §3.7.2.2): its tiles' histograms put into bins by what their
        // literals cost a symbol, then the bins merged two at a time while a
        // merge saves bits (the codes' cost counted); the group of each
        // tile, the number of groups (1: no entropy image is worth it)
        SGCL_API unsigned _groups(const std::vector<Vp8lToken>& tokens, uint32_t xsize, uint32_t ysize, unsigned cache_bits, unsigned bits,
                         std::vector<uint16_t>& group_of) const;

        // An entropy-coded image: the cache, the meta codes (none here),
        // the five codes and the tokens
        SGCL_API void _stream(const uint32_t* px, uint32_t xsize, uint32_t ysize, Vp8lBitWriter& b, bool main);

        // A prefix code: the simple form for one or two symbols below 256,
        // else the code lengths through the code of code lengths
        SGCL_API static void _write_code(const Vp8lCode& c, Vp8lBitWriter& b);

        int _effort = 75;
    };
}
