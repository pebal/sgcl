//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoder and the encoder of
// sgcl/codec/png.h, which its source and the module's other sources
// instantiate
#include <sgcl/codec/error.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/png.h>
#include <sgcl/core/aliases.h>
#include <src/codec/detail/apng.h>
#include <src/codec/detail/output.h>
#include <src/codec/detail/png_encoder.h>
#include <src/codec/detail/png_palette.h>

namespace sgcl::inline v1::codec {
    namespace detail {
        template<class Sink>
        bool png_still(const image& im, const PngOptions& o, Sink& sink) noexcept(NothrowSink<Sink>) {
            if (o.colors != 0 && (o.colors < 2 || o.colors > 256)) {
                sink.failure = error(errc::invalid_argument, 0, "png: options.colors other than 0 or 2..256");
                return false;
            }
            if (o.colors == 0) {
                return PngEncoder<Sink>(im, o.level.value(), sink).run();
            }
            const PngPalette p = png_palette(im, unsigned(o.colors), o.dither);
            return PngEncoder<Sink>(im, o.level.value(), sink, PngChunkMax, &p).run();
        }

        template<class Sink>
        bool png_animation(span<const frame> animation, const PngOptions& o, Sink& sink) noexcept(NothrowSink<Sink>) {
            if (o.colors != 0) {
                sink.failure = error(errc::invalid_argument, 0, "png: options.colors with an animation (a palette is for a still image)");
                return false;
            }
            return apng_encode(animation, o.level.value(), o.loop_count, sink);
        }
    }
}
