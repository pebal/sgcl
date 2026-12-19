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
        // webp::options, outside the class: a default member initializer of a
        // nested struct is not usable in the enclosing class's default arguments
        struct WebpOptions {
            bool lossless = false;     // VP8L, every pixel as it is; else VP8, its alpha lossless in ALPH
            int quality = 85;          // 1..100: the quality of a lossy file, the effort of a lossless one (cwebp's -q); save's default
            uint32_t loop_count = 0;   // an animation's plays, as frames::loop_count says: 0 forever, n times
        };
    }

    // WebP (RFC 9649): the container, simple and extended (VP8X, ICCP, EXIF,
    // ANIM and ANMF), lossless images (VP8L) and lossy ones (VP8, RFC 6386,
    // their alpha in ALPH). decode gives a still image in the file's own
    // format (rgba8 when it says it has alpha, rgb8 when not) and an
    // animation's first frame on its canvas; frames gives every frame,
    // each the whole canvas in rgba8. decode_options set another pixel
    // format, other limits, no metadata.
    //
    // The canvas of an animation is composed here, by RFC 9649: transparent
    // at the start (the background color of ANIM is a hint, left as
    // libwebp's WebPAnimDecoder and browsers leave it), a frame disposed of
    // cleared to transparent, a frame alpha-blended by RFC 9649's formula
    // in integers, rounded to the nearest. The frames' pixels are libwebp's
    // bit for bit; a blended pixel may differ from WebPAnimDecoder's, whose
    // blend is an approximation in fixed point: by one in alpha, and in a
    // color by up to about 255 / A for a pixel of alpha A.
    //
    // Encoding (src/codec/detail/webp_encoder.h): lossless (VP8L, every pixel as it
    // is, src/codec/detail/vp8l_encoder.h) or lossy (VP8, its alpha lossless in ALPH,
    // src/codec/detail/vp8_encoder.h) at options.quality, cwebp's -q; an animation of
    // whole canvases as ANMF frames of what changed. The image's EXIF and
    // ICC profile are written with it.
    class webp {
    public:
        using families = sgcl::families<family::image_format>;

        using options = detail::WebpOptions;

        // The image, the file in memory read in place
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The image from a stream, read as it comes: memory is the image,
        // its ARGB words and a block of the stream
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

        // Every frame from a stream, read as next() asks; std::invalid_argument
        // when in is empty, before anything is made
        SGCL_API static expected<codec::frames, error> frames(const io::reader& in, const decode_options& o = {});

        // The file of a still image as bytes: errc::invalid_argument for a
        // side past 16384 pixels (VP8's and VP8L's 14 bits) or
        // options.quality outside 1..100 (any other image encodes)
        SGCL_API static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept;

        // The file into a stream, written whole once made (RIFF's size
        // comes first): the same refusals, nothing written; errc::io when
        // the stream fails
        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out, const options& o = {});

        // An animation of whole canvases as bytes, each frame shown for its
        // delay, played options.loop_count times: errc::invalid_argument
        // also for no frame or a frame of another size than the first
        SGCL_API static expected<vector<byte>, error> encode(span<const frame> animation, const options& o = {}) noexcept;

        SGCL_API static expected<void, error> encode(span<const frame> animation, const io::writer& out, const options& o = {});

    private:
        // decode_frames' sniff hands the slice it was given to the entry below
        friend expected<codec::frames, error> detail::decode_frames_from(const slice<const byte>& data, const decode_options& o) noexcept;

        // The frames over bytes with their owner (src/codec/webp.cpp)
        SGCL_API static expected<codec::frames, error> _frames(const slice<const byte>& data, const decode_options& o) noexcept;
    };
}
