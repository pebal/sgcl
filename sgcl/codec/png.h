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
#include <sgcl/compress/level.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/writer.h>

#include <cstdint>

namespace sgcl::inline v1::codec {
    // PNG: every color type and bit depth, Adam7, tRNS, the CRC of every
    // chunk and the Adler-32 of the image data checked; EXIF (eXIf) and
    // the ICC profile (iCCP) kept as bytes. The image comes in the file's
    // own pixel format unless decode_options.want asks for another
    // (src/codec/detail/png_decoder.h says which is which). An APNG decodes to its
    // default image; frames gives its frames (src/codec/detail/apng.h), a PNG of no
    // animation one frame.
    //
    // Encoding: any image, as the PNG type that holds its format (8 or 16
    // bits a channel; cmyk8 as truecolor), each row filtered adaptively,
    // the zlib stream at options.level; EXIF and the ICC profile of the
    // image written as eXIf and iCCP (left out past 2^31 - 1 bytes, what a
    // chunk holds). Not interlaced. With options.colors, a palette of at
    // most that many entries (src/codec/detail/png_palette.h): the image's own colors
    // when they fit, quantized otherwise. An animation of whole canvases is
    // written as APNG.
    namespace detail {
        // PNG's default level, a constant: copied, not made by
        // compress::level(int), which may throw, so that the options and
        // the forms that take them by default are noexcept
        inline constexpr compress::level PngLevel{7};

        // png::options, outside the class: a default member initializer of a
        // nested struct is not usable in the enclosing class's default arguments
        struct PngOptions {
            compress::level level = PngLevel;   // compress's: 0 stores, 1 fastest, 9 smallest; 7 the default here, the first of the chain levels (the filtered strategy, libpng's size)
            int colors = 0;                     // 0: the image's own type; 2..256: a palette of at most that many entries (a still image)
            bool dither = true;                 // Floyd–Steinberg where a palette is quantized
            uint32_t loop_count = 0;            // an animation's plays, as frames::loop_count says: 0 forever, n times
        };
    }

    class png {
    public:
        using families = sgcl::families<family::image_format>;

        using options = detail::PngOptions;

        // The file in memory, read in place
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The file from a stream, read as it comes: memory is the image and
        // a constant (a block of the stream, the window of the zlib stream,
        // three rows), not the file
        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // Every frame of an APNG, read one by one as next() asks (a PNG of
        // no animation: one frame), read in place. The bytes of an object
        // that gives them (family::bytes: a vector<byte>, a string, a
        // slice, a class of the program) are kept with their owner while
        // the frames live, no copy, where the object has an as_slice() of
        // its own, copied once where it has none (DESIGN 887, 1011)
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

        // Every frame from a stream, read to its end first
        SGCL_API static expected<codec::frames, error> frames(const io::reader& in, const decode_options& o = {});

        // The file as bytes: errc::invalid_argument for a side past 2^31 - 1
        // pixels, which IHDR cannot hold, or options.colors outside 0 and
        // 2..256 (any other image encodes)
        SGCL_API static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept;

        // The file into a stream: the same refusals, nothing written;
        // errc::io when the stream fails, at the offset of the bytes
        // written before
        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out, const options& o = {});

        // An animation of whole canvases as APNG, each frame shown for its
        // delay, played options.loop_count times: errc::invalid_argument
        // also for no frame, a frame of another size than the first, or
        // options.colors set
        SGCL_API static expected<vector<byte>, error> encode(span<const frame> animation, const options& o = {}) noexcept;

        SGCL_API static expected<void, error> encode(span<const frame> animation, const io::writer& out, const options& o = {});

    private:
        // decode_frames' sniff hands the slice it was given to the entry below
        friend expected<codec::frames, error> detail::decode_frames_from(const slice<const byte>& data, const decode_options& o) noexcept;

        // The frames over bytes with their owner (src/codec/png.cpp)
        SGCL_API static expected<codec::frames, error> _frames(const slice<const byte>& data, const decode_options& o) noexcept;
    };
}
