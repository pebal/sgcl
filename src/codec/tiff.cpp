//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/tiff.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/jpeg.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/codec/tiff.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/adler32.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <src/codec/detail/tiff_codec.h>
#include <src/codec/detail/tiff_codecs.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        bool TiffRepeats::build(const std::vector<uint64_t>& offsets, const std::vector<uint64_t>& counts, uint64_t chunks, uint64_t file, uint64_t& bad) {
            std::vector<uint64_t> all(static_cast<size_t>(chunks));
            for (size_t i = 0; i < all.size(); ++i) {
                all[i] = _key(offsets[i], counts[i]);
            }
            std::sort(all.begin(), all.end());
            for (size_t i = 0; i < all.size();) {
                size_t j = i + 1;
                while (j < all.size() && all[j] == all[i]) {
                    ++j;
                }
                const uint64_t offset = all[i] >> 32, count = all[i] & 0xFFFFFFFFu;
                if (offset > file || count > file - offset) {
                    bad = offset;
                    return false;
                }
                ++unique;
                unique_bytes += count;
                if (j - i > 1) {
                    _keys.push_back(all[i]);
                }
                i = j;
            }
            _saved.resize(_keys.size());
            _where.assign(_keys.size(), SIZE_MAX);
            _size.assign(_keys.size(), 0);
            return true;
        }

        bool TiffReader::start() noexcept {
            if (_n < 8) {
                return _fail(errc::unexpected_end, _n, "tiff: the data ends in the header");
            }
            if (_p[0] == 'I' && _p[1] == 'I') {
                _le = true;
            } else if (_p[0] == 'M' && _p[1] == 'M') {
                _le = false;
            } else {
                return _fail(errc::corrupt, 0, "tiff: not a TIFF byte order");
            }
            const unsigned magic = _u16(2);
            if (magic == 43) {
                return _fail(errc::unsupported, 2, "tiff: BigTIFF");
            }
            if (magic != 42) {
                return _fail(errc::corrupt, 2, "tiff: not TIFF's 42");
            }
            _next = _u32(4);
            return true;
        }

        auto TiffReader::next(uint64_t* total) noexcept -> expected<image, error> {
            const uint64_t at = _next;
            TiffPage pg;
            if (!_ifd(at, pg)) {
                return unexpected(_err);
            }
            _next = pg.next;
            if (total && pg.width && pg.height) {
                // a tiled page counts the pixels its tiles cover, which
                // its decoding walks: up to max(8 x page, 4096^2,
                // max_pixels) whatever the page's size (65 536 pages of
                // 1 x 1 under one 4096 x 4096 tile were 65 536 pixels
                // counted for 2^40 decoded)
                uint64_t count = uint64_t(pg.width) * pg.height;
                TiffLayout lay;
                if (!_layout(pg, lay) && lay.tiled) {
                    count = std::max(count, _saturated_mul(uint64_t(lay.across) * lay.down, uint64_t(lay.cw) * lay.chh));
                }
                if (auto e = check_total(*total, count, _o.limits, at,
                                          "tiff: pages of more pixels together than limits.max_total_pixels")) {
                    return unexpected(*e);
                }
            }
            return _page(pg);
        }

        bool TiffReader::_values(uint64_t entry, std::vector<uint64_t>& out, uint64_t want) noexcept {
            out.clear();
            if (entry == 0) {
                return true;
            }
            const unsigned type = _u16(entry + 2);
            const uint64_t count = _u32(entry + 4);
            static constexpr unsigned sizes[19] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4, 0, 0, 8, 8, 8};
            const unsigned size = type < 19 ? sizes[type] : 0;
            if (size == 0) {
                return true;   // an unknown type: no values
            }
            const uint64_t bytes = count * size;   // count < 2^32, size <= 8
            const uint64_t at = bytes <= 4 ? entry + 8 : _u32(entry + 8);
            if (at + bytes > _n) {
                return _fail(errc::corrupt, entry, "tiff: a field's values outside the file");
            }
            const uint64_t n = std::min(count, want);
            out.resize(size_t(n));
            for (uint64_t i = 0; i < n; ++i) {
                switch (type) {
                    case 1: case 2: case 6: case 7: out[i] = _p[at + i]; break;
                    case 3: case 8: out[i] = _u16(at + 2 * i); break;
                    case 4: case 9: case 13: out[i] = _u32(at + 4 * i); break;
                    default: out[i] = _u32(at + size * i); break;
                }
            }
            return true;
        }

        bool TiffReader::_bytes(uint64_t entry, uint64_t& at, uint64_t& n, bool& ok) noexcept {
            ok = true;
            const unsigned type = _u16(entry + 2);
            if (type != 7 && type != 1) {
                return false;
            }
            n = _u32(entry + 4);
            at = n <= 4 ? entry + 8 : _u32(entry + 8);
            if (at + n > _n) {
                ok = _fail(errc::corrupt, entry, "tiff: a field's values outside the file");
                return false;
            }
            return true;
        }

        bool TiffReader::_charge(uint64_t walked, uint64_t decoded) noexcept {
            _walk = _saturated_add(_walk, decoded);
            if (walked > _walk) {
                return _fail(errc::too_large, 0, "tiff: strips or tiles that point at the same bytes past twice the file and the pages");
            }
            _walk -= walked;
            return true;
        }

        uint64_t TiffReader::_most_decoded(unsigned compression, uint64_t n) noexcept {
            switch (compression) {
                case 1: return n;
                case 32773: return _saturated_mul(n / 2 + 1, 128);
                case 5: {
                    const uint64_t m = _saturated_mul(n, 8) / 9 + 1;
                    return m <= 4096 ? m * (m + 1) / 2 : _saturated_add(4096 * 4097 / 2, _saturated_mul(m - 4096, 4096));
                }
                case 8:
                case 32946: return _saturated_add(_saturated_mul(n, 1032), 516);
                default: return 0;
            }
        }

        bool TiffReader::_holdable(const TiffPage& pg, uint64_t chunks, uint32_t down, uint32_t across, size_t chunk_row, uint32_t chh, bool tiled) noexcept {
            if (_most_decoded(pg.compression, 1) == 0) {
                return _fail(errc::unsupported, 0, "tiff: a compression the module does not read");
            }
            uint64_t need = 0, held = 0;
            for (uint64_t i = 0; i < chunks; ++i) {
                const uint32_t cy = uint32_t((i / across) % down);
                const uint32_t rows = tiled ? chh : std::min(chh, pg.height - cy * chh);
                const uint64_t bytes = _saturated_mul(chunk_row, rows);
                need = _saturated_add(need, bytes);
                held = _saturated_add(held, std::min(bytes, _most_decoded(pg.compression, pg.counts[size_t(i)])));
            }
            if (_saturated_add(held, 65536) < need) {
                return _fail(errc::unexpected_end, _n, "tiff: strips or tiles too short for the page's samples");
            }
            return true;
        }

        bool TiffReader::_ifd(uint64_t at, TiffPage& pg) noexcept {
            if (++_pages > 65536 || at < 8 || at + 2 > _n) {
                return _fail(errc::corrupt, at, "tiff: an IFD outside the file, or a chain of IFDs past 65536");
            }
            if (!_visited.insert(at).second) {
                return _fail(errc::corrupt, at, "tiff: a chain of IFDs that loops");
            }
            const unsigned count = _u16(at);
            if (at + 2 + uint64_t(count) * 12 + 4 > _n) {
                return _fail(errc::unexpected_end, _n, "tiff: the data ends in an IFD");
            }
            std::vector<uint64_t> v;
            // Only the tags read are looked at, each once: a tag repeated
            // keeps its first entry (libtiff ignores the later duplicates
            // too). A field of one value has its first value read, an
            // array (offsets, counts, the color map, JPEG's tables) only
            // its entry, read when the page is decoded and only as far as
            // the page needs: the work of an IFD is constant whatever its
            // entries hold (65535 entries each of the whole file's bytes
            // were 65535 times the file, and a chain of small IFDs each
            // with an array of the file as many times the file)
            uint32_t seen = 0;
            for (unsigned i = 0; i < count; ++i) {
                const uint64_t e = at + 2 + uint64_t(i) * 12;
                const unsigned tag = _u16(e);
                const int bit = _tag_bit(tag);
                if (bit < 0 || (seen >> bit & 1)) {
                    continue;
                }
                seen |= uint32_t(1) << bit;
                const bool array = tag == 273 || tag == 279 || tag == 320 || tag == 324 || tag == 325 || tag == 347 || tag == 34675;
                if (!array && !_values(e, v, 1)) {
                    return false;
                }
                const uint64_t first = v.empty() ? 0 : v[0];
                switch (tag) {
                    case 256: pg.width = uint32_t(first); break;
                    case 257: pg.height = uint32_t(first); break;
                    case 258: pg.bits = unsigned(first); break;   // every sample the same: the first
                    case 259: pg.compression = unsigned(first); break;
                    case 262: pg.photometric = unsigned(first); break;
                    case 266: pg.fill_order = unsigned(first); break;
                    case 273: case 324: pg.offsets_at = e; break;
                    case 274: pg.orientation = unsigned(first); break;
                    case 277: pg.samples = unsigned(first); break;
                    case 278: pg.rows_per_strip = uint32_t(first); break;
                    case 279: case 325: pg.counts_at = e; break;
                    case 284: pg.planar = unsigned(first); break;
                    case 317: pg.predictor = unsigned(first); break;
                    case 320: pg.colormap_at = e; break;
                    case 322: pg.tile_width = uint32_t(first); break;
                    case 323: pg.tile_height = uint32_t(first); break;
                    case 338: pg.extra = unsigned(first); break;
                    case 339: pg.sample_format = unsigned(first); break;
                    case 347: {
                        // JPEG's tables: copied by a JPEG page, checked here
                        uint64_t src, n;
                        bool ok;
                        if (_bytes(e, src, n, ok)) {
                            pg.tables_at = e;
                        } else if (!ok) {
                            return false;
                        }
                        break;
                    }
                    case 34675: {
                        // the ICC profile: at most max_metadata bytes, and
                        // the profiles of all the pages a reader keeps at
                        // most max_metadata and the file's size together
                        // (decode_all of small pages that all point at
                        // one large profile kept it once a page); past
                        // either the profile is left out, as before
                        uint64_t src, n;
                        bool ok;
                        if (!_bytes(e, src, n, ok)) {
                            if (!ok) {
                                return false;
                            }
                            break;
                        }
                        if (!_o.metadata || n > _o.limits.max_metadata || n > _icc_left) {
                            break;
                        }
                        _icc_left -= n;
                        pg.icc.assign(_p + src, _p + src + n);
                        break;
                    }
                    default: break;
                }
            }
            pg.next = _u32(at + 2 + uint64_t(count) * 12);
            return true;
        }

        bool TiffReader::_chunk(const TiffPage& pg, size_t index, uint8_t* out, size_t cap) noexcept {
            const uint64_t off = pg.offsets[index], cnt = pg.counts[index];
            if (off > _n || cnt > _n - off) {
                return _fail(errc::corrupt, off, "tiff: a strip or tile outside the file");
            }
            const uint8_t* in = _p + off;
            switch (pg.compression) {
                case 1: {
                    if (cnt < cap) {
                        return _fail(errc::unexpected_end, off, "tiff: an uncompressed strip shorter than its rows");
                    }
                    sgcl::detail::copy_bytes(out, in, cap);
                    return true;
                }
                case 32773:
                    if (tiff_codec::unpackbits(in, size_t(cnt), out, cap) < cap) {
                        return _fail(errc::unexpected_end, off, "tiff: a PackBits strip shorter than its rows");
                    }
                    return true;
                case 5: {
                    bool ok;
                    const size_t got = tiff_codec::unlzw(in, size_t(cnt), out, cap, ok);
                    if (!ok) {
                        return _fail(errc::corrupt, off, "tiff: an LZW code past the table");
                    }
                    if (got < cap) {
                        return _fail(errc::unexpected_end, off, "tiff: an LZW strip shorter than its rows");
                    }
                    return true;
                }
                case 8:
                case 32946:
                    return _inflate_into(in, size_t(cnt), out, cap, off);
                default:
                    return _fail(errc::unsupported, off, "tiff: a compression the module does not read");
            }
        }

        bool TiffReader::_inflate_into(const uint8_t* in, size_t n, uint8_t* out, size_t cap, uint64_t off) noexcept {
            // the zlib header (RFC 1950): Deflate, a window of 32 KB at
            // most, its check, no preset dictionary
            if (n < 2 || (in[0] & 15) != 8 || (in[0] >> 4) > 7 || (unsigned(in[0]) * 256 + in[1]) % 31 != 0 || (in[1] & 0x20)) {
                return _fail(errc::corrupt, off, "tiff: a Deflate strip that does not inflate");
            }
            if (!_inflate) {
                _inflate = std::make_unique<compress::detail::InflateState>();
            }
            _inflate->reset();
            const uint8_t* p = in + 2;
            const uint8_t* const end = in + n;
            size_t pos = 0;
            const auto st = compress::detail::inflate(*_inflate, p, end, out, pos, cap);
            if (st == compress::detail::InflateStatus::need_room && pos == cap) {
                return true;   // more than its rows: the rows taken (libtiff does)
            }
            if (st != compress::detail::InflateStatus::done) {
                return _fail(errc::corrupt, off, "tiff: a Deflate strip that does not inflate");
            }
            if (pos < cap) {
                return _fail(errc::unexpected_end, off, "tiff: a Deflate strip shorter than its rows");
            }
            // the stream whole: its Adler-32 as zlib::decompress checked it
            hash::adler32 a;
            a.update(span<const byte>(reinterpret_cast<const byte*>(out), cap));
            if (end - p < 4 || (uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]) != a.value()) {
                return _fail(errc::corrupt, off, "tiff: a Deflate strip that does not inflate");
            }
            return true;
        }

        auto TiffReader::_layout(const TiffPage& pg, TiffLayout& l) const noexcept -> optional<error> {
            l.tiled = pg.tile_width && pg.tile_height;
            l.cw = l.tiled ? pg.tile_width : pg.width;
            l.chh = l.tiled ? pg.tile_height : std::min(pg.rows_per_strip ? pg.rows_per_strip : pg.height, pg.height);
            l.across = uint32_t((uint64_t(pg.width) + l.cw - 1) / l.cw);
            l.down = uint32_t((uint64_t(pg.height) + l.chh - 1) / l.chh);
            if (l.tiled) {
                if (pg.tile_width % 16 || pg.tile_height % 16) {
                    return error(errc::corrupt, 0, "tiff: a tile's side not a multiple of 16");
                }
                const uint64_t page = _saturated_mul(round16(pg.width), round16(pg.height));
                const uint64_t tile = uint64_t(l.cw) * l.chh;
                if (tile > std::max<uint64_t>(page, uint64_t(1) << 24)) {
                    return error(errc::corrupt, 0, "tiff: a tile of more pixels than its page");
                }
                if (_saturated_mul(uint64_t(l.across) * l.down, tile) > std::max({_saturated_mul(page, 8), uint64_t(1) << 24, _o.limits.max_pixels})) {
                    return error(errc::too_large, 0, "tiff: tiles that cover more than eight times their page, 4096 x 4096 and limits.max_pixels");
                }
            }
            return nullopt;
        }

        auto TiffReader::_page(TiffPage& pg) noexcept -> expected<image, error> {
            if (pg.width == 0 || pg.height == 0) {
                return unexpected(error(errc::corrupt, 0, "tiff: a page of zero pixels"));
            }
            if (auto e = check_size(pg.width, pg.height, _o.limits, 0)) {
                return unexpected(*e);
            }
            if (pg.sample_format != 1 && pg.sample_format != 4) {
                return unexpected(error(errc::unsupported, 0, "tiff: samples other than unsigned integers"));
            }
            const unsigned ph = pg.photometric;
            const unsigned color = ph == 2 ? 3 : ph == 5 ? 4 : 1;   // the color samples
            if (ph > 6 || ph == 4 || (ph == 6 && pg.compression != 7)) {
                return unexpected(error(errc::unsupported, 0, "tiff: a photometric interpretation the module does not read"));
            }
            if (pg.compression == 7) {
                return _jpeg_page(pg);
            }
            const unsigned bits = pg.bits;
            const bool ok_bits = (ph <= 1 || ph == 3) ? (bits == 1 || bits == 2 || bits == 4 || bits == 8 || bits == 16) : (bits == 8 || bits == 16);
            if (!ok_bits || pg.samples < color || pg.samples > color + 1 + 2 || (ph == 3 && pg.samples != 1)) {
                return unexpected(error(errc::unsupported, 0, "tiff: samples of a depth or count the module does not read"));
            }
            if (pg.predictor != 1 && pg.predictor != 2) {
                return unexpected(error(errc::unsupported, 0, "tiff: a predictor other than none or horizontal"));
            }
            if (pg.predictor == 2 && bits < 8) {
                // as libtiff: horizontal differencing is of samples of 8
                // bits and more; read without it the image would be wrong
                return unexpected(error(errc::unsupported, 0, "tiff: the horizontal predictor over samples under 8 bits"));
            }
            uint64_t walked = 0;   // the work of the page charged to the reader (_charge)
            if (ph == 3) {
                // the color map: 3 · 2^bits values, no more read
                std::vector<uint64_t> v;
                if (!_values(pg.colormap_at, v, uint64_t(3) << bits)) {
                    return unexpected(_err);
                }
                pg.colormap.assign(v.begin(), v.end());
                walked += v.size();
            }
            if (ph == 3 && pg.colormap.size() < 3u << bits) {
                return unexpected(error(errc::corrupt, 0, "tiff: a palette image without its color map"));
            }
            // an extra sample is alpha when ExtraSamples says so (as Go
            // and libtiff read it); CMYK keeps four samples
            const bool alpha = pg.samples > color && (pg.extra == 1 || pg.extra == 2) && ph != 5;
            const bool wide16 = bits == 16;
            pixel_format native;
            if (ph == 3) {
                native = pixel_format::rgb8;
            } else if (ph == 5) {
                native = pixel_format::cmyk8;
            } else if (color == 1) {
                native = alpha ? (wide16 ? pixel_format::gray_alpha16 : pixel_format::gray_alpha8) : (wide16 ? pixel_format::gray16 : pixel_format::gray8);
            } else {
                native = alpha ? (wide16 ? pixel_format::rgba16 : pixel_format::rgba8) : (wide16 ? pixel_format::rgb16 : pixel_format::rgb8);
            }
            const unsigned used = ph == 5 ? 4 : color + (alpha ? 1 : 0);   // the samples the image takes
            // the layout of the chunks
            TiffLayout lay;
            if (auto e = _layout(pg, lay)) {
                return unexpected(*e);
            }
            const bool tiled = lay.tiled;
            const uint32_t cw = lay.cw, chh = lay.chh, across = lay.across, down = lay.down;
            const unsigned planes = pg.planar == 2 ? pg.samples : 1;
            const unsigned per_chunk = pg.planar == 2 ? 1 : pg.samples;
            const uint64_t chunks = uint64_t(across) * down * planes;
            if (!_chunk_arrays(pg, chunks)) {
                return unexpected(_err);
            }
            if (pg.offsets.size() < chunks || pg.counts.size() < chunks) {
                return unexpected(error(errc::corrupt, 0, "tiff: fewer strip or tile offsets than the page has"));
            }
            const size_t chunk_row = (size_t(cw) * per_chunk * bits + 7) / 8;
            size_t chunk_bytes;
            if (!sgcl::detail::checked_mul(chunk_row, size_t(chh), chunk_bytes)) {
                return unexpected(error(errc::too_large, 0, "tiff: a strip or tile past the memory a buffer can have"));
            }
            TiffRepeats repeats;
            uint64_t bad = 0;
            if (!repeats.build(pg.offsets, pg.counts, chunks, _n, bad)) {
                return unexpected(error(errc::corrupt, bad, "tiff: a strip or tile outside the file"));
            }
            if (!_charge(_saturated_add(walked, _walked(repeats, chunks, 0)), _saturated_mul(chunks, chunk_bytes))) {
                return unexpected(_err);
            }
            if (!_holdable(pg, chunks, down, across, chunk_row, chh, tiled)) {
                return unexpected(_err);
            }
            // the common case straight into the image: strips of whole
            // rows, chunky, 8 or 16 bits, samples as the image holds
            // them (no inversion, palette or alpha to divide out)
            if (!tiled && pg.planar == 1 && (bits == 8 || bits == 16) && (ph == 1 || ph == 2) && pg.samples == used && !(alpha && pg.extra == 1)) {
                image out(pg.width, pg.height, native);
                auto& s = ImageAccess::state(out);
                note_output(s.pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
                uint8_t* px = reinterpret_cast<uint8_t*>(s.pixels.data());
                for (uint32_t cy = 0; cy < down; ++cy) {
                    const uint32_t rows = std::min(chh, pg.height - cy * chh);
                    uint8_t* dst = px + size_t(cy) * chh * s.stride;
                    const size_t bytes = s.stride * rows;
                    const ptrdiff_t slot = repeats.find(pg.offsets[cy], pg.counts[cy]);
                    if (slot >= 0 && repeats.where(slot) != SIZE_MAX && repeats.size(slot) == bytes) {
                        // the same strip decoded above: its rows copied
                        sgcl::detail::copy_bytes(dst, px + repeats.where(slot), bytes);
                        continue;
                    }
                    if (slot >= 0 && repeats.where(slot) != SIZE_MAX && !_charge(pg.counts[cy], 0)) {
                        return unexpected(_err);   // decoded before into another size: charged again
                    }
                    if (!_chunk(pg, cy, dst, bytes)) {
                        return unexpected(_err);
                    }
                    if (pg.predictor == 2) {
                        _unpredict(dst, s.stride, rows, pg.width, pg.samples, bits);
                    }
                    if (bits == 16 && _le != (std::endian::native == std::endian::little)) {
                        for (size_t i = 0; i < bytes; i += 2) {
                            std::swap(dst[i], dst[i + 1]);
                        }
                    }
                    if (slot >= 0 && repeats.where(slot) == SIZE_MAX) {
                        repeats.where(slot) = size_t(dst - px);
                        repeats.size(slot) = bytes;
                    }
                }
                _metadata(out, pg);
                if (_o.want && *_o.want != native) {
                    return out.convert(*_o.want);
                }
                return out;
            }
            std::unique_ptr<uint8_t[]> buf(new uint8_t[chunk_bytes]);
            // tiles of the same kind straight into the image too: each tile
            // decoded into a tile's buffer, its rows copied to their place
            // (memory survey E2: a page of the whole image next to it)
            if (tiled && pg.planar == 1 && (bits == 8 || bits == 16) && (ph == 1 || ph == 2) && pg.samples == used && !(alpha && pg.extra == 1)) {
                image out(pg.width, pg.height, native);
                auto& s = ImageAccess::state(out);
                note_output(s.pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
                uint8_t* px = reinterpret_cast<uint8_t*>(s.pixels.data());
                const size_t bpp = size_t(used) * (bits / 8);
                const bool swap = bits == 16 && _le != (std::endian::native == std::endian::little);
                for (uint32_t cy = 0; cy < down; ++cy) {
                    for (uint32_t cx = 0; cx < across; ++cx) {
                        const size_t index = size_t(cy) * across + cx;
                        const size_t bytes = chunk_row * chh;
                        const ptrdiff_t slot = repeats.find(pg.offsets[index], pg.counts[index]);
                        const uint8_t* tile = buf.get();
                        if (slot >= 0 && repeats.saved(slot).size() == bytes) {
                            tile = repeats.saved(slot).data();   // the same tile decoded before
                        } else {
                            if (slot >= 0 && !repeats.saved(slot).empty() && !_charge(pg.counts[index], 0)) {
                                return unexpected(_err);
                            }
                            if (!_chunk(pg, index, buf.get(), bytes)) {
                                return unexpected(_err);
                            }
                            if (pg.predictor == 2) {
                                _unpredict(buf.get(), chunk_row, chh, cw, per_chunk, bits);
                            }
                            if (slot >= 0 && repeats.saved(slot).empty()) {
                                repeats.saved(slot).assign(buf.get(), buf.get() + bytes);
                            }
                        }
                        const uint32_t x0 = cx * cw, y0 = cy * chh;
                        const uint32_t xn = std::min(cw, pg.width - x0);
                        for (uint32_t r = 0; r < chh && y0 + r < pg.height; ++r) {
                            uint8_t* dst = px + size_t(y0 + r) * s.stride + size_t(x0) * bpp;
                            sgcl::detail::copy_bytes(dst, tile + size_t(r) * chunk_row, size_t(xn) * bpp);
                            if (swap) {
                                for (size_t i = 0; i < size_t(xn) * bpp; i += 2) {
                                    std::swap(dst[i], dst[i + 1]);
                                }
                            }
                        }
                    }
                }
                _metadata(out, pg);
                if (_o.want && *_o.want != native) {
                    return out.convert(*_o.want);
                }
                return out;
            }
            // the samples of the whole page, unpacked to 8 or 16 bits a
            // sample, chunky: samples × width a row
            const size_t sample_bytes = wide16 ? 2 : 1;
            const size_t page_row = size_t(pg.width) * pg.samples * sample_bytes;
            std::unique_ptr<uint8_t[]> page(new uint8_t[page_row * pg.height]());
            for (unsigned plane = 0; plane < planes; ++plane) {
                for (uint32_t cy = 0; cy < down; ++cy) {
                    for (uint32_t cx = 0; cx < across; ++cx) {
                        const size_t index = (size_t(plane) * down + cy) * across + cx;
                        // the last strip may hold fewer rows
                        const uint32_t rows = tiled ? chh : std::min(chh, pg.height - cy * chh);
                        const size_t bytes = chunk_row * rows;
                        const ptrdiff_t slot = repeats.find(pg.offsets[index], pg.counts[index]);
                        if (slot >= 0 && repeats.saved(slot).size() == bytes) {
                            // the same strip or tile decoded before: its bytes
                            sgcl::detail::copy_bytes(buf.get(), repeats.saved(slot).data(), bytes);
                        } else {
                            // a reference decoded before into another size
                            // (a plane's short last strip saved first) is
                            // decoded again: charged again, beyond the
                            // once of unique_bytes
                            if (slot >= 0 && !repeats.saved(slot).empty() && !_charge(pg.counts[index], 0)) {
                                return unexpected(_err);
                            }
                            if (!_chunk(pg, index, buf.get(), bytes)) {
                                return unexpected(_err);
                            }
                            if (pg.fill_order == 2 && bits < 8) {
                                for (size_t i = 0; i < bytes; ++i) {
                                    uint8_t b = buf[i];
                                    b = uint8_t((b * 0x0202020202ull & 0x010884422010ull) % 1023);   // bits reversed
                                    buf[i] = b;
                                }
                            }
                            if (pg.predictor == 2) {
                                _unpredict(buf.get(), chunk_row, rows, cw, per_chunk, bits);
                            }
                            if (slot >= 0 && repeats.saved(slot).empty()) {
                                repeats.saved(slot).assign(buf.get(), buf.get() + bytes);
                            }
                        }
                        // into the page: rows of this chunk, columns inside the page
                        const uint32_t x0 = cx * cw, y0 = cy * chh;
                        const uint32_t xn = std::min(cw, pg.width - x0);
                        for (uint32_t r = 0; r < rows && y0 + r < pg.height; ++r) {
                            const uint8_t* src = buf.get() + size_t(r) * chunk_row;
                            uint8_t* dst = page.get() + size_t(y0 + r) * page_row;
                            for (uint32_t x = 0; x < xn; ++x) {
                                for (unsigned k = 0; k < per_chunk; ++k) {
                                    const unsigned sample = pg.planar == 2 ? plane : k;
                                    const size_t si = size_t(x) * per_chunk + k;   // the sample's index in the chunk's row
                                    uint32_t v;
                                    if (bits == 16) {
                                        v = _le ? uint32_t(src[2 * si]) | uint32_t(src[2 * si + 1]) << 8 : uint32_t(src[2 * si]) << 8 | src[2 * si + 1];
                                    } else if (bits == 8) {
                                        v = src[si];
                                    } else {
                                        const size_t bit = si * bits;
                                        v = (src[bit / 8] >> (8 - bits - bit % 8)) & ((1u << bits) - 1);
                                    }
                                    const size_t di = (size_t(x0 + x) * pg.samples + sample);
                                    if (wide16) {
                                        const uint16_t sv = uint16_t(v);
                                        std::memcpy(dst + 2 * di, &sv, 2);
                                    } else {
                                        dst[di] = uint8_t(v);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            // the samples to the image's pixels
            const pixel_format f = _o.want ? *_o.want : native;
            image out(pg.width, pg.height, native);
            auto& s = ImageAccess::state(out);
            note_output(s.pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
            const unsigned maxv = (1u << bits) - 1;
            for (uint32_t y = 0; y < pg.height; ++y) {
                const uint8_t* src = page.get() + size_t(y) * page_row;
                uint8_t* d8 = reinterpret_cast<uint8_t*>(s.pixels.data()) + size_t(y) * s.stride;
                for (uint32_t x = 0; x < pg.width; ++x) {
                    auto sample = [&](unsigned k) -> uint32_t {
                        const size_t i = size_t(x) * pg.samples + k;
                        if (wide16) {
                            uint16_t v;
                            std::memcpy(&v, src + 2 * i, 2);
                            return v;
                        }
                        return src[i];
                    };
                    if (ph == 3) {
                        const uint32_t i = sample(0);
                        const size_t n = size_t(1) << bits;
                        d8[3 * x] = narrow(pg.colormap[i]);
                        d8[3 * x + 1] = narrow(pg.colormap[n + i]);
                        d8[3 * x + 2] = narrow(pg.colormap[2 * n + i]);
                        continue;
                    }
                    uint32_t c[5];
                    for (unsigned k = 0; k < used; ++k) {
                        c[k] = sample(k);
                    }
                    if (ph <= 1) {
                        if (bits < 8) {
                            // to 8 bits, alpha with the gray (1, 2 or 4
                            // bits a sample each)
                            for (unsigned k = 0; k < used; ++k) {
                                c[k] = (c[k] * 255 + maxv / 2) / maxv;
                            }
                        }
                        if (ph == 0) {
                            c[0] = (wide16 ? 65535u : 255u) - c[0];
                        }
                    }
                    if (alpha && pg.extra == 1 && ph != 5) {
                        // associated alpha: the color divided by it
                        const uint32_t a = c[color], top = wide16 ? 65535u : 255u;
                        for (unsigned k = 0; k < color; ++k) {
                            c[k] = a ? std::min<uint32_t>(top, (c[k] * top + a / 2) / a) : 0;
                        }
                    }
                    if (ph == 5 && bits == 16) {
                        // CMYK of 16 bits into cmyk8, four bytes a pixel:
                        // tested before wide16, which writes two a sample
                        for (unsigned k = 0; k < 4; ++k) {
                            d8[4 * size_t(x) + k] = narrow(uint16_t(c[k]));
                        }
                    } else if (wide16) {
                        for (unsigned k = 0; k < used; ++k) {
                            const uint16_t v = uint16_t(c[k]);
                            std::memcpy(d8 + (size_t(x) * used + k) * 2, &v, 2);
                        }
                    } else {
                        for (unsigned k = 0; k < used; ++k) {
                            d8[size_t(x) * used + k] = uint8_t(c[k]);
                        }
                    }
                }
            }
            _metadata(out, pg);
            if (f != native) {
                return out.convert(f);
            }
            return out;
        }

        void TiffReader::_unpredict(uint8_t* buf, size_t row_bytes, uint32_t rows, uint32_t width, unsigned per, unsigned bits) const noexcept {
            for (uint32_t r = 0; r < rows; ++r) {
                uint8_t* p = buf + size_t(r) * row_bytes;
                if (bits == 8) {
                    for (size_t i = per; i < size_t(width) * per; ++i) {
                        p[i] = uint8_t(p[i] + p[i - per]);
                    }
                } else if (bits == 16) {
                    auto get = [&](size_t i) { return _le ? unsigned(p[2 * i]) | unsigned(p[2 * i + 1]) << 8 : unsigned(p[2 * i]) << 8 | p[2 * i + 1]; };
                    auto set = [&](size_t i, unsigned v) {
                        if (_le) {
                            p[2 * i] = uint8_t(v);
                            p[2 * i + 1] = uint8_t(v >> 8);
                        } else {
                            p[2 * i] = uint8_t(v >> 8);
                            p[2 * i + 1] = uint8_t(v);
                        }
                    };
                    for (size_t i = per; i < size_t(width) * per; ++i) {
                        set(i, (get(i) + get(i - per)) & 0xffff);
                    }
                }
            }
        }

        void TiffReader::_metadata(image& out, const TiffPage& pg) noexcept {
            if (!_o.metadata) {
                return;
            }
            ImageAccess::set_orientation(out, pg.orientation);
            if (!pg.icc.empty()) {
                out.set_icc(span<const byte>(reinterpret_cast<const byte*>(pg.icc.data()), pg.icc.size()));
            }
        }

        auto TiffReader::_jpeg_page(TiffPage& pg) noexcept -> expected<image, error> {
            TiffLayout lay;
            if (auto e = _layout(pg, lay)) {
                return unexpected(*e);
            }
            const uint32_t cw = lay.cw, chh = lay.chh, across = lay.across, down = lay.down;
            const uint64_t chunks = uint64_t(across) * down;
            if (pg.planar != 2 && !_chunk_arrays(pg, chunks)) {
                return unexpected(_err);
            }
            if (pg.planar == 2 || pg.offsets.size() < chunks || pg.counts.size() < chunks) {
                return unexpected(error(errc::unsupported, 0, "tiff: JPEG of planar samples, or fewer strips than the page has"));
            }
            if (pg.tables_at) {
                // JPEGTables: a few DQT and DHT segments (about 1 KB);
                // put in front of every strip, so bounded
                uint64_t src, n;
                bool ok;
                if (_bytes(pg.tables_at, src, n, ok)) {
                    if (n > 65536) {
                        return unexpected(error(errc::corrupt, pg.tables_at, "tiff: JPEGTables past 64 KB"));
                    }
                    pg.jpeg_tables.assign(_p + src, _p + src + n);
                } else if (!ok) {
                    return unexpected(_err);
                }
            }
            const pixel_format native = pg.samples == 1 ? pixel_format::gray8 : pg.samples == 4 ? pixel_format::cmyk8 : pixel_format::rgb8;
            TiffRepeats repeats;
            uint64_t bad = 0;
            if (!repeats.build(pg.offsets, pg.counts, chunks, _n, bad)) {
                return unexpected(error(errc::corrupt, bad, "tiff: a JPEG strip or tile outside the file"));
            }
            if (!_charge(_walked(repeats, chunks, pg.jpeg_tables.size()), _saturated_mul(uint64_t(pg.width) * pg.height, bytes_per_pixel(native)))) {
                return unexpected(_err);
            }
            // the page made at the first strip or tile that decodes, not
            // before (a header's sides over a strip cut short set nothing
            // aside: PA-1); a strip that fails ends the page as before
            optional<image> out;
            ImageState* s = nullptr;
            const size_t bpp = bytes_per_pixel(native);
            std::vector<uint8_t> stream;
            for (uint32_t cy = 0; cy < down; ++cy) {
                for (uint32_t cx = 0; cx < across; ++cx) {
                    const size_t index = size_t(cy) * across + cx;
                    const uint64_t off = pg.offsets[index], cnt = pg.counts[index];
                    const ptrdiff_t slot = repeats.find(off, cnt);
                    const uint32_t x0 = cx * cw, y0 = cy * chh;
                    if (slot >= 0 && !repeats.saved(slot).empty()) {
                        // the same JPEG decoded before: its frame's rows
                        const uint32_t fw = uint32_t(repeats.where(slot)), fh = uint32_t(repeats.size(slot));
                        const uint32_t xn = std::min({cw, pg.width - x0, fw});
                        const uint32_t yn = std::min({chh, pg.height - y0, fh});
                        for (uint32_t r = 0; r < yn; ++r) {
                            sgcl::detail::copy_bytes(s->pixels.data() + size_t(y0 + r) * s->stride + size_t(x0) * bpp,
                                                     repeats.saved(slot).data() + size_t(r) * fw * bpp, size_t(xn) * bpp);
                        }
                        continue;
                    }
                    if (off > _n || cnt > _n - off || cnt < 4) {
                        return unexpected(error(errc::corrupt, off, "tiff: a JPEG strip or tile outside the file"));
                    }
                    stream.clear();
                    if (pg.jpeg_tables.size() > 4) {
                        stream.insert(stream.end(), pg.jpeg_tables.begin(), pg.jpeg_tables.end() - 2);   // without EOI
                        stream.insert(stream.end(), _p + off + 2, _p + off + cnt);                       // without SOI
                    } else {
                        stream.insert(stream.end(), _p + off, _p + off + cnt);
                    }
                    decode_options jo;
                    jo.limits = _o.limits;
                    // a strip's or tile's JPEG is the strip or the tile
                    // (TIFF Technical Note 2), its sides padded at most
                    // to its MCU: a larger frame is refused (too_large),
                    // so strips that all point at one big JPEG cost no
                    // more than the page with each strip padded to 16 rows
                    jo.limits.max_pixels = std::min(_o.limits.max_pixels, round16(cw) * round16(chh));
                    jo.metadata = false;
                    jo.want = native;
                    auto part = jpeg::decode(span<const byte>(reinterpret_cast<const byte*>(stream.data()), stream.size()), jo);
                    if (!part) {
                        return unexpected(error(part.error().code(), off, string(std::string("tiff: a JPEG strip or tile: ") + std::string(part.error().message().as_string_view()))));
                    }
                    if (!out) {
                        out.emplace(pg.width, pg.height, native);
                        s = &ImageAccess::state(*out);
                        note_output(s->pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
                    }
                    const uint32_t xn = std::min({cw, pg.width - x0, part->width()});
                    const uint32_t yn = std::min({chh, pg.height - y0, part->height()});
                    for (uint32_t r = 0; r < yn; ++r) {
                        sgcl::detail::copy_bytes(s->pixels.data() + size_t(y0 + r) * s->stride + size_t(x0) * bpp, part->row(r).data(), size_t(xn) * bpp);
                    }
                    if (slot >= 0) {
                        // kept for the other references: what any of them
                        // copies, the frame's rows and columns inside a strip
                        // or tile, packed (a frame of 16 rows for a strip of
                        // one, kept whole, was 16 times the strip)
                        const uint32_t kw = std::min(cw, part->width()), kh = std::min(chh, part->height());
                        const size_t row = size_t(kw) * bpp;
                        auto& kept = repeats.saved(slot);
                        kept.resize(row * kh);
                        for (uint32_t r = 0; r < kh; ++r) {
                            sgcl::detail::copy_bytes(kept.data() + size_t(r) * row, part->row(r).data(), row);
                        }
                        repeats.where(slot) = kw;
                        repeats.size(slot) = kh;
                    }
                }
            }
            if (!out) {
                return unexpected(error(errc::corrupt, 0, "tiff: a JPEG page of no strip or tile"));
            }
            _metadata(*out, pg);
            if (_o.want && *_o.want != native) {
                return out->convert(*_o.want);
            }
            return std::move(*out);
        }
    }

    auto tiff::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        if (o.want && !detail::valid(*o.want)) {
            return unexpected(error(errc::invalid_argument, 0, "tiff: decode_options.want outside the list"));
        }
        detail::TiffReader r(data, o);
        if (!r.start()) {
            return unexpected(r.failure());
        }
        if (!r.more()) {
            return unexpected(error(errc::corrupt, 4, "tiff: no page"));
        }
        return r.next();
    }

    auto tiff::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        vector<byte> all;
        if (auto e = _read_all(in, o, all); !e) {
            return unexpected(e.error());
        }
        return decode(all.as_slice(), o);
    }

    auto tiff::decode_all(span<const byte> data, const decode_options& o) noexcept -> expected<vector<image>, error> {
        if (o.want && !detail::valid(*o.want)) {
            return unexpected(error(errc::invalid_argument, 0, "tiff: decode_options.want outside the list"));
        }
        detail::TiffReader r(data, o);
        if (!r.start()) {
            return unexpected(r.failure());
        }
        vector<image> out;
        uint64_t total = 0;   // the pixels of the pages so far (limits.max_total_pixels)
        while (r.more()) {
            auto im = r.next(&total);
            if (!im) {
                return unexpected(im.error());
            }
            out.push_back(*im);
        }
        if (out.empty()) {
            return unexpected(error(errc::corrupt, 4, "tiff: no page"));
        }
        return out;
    }

    auto tiff::decode_all(const io::reader& in, const decode_options& o) -> expected<vector<image>, error> {
        vector<byte> all;
        if (auto e = _read_all(in, o, all); !e) {
            return unexpected(e.error());
        }
        return decode_all(all.as_slice(), o);
    }

    auto tiff::encode(span<const image> pages, const options& o) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::tiff_encode(pages, o, sink)) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto tiff::encode(span<const image> pages, const io::writer& out, const options& o) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::tiff_encode(pages, o, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }

    auto tiff::_read_all(const io::reader& in, const decode_options& o, vector<byte>& all) -> expected<void, error> {
        detail::ReaderInput source(in);
        const uint64_t most = detail::stream_limit(o.limits, 8);
        for (;;) {
            const uint8_t* p;
            size_t got;
            if (!source.peek(65536, p, got)) {
                return unexpected(*source.failure);
            }
            if (got == 0) {
                return {};
            }
            if (all.size() + got > most) {
                return unexpected(error(errc::too_large, all.size()));
            }
            all.insert(all.end(), reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + got);
            source.consume(got);
        }
    }
}
