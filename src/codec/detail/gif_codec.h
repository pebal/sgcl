//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoder and the encoder of
// sgcl/codec/gif.h, which its source and the module's other sources
// instantiate
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/codec/detail/gif_decoder.h>
#include <src/codec/detail/input.h>
#include <sgcl/core/make_tracked.h>

#include <chrono>
#include <cstdint>

namespace sgcl::inline v1::codec {
    namespace detail {
        // The frames of a GIF over an input of MemoryInput's shape; the
        // bytes (their owner held) or the stream kept with it
        template<class Input>
        struct GifFrames final : FramesState {
            slice<const byte> data;       // the bytes read from memory (empty for a stream)
            Input input;
            decode_options options;
            GifDecoder<Input> decoder;
            optional<error> failed;
            bool ended = false;
            bool given = false;     // a frame given: a file of none is an error at its end, as decode's
            bool reading = false;   // in a read of the stream; still set after one that threw
            // The decoder's plain memory (its canvas, its copy for disposal
            // 3, the indices, the LZW tables), counted after each frame
            // (DESIGN 1417): frames let go of mid-animation bring their
            // cycle; release() at the end or the first failure gives it back
            compress::detail::CountedBytes counted;

            template<class Source>
            SGCL_INLINE_HOT GifFrames(const slice<const byte>& d, const Source& source, const decode_options& o) noexcept
            : data(d), input(source), options(o), decoder(input, options) {
            }

            // A read of the stream that threw leaves the decoder in the
            // middle of a block: the reading stops there, errc::io after it
            expected<optional<frame>, error> next() noexcept(NothrowInput<Input>) override {
                if constexpr (NothrowInput<Input>) {
                    auto r = _next();
                    counted.set(decoder.held_bytes());
                    return r;
                } else {
                    if (reading && !failed) {
                        failed = error(errc::io, input.offset(), "gif: a read of the stream threw before");
                        decoder.release();   // the first failure ends the work: the decoder's memory given back now
                    }
                    reading = true;
                    auto r = _next();
                    reading = false;
                    counted.set(decoder.held_bytes());
                    return r;
                }
            }

        private:
            expected<optional<frame>, error> _next() noexcept(NothrowInput<Input>) {
                if (failed) {
                    return unexpected(*failed);
                }
                if (ended) {
                    return optional<frame>();
                }
                switch (decoder.next()) {
                    case GifDecoder<Input>::Step::frame: {
                        plays = decoder.plays();
                        given = true;
                        const auto ms = std::chrono::milliseconds(int64_t(decoder.delay()) * 10);
                        return optional<frame>(frame{decoder.picture(), duration(ms)});
                    }
                    case GifDecoder<Input>::Step::end:
                        plays = decoder.plays();
                        decoder.release();
                        if (!given) {
                            // as gif_first: no image in the file
                            failed = error(errc::corrupt, input.offset(), "gif: no image");
                            return unexpected(*failed);
                        }
                        ended = true;
                        return optional<frame>();
                    default:
                        failed = *decoder.failure();
                        decoder.release();
                        return unexpected(*failed);
                }
            }
        };

        template<class Input, class Source>
        expected<frames, error> gif_frames(const slice<const byte>& data, const Source& source, const decode_options& o) noexcept(NothrowInput<Input>) {
            if (o.want && !valid(*o.want)) {
                return unexpected(error(errc::invalid_argument, 0, "gif: decode_options.want outside the list"));
            }
            auto s = make_tracked<GifFrames<Input>>(data, source, o);
            if (!s->decoder.start()) {
                return unexpected(*s->decoder.failure());
            }
            s->width = s->decoder.width();
            s->height = s->decoder.height();
            s->plays = s->decoder.plays();
            tracked_ptr<FramesState> state = std::move(s);
            return FramesAccess::make(state);
        }

        template<class Input>
        expected<image, error> gif_first(Input& in, const decode_options& o) noexcept(NothrowInput<Input>) {
            if (o.want && !valid(*o.want)) {
                return unexpected(error(errc::invalid_argument, 0, "gif: decode_options.want outside the list"));
            }
            // on the stack: its error holds tracked words (Rule 1)
            GifDecoder<Input> d(in, o);
            d.canvas_as_image();   // one frame: its canvas is the image
            if (!d.start()) {
                return unexpected(*d.failure());
            }
            switch (d.next()) {
                case GifDecoder<Input>::Step::frame:
                    return d.take_picture();
                case GifDecoder<Input>::Step::end:
                    return unexpected(error(errc::corrupt, in.offset(), "gif: no image"));
                default:
                    return unexpected(*d.failure());
            }
        }
    }
}
