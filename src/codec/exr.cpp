//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/exr.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/float_pixels.h>
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/exr.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/exr_codec.h>
#include <src/codec/detail/exr_codecs.h>
#include <src/codec/detail/exr_dwa.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        auto ExrDecoder::run() noexcept -> expected<image, error> {
            using namespace openexr;
            if (_o.want && !valid(*_o.want)) {
                return unexpected(error(errc::invalid_argument, 0, "exr: decode_options.want outside the list"));
            }
            if (_n < 8) {
                return unexpected(error(errc::unexpected_end, _n, "exr: shorter than its magic and version"));
            }
            if (std::memcmp(_p, "\x76\x2f\x31\x01", 4) != 0) {
                return unexpected(error(errc::corrupt, 0, "exr: not an OpenEXR magic number"));
            }
            const uint32_t version = le32(_p + 4);
            if ((version & 0xff) != 2) {
                return unexpected(error(errc::unsupported, 4, "exr: a version other than 2"));
            }
            const bool tiled_flag = version & 0x200, multipart = version & 0x1000, deep = version & 0x800;
            if (deep && !multipart) {
                return unexpected(error(errc::unsupported, 4, "exr: deep data"));
            }
            _at = 8;
            std::vector<Header> parts;
            for (;;) {
                if (multipart) {
                    if (_at >= _n) {
                        return unexpected(_short());
                    }
                    if (_p[_at] == 0) {
                        ++_at;   // the empty header after the last
                        break;
                    }
                }
                Header h;
                if (!_header(h)) {
                    return unexpected(_err);
                }
                parts.push_back(std::move(h));
                if (!multipart) {
                    break;
                }
            }
            // the part read: the first image part
            size_t which = parts.size();
            for (size_t k = 0; k < parts.size(); ++k) {
                const auto& t = parts[k].type;
                if (!multipart || t == "scanlineimage" || t == "tiledimage") {
                    which = k;
                    break;
                }
            }
            if (which == parts.size()) {
                return unexpected(error(errc::unsupported, _at, "exr: no image part (deep data only)"));
            }
            Header& h = parts[which];
            if (!h.have_channels || !h.have_compression || !h.have_window) {
                return unexpected(error(errc::corrupt, _at, "exr: a header without channels, compression or dataWindow"));
            }
            const bool tiled = multipart ? h.type == "tiledimage" : tiled_flag;
            if (tiled && (!h.have_tiles || h.tile_w == 0 || h.tile_h == 0)) {
                return unexpected(error(errc::corrupt, _at, "exr: a tiled file without its tile description"));
            }
            if (h.compression > int(ExrCompression::dwab)) {
                return unexpected(error(errc::unsupported, _at, "exr: a compression the module does not know"));
            }
            const auto comp = ExrCompression(h.compression);
            const bool dwa = comp == ExrCompression::dwaa || comp == ExrCompression::dwab;
            const int64_t x0 = h.window[0], y0 = h.window[1], x1 = h.window[2], y1 = h.window[3];
            if (x1 < x0 || y1 < y0) {
                return unexpected(error(errc::corrupt, _at, "exr: an empty data window"));
            }
            const int64_t w64 = x1 - x0 + 1, h64 = y1 - y0 + 1;
            if (w64 > 0xFFFFFFFFll || h64 > 0xFFFFFFFFll) {
                return unexpected(error(errc::too_large, _at));
            }
            const uint32_t width = uint32_t(w64), height = uint32_t(h64);
            if (auto e = check_size(width, height, _o.limits, _at)) {
                return unexpected(*e);
            }
            if (!_choose(h)) {
                return unexpected(_err);
            }
            for (const auto& c : h.channels) {
                if (c.xs < 1 || c.ys < 1 || (tiled && (c.xs != 1 || c.ys != 1))) {
                    return unexpected(error(errc::corrupt, _at, "exr: a channel's sampling below 1, or other than 1 in a tiled file"));
                }
            }
            for (int k = 0; k < 4; ++k) {
                if (_pick[k] >= 0 && (h.channels[size_t(_pick[k])].xs != 1 || h.channels[size_t(_pick[k])].ys != 1)) {
                    return unexpected(error(errc::unsupported, _at, "exr: a subsampled color channel (luminance and chroma)"));
                }
            }
            // the largest block (a block's lines across the window, or a
            // tile), every channel's samples in it, in bytes, against
            // the bound of the image (16 bytes a pixel of max_pixels):
            // this bounds the buffers of every block before any is
            // allocated. A header of 4096 channels over a window inside
            // max_pixels asked for 262 GB a block of ZIP
            const uint64_t most = std::min(stream_limit(_o.limits, 16, 0), uint64_t(PTRDIFF_MAX));
            uint64_t largest = 0;
            {
                const uint64_t block_lines = tiled ? h.tile_h : lines_per_block(comp);
                for (const auto& c : h.channels) {
                    const uint64_t across = tiled ? std::min<uint64_t>(h.tile_w, width) : uint64_t(samples(x0, x1, c.xs));
                    const uint64_t down = std::min<uint64_t>(block_lines, uint64_t(samples(y0, y1, c.ys)));
                    uint64_t n;
                    if (!sgcl::detail::checked_mul(across, down, n) || !sgcl::detail::checked_mul(n, uint64_t(type_size(c.type)), n) ||
                        !sgcl::detail::checked_add(largest, n, largest) || largest > most) {
                        return unexpected(error(errc::too_large, _at, "exr: a block of the channels' samples past 16 bytes a pixel of limits.max_pixels"));
                    }
                }
            }
            // the offset table: the parts' tables in order, this part's
            // first entries its blocks (level 0 of a tiled one)
            uint64_t table = _at;
            int64_t blocks;
            uint32_t nx_tiles = 0, ny_tiles = 0;
            const uint32_t lines = lines_per_block(comp);
            if (tiled) {
                nx_tiles = uint32_t((uint64_t(width) + h.tile_w - 1) / h.tile_w);
                ny_tiles = uint32_t((uint64_t(height) + h.tile_h - 1) / h.tile_h);
                blocks = int64_t(nx_tiles) * ny_tiles;
            } else {
                blocks = (int64_t(height) + lines - 1) / lines;
            }
            for (size_t k = 0; k < which; ++k) {
                if (!parts[k].have_chunks || parts[k].chunks < 0) {
                    return unexpected(error(errc::corrupt, _at, "exr: a part of a multi-part file without its chunkCount"));
                }
                table += uint64_t(parts[k].chunks) * 8;
            }
            if (table > _n || uint64_t(blocks) > (_n - table) / 8) {
                return unexpected(_short_at(table));
            }
            // the work of every block together: each entry of the table
            // decodes at most the largest block, so the blocks come to no
            // more than 16 bytes a pixel of max_pixels or 2048 times the
            // file, whichever is more (twice deflate's largest ratio: a
            // file whose blocks are its own is inside it whatever its
            // passes). Entries that all point at one chunk of a few KB
            // over a window of 4096 channels decompressed 1.6 TB
            {
                uint64_t work, file;
                if (!sgcl::detail::checked_mul(_n, uint64_t(2048), file)) {
                    file = UINT64_MAX;
                }
                if (!sgcl::detail::checked_mul(uint64_t(blocks), largest, work) || work > std::max(most, file)) {
                    return unexpected(error(errc::too_large, table, "exr: blocks that come to more than 16 bytes a pixel of limits.max_pixels and 2048 times the file"));
                }
            }
            // the bytes after the table hold the samples of the window
            // (DESIGN 560's rule a, 561 (3)): every compression but DWA
            // decodes at most 2048 bytes from one (twice deflate's
            // largest ratio; PXR24 ~1376, PIZ ~453, RLE 64, B44 ~11),
            // so the window's samples past 2048 times them and 64 KiB
            // cannot be there, and the image is not made (a table of
            // zeros claiming 2048 × 2048 RGBA FLOAT made 64 MiB). DWA's
            // DC is zlib of a word for 64 pixels: it keeps the bound
            // above
            if (!dwa) {
                const uint64_t after = _n - table - uint64_t(blocks) * 8;
                uint64_t raw = 0, n, room;
                for (const auto& c : h.channels) {
                    if (!sgcl::detail::checked_mul(uint64_t(samples(x0, x1, c.xs)), uint64_t(samples(y0, y1, c.ys)), n) ||
                        !sgcl::detail::checked_mul(n, uint64_t(type_size(c.type)), n) || !sgcl::detail::checked_add(raw, n, raw)) {
                        raw = UINT64_MAX;
                        break;
                    }
                }
                if (!sgcl::detail::checked_mul(after, uint64_t(2048), room)) {
                    room = UINT64_MAX - 65536;
                }
                if (raw > room + 65536) {
                    return unexpected(_short_at(_n));
                }
            }
            // every chunk's bytes within the data before the image is made
            // (DESIGN 561 (3); P-A: 5.9 KB whose last chunk passed the end
            // made an image of 5.6 MB first): the error the walk below
            // gives at that chunk, given here; other defects of a chunk
            // stay the walk's
            {
                const size_t head = (multipart ? 4 : 0) + (tiled ? 16 : 4) + 4;
                for (int64_t b = 0; b < blocks; ++b) {
                    const uint64_t at = le64(_p + table + 8 * uint64_t(b));
                    if (at >= table && at <= _n && _n - at >= head && le32(_p + at + head - 4) > _n - at - head) {
                        return unexpected(_short_at(_n));
                    }
                }
            }
            const bool half = _all_half(h);
            bool native_half_plain = half;   // every color channel there and a half
            for (int k = 0; k < (_pick[3] >= 0 ? 4 : 3); ++k) {
                native_half_plain = native_half_plain && _pick[k] >= 0;
            }
            const bool has_alpha = _pick[3] >= 0;
            const pixel_format native = half ? (has_alpha ? pixel_format::rgba_f16 : pixel_format::rgb_f16) : (has_alpha ? pixel_format::rgba_f32 : pixel_format::rgb_f32);
            const pixel_format f = _o.want ? *_o.want : native;
            image out(width, height, f);
            auto& s = ImageAccess::state(out);
            note_output(s.pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
            const ConvertRow convert = f == native ? nullptr : converter(native, f);
            const unsigned bpp = bytes_per_pixel(native);
            // rows of the native format a block at a time, converted into the image
            // (a tile past the window holds no more than the window)
            const uint32_t block_h = tiled ? std::min(h.tile_h, height) : lines;
            const uint32_t block_w = tiled ? std::min(h.tile_w, width) : width;
            std::vector<uint8_t> rows(convert ? size_t(block_w) * std::min<uint64_t>(block_h, height) * bpp : 0);
            std::vector<uint8_t> raw, tmp;
            std::vector<uint16_t> words;
            std::vector<BlockChannel> bc(h.channels.size());
            compress::detail::InflateState* inflate = nullptr;
            std::unique_ptr<compress::detail::InflateState> inflate_owner;
            // DWA's rules name the channels: their names, its buffers
            std::vector<std::string_view> names;
            std::unique_ptr<DwaState> dwa_state;
            if (dwa) {
                for (const auto& c : h.channels) {
                    names.push_back(c.name);
                }
                dwa_state = std::make_unique<DwaState>();
            }
            // the chunks' bytes walked, at most twice the file: a file's
            // chunks are its own, and entries that point at a few chunks
            // made each block's work (its rules, its streams) over again
            // from bytes read once
            uint64_t walk;
            if (!sgcl::detail::checked_mul(_n, uint64_t(2), walk)) {
                walk = UINT64_MAX;
            }
            for (int64_t b = 0; b < blocks; ++b) {
                const uint64_t at = le64(_p + table + 8 * uint64_t(b));
                uint64_t q = at;
                const size_t head = (multipart ? 4 : 0) + (tiled ? 16 : 4) + 4;
                if (at < table || at > _n || _n - at < head) {
                    return unexpected(error(errc::corrupt, table + 8 * uint64_t(b), "exr: a chunk's offset outside the file"));
                }
                if (multipart) {
                    if (le32(_p + q) != which) {
                        return unexpected(error(errc::corrupt, q, "exr: a chunk of another part where this part's belongs"));
                    }
                    q += 4;
                }
                int64_t bx0, by0, bx1, by1;
                if (tiled) {
                    const int32_t tx = int32_t(le32(_p + q)), ty = int32_t(le32(_p + q + 4)), lx = int32_t(le32(_p + q + 8)), ly = int32_t(le32(_p + q + 12));
                    q += 16;
                    if (lx != 0 || ly != 0 || tx < 0 || ty < 0 || uint32_t(tx) >= nx_tiles || uint32_t(ty) >= ny_tiles) {
                        return unexpected(error(errc::corrupt, q, "exr: a tile outside level 0"));
                    }
                    bx0 = x0 + int64_t(tx) * h.tile_w;
                    by0 = y0 + int64_t(ty) * h.tile_h;
                    bx1 = std::min<int64_t>(bx0 + h.tile_w - 1, x1);
                    by1 = std::min<int64_t>(by0 + h.tile_h - 1, y1);
                } else {
                    const int64_t y = int32_t(le32(_p + q));
                    q += 4;
                    if (y < y0 || y > y1 || (y - y0) % lines != 0) {
                        return unexpected(error(errc::corrupt, q, "exr: a chunk's first line outside the data window or off its block"));
                    }
                    bx0 = x0;
                    bx1 = x1;
                    by0 = y;
                    by1 = std::min<int64_t>(y + lines - 1, y1);
                }
                const uint64_t packed = le32(_p + q);
                q += 4;
                if (packed > _n - q) {
                    return unexpected(_short_at(_n));
                }
                if (q + packed - at > walk) {
                    return unexpected(error(errc::too_large, at, "exr: chunks that point at the same bytes past twice the file"));
                }
                walk -= q + packed - at;
                const uint8_t* data = _p + q;
                // the block's channels and its raw size
                size_t size = 0;
                for (size_t c = 0; c < h.channels.size(); ++c) {
                    const auto& ch = h.channels[c];
                    bc[c].type = ch.type;
                    bc[c].linear = ch.linear;
                    bc[c].xs = ch.xs;
                    bc[c].ys = ch.ys;
                    bc[c].nx = size_t(samples(bx0, bx1, ch.xs));
                    bc[c].ny = size_t(samples(by0, by1, ch.ys));
                    size += bc[c].nx * bc[c].ny * type_size(ch.type);
                }
                const uint8_t* block;
                bool in_words = false, piz_lut = false;
                if (packed == size || comp == ExrCompression::none) {
                    if (packed != size) {
                        return unexpected(error(errc::corrupt, q, "exr: an uncompressed chunk of another size than its block"));
                    }
                    block = data;
                } else {
                    raw.resize(size);
                    const size_t nlines = size_t(by1 - by0 + 1);
                    auto line_of = [](const BlockChannel& c, int64_t y) { return on_line(y, c.ys); };
                    bool ok = true;
                    switch (comp) {
                        case ExrCompression::rle:
                            tmp.resize(size);
                            ok = rle_decode(data, size_t(packed), tmp.data(), size);
                            if (ok) {
                                unpredict_and_join(tmp.data(), size, raw.data());
                            }
                            break;
                        case ExrCompression::zips:
                        case ExrCompression::zip:
                            if (!inflate) {
                                inflate_owner = std::make_unique<compress::detail::InflateState>();
                                inflate = inflate_owner.get();
                            }
                            tmp.resize(size);
                            ok = zlib_into(data, size_t(packed), tmp.data(), size, *inflate);
                            if (ok) {
                                unpredict_and_join(tmp.data(), size, raw.data());
                            }
                            break;
                        case ExrCompression::piz:
                            words.resize(size / 2);
                            // the table of values applied as the pixels are placed where
                            // every channel placed is a half and the words go straight in
                            piz_lut = std::endian::native == std::endian::little && native_half_plain;
                            if (!_piz) {
                                _piz = std::make_unique<PizState>();
                            }
                            ok = piz_decode(data, size_t(packed), bc, words.data(), words.size(), *_piz, piz_lut);
                            in_words = std::endian::native == std::endian::little;
                            if (ok && !in_words) {
                                from_channels(words.data(), nlines, bc, by0, raw.data(), line_of);
                            }
                            break;
                        case ExrCompression::pxr24: {
                            if (!inflate) {
                                inflate_owner = std::make_unique<compress::detail::InflateState>();
                                inflate = inflate_owner.get();
                            }
                            const size_t planes = pxr24_size(nlines, bc);
                            tmp.resize(planes);
                            ok = zlib_into(data, size_t(packed), tmp.data(), planes, *inflate);
                            if (ok) {
                                pxr24_unplanes(tmp.data(), nlines, bc, by0, raw.data(), line_of);
                            }
                            break;
                        }
                        case ExrCompression::b44:
                        case ExrCompression::b44a:
                            for (const auto& c : bc) {
                                if (c.type == 1 && c.linear) {
                                    return unexpected(error(errc::unsupported, q, "exr: B44 of a channel marked perceptually linear"));
                                }
                            }
                            words.resize(size / 2);
                            ok = b44_decode(data, size_t(packed), bc, words.data());
                            in_words = std::endian::native == std::endian::little;
                            if (ok && !in_words) {
                                from_channels(words.data(), nlines, bc, by0, raw.data(), line_of);
                            }
                            break;
                        case ExrCompression::dwaa:
                        case ExrCompression::dwab: {
                            if (!inflate) {
                                inflate_owner = std::make_unique<compress::detail::InflateState>();
                                inflate = inflate_owner.get();
                            }
                            words.resize(size / 2);
                            const DwaStatus st = dwa_decode(data, size_t(packed), names, bc, words.data(), *dwa_state, *inflate, most);
                            if (st == DwaStatus::unsupported) {
                                return unexpected(error(errc::unsupported, q, "exr: a DWA block of version 1 (before OpenEXR 2.2)"));
                            }
                            if (st == DwaStatus::too_large) {
                                return unexpected(error(errc::too_large, q, "exr: a DWA block's AC words past 16 bytes a pixel of limits.max_pixels"));
                            }
                            ok = st == DwaStatus::ok;
                            in_words = std::endian::native == std::endian::little;
                            if (ok && !in_words) {
                                from_channels(words.data(), nlines, bc, by0, raw.data(), line_of);
                            }
                            break;
                        }
                        default:
                            ok = false;
                            break;
                    }
                    if (!ok) {
                        return unexpected(error(errc::corrupt, q, "exr: a chunk that does not decompress to its block"));
                    }
                    block = raw.data();
                }
                if (in_words) {
                    _place_words(h, bc, words.data(), bx0 - x0, by0, by1, s, native, bpp, convert, rows, size_t(bx1 - bx0 + 1), y0,
                                 piz_lut ? _piz->lut.data() : nullptr);
                } else {
                    _place(h, bc, block, bx0 - x0, by0, by1, s, native, bpp, convert, rows, size_t(bx1 - bx0 + 1), y0);
                }
            }
            return out;
        }

        bool ExrDecoder::_header(openexr::Header& h) {
            for (;;) {
                std::string_view name, type;
                if (!_text(name)) {
                    return false;
                }
                if (name.empty()) {
                    return true;
                }
                if (!_text(type)) {
                    return false;
                }
                if (_n - _at < 4) {
                    _err = _short();
                    return false;
                }
                const uint32_t size = openexr::le32(_p + _at);
                _at += 4;
                if (size > _n - _at) {
                    _err = _short();
                    return false;
                }
                if (_at > _header_most) {
                    _err = error(errc::too_large, _at, "exr: a header past limits.max_metadata");
                    return false;
                }
                const uint8_t* v = _p + _at;
                if (name == "channels" && type == "chlist") {
                    if (!_channels(v, size, h)) {
                        return false;
                    }
                    h.have_channels = true;
                } else if (name == "compression" && type == "compression" && size == 1) {
                    h.compression = v[0];
                    h.have_compression = true;
                } else if (name == "dataWindow" && type == "box2i" && size == 16) {
                    for (int k = 0; k < 4; ++k) {
                        h.window[k] = int32_t(openexr::le32(v + 4 * k));
                    }
                    h.have_window = true;
                } else if (name == "lineOrder" && type == "lineOrder" && size == 1) {
                    h.line_order = v[0];
                } else if (name == "tiles" && type == "tiledesc" && size == 9) {
                    h.tile_w = openexr::le32(v);
                    h.tile_h = openexr::le32(v + 4);
                    h.level_mode = v[8] & 0x0f;
                    h.have_tiles = true;
                } else if (name == "type" && type == "string") {
                    h.type = std::string_view(reinterpret_cast<const char*>(v), size);
                } else if (name == "chunkCount" && type == "int" && size == 4) {
                    h.chunks = int32_t(openexr::le32(v));
                    h.have_chunks = true;
                }
                _at += size;
            }
        }

        bool ExrDecoder::_text(std::string_view& s) noexcept {
            const size_t start = _at;
            while (_at < _n && _p[_at] != 0) {
                if (_at - start >= 255) {
                    _err = error(errc::corrupt, _at, "exr: a name of more than 255 bytes in the header");
                    return false;
                }
                ++_at;
            }
            if (_at >= _n) {
                _err = _short();
                return false;
            }
            s = std::string_view(reinterpret_cast<const char*>(_p + start), _at - start);
            ++_at;
            return true;
        }

        bool ExrDecoder::_channels(const uint8_t* v, size_t size, openexr::Header& h) {
            size_t i = 0;
            for (;;) {
                if (i >= size) {
                    _err = error(errc::corrupt, _at, "exr: a channel list without its end");
                    return false;
                }
                if (v[i] == 0) {
                    break;
                }
                const size_t start = i;
                while (i < size && v[i] != 0) {
                    ++i;
                }
                if (i >= size || size - i < 17) {
                    _err = error(errc::corrupt, _at, "exr: a channel cut short");
                    return false;
                }
                openexr::Channel c;
                c.name = std::string_view(reinterpret_cast<const char*>(v + start), i - start);
                ++i;
                c.type = int(int32_t(openexr::le32(v + i)));
                c.linear = v[i + 4] != 0;
                c.xs = int(int32_t(openexr::le32(v + i + 8)));
                c.ys = int(int32_t(openexr::le32(v + i + 12)));
                i += 16;
                if (c.type < 0 || c.type > 2) {
                    _err = error(errc::corrupt, _at, "exr: a channel of a pixel type other than UINT, HALF and FLOAT");
                    return false;
                }
                if (h.channels.size() >= 4096) {
                    _err = error(errc::too_large, _at, "exr: more than 4096 channels");
                    return false;
                }
                h.channels.push_back(std::move(c));
            }
            return true;
        }

        bool ExrDecoder::_choose(const openexr::Header& h) {
                // the channel named layer + name (layer empty: name alone)
                auto find = [&](std::string_view name, std::string_view layer = {}) {
                    for (size_t i = 0; i < h.channels.size(); ++i) {
                        const std::string_view n = h.channels[i].name;
                        if (n.size() == layer.size() + name.size() && n.starts_with(layer) && n.ends_with(name)) {
                            return int(i);
                        }
                    }
                    return -1;
                };
                const char* names[4] = {"R", "G", "B", "A"};
                for (int k = 0; k < 4; ++k) {
                    _pick[k] = find(names[k]);
                }
                if (_pick[0] < 0 && _pick[1] < 0 && _pick[2] < 0) {
                    // a layer: "<layer>.R" and its kin, the first such layer in the list (alphabetical in the file)
                    for (const auto& c : h.channels) {
                        const size_t dot = c.name.rfind('.');
                        if (dot == std::string::npos) {
                            continue;
                        }
                        const std::string_view tail = c.name.substr(dot + 1), layer = c.name.substr(0, dot + 1);
                        if (tail == "R" || tail == "G" || tail == "B") {
                            for (int k = 0; k < 4; ++k) {
                                _pick[k] = find(names[k], layer);
                            }
                            break;
                        }
                    }
                }
                if (_pick[0] < 0 && _pick[1] < 0 && _pick[2] < 0) {
                    const int y = find("Y");
                    if (y < 0) {
                        _err = error(errc::unsupported, _at, "exr: no R, G, B or Y channel");
                        return false;
                    }
                    _pick[0] = _pick[1] = _pick[2] = y;
                    _gray = true;
                }
                return true;
            }

        bool ExrDecoder::_all_half(const openexr::Header& h) const noexcept {
            for (int k = 0; k < 4; ++k) {
                if (_pick[k] >= 0 && h.channels[size_t(_pick[k])].type != 1) {
                    return false;
                }
            }
            return true;
        }

        void ExrDecoder::_place(const openexr::Header& h, const std::vector<openexr::BlockChannel>& bc, const uint8_t* block, int64_t x_at, int64_t by0, int64_t by1,
                    ImageState& s, pixel_format native, unsigned bpp, ConvertRow convert, std::vector<uint8_t>& rows, size_t nx, int64_t y0) noexcept {
            const uint8_t* p = block;
            for (int64_t y = by0; y <= by1; ++y) {
                const uint8_t* at[4] = {nullptr, nullptr, nullptr, nullptr};
                for (size_t c = 0; c < bc.size(); ++c) {
                    if (!openexr::on_line(y, bc[c].ys)) {
                        continue;
                    }
                    for (int k = 0; k < 4; ++k) {
                        if (_pick[k] == int(c)) {
                            at[k] = p;
                        }
                    }
                    p += bc[c].nx * openexr::type_size(bc[c].type);
                }
                _line(h, at, y - y0, x_at, s, native, bpp, convert, rows, nx);
            }
        }

        void ExrDecoder::_place_words(const openexr::Header& h, const std::vector<openexr::BlockChannel>& bc, const uint16_t* words, int64_t x_at, int64_t by0, int64_t by1,
                          ImageState& s, pixel_format native, unsigned bpp, ConvertRow convert, std::vector<uint8_t>& rows, size_t nx, int64_t y0,
                          const uint16_t* lut) noexcept {
            const uint16_t* start[4] = {nullptr, nullptr, nullptr, nullptr};
            const uint16_t* w = words;
            for (size_t c = 0; c < bc.size(); ++c) {
                for (int k = 0; k < 4; ++k) {
                    if (_pick[k] == int(c)) {
                        start[k] = w;
                    }
                }
                w += bc[c].nx * bc[c].ny * (openexr::type_size(bc[c].type) / 2);
            }
            for (int64_t y = by0; y <= by1; ++y) {
                const uint8_t* at[4] = {nullptr, nullptr, nullptr, nullptr};
                for (int k = 0; k < 4; ++k) {
                    if (start[k]) {
                        const auto& c = bc[size_t(_pick[k])];
                        at[k] = reinterpret_cast<const uint8_t*>(start[k] + size_t(y - by0) * c.nx * (openexr::type_size(c.type) / 2));
                    }
                }
                if (lut) {
                    // halves, every channel there (piz_lut's condition)
                    uint8_t* dst = convert ? rows.data() : reinterpret_cast<uint8_t*>(s.pixels.data()) + size_t(y - y0) * s.stride + size_t(x_at) * bpp;
                    interleave_lut(at, dst, nx, channels(native), lut);
                    if (convert) {
                        convert(reinterpret_cast<const std::byte*>(rows.data()), s.pixels.data() + size_t(y - y0) * s.stride + size_t(x_at) * bytes_per_pixel(s.format), nx);
                    }
                } else {
                    _line(h, at, y - y0, x_at, s, native, bpp, convert, rows, nx);
                }
            }
        }

        void ExrDecoder::interleave_lut(const uint8_t* const (&at)[4], uint8_t* dst, size_t nx, unsigned nch, const uint16_t* lut) noexcept {
            const uint16_t* a = reinterpret_cast<const uint16_t*>(at[0]);
            const uint16_t* b = reinterpret_cast<const uint16_t*>(at[1]);
            const uint16_t* c = reinterpret_cast<const uint16_t*>(at[2]);
            uint16_t* d = reinterpret_cast<uint16_t*>(dst);
            if (nch == 4) {
                const uint16_t* e = reinterpret_cast<const uint16_t*>(at[3]);
                for (size_t x = 0; x < nx; ++x) {
                    d[4 * x] = lut[a[x]];
                    d[4 * x + 1] = lut[b[x]];
                    d[4 * x + 2] = lut[c[x]];
                    d[4 * x + 3] = lut[e[x]];
                }
            } else {
                for (size_t x = 0; x < nx; ++x) {
                    d[3 * x] = lut[a[x]];
                    d[3 * x + 1] = lut[b[x]];
                    d[3 * x + 2] = lut[c[x]];
                }
            }
        }

        void ExrDecoder::_line(const openexr::Header& h, const uint8_t* const (&in)[4], int64_t row, int64_t x_at, ImageState& s, pixel_format native, unsigned bpp,
                   ConvertRow convert, std::vector<uint8_t>& rows, size_t nx) noexcept {
            const bool half = native == pixel_format::rgb_f16 || native == pixel_format::rgba_f16;
            const unsigned nch = channels(native);
            if (_zeros.size() < nx * 4) {
                _zeros.assign(nx * 4, 0);
            }
            const uint8_t* at[4];
            int type[4];
            bool plain = true;   // every channel of the native type
            for (unsigned k = 0; k < 4; ++k) {
                at[k] = in[k] ? in[k] : _zeros.data();
                type[k] = _pick[k] >= 0 && in[k] ? h.channels[size_t(_pick[k])].type : (half ? 1 : 2);
                plain = plain && (k >= nch || type[k] == (half ? 1 : 2));
            }
            uint8_t* dst = convert ? rows.data() : reinterpret_cast<uint8_t*>(s.pixels.data()) + size_t(row) * s.stride + size_t(x_at) * bpp;
            if (plain && std::endian::native == std::endian::little) {
                if (half) {
                    interleave<uint16_t>(at, dst, nx, nch);
                } else {
                    interleave<uint32_t>(at, dst, nx, nch);
                }
            } else {
                for (unsigned k = 0; k < nch; ++k) {
                    const uint8_t* src = at[k];
                    if (half) {
                        for (size_t x = 0; x < nx; ++x) {
                            const uint16_t v = openexr::le16(src + 2 * x);
                            std::memcpy(dst + x * bpp + 2 * k, &v, 2);
                        }
                    } else {
                        for (size_t x = 0; x < nx; ++x) {
                            const float v = type[k] == 1 ? half_to_float(openexr::le16(src + 2 * x))
                                            : type[k] == 2 ? std::bit_cast<float>(openexr::le32(src + 4 * x))
                                                           : float(openexr::le32(src + 4 * x));
                            std::memcpy(dst + x * bpp + 4 * k, &v, 4);
                        }
                    }
                }
            }
            if (convert) {
                convert(reinterpret_cast<const std::byte*>(rows.data()), s.pixels.data() + size_t(row) * s.stride + size_t(x_at) * bytes_per_pixel(s.format), nx);
            }
        }

        expected<image, error> exr_read_all(ReaderInput& source, const decode_options& o) {
            vector<byte> all;
            const uint64_t most = stream_limit(o.limits, 16);
            for (;;) {
                const uint8_t* p;
                size_t got;
                if (!source.peek(65536, p, got)) {
                    return unexpected(*source.failure);
                }
                if (got == 0) {
                    break;
                }
                if (all.size() + got > most) {
                    return unexpected(error(errc::too_large, all.size()));
                }
                all.insert(all.end(), reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + got);
                source.consume(got);
            }
            return ExrDecoder(reinterpret_cast<const uint8_t*>(all.data()), all.size(), o).run();
        }
    }

    auto exr::encode(const image& im, const options& o) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::exr_encode(im, o, sink)) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto exr::encode(const image& im, const io::writer& out, const options& o) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::exr_encode(im, o, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}

namespace sgcl::inline v1::codec {
    expected<image, error> exr::decode(span<const byte> data, const decode_options& o) noexcept {
        return detail::ExrDecoder(reinterpret_cast<const uint8_t*>(data.data()), data.size(), o).run();
    }
}

namespace sgcl::inline v1::codec {
    expected<image, error> exr::decode(const io::reader& in, const decode_options& o) {
        detail::ReaderInput source(in);
        return detail::exr_read_all(source, o);
    }
}
