//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/apng.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/crc32.h>
#include <src/codec/detail/apng.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/png_decoder.h>
#include <src/core/detail/counted_memory.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    auto ApngFrames::next() noexcept -> expected<optional<frame>, error> {
        if (failed) {
            return unexpected(*failed);
        }
        if (ended) {
            return optional<frame>();
        }
        auto r = _next();
        if (!r) {
            failed = r.error();
        }
        if (!r || ended) {
            sgcl::detail::CountedVector<uint8_t>().swap(saved);   // the work ended: its rectangle given back
        }
        return r;
    }

    bool ApngFrames::start(error& e) noexcept {
            const uint8_t* p = _p();
            const size_t n = data.size();
            // shorter than the signature: the data ends (as png::decode says)
            // where what there is begins it
            if (n < 8 && (n == 0 || std::memcmp(p, "\x89PNG\r\n\x1a\n", n) == 0)) {
                e = error(errc::unexpected_end, n, "png: the data ends in the signature");
                return false;
            }
            if (n < 8 || std::memcmp(p, "\x89PNG\r\n\x1a\n", 8) != 0) {
                e = error(errc::corrupt, 0, "png: not a PNG signature");
                return false;
            }
            at = 8;
            for (;;) {
                uint32_t type, length;
                const uint8_t* body;
                if (!_chunk(type, length, body, e)) {
                    return false;
                }
                if (type == png_tag("IHDR")) {
                    if (length != 13) {
                        e = error(errc::corrupt, at, "png: IHDR of another size than 13");
                        return false;
                    }
                    ihdr.assign(body, body + 13);
                    width = png_be32(body);
                    height = png_be32(body + 4);
                    if (auto c = check_size(width, height, options.limits, at)) {
                        e = *c;
                        return false;
                    }
                    canvas_format = body[8] == 16 ? pixel_format::rgba16 : pixel_format::rgba8;
                } else if (ihdr.empty()) {
                    e = error(errc::corrupt, at, "png: the first chunk is not IHDR");
                    return false;
                } else if (type == png_tag("PLTE")) {
                    plte.assign(body, body + length);
                } else if (type == png_tag("tRNS")) {
                    trns.assign(body, body + length);
                } else if (type == png_tag("acTL") && length == 8) {
                    animated = true;
                    declared = png_be32(body);
                    plays = png_be32(body + 4);
                    if (declared == 0) {
                        // PNG 3rd ed., acTL: "0 is not a valid value"
                        e = error(errc::corrupt, at, "png: acTL of no frame");
                        return false;
                    }
                } else if (type == png_tag("fcTL") || type == png_tag("IDAT") || type == png_tag("IEND")) {
                    return true;   // at the chunk itself: the frames begin there
                }
                at += 12 + size_t(length);
            }
        }

    bool ApngFrames::_chunk(uint32_t& type, uint32_t& length, const uint8_t*& body, error& e) const noexcept {
        const uint8_t* p = _p();
        const size_t n = data.size();
        if (n - at < 12) {
            e = error(errc::unexpected_end, at, "png: the data ends in a chunk");
            return false;
        }
        length = png_be32(p + at);
        type = png_be32(p + at + 4);
        if (length > 0x7FFFFFFFu || n - at - 12 < length) {
            e = error(length > 0x7FFFFFFFu ? errc::corrupt : errc::unexpected_end, at, "png: a chunk past the data");
            return false;
        }
        body = p + at + 8;
        hash::crc32 c;
        c.update(span<const byte>(reinterpret_cast<const byte*>(p + at + 4), size_t(length) + 4));
        if (c.value() != png_be32(body + length)) {
            e = error(errc::checksum, at, "png: a chunk's CRC does not match");
            return false;
        }
        return true;
    }

    void ApngFrames::_put_chunk(std::vector<uint8_t>& out, const char* type, const uint8_t* body, size_t n) {
        uint8_t head[8];
        png_put32(head, uint32_t(n));
        std::memcpy(head + 4, type, 4);
        out.insert(out.end(), head, head + 8);
        out.insert(out.end(), body, body + n);
        hash::crc32 c;
        c.update(span<const byte>(reinterpret_cast<const byte*>(out.data() + out.size() - n - 4), n + 4));
        uint8_t tail[4];
        png_put32(tail, c.value());
        out.insert(out.end(), tail, tail + 4);
    }

    auto ApngFrames::_decode(uint32_t w, uint32_t h, const std::vector<ApngPiece>& pieces, uint64_t bytes) -> expected<image, error> {
            // the frame's header as a PNG's (IHDR of its sides, the file's
            // PLTE and tRNS: a few hundred bytes); its data then given to
            // the decoder in place, piece by piece (memory survey E8)
            std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
            std::vector<uint8_t> head(ihdr.begin(), ihdr.end());
            png_put32(head.data(), w);
            png_put32(head.data() + 4, h);
            _put_chunk(png, "IHDR", head.data(), head.size());
            if (!plte.empty()) {
                _put_chunk(png, "PLTE", plte.data(), plte.size());
            }
            if (!trns.empty()) {
                _put_chunk(png, "tRNS", trns.data(), trns.size());
            }
            decode_options o = options;
            o.want = canvas_format;
            o.metadata = false;
            MemoryInput in(span<const byte>(reinterpret_cast<const byte*>(png.data()), png.size()));
            PngDecoder<MemoryInput> d(in, o);
            if (!d.frame_start(bytes)) {
                return unexpected(d.failure());
            }
            for (const ApngPiece& piece : pieces) {
                if (!d.frame_data(piece.data, piece.size)) {
                    return unexpected(d.failure());
                }
            }
            return d.frame_end();
        }

    auto ApngFrames::_next() -> expected<optional<frame>, error> {
        error e;
        if (!animated) {
            // a still PNG: one frame, the image
            ended = true;
            MemoryInput in(data);
            auto im = PngDecoder<MemoryInput>(in, options).run();
            if (!im) {
                return unexpected(im.error());
            }
            ++given;
            return optional<frame>(frame{*im, duration()});
        }
        if (given == declared) {
            // acTL's count must be the number of fcTL chunks (PNG 3rd
            // ed., acTL): one more after the last frame is an error.
            // What follows is walked to IEND; a chunk that cannot be
            // read there ends the animation as before
            ended = true;
            for (;;) {
                uint32_t type, length;
                const uint8_t* body;
                if (!_chunk(type, length, body, e) || type == png_tag("IEND")) {
                    return optional<frame>();
                }
                if (type == png_tag("fcTL")) {
                    return unexpected(error(errc::corrupt, at, "png: more frames than acTL declares"));
                }
                at += 12 + size_t(length);
            }
        }
        // the next fcTL, past chunks of no frame (the default image when
        // it is not one, ancillary chunks)
        ApngControl c;
        bool have_control = false;
        for (;;) {
            uint32_t type, length;
            const uint8_t* body;
            if (!_chunk(type, length, body, e)) {
                return unexpected(e);
            }
            if (type == png_tag("IEND")) {
                // fewer frames than acTL declares: an error (PNG 3rd ed.,
                // acTL), as the animation of no frame always was
                return unexpected(error(errc::corrupt, at, given == 0 ? "png: an animation of no frame"
                                                                      : "png: fewer frames than acTL declares"));
            }
            if (type == png_tag("fcTL")) {
                if (length != 26) {
                    return unexpected(error(errc::corrupt, at, "png: fcTL of another size than 26"));
                }
                c.sequence = png_be32(body);
                c.width = png_be32(body + 4);
                c.height = png_be32(body + 8);
                c.x = png_be32(body + 12);
                c.y = png_be32(body + 16);
                c.delay_num = uint16_t(body[20] << 8 | body[21]);
                c.delay_den = uint16_t(body[22] << 8 | body[23]);
                c.dispose = body[24];
                c.blend = body[25];
                if (c.sequence != sequence++) {
                    return unexpected(error(errc::corrupt, at, "png: fcTL out of its sequence"));
                }
                if (c.width == 0 || c.height == 0 || c.x > width || c.y > height || c.width > width - c.x || c.height > height - c.y ||
                    c.dispose > 2 || c.blend > 1) {
                    return unexpected(error(errc::corrupt, at, "png: fcTL of a rectangle outside the canvas, or a dispose or blend outside the list"));
                }
                if (given == 0 && !idat_done) {
                    // before IDAT: the default image is the first frame, the whole canvas
                    idat_frame = true;
                    if (c.x != 0 || c.y != 0 || c.width != width || c.height != height) {
                        return unexpected(error(errc::corrupt, at, "png: the default image as a frame of other than the canvas"));
                    }
                }
                at += 12 + size_t(length);
                have_control = true;
                break;
            }
            if (type == png_tag("IDAT")) {
                // the default image, not a frame: past its chunks
                idat_done = true;
            }
            at += 12 + size_t(length);
        }
        // the frame's data: IDAT (the first frame, the default image) or fdAT
        // the frame's data: where its pieces lie in the file (a few bytes a
        // chunk), decoded there, not gathered into a copy (memory survey E8)
        std::vector<ApngPiece> pieces;
        uint64_t bytes = 0;
        const bool from_idat = given == 0 && idat_frame && !idat_done;
        const uint64_t most = stream_limit(options.limits, 8);
        for (;;) {
            uint32_t type, length;
            const uint8_t* body;
            if (!_chunk(type, length, body, e)) {
                return unexpected(e);
            }
            if (from_idat && type == png_tag("IDAT")) {
                if (length) {
                    pieces.push_back(ApngPiece{body, length});
                    bytes += length;
                }
            } else if (!from_idat && type == png_tag("fdAT")) {
                if (length < 4 || png_be32(body) != sequence++) {
                    return unexpected(error(errc::corrupt, at, "png: fdAT out of its sequence"));
                }
                if (length > 4) {
                    pieces.push_back(ApngPiece{body + 4, length - 4});
                    bytes += length - 4;
                }
            } else if (bytes || type == png_tag("fcTL") || type == png_tag("IEND")) {
                break;
            }
            if (bytes > most) {
                return unexpected(error(errc::too_large, at));
            }
            at += 12 + size_t(length);
        }
        if (from_idat) {
            idat_done = true;
        }
        if (!bytes) {
            return unexpected(error(errc::corrupt, at, "png: a frame without its data"));
        }
        (void)have_control;
        auto picture = _decode(c.width, c.height, pieces, bytes);
        if (!picture) {
            return unexpected(picture.error());
        }
        if (!canvas) {
            canvas.emplace(width, height, canvas_format);   // transparent black
            note_output(image_bytes(width, height, canvas_format));   // for the fuzzing's memory mode (input.h)
        }
        _dispose_last();
        const unsigned bpp = bytes_per_pixel(canvas_format);
        auto& cs = ImageAccess::state(*canvas);
        const auto& ps = ImageAccess::state(*picture);
        const size_t rect_row = size_t(c.width) * bpp;
        uint8_t* base = reinterpret_cast<uint8_t*>(cs.pixels.data()) + size_t(c.y) * cs.stride + size_t(c.x) * bpp;
        // dispose previous: the rectangle kept as it is before the frame
        // (the first frame's previous is the transparent canvas)
        const uint8_t dispose = given == 0 && c.dispose == 2 ? 1 : c.dispose;
        if (dispose == 2) {
            saved.resize(rect_row * c.height);
            for (uint32_t r = 0; r < c.height; ++r) {
                sgcl::detail::copy_bytes(saved.data() + r * rect_row, base + size_t(r) * cs.stride, rect_row);
            }
        }
        const uint8_t* src = reinterpret_cast<const uint8_t*>(ps.pixels.data());
        for (uint32_t r = 0; r < c.height; ++r) {
            uint8_t* d = base + size_t(r) * cs.stride;
            const uint8_t* s = src + size_t(r) * ps.stride;
            if (c.blend == 0) {
                sgcl::detail::copy_bytes(d, s, rect_row);
            } else if (canvas_format == pixel_format::rgba8) {
                blend_row8(d, s, c.width);
            } else {
                blend_row16(d, s, c.width);
            }
        }
        last = c;
        last.dispose = dispose;
        dispose_pending = true;
        ++given;
        const uint32_t den = c.delay_den ? c.delay_den : 100;
        const int64_t ns = int64_t(c.delay_num) * 1'000'000'000 / den;
        const image shown = options.want && *options.want != canvas_format ? canvas->convert(*options.want) : canvas->clone();
        return optional<frame>(frame{shown, duration(std::chrono::nanoseconds(ns))});
    }

    void ApngFrames::_dispose_last() noexcept {
        if (!dispose_pending) {
            return;
        }
        dispose_pending = false;
        if (last.dispose == 0) {
            return;
        }
        const unsigned bpp = bytes_per_pixel(canvas_format);
        auto& cs = ImageAccess::state(*canvas);
        const size_t rect_row = size_t(last.width) * bpp;
        uint8_t* base = reinterpret_cast<uint8_t*>(cs.pixels.data()) + size_t(last.y) * cs.stride + size_t(last.x) * bpp;
        for (uint32_t r = 0; r < last.height; ++r) {
            if (last.dispose == 1) {
                sgcl::detail::fill_bytes(base + size_t(r) * cs.stride, 0, rect_row);
            } else {
                sgcl::detail::copy_bytes(base + size_t(r) * cs.stride, saved.data() + r * rect_row, rect_row);
            }
        }
    }

    void ApngFrames::blend_row8(uint8_t* d, const uint8_t* s, uint32_t n) noexcept {
        for (uint32_t x = 0; x < n; ++x, d += 4, s += 4) {
            const unsigned sa = s[3];
            if (sa == 255) {
                std::memcpy(d, s, 4);
            } else if (sa != 0) {
                const unsigned da = d[3];
                const unsigned u = sa * 255, v = (255 - sa) * da, al = u + v;   // the alpha, times 255
                for (int k = 0; k < 3; ++k) {
                    d[k] = uint8_t((s[k] * u + d[k] * v + al / 2) / al);
                }
                d[3] = uint8_t((al + 127) / 255);
            }
        }
    }

    void ApngFrames::blend_row16(uint8_t* d, const uint8_t* s, uint32_t n) noexcept {
        for (uint32_t x = 0; x < n; ++x, d += 8, s += 8) {
            uint16_t sp[4], dp[4];
            std::memcpy(sp, s, 8);
            std::memcpy(dp, d, 8);
            const uint64_t sa = sp[3];
            if (sa == 65535) {
                std::memcpy(d, s, 8);
            } else if (sa != 0) {
                const uint64_t u = sa * 65535, v = (65535 - sa) * dp[3], al = u + v;
                for (int k = 0; k < 3; ++k) {
                    dp[k] = uint16_t((sp[k] * u + dp[k] * v + al / 2) / al);
                }
                dp[3] = uint16_t((al + 32767) / 65535);
                std::memcpy(d, dp, 8);
            }
        }
    }

    expected<frames, error> apng_frames(const slice<const byte>& data, vector<byte> own, const decode_options& o) noexcept {
        if (o.want && !valid(*o.want)) {
            return unexpected(error(errc::invalid_argument, 0, "png: decode_options.want outside the list"));
        }
        auto s = make_tracked<ApngFrames>();
        s->own = std::move(own);
        s->data = s->own.empty() ? data : std::as_const(s->own).as_slice();
        s->options = o;
        error e;
        if (!s->start(e)) {
            return unexpected(e);
        }
        if (!s->animated) {
            s->plays = 1;
        }
        tracked_ptr<FramesState> state = std::move(s);
        return FramesAccess::make(state);
    }

    expected<frames, error> apng_frames(ReaderInput& source, const decode_options& o) {
        const uint64_t most = stream_limit(o.limits, 8);
        vector<byte> all;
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
        if (all.empty()) {
            return unexpected(error(errc::unexpected_end, 0, "png: an empty stream"));
        }
        return apng_frames(slice<const byte>(), std::move(all), o);
    }

    pixel_format apng_format(span<const frame> animation) noexcept {
        bool color = false, alpha_any = false, deep = false;
        for (const frame& f : animation) {
            const pixel_format p = f.picture.format();
            color = color || !gray(p);
            alpha_any = alpha_any || alpha(p);
            deep = deep || wide(p) || floating(p);
        }
        if (color) {
            return alpha_any ? (deep ? pixel_format::rgba16 : pixel_format::rgba8) : (deep ? pixel_format::rgb16 : pixel_format::rgb8);
        }
        return alpha_any ? (deep ? pixel_format::gray_alpha16 : pixel_format::gray_alpha8) : (deep ? pixel_format::gray16 : pixel_format::gray8);
    }
}
