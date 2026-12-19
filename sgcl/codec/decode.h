//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/reader.h>

namespace sgcl::inline v1::codec {
    namespace detail {
        inline error unknown_format() noexcept {
            return error(errc::unsupported, 0, "not an image format the module reads");
        }

        inline error not_animated() noexcept {
            return error(errc::unsupported, 0, "not an animation format the module reads (GIF, WebP, PNG)");
        }
    }

    // An image in any of the module's formats, told by its signature
    // (sniff): unsupported for anything else
    SGCL_API expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

    // The same from a stream, read as it comes
    SGCL_API expected<image, error> decode(const io::reader& in, const decode_options& o = {});

    // Every frame of an animation (GIF, WebP, APNG; a still WebP or PNG is
    // one frame), told by its signature, read as next() asks. Another
    // format is errc::unsupported. The bytes of an object that gives them
    // (family::bytes: a vector<byte>, a string, a slice, a class of the
    // program) are kept with their owner while the frames live, no copy,
    // where the object has an as_slice() of its own, copied once where it
    // has none (an array<byte, N>); a piece keeps its whole owner alive
    // (DESIGN 887, 1011). Text without an owner (a string_view, a literal,
    // a std::string) does not compile: a file is bytes
    template<class B>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    expected<codec::frames, error> decode_frames(const B& data, const decode_options& o = {}) noexcept(noexcept(slice<const byte>(data))) {
        return detail::decode_frames_from(slice<const byte>(data), o);
    }

    // An expected of such an object, passed whole
    // (decode_frames(io::read_file(p))), is taken as its value: kept as the
    // object is; without a value, bad_expected_access<E> with the error's
    // message, as decode_frames(*e) throws (DESIGN 1079)
    template<class B, class E>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    expected<codec::frames, error> decode_frames(const expected<B, E>& data, const decode_options& o = {}) {
        return codec::decode_frames(data.value(), o);
    }

    // Bytes from anywhere else (a std::vector, a std::array, a buffer on
    // the stack): copied once into a buffer the frames keep, after the
    // signature is told (a format that is not an animation's copies nothing)
    SGCL_API expected<codec::frames, error> decode_frames(span<const byte> data, const decode_options& o = {}) noexcept;

    // Every frame from a stream; std::invalid_argument when in is empty,
    // before anything is made
    SGCL_API expected<codec::frames, error> decode_frames(const io::reader& in, const decode_options& o = {});
}
