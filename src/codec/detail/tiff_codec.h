//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoder and the encoder of
// sgcl/codec/tiff.h, which its source and the module's other sources
// instantiate
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/codec/tiff.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <src/codec/detail/icc.h>
#include <src/codec/detail/output.h>
#include <sgcl/codec/detail/pixels.h>
#include <src/codec/detail/tiff_codecs.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <set>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {

        // How a page is cut: strips or tiles of cw × chh, across × down of
        // them
        struct TiffLayout {
            bool tiled = false;
            uint32_t cw = 0, chh = 0;
            uint32_t across = 0, down = 0;
        };

        // The strips or tiles of a page that point at the same bytes (the
        // same offset and byte count; one page has one compression and one
        // JPEGTables): writers that deduplicate tiles (GDAL's sparse and
        // repeated tiles of a cloud-optimized GeoTIFF) point many at one.
        // Each such reference is decoded once and its bytes copied for the
        // others, and its bytes are charged to the reader's work once; a
        // strip of another size (a plane's last, shorter one) that points
        // at it is decoded again and charged again. The
        // references are found by sorting the page's (offset, count) pairs:
        // one allocation, O(n log n) whatever the offsets are (no table whose
        // buckets the input chooses), and nothing kept for a page without
        // repeats
        class TiffRepeats {
        public:
            // The page's `chunks` references: what decoding them walks
            // (`unique_bytes`, the bytes of each distinct reference once,
            // and `unique`, how many there are); false for a reference past
            // the `file` bytes, its offset in `bad` (checked here, before its
            // bytes are charged: such a strip is corrupt, not too large)
            SGCL_API bool build(const std::vector<uint64_t>& offsets, const std::vector<uint64_t>& counts, uint64_t chunks, uint64_t file, uint64_t& bad);

            // The slot of a reference that repeats, -1 for one that does not
            SGCL_INLINE_HOT ptrdiff_t find(uint64_t offset, uint64_t count) const noexcept {
                if (_keys.empty()) {
                    return -1;
                }
                const uint64_t k = _key(offset, count);
                auto it = std::lower_bound(_keys.begin(), _keys.end(), k);
                return it != _keys.end() && *it == k ? it - _keys.begin() : -1;
            }

            // A slot's decoded bytes kept aside (a strip or tile decoded
            // into a buffer), with the sides of a JPEG's frame
            std::vector<uint8_t>& saved(ptrdiff_t slot) noexcept {
                return _saved[size_t(slot)];
            }

            // A slot decoded in place (into the image): where and how many
            // bytes, SIZE_MAX before it is; for a JPEG frame kept in
            // saved(), its width and its height
            size_t& where(ptrdiff_t slot) noexcept {
                return _where[size_t(slot)];
            }

            size_t& size(ptrdiff_t slot) noexcept {
                return _size[size_t(slot)];
            }

            uint64_t unique = 0;
            uint64_t unique_bytes = 0;

        private:
            // offsets and counts are 32-bit fields
            static uint64_t _key(uint64_t offset, uint64_t count) noexcept {
                return (offset & 0xFFFFFFFFu) << 32 | (count & 0xFFFFFFFFu);
            }

            std::vector<uint64_t> _keys;               // the references of two or more chunks, sorted
            std::vector<std::vector<uint8_t>> _saved;  // their bytes, once decoded into a buffer
            std::vector<size_t> _where, _size;         // or where they were decoded in place
        };

        // The directory of a page (an IFD): what decoding needs of it
        struct TiffPage {
            uint32_t width = 0, height = 0;
            unsigned samples = 1;
            unsigned bits = 1;
            unsigned compression = 1;
            unsigned photometric = 1;
            unsigned planar = 1;
            unsigned predictor = 1;
            unsigned extra = 0;          // the first extra sample: 1 associated alpha, 2 unassociated, 0 none or unspecified
            unsigned sample_format = 1;
            unsigned fill_order = 1;
            unsigned orientation = 1;
            uint32_t rows_per_strip = 0xFFFFFFFFu;
            uint32_t tile_width = 0, tile_height = 0;
            // the entries of the arrays, read when the page is decoded and
            // only as far as the page needs them (0: none)
            uint64_t offsets_at = 0, counts_at = 0, colormap_at = 0, tables_at = 0;
            std::vector<uint64_t> offsets, counts;
            std::vector<uint16_t> colormap;
            std::vector<uint8_t> jpeg_tables;
            std::vector<uint8_t> icc;
            uint64_t next = 0;           // the next IFD's offset, 0 for none
        };

        // The TIFF reader (TIFF 6.0, Adobe's 1992 specification, with the
        // Deflate and JPEG of the technical notes) over the file in memory:
        // the header ("II" or "MM", 42), a chain of IFDs, each a page; per
        // page the strips or tiles, decompressed (none, PackBits, LZW,
        // Deflate both codes, JPEG through the module's decoder with
        // JPEGTables in front), the horizontal predictor undone, the
        // samples to pixels: bilevel and gray of 1, 2, 4, 8 and 16 bits
        // (WhiteIsZero inverted), palette, RGB and CMYK of 8 and 16, an
        // extra sample as alpha (associated alpha divided out), chunky or
        // planar. Floating point samples, old JPEG (6), CCITT, LAB and
        // uncompressed YCbCr are unsupported. The orientation tag and the
        // ICC profile come with the image.
        class TiffReader {
        public:
            TiffReader(span<const byte> data, const decode_options& o) noexcept
            : _p(reinterpret_cast<const uint8_t*>(data.data())), _n(data.size()), _o(o),
              _walk(_saturated_add(uint64_t(data.size()), uint64_t(data.size()))),
              _icc_left(_saturated_add(uint64_t(o.limits.max_metadata), uint64_t(data.size()))) {
            }

            // The header: false with the error
            SGCL_API bool start() noexcept;

            // Whether a page follows
            SGCL_INLINE_HOT bool more() const noexcept {
                return _next != 0;
            }

            // The next page's image: false with the error. With `total`
            // (decode_all's sum of the pages so far), the page counted
            // against limits.max_total_pixels (never less than max_pixels)
            // before anything is allocated for it: too_large at its IFD past
            // it
            SGCL_API expected<image, error> next(uint64_t* total = nullptr) noexcept;

            SGCL_INLINE_HOT const error& failure() const noexcept {
                return _err;
            }

        private:
            bool _fail(errc code, uint64_t at, const char* what) noexcept {
                _err = error(code, at, string(what));
                return false;
            }

            SGCL_INLINE_HOT unsigned _u16(uint64_t at) const noexcept {
                return _le ? unsigned(_p[at]) | unsigned(_p[at + 1]) << 8 : unsigned(_p[at]) << 8 | _p[at + 1];
            }

            SGCL_INLINE_HOT uint32_t _u32(uint64_t at) const noexcept {
                return _le ? uint32_t(_u16(at)) | uint32_t(_u16(at + 2)) << 16 : uint32_t(_u16(at)) << 16 | _u16(at + 2);
            }

            static constexpr uint64_t _saturated_add(uint64_t a, uint64_t b) noexcept {
                uint64_t r;
                return sgcl::detail::checked_add(a, b, r) ? r : UINT64_MAX;
            }

            static constexpr uint64_t _saturated_mul(uint64_t a, uint64_t b) noexcept {
                uint64_t r;
                return sgcl::detail::checked_mul(a, b, r) ? r : UINT64_MAX;
            }

            // A field's first `want` values as numbers (BYTE, SHORT, LONG;
            // the first of RATIONALs' numerators otherwise ignored): fewer
            // when the field holds fewer, none for an unknown type or no
            // entry (0); false when the field lies outside the data. The
            // whole field is checked, in constant time; only the values
            // wanted are read
            SGCL_API bool _values(uint64_t entry, std::vector<uint64_t>& out, uint64_t want) noexcept;

            // A field of bytes (BYTE or UNDEFINED): where they lie and how
            // many; false for another type (the field skipped) and, with
            // ok false, for bytes outside the data
            SGCL_API bool _bytes(uint64_t entry, uint64_t& at, uint64_t& n, bool& ok) noexcept;

            // Work of a page charged to the reader: the bytes of strips and
            // tiles walked, the tables put in front of each JPEG strip and the
            // values of the arrays read, at most twice the file and the bytes
            // of the pages decoded, however the strips of the pages point at
            // the same bytes (decode_all reads every page of the chain)
            SGCL_API bool _charge(uint64_t walked, uint64_t decoded) noexcept;

            // The page's offsets and counts: `chunks` of each, no more read
            bool _chunk_arrays(TiffPage& pg, uint64_t chunks) noexcept {
                return _values(pg.offsets_at, pg.offsets, chunks) && _values(pg.counts_at, pg.counts, chunks);
            }

            // What reading the page's chunks walks: the values of both
            // arrays, and each distinct reference's bytes once with `extra`
            // bytes put in front of it (a reference repeated is decoded
            // once: TiffRepeats)
            static uint64_t _walked(const TiffRepeats& r, uint64_t chunks, uint64_t extra) noexcept {
                return _saturated_add(_saturated_mul(chunks, 16), _saturated_add(_saturated_mul(r.unique, extra), r.unique_bytes));
            }

            // The most bytes `n` bytes of a strip in the page's compression
            // can decode to: none 1:1; PackBits 128 bytes a two-byte run;
            // LZW m codes of 9 bits at least, the k-th code's string at
            // most k bytes long (each entry is the string before it and one
            // byte, a clear code starting over) and 4096 at the most: m(m +
            // 1) / 2 up to 4096 codes, 4096 a code past them; Deflate 258
            // bytes a length and distance code pair of two bits at least
            // (1032:1). 0 for a compression the module does not read
            SGCL_API static uint64_t _most_decoded(unsigned compression, uint64_t n) noexcept;

            // The page's strips or tiles can hold its samples (DESIGN 560's
            // rule a, 561 (3)): each must decode to its rows in full, so
            // the bytes its count can decode to, at most its rows, summed
            // over the chunks (a reference repeated decodes again, as the
            // file says) and 64 KiB of slack, reach the samples of the page
            // before its image or its page buffer is made; unexpected_end
            // otherwise, with nothing allocated (a 1-byte strip claiming
            // 4000 × 4000 made 16 MB). Checked once a page, over the arrays
            // already read
            SGCL_API bool _holdable(const TiffPage& pg, uint64_t chunks, uint32_t down, uint32_t across, size_t chunk_row, uint32_t chh, bool tiled) noexcept;

            // The bit of a tag the reader reads (its place in the list), -1
            // for a tag it skips
            static constexpr int _tag_bit(unsigned tag) noexcept {
                constexpr uint16_t read[] = {256, 257, 258, 259, 262, 266, 273, 274, 277, 278, 279,
                                             284, 317, 320, 322, 323, 324, 325, 338, 339, 347};
                for (int i = 0; i < int(std::size(read)); ++i) {
                    if (read[i] == tag) {
                        return i;
                    }
                }
                return tag == 34675 ? int(std::size(read)) : -1;
            }

            SGCL_API bool _ifd(uint64_t at, TiffPage& pg) noexcept;

            // A strip's or tile's bytes decompressed into out (cap bytes
            // wanted): false with the error
            SGCL_API bool _chunk(const TiffPage& pg, size_t index, uint8_t* out, size_t cap) noexcept;

            // A zlib stream (Deflate, 8 and 32946) inflated straight into
            // out, its first cap bytes, a stream that holds more taken as
            // its rows (libtiff does): no vector of its own grown by
            // doubling and copied (memory survey E2: 5.3 times the image)
            SGCL_API bool _inflate_into(const uint8_t* in, size_t n, uint8_t* out, size_t cap, uint64_t off) noexcept;

            SGCL_INLINE_HOT static constexpr uint64_t round16(uint64_t v) noexcept {
                return (v + 15) & ~uint64_t(15);
            }

            // The chunks of a page: strips of rows_per_strip rows (the page
            // whole when it is 0 or past the height) or tiles, and how many
            // there are across and down (counted in 64 bits: a side near
            // 2^32 does not wrap to no chunk at all). A tile's sides are
            // multiples of 16 (TIFF 6.0, section 15), and a tile is no larger
            // than its page with the sides rounded up to 16, or than 4096 ×
            // 4096 pixels when that is more (the overviews of a
            // cloud-optimized GeoTIFF keep the tiles of the full image, up to
            // 4096 a side): its buffer, and so a few bytes of fields, cannot
            // ask for more than that (tiles of 2^20 × 2^20 asked for 4 TB).
            // The tiles together cover at most eight times the page, or one
            // tile of 4096 × 4096 or limits.max_pixels when that is more
            // (too_large past it: what a file may make the decoder decode):
            // tiles of 16 × 2^20 laid across a page of 65536 × 1 were each
            // within the bound above and 4096 of them decoded 2^36 pixels for
            // a page of 2^16, while thin pages under tiles a few times their
            // height (overviews of long images) stay inside it
            SGCL_API optional<error> _layout(const TiffPage& pg, TiffLayout& l) const noexcept;

            SGCL_API expected<image, error> _page(TiffPage& pg) noexcept;

            // The horizontal predictor (13): each sample the difference from
            // the one of its channel to the left, 8 and 16 bits
            SGCL_API void _unpredict(uint8_t* buf, size_t row_bytes, uint32_t rows, uint32_t width, unsigned per, unsigned bits) const noexcept;

            SGCL_API void _metadata(image& out, const TiffPage& pg) noexcept;

            // A page of JPEG (7): each strip or tile a JPEG stream after the
            // tables of JPEGTables (their SOI and EOI dropped), decoded by
            // the module's JPEG decoder and put in its place
            SGCL_API expected<image, error> _jpeg_page(TiffPage& pg) noexcept;

            const uint8_t* _p;
            size_t _n;
            const decode_options& _o;
            bool _le = true;
            uint64_t _next = 0;
            std::unique_ptr<compress::detail::InflateState> _inflate;   // the Deflate strips' decoder, made at the first
            unsigned _pages = 0;
            std::set<uint64_t> _visited;   // the IFDs read: a chain that loops is refused
            uint64_t _walk;                // what strips, tiles and arrays may still cost (_charge)
            uint64_t _icc_left;            // the bytes of ICC profiles the pages may still keep
            error _err;
        };

        // The most bytes a TIFF file holds: its offsets are 32 bits
        inline constexpr uint64_t TiffFileMax = 0xFFFFFFFFu;

        // The TIFF writer: one page or several, little-endian, chunky,
        // strips of about 64 KB; gray (BlackIsZero), gray with alpha, RGB,
        // RGBA (unassociated alpha) at 8 or 16 bits, CMYK at 8; the
        // compression asked (LZW and Deflate with the horizontal
        // predictor); the orientation and the ICC profile of each image;
        // 72 pixels an inch (XResolution, YResolution, ResolutionUnit: the
        // fields TIFF 6.0 requires of a baseline image). most: the largest
        // file, TiffFileMax but in the tests; every part (strip, table,
        // profile, IFD) checked against it before it is appended, the file
        // refused (invalid_argument) where one would pass it
        template<class Sink>
        bool tiff_encode(span<const image> pages, const TiffOptions& o, Sink& sink, uint64_t most = TiffFileMax) noexcept(NothrowSink<Sink>) {
            if (pages.size() == 0) {
                sink.failure = error(errc::invalid_argument, 0, "tiff: no page");
                return false;
            }
            if (o.compression != TiffCompression::none && o.compression != TiffCompression::lzw && o.compression != TiffCompression::deflate) {
                sink.failure = error(errc::invalid_argument, 0, "tiff: options.compression outside the list");
                return false;
            }
            std::vector<uint8_t> file = {'I', 'I', 42, 0, 0, 0, 0, 0};
            auto put16 = [](std::vector<uint8_t>& b, uint32_t v) {
                b.push_back(uint8_t(v));
                b.push_back(uint8_t(v >> 8));
            };
            auto put32 = [&](std::vector<uint8_t>& b, uint32_t v) {
                put16(b, v & 0xffff);
                put16(b, v >> 16);
            };
            auto set32 = [](std::vector<uint8_t>& b, size_t at, uint32_t v) {
                for (int k = 0; k < 4; ++k) {
                    b[at + size_t(k)] = uint8_t(v >> (8 * k));
                }
            };
            size_t link = 4;   // where the offset of the next IFD goes
            // whether n more bytes (and a byte of padding) keep the file
            // within `most`; when not, the refusal
            auto room = [&](uint64_t n) {
                if (uint64_t(file.size()) + 1 + n > most) {
                    sink.failure = error(errc::invalid_argument, 0, "tiff: a file past 4 GB, more than TIFF's offsets hold");
                    return false;
                }
                return true;
            };
            for (const image& im : pages) {
                const auto& s = ImageAccess::state(im);
                // a float image as 16 bits a channel, sRGB-encoded (image::convert's rules)
                const ConvertRow from_float = floating(s.format) ? converter(s.format, integer_of(s.format, true)) : nullptr;
                pixel_format target = integer_of(s.format, true);
                unsigned photometric = 1, samples = 1, bits = wide(target) ? 16 : 8, extra = 0;
                switch (target) {
                    case pixel_format::gray8: case pixel_format::gray16: break;
                    case pixel_format::gray_alpha8: case pixel_format::gray_alpha16: samples = 2; extra = 2; break;
                    case pixel_format::rgb8: case pixel_format::rgb16: photometric = 2; samples = 3; break;
                    case pixel_format::rgba8: case pixel_format::rgba16: photometric = 2; samples = 4; extra = 2; break;
                    default: photometric = 5; samples = 4; bits = 8; target = pixel_format::cmyk8; break;
                }
                const uint32_t w = s.width, h = s.height;
                const size_t row = size_t(w) * samples * (bits / 8);
                const uint32_t rows_per_strip = uint32_t(std::max<size_t>(1, std::min<size_t>(h, 65536 / std::max<size_t>(row, 1))));
                const uint32_t strips = (h + rows_per_strip - 1) / rows_per_strip;
                std::vector<uint32_t> offsets, counts;
                std::vector<uint8_t> chunk, raw(row * rows_per_strip), deep(from_float ? row : 0);
                const uint8_t* pixels = reinterpret_cast<const uint8_t*>(s.pixels.data());
                for (uint32_t k = 0; k < strips; ++k) {
                    const uint32_t y0 = k * rows_per_strip, rows = std::min(rows_per_strip, h - y0);
                    for (uint32_t r = 0; r < rows; ++r) {
                        const uint8_t* src = pixels + size_t(y0 + r) * s.stride;
                        if (from_float) {
                            from_float(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(deep.data()), w);
                            src = deep.data();
                        }
                        uint8_t* d = raw.data() + size_t(r) * row;
                        if (bits == 16) {
                            for (size_t i = 0; i < row; i += 2) {
                                uint16_t v;
                                std::memcpy(&v, src + i, 2);
                                d[i] = uint8_t(v);
                                d[i + 1] = uint8_t(v >> 8);
                            }
                        } else {
                            sgcl::detail::copy_bytes(d, src, row);
                        }
                        if (o.compression != TiffCompression::none) {
                            // the horizontal predictor, from the right
                            if (bits == 8) {
                                for (size_t i = row; i-- > samples;) {
                                    d[i] = uint8_t(d[i] - d[i - samples]);
                                }
                            } else {
                                for (size_t i = row / 2; i-- > samples;) {
                                    const unsigned v = (unsigned(d[2 * i]) | unsigned(d[2 * i + 1]) << 8) - (unsigned(d[2 * (i - samples)]) | unsigned(d[2 * (i - samples) + 1]) << 8);
                                    d[2 * i] = uint8_t(v);
                                    d[2 * i + 1] = uint8_t(v >> 8);
                                }
                            }
                        }
                    }
                    chunk.clear();
                    const size_t n = row * rows;
                    if (o.compression == TiffCompression::lzw) {
                        tiff_codec::LzwWriter lzw;
                        lzw.write(raw.data(), n, chunk);
                        lzw.finish(chunk);
                    } else if (o.compression == TiffCompression::deflate) {
                        auto z = compress::zlib::compress(span<const byte>(reinterpret_cast<const byte*>(raw.data()), n));
                        const auto* b = reinterpret_cast<const uint8_t*>(z.data());
                        chunk.assign(b, b + z.size());
                    } else {
                        chunk.assign(raw.data(), raw.data() + n);
                    }
                    if (!room(chunk.size())) {
                        return false;
                    }
                    if (file.size() & 1) {
                        file.push_back(0);
                    }
                    offsets.push_back(uint32_t(file.size()));
                    counts.push_back(uint32_t(chunk.size()));
                    file.insert(file.end(), chunk.begin(), chunk.end());
                }
                // what follows the strips (the tables, the resolution, the
                // profile, the IFD), checked whole before any of it is
                // appended: each part padded to an even offset
                // the profile only where its color space is the pixels'
                const bool icc = !s.icc.empty() && s.icc.size() <= 0x7FFFFFFF &&
                                 icc_fits(s.icc.data(), s.icc.size(), photometric == 1 ? IccModel::gray : photometric == 2 ? IccModel::rgb : IccModel::cmyk);
                const unsigned entries = 14 + (o.compression != TiffCompression::none) + (extra != 0) + icc;
                uint64_t tail = 8 + 1;   // the resolution's 72/1
                if (samples > 2) {
                    tail += 2 * samples + 1;
                }
                if (strips > 1) {
                    tail += 2 * (4 * uint64_t(strips) + 1);
                }
                if (icc) {
                    tail += s.icc.size() + 1;
                }
                tail += 2 + 12 * uint64_t(entries) + 4;
                if (!room(tail)) {
                    return false;
                }
                // the values that do not fit an entry, then the IFD
                auto out_of_line = [&](const std::vector<uint8_t>& bytes) {
                    if (file.size() & 1) {
                        file.push_back(0);
                    }
                    const uint32_t at = uint32_t(file.size());
                    file.insert(file.end(), bytes.begin(), bytes.end());
                    return at;
                };
                std::vector<uint8_t> tmp;
                uint32_t bits_at = 0;
                if (samples > 2) {
                    tmp.clear();
                    for (unsigned i = 0; i < samples; ++i) {
                        put16(tmp, bits);
                    }
                    bits_at = out_of_line(tmp);
                }
                tmp.clear();
                for (uint32_t v : offsets) {
                    put32(tmp, v);
                }
                const uint32_t offsets_at = strips > 1 ? out_of_line(tmp) : offsets[0];
                tmp.clear();
                for (uint32_t v : counts) {
                    put32(tmp, v);
                }
                const uint32_t counts_at = strips > 1 ? out_of_line(tmp) : counts[0];
                tmp.clear();
                put32(tmp, 72);
                put32(tmp, 1);
                const uint32_t resolution_at = out_of_line(tmp);   // 72/1, of X and Y both
                uint32_t icc_at = 0;
                if (icc) {
                    const auto* b = reinterpret_cast<const uint8_t*>(s.icc.data());
                    icc_at = out_of_line(std::vector<uint8_t>(b, b + s.icc.size()));
                }
                if (file.size() & 1) {
                    file.push_back(0);
                }
                const uint32_t ifd = uint32_t(file.size());
                set32(file, link, ifd);
                struct Entry {
                    uint16_t tag, type;
                    uint32_t count, value;
                };
                std::vector<Entry> e;
                e.push_back({256, 4, 1, w});
                e.push_back({257, 4, 1, h});
                e.push_back({258, 3, samples, samples > 2 ? bits_at : (samples == 2 ? (bits | bits << 16) : bits)});
                e.push_back({259, 3, 1, o.compression == TiffCompression::lzw ? 5u : o.compression == TiffCompression::deflate ? 8u : 1u});
                e.push_back({262, 3, 1, photometric});
                e.push_back({273, 4, strips, offsets_at});
                e.push_back({274, 3, 1, s.orientation});
                e.push_back({277, 3, 1, samples});
                e.push_back({278, 4, 1, rows_per_strip});
                e.push_back({279, 4, strips, counts_at});
                e.push_back({282, 5, 1, resolution_at});
                e.push_back({283, 5, 1, resolution_at});
                e.push_back({284, 3, 1, 1});
                e.push_back({296, 3, 1, 2});   // inches
                if (o.compression != TiffCompression::none) {
                    e.push_back({317, 3, 1, 2});
                }
                if (extra) {
                    e.push_back({338, 3, 1, extra});
                }
                if (icc) {
                    e.push_back({34675, 7, uint32_t(s.icc.size()), icc_at});
                }
                put16(file, uint32_t(e.size()));   // e.size() == entries
                for (const Entry& x : e) {
                    put16(file, x.tag);
                    put16(file, x.type);
                    put32(file, x.count);
                    if (x.type == 3 && x.count == 1) {
                        put16(file, x.value);
                        put16(file, 0);
                    } else {
                        put32(file, x.value);
                    }
                }
                link = file.size();
                put32(file, 0);
                (void)target;
            }
            return sink.put(file.data(), file.size());
        }
    }
}
