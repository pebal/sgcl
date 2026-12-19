//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/codec/pixels.h>
#include <sgcl/core/detail/os.h>
#include <src/codec/detail/icc.h>
#include <src/codec/detail/output.h>
#include <sgcl/codec/detail/pixels.h>
#include <src/codec/detail/png_filter.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/adler32.h>
#include <sgcl/hash/crc32.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    // PNG's four-byte numbers, a chunk's length and a side of IHDR, stop
    // at 2^31 - 1
    inline constexpr size_t PngChunkMax = 0x7FFFFFFFu;

    // An image as a palette and an index a pixel (a byte each, the image's
    // order), the colors as rgba8 bytes: what PngEncoder writes as color
    // type 3 (detail/png_palette.h makes it)
    struct PngPalette {
        std::vector<uint8_t> rgba;    // 4 bytes an entry, 1..256 entries, the translucent ones first
        std::vector<uint8_t> index;   // width × height
        unsigned translucent = 0;     // the entries tRNS lists (those of alpha below 255, first)
    };

    // The PNG encoder (PNG 3rd ed.): an image of any pixel format as the
    // PNG type that holds it, 8 or 16 bits a channel (gray, gray with
    // alpha, truecolor, truecolor with alpha; cmyk8 as truecolor, through
    // the conversion of image::convert), never interlaced; or, given a
    // PngPalette, as color type 3 of the fewest bits that hold its entries
    // (1, 2, 4 or 8), PLTE and tRNS, its rows unfiltered (the
    // specification's advice for a palette, libpng's default). Each row filtered by the one of the five filters whose
    // output has the least sum of absolute values, its bytes taken as
    // signed (the heuristic PNG's specification recommends and libpng
    // uses; level 0 stores, so filters none); the rows through one zlib
    // stream of the level asked (compress's Deflater), its output cut
    // into IDAT chunks of 64 KB. The EXIF block and the ICC profile of
    // the image go into eXIf and iCCP. Memory: the Deflater's, the rows
    // (the row above, the row as PNG has it, the two filtered candidates),
    // an output buffer; made once, none per row.
    template<class Sink>
    class PngEncoder {
    public:
        // most: the largest side and chunk, PngChunkMax but in the tests,
        // which hold the bounds at small values
        SGCL_INLINE_HOT PngEncoder(const image& im, int level, Sink& sink, size_t most = PngChunkMax, const PngPalette* palette = nullptr) noexcept
        : _im(im), _level(level), _sink(sink), _most(most), _palette(palette) {
        }

        // false when the sink failed, or for an image PNG cannot hold (a
        // side past 2^31 - 1, IHDR's limit), refused before anything is
        // written: the error in the sink's failure. Metadata a chunk cannot
        // hold (an EXIF block or a compressed profile past 2^31 - 1 bytes)
        // is left out, as JPEG leaves out what a segment does not hold
        bool run() noexcept(NothrowSink<Sink>) {
            return header() && data() && end();
        }

        // The pieces of run, for APNG: the signature and the chunks before
        // the image data (IHDR, iCCP, eXIf, PLTE, tRNS); the image data as
        // IDAT, or as fdAT chunks numbered from *sequence on (a frame after
        // the first); IEND. data alone, of an encoder whose header was not
        // written, still sets up the rows (an APNG frame of the header's
        // format)
        bool header() noexcept(NothrowSink<Sink>) {
            if (!_prepare()) {
                return false;
            }
            const auto& s = ImageAccess::state(_im);
            const uint32_t w = s.width, h = s.height;
            const uint8_t color = _color, depth = _depth;
            if (!_put(reinterpret_cast<const uint8_t*>("\x89PNG\r\n\x1a\n"), 8)) {
                return false;
            }
            uint8_t ihdr[13];
            be32(ihdr, w);
            be32(ihdr + 4, h);
            ihdr[8] = depth;
            ihdr[9] = color;
            ihdr[10] = ihdr[11] = ihdr[12] = 0;
            if (!_chunk("IHDR", ihdr, 13)) {
                return false;
            }
            // the profile only where its color space is the pixels' (PNG 3rd
            // ed., 11.3.2.3: gray for color types 0 and 4, RGB for 2, 3, 6)
            if (!s.icc.empty() && icc_fits(s.icc.data(), s.icc.size(), color == 0 || color == 4 ? IccModel::gray : IccModel::rgb)) {
                // a name (the one libpng writes by default), its 0, method 0, the profile in zlib
                auto z = compress::zlib::compress(std::as_const(s.icc).as_slice(), {.level = compress::level(_level)});
                std::vector<uint8_t> body;
                body.reserve(13 + z.size());
                const char name[] = "ICC Profile";
                body.insert(body.end(), name, name + sizeof(name));   // with its 0
                body.push_back(0);
                const auto* zp = reinterpret_cast<const uint8_t*>(z.data());
                body.insert(body.end(), zp, zp + z.size());
                if (body.size() <= _most && !_chunk("iCCP", body.data(), body.size())) {
                    return false;
                }
            }
            if (!s.exif.empty() && s.exif.size() <= _most) {
                if (!_chunk("eXIf", reinterpret_cast<const uint8_t*>(s.exif.data()), s.exif.size())) {
                    return false;
                }
            }
            if (_palette) {
                std::vector<uint8_t> plte, trns;
                for (size_t i = 0; i < _palette->rgba.size(); i += 4) {
                    plte.insert(plte.end(), _palette->rgba.begin() + ptrdiff_t(i), _palette->rgba.begin() + ptrdiff_t(i) + 3);
                }
                for (unsigned i = 0; i < _palette->translucent; ++i) {
                    trns.push_back(_palette->rgba[4 * size_t(i) + 3]);
                }
                if (!_chunk("PLTE", plte.data(), plte.size()) || (!trns.empty() && !_chunk("tRNS", trns.data(), trns.size()))) {
                    return false;
                }
            }
            return true;
        }

        bool data(uint32_t* sequence = nullptr) noexcept(NothrowSink<Sink>) {
            if (!_prepared && !_prepare()) {
                return false;
            }
            _sequence = sequence;
            const auto& s = ImageAccess::state(_im);
            const uint32_t w = s.width, h = s.height;
            const uint8_t depth = _depth;

            // The memory of the encoding: the rows, then the zlib stream's
            const size_t row = _rowbytes + 1;   // with its filter byte
            _memory.reset(new uint8_t[5 * row]);
            const uint8_t* zero = _memory.get();
            uint8_t* prior = _memory.get() + row;
            uint8_t* raw = prior + row;
            _best = raw + row;
            _trial = _best + row;
            sgcl::detail::fill_bytes(_memory.get(), 0, 3 * row);
            // filtered rows: zlib's Z_FILTERED, as libpng has it whenever it filters
            // the output's room: what the rows can come to (stored blocks at
            // worst: 5 bytes a block of 65535 more, the zlib frame), up to
            // the most the Deflater writes at once; a small image's encode
            // set 256 KiB aside whatever its size, and the Deflater its 96 KB
            // window and 64 KB of symbols (quality-1 Q14): both made for the
            // rows' bytes
            const uint64_t rows_bytes = uint64_t(h) * row;
            _deflater = std::make_unique<compress::detail::Deflater>(_level, _level != 0, nullptr, 0, rows_bytes);
            _z.reserve(size_t(std::min<uint64_t>(OutputReserve, rows_bytes + rows_bytes / 65535 * 5 + 64)));
            const uint8_t cmf = 0x78;
            const uint8_t hint = _level == 0 || _level == 1 || _level == compress::level::huffman_only ? 0 : _level < 6 ? 1 : _level == 6 ? 2 : 3;
            uint8_t flg = uint8_t(hint << 6);
            flg = uint8_t(flg + (31 - (cmf * 256 + flg) % 31) % 31);
            _z.push_back(cmf);
            _z.push_back(flg);

            if (_palette) {
                // the indices packed to the depth, high bits first; no filter
                const uint8_t* index = _palette->index.data();
                for (uint32_t y = 0; y < h; ++y) {
                    const uint8_t* src = index + size_t(y) * w;
                    uint8_t* cur = raw + 1;
                    if (depth == 8) {
                        sgcl::detail::copy_bytes(cur, src, w);
                    } else {
                        sgcl::detail::fill_bytes(cur, 0, _rowbytes);
                        const unsigned per = 8 / depth;
                        for (uint32_t x = 0; x < w; ++x) {
                            cur[x / per] = uint8_t(cur[x / per] | src[x] << (8 - depth * (x % per + 1)));
                        }
                    }
                    raw[0] = FilterNone;
                    if (!_deflate(raw, row)) {
                        return false;
                    }
                }
                return _finish_data();
            }
            const uint8_t* pixels = reinterpret_cast<const uint8_t*>(s.pixels.data());
            const ConvertRow to_rgb = _format == pixel_format::cmyk8 ? converter(pixel_format::cmyk8, pixel_format::rgb8) : nullptr;
            const ConvertRow from_float = floating(s.format) ? converter(s.format, _format) : nullptr;
            std::unique_ptr<uint8_t[]> deep(from_float ? new uint8_t[_rowbytes] : nullptr);
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* src = pixels + size_t(y) * s.stride;
                if (from_float) {
                    from_float(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(deep.get()), w);
                    src = deep.get();
                }
                const uint8_t* cur;
                if (depth == 16) {
                    // the machine's order to PNG's, big-endian
                    for (size_t i = 0; i < _rowbytes; i += 2) {
                        uint16_t v;
                        std::memcpy(&v, src + i, 2);
                        raw[1 + i] = uint8_t(v >> 8);
                        raw[1 + i + 1] = uint8_t(v);
                    }
                    cur = raw + 1;
                } else if (to_rgb) {
                    to_rgb(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(raw + 1), w);
                    cur = raw + 1;
                } else {
                    cur = src;
                }
                const bool converted = depth == 16 || to_rgb;
                const uint8_t* up = y == 0 ? zero + 1 : converted ? prior + 1 : src - s.stride;
                const uint8_t* filtered = _filter(cur, up);
                if (!_deflate(filtered, row)) {
                    return false;
                }
                if (converted) {
                    std::swap(prior, raw);   // this row is the next one's row above
                }
            }
            return _finish_data();
        }

        bool end() noexcept(NothrowSink<Sink>) {
            return _chunk("IEND", nullptr, 0);
        }

        // The chunk of any type, for APNG's own (acTL, fcTL)
        bool chunk(const char* type, const uint8_t* data, size_t n) noexcept(NothrowSink<Sink>) {
            return _chunk(type, data, n);
        }

    private:
        // The format written and the rows' size, from the image (or the
        // palette); the sides against IHDR's limit
        bool _prepare() noexcept {
            const auto& s = ImageAccess::state(_im);
            if (s.width > _most || s.height > _most) {
                _sink.failure = error(errc::invalid_argument, 0, "png: a side past 2^31 - 1 pixels, more than IHDR holds");
                return false;
            }
            _prepared = true;
            if (_palette) {
                const size_t n = _palette->rgba.size() / 4;
                _color = 3;
                _depth = n <= 2 ? 1 : n <= 4 ? 2 : n <= 16 ? 4 : 8;
                _bpp = 1;
                _rowbytes = (size_t(s.width) * _depth + 7) / 8;
                return true;
            }
            // a float image as 16 bits a channel, sRGB-encoded (image::convert's rules)
            _format = integer_of(s.format, true);
            switch (_format) {
                case pixel_format::gray8: _color = 0; _depth = 8; break;
                case pixel_format::gray_alpha8: _color = 4; _depth = 8; break;
                case pixel_format::rgb8: _color = 2; _depth = 8; break;
                case pixel_format::rgba8: _color = 6; _depth = 8; break;
                case pixel_format::gray16: _color = 0; _depth = 16; break;
                case pixel_format::gray_alpha16: _color = 4; _depth = 16; break;
                case pixel_format::rgb16: _color = 2; _depth = 16; break;
                case pixel_format::rgba16: _color = 6; _depth = 16; break;
                default: _color = 2; _depth = 8; break;   // cmyk8: truecolor
            }
            _bpp = (_color == 0 ? 1 : _color == 4 ? 2 : _color == 2 ? 3 : 4) * (_depth / 8);
            _rowbytes = size_t(s.width) * _bpp;
            return true;
        }

        // The zlib stream's end and its Adler-32, the last data chunk out
        bool _finish_data() noexcept(NothrowSink<Sink>) {
            _deflater->finish(_z);
            uint8_t adler[4];
            be32(adler, _adler.value());
            _z.insert(_z.end(), adler, adler + 4);
            return _data_chunk(_z.data(), _z.size());
        }

        // IDAT, or an APNG frame's fdAT: its sequence number first
        bool _data_chunk(const uint8_t* data, size_t n) noexcept(NothrowSink<Sink>) {
            if (!_sequence) {
                return _chunk("IDAT", data, n);
            }
            std::vector<uint8_t> body(n + 4);
            be32(body.data(), (*_sequence)++);
            sgcl::detail::copy_bytes(body.data() + 4, data, n);
            return _chunk("fdAT", body.data(), body.size());
        }

        static constexpr size_t IdatSize = 65536;
        static constexpr size_t OutputReserve = 262144;   // past the largest block the Deflater writes at once

        SGCL_INLINE_HOT static void be32(uint8_t* p, uint32_t v) noexcept {
            p[0] = uint8_t(v >> 24);
            p[1] = uint8_t(v >> 16);
            p[2] = uint8_t(v >> 8);
            p[3] = uint8_t(v);
        }

        SGCL_INLINE_HOT bool _put(const uint8_t* p, size_t n) noexcept(NothrowSink<Sink>) {
            return _sink.put(p, n);
        }

        bool _chunk(const char* type, const uint8_t* data, size_t n) noexcept(NothrowSink<Sink>) {
            uint8_t head[8];
            be32(head, uint32_t(n));
            std::memcpy(head + 4, type, 4);
            hash::crc32 c;
            c.update(span<const byte>(reinterpret_cast<const byte*>(head + 4), 4));
            if (n) {
                c.update(span<const byte>(reinterpret_cast<const byte*>(data), n));
            }
            uint8_t tail[4];
            be32(tail, c.value());
            return _put(head, 8) && (n == 0 || _put(data, n)) && _put(tail, 4);
        }

        // A filtered row (its filter byte first) through the zlib stream,
        // the full IDAT chunks it completes out
        bool _deflate(const uint8_t* filtered, size_t n) noexcept(NothrowSink<Sink>) {
            _adler.update(span<const byte>(reinterpret_cast<const byte*>(filtered), n));
            _deflater->write(filtered, n, _z);
            while (_z.size() >= IdatSize) {
                if (!_data_chunk(_z.data(), IdatSize)) {
                    return false;
                }
                _z.erase(_z.begin(), _z.begin() + IdatSize);
            }
            return true;
        }

        // The row with the filter of least score, into _best (its filter
        // byte at [0]); ties to the earlier filter, None first
        const uint8_t* _filter(const uint8_t* cur, const uint8_t* up) noexcept {

            const size_t n = _rowbytes;
            _best[0] = FilterNone;
            sgcl::detail::copy_bytes(_best + 1, cur, n);
            if (_level == 0) {
                return _best;
            }
            // the sum the heuristic minimizes (png_filter.h: score)
            uint64_t best = score(_best + 1, n);
            for (uint8_t f = FilterSub; f <= FilterPaeth; ++f) {
                _trial[0] = f;
                const uint64_t trial = filter_scored(f, cur, up, _trial + 1, n, _bpp);
                if (trial < best) {
                    best = trial;
                    std::swap(_best, _trial);
                }
            }
            return _best;
        }

        const image& _im;
        int _level;
        Sink& _sink;
        size_t _most;
        const PngPalette* _palette;
        uint32_t* _sequence = nullptr;
        bool _prepared = false;
        uint8_t _color = 6, _depth = 8;
        pixel_format _format = pixel_format::rgba8;
        unsigned _bpp = 1;
        size_t _rowbytes = 0;
        std::unique_ptr<uint8_t[]> _memory;
        uint8_t* _best = nullptr;
        uint8_t* _trial = nullptr;
        std::unique_ptr<compress::detail::Deflater> _deflater;
        std::vector<uint8_t> _z;
        hash::adler32 _adler;
    };
}
