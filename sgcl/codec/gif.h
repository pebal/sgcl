//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/family.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/writer.h>

#include <cstdint>

namespace sgcl::inline v1::codec {
    namespace detail {
        // gif::options, outside the class: a default member initializer of a
        // nested struct is not usable in the enclosing class's default arguments
        struct GifOptions {
            int colors = 256;          // 2..256: the most entries of a palette, a transparent one counted
            bool dither = true;        // Floyd–Steinberg where the image has more colors than the palette
            uint32_t loop_count = 0;   // an animation's plays, as frames::loop_count says: 0 forever, 1 once, n times
        };
    }

    // GIF (GIF87a and GIF89a): every frame on the whole canvas, with its
    // transparency and disposal (src/codec/detail/gif_decoder.h), the loop count of
    // NETSCAPE2.0. decode gives the first frame as an image, frames all of
    // them; each rgba8 unless decode_options.want asks for another format.
    //
    // Encoding (GIF89a, src/codec/detail/gif_encoder.h): a still image, or an
    // animation of whole canvases (frames as frames::next gives them), each
    // frame with a palette of its own: the image's colors as they are when
    // they fit, else median cut and, unless options.dither is false,
    // Floyd–Steinberg; alpha below 128 transparent. An animation's frames
    // after the first cover what changed, their disposal chosen here.
    class gif {
    public:
        using families = sgcl::families<family::image_format>;

        using options = detail::GifOptions;

        // The first frame, the file in memory read in place
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The first frame, from a stream read as far as it goes
        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // Every frame, read one by one as next() asks, in place. The bytes
        // of an object that gives them (family::bytes: a vector<byte>, a
        // string, a slice, a class of the program) are kept with their
        // owner while the frames live, no copy, where the object has an
        // as_slice() of its own, copied once where it has none (DESIGN 887,
        // 1011)
        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<codec::frames, error> frames(const B& data, const decode_options& o = {}) noexcept(noexcept(slice<const byte>(data))) {
            return _frames(slice<const byte>(data), o);
        }

        // An expected of such an object, passed whole
        // (frames(io::read_file(p))), is taken as its value: kept as the
        // object is; without a value, bad_expected_access<E> with the error's
        // message, as frames(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<codec::frames, error> frames(const expected<B, E>& data, const decode_options& o = {}) {
            return frames(data.value(), o);
        }

        // Bytes from anywhere else (a std::vector, a std::array, a buffer
        // on the stack): copied once into a buffer the frames keep
        SGCL_API static expected<codec::frames, error> frames(span<const byte> data, const decode_options& o = {}) noexcept;

        // Every frame from a stream, read as next() asks: memory the canvas
        // and a block of the stream, not the file; std::invalid_argument when
        // in is empty, before anything is made
        SGCL_API static expected<codec::frames, error> frames(const io::reader& in, const decode_options& o = {});

        // The file of a still image as bytes: errc::invalid_argument for a
        // side past 65535 pixels (the logical screen's 16 bits) or
        // options.colors outside 2..256 (any other image encodes)
        SGCL_API static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept;

        // The file into a stream: the same refusals, nothing written;
        // errc::io when the stream fails, at the offset of the bytes
        // written before
        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out, const options& o = {});

        // An animation of whole canvases as bytes, each frame shown for its
        // delay, played options.loop_count times: errc::invalid_argument
        // also for no frame or a frame of another size than the first
        SGCL_API static expected<vector<byte>, error> encode(span<const frame> animation, const options& o = {}) noexcept;

        SGCL_API static expected<void, error> encode(span<const frame> animation, const io::writer& out, const options& o = {});

    private:
        // decode_frames' sniff hands the slice it was given to the entry below
        friend expected<codec::frames, error> detail::decode_frames_from(const slice<const byte>& data, const decode_options& o) noexcept;

        // The frames over bytes with their owner (src/codec/gif.cpp)
        SGCL_API static expected<codec::frames, error> _frames(const slice<const byte>& data, const decode_options& o) noexcept;
    };
}
