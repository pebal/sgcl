//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoder and the encoder of
// sgcl/codec/exr.h, which its source and the module's other sources
// instantiate
#include <sgcl/codec/detail/simd.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/exr.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <src/codec/detail/exr_codecs.h>
#include <src/codec/detail/exr_dwa.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        namespace openexr {
            // lines a block of each compression holds
            SGCL_INLINE_HOT constexpr uint32_t lines_per_block(ExrCompression c) noexcept {
                switch (c) {
                    case ExrCompression::zip: case ExrCompression::pxr24: return 16;
                    case ExrCompression::piz: case ExrCompression::b44: case ExrCompression::b44a: case ExrCompression::dwaa: return 32;
                    case ExrCompression::dwab: return 256;
                    default: return 1;
                }
            }

            // a / b rounded down, b > 0
            SGCL_INLINE_HOT constexpr int64_t floor_div(int64_t a, int64_t b) noexcept {
                return a >= 0 ? a / b : -((-a + b - 1) / b);
            }

            // the x in [lo, hi] that are multiples of s
            SGCL_INLINE_HOT constexpr int64_t samples(int64_t lo, int64_t hi, int64_t s) noexcept {
                return floor_div(hi, s) - floor_div(lo - 1, s);
            }

            SGCL_INLINE_HOT constexpr bool on_line(int64_t y, int64_t s) noexcept {
                return y - floor_div(y, s) * s == 0;
            }

            struct Channel {
                std::string_view name;   // a view into the file's header: the decoder's bytes outlive the header (memory survey E13)
                int type;   // 0 UINT, 1 HALF, 2 FLOAT
                bool linear;
                int xs, ys;
            };

            struct Header {
                std::vector<Channel> channels;
                bool have_channels = false, have_compression = false, have_window = false;
                int compression = 0;
                int32_t window[4] = {0, 0, 0, 0};   // xmin, ymin, xmax, ymax
                int line_order = 0;
                bool have_tiles = false;
                uint32_t tile_w = 0, tile_h = 0;
                int level_mode = 0;
                std::string_view type;   // a view into the header, as the names
                bool have_chunks = false;
                int64_t chunks = 0;
            };
        }

        // The decoder of OpenEXR (the file layout of OpenEXR 2 and 3) over a
        // whole file in memory: the magic and the version, the header (each
        // part's of a multi-part file, the first image part read), the offset
        // table, then each chunk by its offset, decompressed into the file's
        // layout of the block and its chosen channels put into the image
        class ExrDecoder {
        public:
            SGCL_INLINE_HOT ExrDecoder(const uint8_t* p, size_t n, const decode_options& o) noexcept
            : _p(p), _n(n), _o(o) {
                // the header's bytes: max_metadata and 1 MB, saturated (a
                // max_metadata of SIZE_MAX, no limit, wrapped to 1 MB)
                if (!sgcl::detail::checked_add(uint64_t(o.limits.max_metadata), uint64_t(1) << 20, _header_most)) {
                    _header_most = UINT64_MAX;
                }
            }

            SGCL_API expected<image, error> run() noexcept;

        private:
            static uint64_t le64(const uint8_t* p) noexcept {
                return uint64_t(openexr::le32(p)) | uint64_t(openexr::le32(p + 4)) << 32;
            }

            // A header: attributes to the null byte that ends them
            SGCL_API bool _header(openexr::Header& h);

            // A name of the header: to its null, at most 255 bytes
            SGCL_API bool _text(std::string_view& s) noexcept;

            SGCL_API bool _channels(const uint8_t* v, size_t size, openexr::Header& h);

            // R, G, B and A: at the top level, else the first layer with any
            // of them, else Y as gray
            SGCL_API bool _choose(const openexr::Header& h);

            SGCL_API bool _all_half(const openexr::Header& h) const noexcept;

            // The block's lines into the image: for each line, where each
            // chosen channel's samples begin (in the file's layout), then the
            // pixels of the native format
            SGCL_API void _place(const openexr::Header& h, const std::vector<openexr::BlockChannel>& bc, const uint8_t* block, int64_t x_at, int64_t by0, int64_t by1,
                        ImageState& s, pixel_format native, unsigned bpp, ConvertRow convert, std::vector<uint8_t>& rows, size_t nx, int64_t y0) noexcept;

            // The same from a block's 16-bit words channel after channel (PIZ
            // and B44 make them so): line r of channel c at its lines' start
            SGCL_API void _place_words(const openexr::Header& h, const std::vector<openexr::BlockChannel>& bc, const uint16_t* words, int64_t x_at, int64_t by0, int64_t by1,
                              ImageState& s, pixel_format native, unsigned bpp, ConvertRow convert, std::vector<uint8_t>& rows, size_t nx, int64_t y0,
                              const uint16_t* lut) noexcept;

            SGCL_API static void interleave_lut(const uint8_t* const (&at)[4], uint8_t* dst, size_t nx, unsigned nch, const uint16_t* lut) noexcept;

            // One line of the image from the chosen channels' samples
            // (little-endian, or the machine's words, which on a
            // little-endian machine are the same bytes); a channel missing 0
            SGCL_API void _line(const openexr::Header& h, const uint8_t* const (&in)[4], int64_t row, int64_t x_at, ImageState& s, pixel_format native, unsigned bpp,
                       ConvertRow convert, std::vector<uint8_t>& rows, size_t nx) noexcept;

            // channels of one width interleaved into pixels: the loops the
            // compiler turns into the processor's interleaving stores
            template<class T>
            static void interleave(const uint8_t* const (&at)[4], uint8_t* dst, size_t nx, unsigned nch) noexcept {
                auto get = [](const uint8_t* p, size_t x) {
                    T v;
                    std::memcpy(&v, p + x * sizeof(T), sizeof(T));
                    return v;
                };
                T* d = reinterpret_cast<T*>(dst);
                if (nch == 4) {
                    for (size_t x = 0; x < nx; ++x) {
                        d[4 * x] = get(at[0], x);
                        d[4 * x + 1] = get(at[1], x);
                        d[4 * x + 2] = get(at[2], x);
                        d[4 * x + 3] = get(at[3], x);
                    }
                } else {
                    for (size_t x = 0; x < nx; ++x) {
                        d[3 * x] = get(at[0], x);
                        d[3 * x + 1] = get(at[1], x);
                        d[3 * x + 2] = get(at[2], x);
                    }
                }
            }

            error _short() const noexcept {
                return error(errc::unexpected_end, _n, "exr: the data ends in the header");
            }

            error _short_at(uint64_t at) const noexcept {
                return error(errc::unexpected_end, at, "exr: the data ends before the last chunk");
            }

            const uint8_t* _p;
            size_t _n;
            const decode_options& _o;
            size_t _at = 0;
            uint64_t _header_most = 0;   // the header's bytes may reach (the constructor)
            error _err;
            int _pick[4] = {-1, -1, -1, -1};
            bool _gray = false;
            std::vector<uint8_t> _zeros;
            std::unique_ptr<openexr::PizState> _piz;   // made at the first PIZ block: 136 KB no other compression needs (memory survey E13)
        };

        namespace openexr {
            // a line of pixels split into its channels, in the file's order of
            // them (the machine's words: a little-endian machine's are the
            // file's bytes); where the next line goes back
            //
            // The vector road (NEON for 3 and 4 channels, SSE2 for 4: a
            // transpose by unpacks) reads each pixel once and writes every
            // channel's run; the plain road reads the line once a channel
            template<class T>
            uint8_t* split_line_plain(const uint8_t* src, uint32_t nx, unsigned nch, const unsigned* order, uint8_t* out) noexcept {
                const T* s = reinterpret_cast<const T*>(src);
                for (unsigned k = 0; k < nch; ++k) {
                    T* d = reinterpret_cast<T*>(out);
                    const unsigned c = order[k];
                    if (nch == 4) {
                        for (uint32_t x = 0; x < nx; ++x) {
                            d[x] = s[4 * x + c];
                        }
                    } else {
                        for (uint32_t x = 0; x < nx; ++x) {
                            d[x] = s[3 * x + c];
                        }
                    }
                    out += size_t(nx) * sizeof(T);
                }
                return out;
            }

            template<class T>
            uint8_t* split_line(const uint8_t* src, uint32_t nx, unsigned nch, const unsigned* order, uint8_t* out) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
                static_assert(sizeof(T) == 2 || sizeof(T) == 4);
                constexpr uint32_t L = 16 / sizeof(T);   // pixels a vector
#if defined(SGCL_CODEC_SSE2)
                if (nch == 4 && nx >= L) {
#else
                if ((nch == 3 || nch == 4) && nx >= L) {
#endif
                    const T* s = reinterpret_cast<const T*>(src);
                    T* d[4] = {};   // the run of channel c (the file's order k holds order[k])
                    for (unsigned k = 0; k < nch; ++k) {
                        d[order[k]] = reinterpret_cast<T*>(out) + size_t(k) * nx;
                    }
                    uint32_t x = 0;
                    for (; x + L <= nx; x += L) {
#if defined(SGCL_CODEC_NEON)
                        if constexpr (sizeof(T) == 2) {
                            const uint16_t* p = reinterpret_cast<const uint16_t*>(s) + size_t(nch) * x;
                            if (nch == 4) {
                                const uint16x8x4_t v = vld4q_u16(p);
                                for (unsigned c = 0; c < 4; ++c) {
                                    vst1q_u16(reinterpret_cast<uint16_t*>(d[c] + x), v.val[c]);
                                }
                            } else {
                                const uint16x8x3_t v = vld3q_u16(p);
                                for (unsigned c = 0; c < 3; ++c) {
                                    vst1q_u16(reinterpret_cast<uint16_t*>(d[c] + x), v.val[c]);
                                }
                            }
                        } else {
                            const uint32_t* p = reinterpret_cast<const uint32_t*>(s) + size_t(nch) * x;
                            if (nch == 4) {
                                const uint32x4x4_t v = vld4q_u32(p);
                                for (unsigned c = 0; c < 4; ++c) {
                                    vst1q_u32(reinterpret_cast<uint32_t*>(d[c] + x), v.val[c]);
                                }
                            } else {
                                const uint32x4x3_t v = vld3q_u32(p);
                                for (unsigned c = 0; c < 3; ++c) {
                                    vst1q_u32(reinterpret_cast<uint32_t*>(d[c] + x), v.val[c]);
                                }
                            }
                        }
#else
                        auto load = [&](size_t i) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + 4 * size_t(x)) + i); };
                        const __m128i v0 = load(0), v1 = load(1), v2 = load(2), v3 = load(3);
                        __m128i ch[4];
                        if constexpr (sizeof(T) == 2) {
                            const __m128i a = _mm_unpacklo_epi16(v0, v1), b = _mm_unpackhi_epi16(v0, v1);
                            const __m128i c = _mm_unpacklo_epi16(v2, v3), e = _mm_unpackhi_epi16(v2, v3);
                            const __m128i f0 = _mm_unpacklo_epi16(a, b), f1 = _mm_unpackhi_epi16(a, b);
                            const __m128i g0 = _mm_unpacklo_epi16(c, e), g1 = _mm_unpackhi_epi16(c, e);
                            ch[0] = _mm_unpacklo_epi64(f0, g0);
                            ch[1] = _mm_unpackhi_epi64(f0, g0);
                            ch[2] = _mm_unpacklo_epi64(f1, g1);
                            ch[3] = _mm_unpackhi_epi64(f1, g1);
                        } else {
                            const __m128i a = _mm_unpacklo_epi32(v0, v1), b = _mm_unpacklo_epi32(v2, v3);
                            const __m128i c = _mm_unpackhi_epi32(v0, v1), e = _mm_unpackhi_epi32(v2, v3);
                            ch[0] = _mm_unpacklo_epi64(a, b);
                            ch[1] = _mm_unpackhi_epi64(a, b);
                            ch[2] = _mm_unpacklo_epi64(c, e);
                            ch[3] = _mm_unpackhi_epi64(c, e);
                        }
                        for (unsigned c = 0; c < 4; ++c) {
                            _mm_storeu_si128(reinterpret_cast<__m128i*>(d[c] + x), ch[c]);
                        }
#endif
                    }
                    for (; x < nx; ++x) {
                        for (unsigned c = 0; c < nch; ++c) {
                            d[c][x] = s[size_t(nch) * x + c];
                        }
                    }
                    return out + size_t(nch) * nx * sizeof(T);
                }
#endif
                return split_line_plain<T>(src, nx, nch, order, out);
            }
        }

        // The most bytes of one block's data: OpenEXR reads its size as a
        // signed 32-bit int
        inline constexpr uint64_t ExrBlockMax = 0x7FFFFFFFu;

        // The encoder: one part, scanlines or tiles of one level, the
        // channels A, B, G, R (as the file orders them), HALF for an image
        // of half floats or of integers (its light by the sRGB curve) and
        // FLOAT for one of floats. most_block: the largest block's data,
        // ExrBlockMax but in the tests; a block past it is invalid_argument
        // (a compressed block whose Huffman code passes PIZ's 32-bit count
        // of bits is stored raw, and refused only when that is past it)
        template<class Sink>
        bool exr_encode(const image& im, const ExrOptions& o, Sink& sink, uint64_t most_block = ExrBlockMax) noexcept(NothrowSink<Sink>) {
            using namespace openexr;
            if (int(o.compression) > int(ExrCompression::dwab)) {
                sink.failure = error(errc::invalid_argument, 0, "exr: options.compression outside the list");
                return false;
            }
            if (!(o.dwa_level >= 0.0f) || !std::isfinite(o.dwa_level)) {
                sink.failure = error(errc::invalid_argument, 0, "exr: options.dwa_level negative or not finite");
                return false;
            }
            if (o.tiled && o.tile_size == 0) {
                sink.failure = error(errc::invalid_argument, 0, "exr: options.tile_size of 0");
                return false;
            }
            const auto& s = ImageAccess::state(im);
            const uint32_t w = s.width, h = s.height;
            if (w > 0x7FFFFFFFu || h > 0x7FFFFFFFu) {
                sink.failure = error(errc::invalid_argument, 0, "exr: a side past 2^31 - 1 pixels, more than the data window holds");
                return false;
            }
            const bool f32 = s.format == pixel_format::rgb_f32 || s.format == pixel_format::rgba_f32;
            const bool a = alpha(s.format);
            const pixel_format work = f32 ? (a ? pixel_format::rgba_f32 : pixel_format::rgb_f32) : (a ? pixel_format::rgba_f16 : pixel_format::rgb_f16);
            const ConvertRow convert = s.format == work ? nullptr : converter(s.format, work);
            const int type = f32 ? 2 : 1;
            const size_t ts = type_size(type);
            const unsigned nch = a ? 4 : 3;
            // the file's order of the channels and their place in a pixel of `work`
            static constexpr unsigned order4[4] = {3, 2, 1, 0};   // A B G R
            static constexpr unsigned order3[3] = {2, 1, 0};      // B G R
            const unsigned* order = a ? order4 : order3;
            std::vector<uint8_t> file = {0x76, 0x2f, 0x31, 0x01, 2, uint8_t(o.tiled ? 2 : 0), 0, 0};
            auto attr = [&](const char* name, const char* t, const std::vector<uint8_t>& v) {
                file.insert(file.end(), name, name + std::strlen(name) + 1);
                file.insert(file.end(), t, t + std::strlen(t) + 1);
                uint8_t n[4];
                put32(n, uint32_t(v.size()));
                file.insert(file.end(), n, n + 4);
                file.insert(file.end(), v.begin(), v.end());
            };
            auto u32s = [](std::initializer_list<uint32_t> l) {
                std::vector<uint8_t> v;
                for (uint32_t x : l) {
                    uint8_t b[4];
                    put32(b, x);
                    v.insert(v.end(), b, b + 4);
                }
                return v;
            };
            std::vector<uint8_t> chlist;
            for (unsigned k = 0; k < nch; ++k) {
                const char name = "RGBA"[order[k]];
                chlist.push_back(uint8_t(name));
                chlist.push_back(0);
                const auto t = u32s({uint32_t(type), 0, 1, 1});   // the type, pLinear and three reserved bytes, the samplings
                chlist.insert(chlist.end(), t.begin(), t.end());
            }
            chlist.push_back(0);
            const auto box = u32s({0, 0, w - 1, h - 1});
            const uint32_t lines = lines_per_block(o.compression);
            const uint32_t bw = o.tiled ? std::min(o.tile_size, w) : w;
            const uint32_t bh = o.tiled ? std::min(o.tile_size, h) : std::min(lines, h);
            const uint32_t nx_tiles = o.tiled ? uint32_t((uint64_t(w) + o.tile_size - 1) / o.tile_size) : 1;
            const uint32_t ny_tiles = o.tiled ? uint32_t((uint64_t(h) + o.tile_size - 1) / o.tile_size) : uint32_t((uint64_t(h) + lines - 1) / lines);
            const uint64_t blocks = uint64_t(nx_tiles) * ny_tiles;
            if (blocks > 0x7FFFFFFFu) {
                sink.failure = error(errc::invalid_argument, 0, "exr: more chunks than chunkCount holds (2^31 - 1)");
                return false;
            }
            // the attributes in the order of their names, as OpenEXR writes
            // them; chunkCount and type, which a single part may leave out,
            // written as OpenEXR 3 writes them
            attr("channels", "chlist", chlist);
            attr("chunkCount", "int", u32s({uint32_t(blocks)}));
            attr("compression", "compression", {uint8_t(o.compression)});
            attr("dataWindow", "box2i", box);
            attr("displayWindow", "box2i", box);
            attr("lineOrder", "lineOrder", {0});
            attr("pixelAspectRatio", "float", u32s({0x3f800000u}));
            attr("screenWindowCenter", "v2f", u32s({0, 0}));
            attr("screenWindowWidth", "float", u32s({0x3f800000u}));
            if (o.tiled) {
                auto t = u32s({o.tile_size, o.tile_size});
                t.push_back(0);   // one level, rounded down
                attr("tiles", "tiledesc", t);
            }
            const char* kind = o.tiled ? "tiledimage" : "scanlineimage";
            attr("type", "string", std::vector<uint8_t>(kind, kind + std::strlen(kind)));
            file.push_back(0);
            const size_t table = file.size();
            file.resize(table + size_t(blocks) * 8, 0);
            // the file's bytes held in one block from the start where their
            // size is known (none); compressed, the vector doubles with what
            // the blocks come to: half the samples set aside was 4 MB for the
            // few KB a flat image makes (memory survey E11)
            if (o.compression == ExrCompression::none) {
                const size_t samples = size_t(w) * h * (a ? 4 : 3) * (f32 ? 4 : 2);
                file.reserve(file.size() + size_t(blocks) * 24 + samples);
            }
            const size_t first_block_at = file.size();
            const unsigned bpp = bytes_per_pixel(work);
            std::vector<uint8_t> row(size_t(w) * bpp), raw, tmp, packed;
            std::vector<uint16_t> words;
            std::vector<BlockChannel> bc(nch);
            std::unique_ptr<HufEncodeState> huf;   // made at the first PIZ block: 528 KB no other compression needs (memory survey E11)
            std::unique_ptr<DwaEncodeState> dwa;
            std::vector<std::string_view> names;
            if (o.compression == ExrCompression::dwaa || o.compression == ExrCompression::dwab) {
                dwa = std::make_unique<DwaEncodeState>();
                static constexpr const char* rgba = "RGBA";
                for (unsigned k = 0; k < nch; ++k) {
                    names.push_back(std::string_view(rgba + order[k], 1));
                }
            }
            const uint8_t* pixels = reinterpret_cast<const uint8_t*>(s.pixels.data());
            auto line_of = [](const BlockChannel&, int64_t) { return true; };
            for (uint32_t ty = 0; ty < ny_tiles; ++ty) {
                for (uint32_t tx = 0; tx < nx_tiles; ++tx) {
                    const uint32_t bx0 = tx * bw, by0 = ty * bh;
                    const uint32_t nx = std::min(bw, w - bx0), ny = std::min(bh, h - by0);
                    for (auto& c : bc) {
                        c = BlockChannel{type, false, 1, 1, nx, ny};
                    }
                    const size_t size = size_t(nx) * ny * nch * ts;
                    if (o.compression == ExrCompression::none && size > most_block) {
                        sink.failure = error(errc::invalid_argument, 0, "exr: a block past 2^31 - 1 bytes, more than its size field holds");
                        return false;
                    }
                    raw.resize(size);
                    uint8_t* r = raw.data();
                    for (uint32_t y = by0; y < by0 + ny; ++y) {
                        const uint8_t* src = pixels + size_t(y) * s.stride;
                        if (convert) {
                            convert(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(row.data()), w);
                            src = row.data();
                        }
                        src += size_t(bx0) * bpp;
                        if constexpr (std::endian::native == std::endian::little) {
                            if (ts == 2) {
                                r = split_line<uint16_t>(src, nx, nch, order, r);
                            } else {
                                r = split_line<uint32_t>(src, nx, nch, order, r);
                            }
                        } else {
                            for (unsigned k = 0; k < nch; ++k) {
                                const unsigned c = order[k];
                                for (uint32_t x = 0; x < nx; ++x) {
                                    if (ts == 2) {
                                        uint16_t v;
                                        std::memcpy(&v, src + size_t(x) * bpp + 2 * c, 2);
                                        put16(r + 2 * size_t(x), v);
                                    } else {
                                        uint32_t v;
                                        std::memcpy(&v, src + size_t(x) * bpp + 4 * c, 4);
                                        put32(r + 4 * size_t(x), v);
                                    }
                                }
                                r += size_t(nx) * ts;
                            }
                        }
                    }
                    packed.clear();
                    bool coded = true;   // false: the block's code does not fit its format, kept raw
                    switch (o.compression) {
                        case ExrCompression::rle:
                            tmp.resize(size);
                            predict_and_split(raw.data(), size, tmp.data());
                            packed.resize(size + size / 127 + 2);
                            packed.resize(rle_encode(tmp.data(), size, packed.data()));
                            break;
                        case ExrCompression::zips:
                        case ExrCompression::zip: {
                            tmp.resize(size);
                            predict_and_split(raw.data(), size, tmp.data());
                            const vector<byte> z = compress::zlib::compress(span<const byte>(reinterpret_cast<const byte*>(tmp.data()), size), {.level = ExrZipLevel});
                            packed.assign(reinterpret_cast<const uint8_t*>(z.data()), reinterpret_cast<const uint8_t*>(z.data()) + z.size());
                            break;
                        }
                        case ExrCompression::piz:
                            words.resize(size / 2);
                            to_channels(raw.data(), ny, bc, by0, words.data(), line_of);
                            if (!huf) {
                                huf = std::make_unique<HufEncodeState>();
                            }
                            coded = piz_encode(words.data(), words.size(), bc, packed, *huf);
                            break;
                        case ExrCompression::pxr24: {
                            tmp.resize(pxr24_size(ny, bc));
                            pxr24_planes(raw.data(), ny, bc, by0, tmp.data(), line_of);
                            const vector<byte> z = compress::zlib::compress(span<const byte>(reinterpret_cast<const byte*>(tmp.data()), tmp.size()), {.level = ExrZipLevel});
                            packed.assign(reinterpret_cast<const uint8_t*>(z.data()), reinterpret_cast<const uint8_t*>(z.data()) + z.size());
                            break;
                        }
                        case ExrCompression::b44:
                        case ExrCompression::b44a:
                            words.resize(size / 2);
                            to_channels(raw.data(), ny, bc, by0, words.data(), line_of);
                            b44_encode(words.data(), bc, o.compression == ExrCompression::b44a, packed);
                            break;
                        case ExrCompression::dwaa:
                        case ExrCompression::dwab:
                            words.resize(size / 2);
                            to_channels(raw.data(), ny, bc, by0, words.data(), line_of);
                            coded = dwa_encode(words.data(), bc, names, o.dwa_level, packed, *dwa);
                            break;
                        default:
                            break;
                    }
                    // a block that does not get smaller is stored as it is,
                    // as OpenEXR does (and its reader tells by the size)
                    const bool keep = coded && o.compression != ExrCompression::none && packed.size() < size;
                    const std::vector<uint8_t>& body = keep ? packed : raw;
                    if (body.size() > most_block) {
                        sink.failure = error(errc::invalid_argument, 0, "exr: a block past 2^31 - 1 bytes, more than its size field holds");
                        return false;
                    }
                    put32(file.data() + table + 8 * size_t(uint64_t(ty) * nx_tiles + tx), uint32_t(file.size()));
                    put32(file.data() + table + 8 * size_t(uint64_t(ty) * nx_tiles + tx) + 4, uint32_t(uint64_t(file.size()) >> 32));
                    uint8_t head[20];
                    size_t hn;
                    if (o.tiled) {
                        put32(head, tx);
                        put32(head + 4, ty);
                        put32(head + 8, 0);
                        put32(head + 12, 0);
                        hn = 16;
                    } else {
                        put32(head, by0);
                        hn = 4;
                    }
                    put32(head + hn, uint32_t(body.size()));
                    const size_t at = file.size();
                    file.resize(at + hn + 4 + body.size());
                    sgcl::detail::copy_bytes(file.data() + at, head, hn + 4);
                    sgcl::detail::copy_bytes(file.data() + at + hn + 4, body.data(), body.size());
                    if (o.compression != ExrCompression::none) {
                        // compressed: room for the blocks left as the ones so far
                        // project it (a quarter over), at most their raw size, grown
                        // by at least half: no doubling copies, a flat image's few
                        // KB still few (E11)
                        const uint64_t done = uint64_t(ty) * nx_tiles + tx + 1;
                        const size_t left = size_t(uint64_t(blocks) - done);
                        if (left) {
                            const size_t avg = (file.size() - first_block_at) / size_t(done);
                            const size_t want = file.size() + left * (avg + avg / 4 + hn + 4);
                            if (file.capacity() < want) {
                                const size_t cap = file.size() + left * (size + hn + 4);
                                file.reserve(std::min(cap, std::max(want, file.capacity() + file.capacity() / 2)));
                            }
                        }
                    }
                }
            }
            if constexpr (std::is_same_v<Sink, VectorSink>) {
                // the bytes copied in one piece, not appended byte by byte
                auto& out = sink.out;
                const size_t at = out.size();
                out.resize(at + file.size());
                sgcl::detail::copy_bytes(out.data() + at, file.data(), file.size());
                return true;
            } else {
                return sink.put(file.data(), file.size());
            }
        }
    }

    namespace detail {
        // A stream to its end, then decoded: at most 16 bytes a pixel of
        // limits.max_pixels and 64 MB more
        SGCL_API expected<image, error> exr_read_all(ReaderInput& source, const decode_options& o);
    }
}
