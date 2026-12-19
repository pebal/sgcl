//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/pixels.h>
#include <sgcl/core/detail/os.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <sgcl/codec/detail/pixels.h>
#include <src/codec/detail/png_encoder.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// APNG (PNG 3rd ed., the animation chunks acTL, fcTL and fdAT): the frames
// of an animated PNG read one by one and composed on the canvas, and an
// animation written as one.
namespace sgcl::inline v1::codec::detail {
    SGCL_INLINE_HOT uint32_t png_be32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }

    SGCL_INLINE_HOT void png_put32(uint8_t* p, uint32_t v) noexcept {
        p[0] = uint8_t(v >> 24);
        p[1] = uint8_t(v >> 16);
        p[2] = uint8_t(v >> 8);
        p[3] = uint8_t(v);
    }

    // A frame's control chunk: the rectangle, the delay, what follows it
    struct ApngControl {
        uint32_t sequence = 0, width = 0, height = 0, x = 0, y = 0;
        uint16_t delay_num = 0, delay_den = 0;
        uint8_t dispose = 0;   // 0 none, 1 background (transparent black), 2 previous
        uint8_t blend = 0;     // 0 source, 1 over
    };

    // A piece of a frame's data in the file: an IDAT's body, an fdAT's
    // after its sequence number
    struct ApngPiece {
        const uint8_t* data;
        uint32_t size;
    };

    // The frames of a PNG over its whole bytes: each frame's data (the
    // default image's IDAT when a fcTL comes before it, else fdAT after
    // each fcTL) decoded by PngDecoder in place, piece by piece, after a
    // header of its own (IHDR of the frame's sides, the file's PLTE and
    // tRNS), into the canvas's format (rgba8, rgba16 for 16-bit samples)
    // and drawn on the canvas as the frame's blend says, disposed as it
    // says after it is given. A PNG without acTL is one frame, its image.
    struct ApngFrames final : FramesState {
        slice<const byte> data;   // the file: the program's bytes, or own's
        vector<byte> own;         // a stream's bytes, read whole
        decode_options options;
        vector<uint8_t> ihdr, plte, trns;   // managed, as the frames' state (DESIGN 886)
        bool animated = false;
        uint32_t declared = 0;    // acTL's frames
        uint32_t given = 0;
        size_t at = 0;            // the next chunk's offset
        uint32_t sequence = 0;    // the next sequence number expected
        bool idat_frame = false;  // the default image is the first frame
        bool idat_done = false;
        optional<image> canvas;
        // A dispose-previous frame's rectangle as it was: counted (DESIGN
        // 1417; managed before, DESIGN 886, each frame's larger rectangle
        // leaving the last to the sweep), at most the canvas's bytes, let go
        // of when the frames end or fail (CodecCountedApng, tests/codec/apng_palette.cpp)
        sgcl::detail::CountedVector<uint8_t> saved;
        ApngControl last;
        bool dispose_pending = false;
        optional<error> failed;
        bool ended = false;
        pixel_format canvas_format = pixel_format::rgba8;

        SGCL_API expected<optional<frame>, error> next() noexcept override;

        // The header: IHDR, PLTE, tRNS, acTL up to the first image data
        SGCL_API bool start(error& e) noexcept;

    private:
        const uint8_t* _p() const noexcept {
            return reinterpret_cast<const uint8_t*>(data.data());
        }

        // The chunk at `at`, its CRC checked; `at` is left on it
        SGCL_API bool _chunk(uint32_t& type, uint32_t& length, const uint8_t*& body, error& e) const noexcept;

        SGCL_API static void _put_chunk(std::vector<uint8_t>& out, const char* type, const uint8_t* body, size_t n);

        SGCL_API expected<image, error> _decode(uint32_t w, uint32_t h, const std::vector<ApngPiece>& pieces, uint64_t bytes);

        SGCL_API expected<optional<frame>, error> _next();

        // What the frame before asked to be done after it was shown
        SGCL_API void _dispose_last() noexcept;

    public:
        // Over: the frame's pixel over the canvas's, straight alpha (the
        // composition the specification gives, to the nearest value)
        SGCL_API static void blend_row8(uint8_t* d, const uint8_t* s, uint32_t n) noexcept;

        SGCL_API static void blend_row16(uint8_t* d, const uint8_t* s, uint32_t n) noexcept;
    };

    SGCL_API expected<frames, error> apng_frames(const slice<const byte>& data, vector<byte> own, const decode_options& o) noexcept;

    // A stream to its end (APNG's frames are read from the bytes whole):
    // at most 8 bytes a pixel of limits.max_pixels and 64 MB more
    SGCL_API expected<frames, error> apng_frames(ReaderInput& source, const decode_options& o);

    // The delay of a frame as fcTL's fraction of a second: milliseconds over
    // 1000 while they fit 16 bits, hundredths up to 655 s, whole seconds past
    SGCL_INLINE_HOT void apng_delay(const duration& d, uint16_t& num, uint16_t& den) noexcept {
        const int64_t ns = d.nanoseconds();
        const int64_t ms = ns <= 0 ? 0 : ns / 1'000'000 + (ns % 1'000'000 >= 500'000 ? 1 : 0);
        if (ms <= 65535) {
            num = uint16_t(ms);
            den = 1000;
        } else if ((ms + 5) / 10 <= 65535) {
            num = uint16_t((ms + 5) / 10);
            den = 100;
        } else {
            num = uint16_t(std::min<int64_t>((ms + 500) / 1000, 65535));
            den = 1;
        }
    }

    // The format of an animation's PNG: gray only when every frame is, alpha
    // when one has it, 16 bits when one has more than 8
    SGCL_API pixel_format apng_format(span<const frame> animation) noexcept;

    // The APNG encoder: the first frame the default image (IDAT, its
    // metadata with it), each later one the rectangle of what changed since
    // the frame before (one pixel when nothing did), replacing it (blend
    // source, dispose none); acTL's plays the options' loop_count
    template<class Sink>
    bool apng_encode(span<const frame> animation, int level, uint32_t loop_count, Sink& sink) noexcept(NothrowSink<Sink>) {
        if (animation.size() == 0) {
            sink.failure = error(errc::invalid_argument, 0, "png: an animation of no frame");
            return false;
        }
        const uint32_t w = animation[0].picture.width(), h = animation[0].picture.height();
        for (const frame& f : animation) {
            if (f.picture.width() != w || f.picture.height() != h) {
                sink.failure = error(errc::invalid_argument, 0, "png: an animation's frames of different sizes");
                return false;
            }
        }
        if (animation.size() > 0x7FFFFFFFu || w > PngChunkMax || h > PngChunkMax) {
            sink.failure = error(errc::invalid_argument, 0, "png: more frames or a side past 2^31 - 1");
            return false;
        }
        const pixel_format f = apng_format(animation);
        auto as = [&](const image& im) { return im.format() == f ? im : im.convert(f); };
        image prev = as(animation[0].picture);
        PngEncoder<Sink> first(prev, level, sink);
        uint32_t sequence = 0;
        auto control = [&](uint32_t x, uint32_t y, uint32_t cw, uint32_t ch, const duration& d) {
            uint8_t c[26];
            png_put32(c, sequence++);
            png_put32(c + 4, cw);
            png_put32(c + 8, ch);
            png_put32(c + 12, x);
            png_put32(c + 16, y);
            uint16_t num, den;
            apng_delay(d, num, den);
            c[20] = uint8_t(num >> 8);
            c[21] = uint8_t(num);
            c[22] = uint8_t(den >> 8);
            c[23] = uint8_t(den);
            c[24] = 0;   // dispose none
            c[25] = 0;   // blend source
            return first.chunk("fcTL", c, 26);
        };
        if (!first.header()) {
            return false;
        }
        uint8_t actl[8];
        png_put32(actl, uint32_t(animation.size()));
        png_put32(actl + 4, loop_count);
        if (!first.chunk("acTL", actl, 8) || !control(0, 0, w, h, animation[0].delay) || !first.data()) {
            return false;
        }
        const unsigned bpp = bytes_per_pixel(f);
        for (size_t k = 1; k < animation.size(); ++k) {
            image cur = as(animation[k].picture);
            // the rectangle of what differs from the frame before
            uint32_t x0 = w, y0 = h, x1 = 0, y1 = 0;
            const auto& a = ImageAccess::state(cur);
            const auto& b = ImageAccess::state(prev);
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* ra = reinterpret_cast<const uint8_t*>(a.pixels.data()) + size_t(y) * a.stride;
                const uint8_t* rb = reinterpret_cast<const uint8_t*>(b.pixels.data()) + size_t(y) * b.stride;
                if (std::memcmp(ra, rb, a.stride) == 0) {
                    continue;
                }
                uint32_t l = 0, r = w - 1;
                while (std::memcmp(ra + size_t(l) * bpp, rb + size_t(l) * bpp, bpp) == 0) {
                    ++l;
                }
                while (std::memcmp(ra + size_t(r) * bpp, rb + size_t(r) * bpp, bpp) == 0) {
                    --r;
                }
                x0 = std::min(x0, l);
                x1 = std::max(x1, r);
                y0 = std::min(y0, y);
                y1 = y;
            }
            if (x0 > x1) {
                x0 = y0 = x1 = y1 = 0;   // nothing changed: one pixel, as it was
            }
            const image part = x0 == 0 && y0 == 0 && x1 == w - 1 && y1 == h - 1 ? cur : cur.cropped(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
            if (!control(x0, y0, x1 - x0 + 1, y1 - y0 + 1, animation[k].delay)) {
                return false;
            }
            PngEncoder<Sink> e(part, level, sink);
            if (!e.data(&sequence)) {
                return false;
            }
            prev = cur;
        }
        return first.end();
    }
}
