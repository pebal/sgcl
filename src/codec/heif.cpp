//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/heif.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/heif.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/heif_apple.h>
#include <src/codec/detail/input.h>

namespace sgcl::inline v1::codec {
    auto heif::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        return detail::heif_decode_bytes(data, o);
    }

    auto heif::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::heif_decode_stream(source, o);
    }

    auto heif::encode(const image& im, const options& o) noexcept -> expected<vector<byte>, error> {
#if defined(__APPLE__)
        return detail::heif_encode(im, o.quality);
#else
        (void)im;
        (void)o;
        return unexpected(detail::heif_unsupported());
#endif
    }

    auto heif::encode(const image& im, const io::writer& out, const options& o) -> expected<void, error> {
#if defined(__APPLE__)
        return detail::heif_encode(im, o.quality, out);
#else
        (void)im;
        (void)out;
        (void)o;
        return unexpected(detail::heif_unsupported());
#endif
    }
}

namespace sgcl::inline v1::codec {
    auto heif::encode(const image& im) noexcept -> expected<vector<byte>, error> {
        return encode(im, options{});
    }

    auto heif::encode(const image& im, const io::writer& out) -> expected<void, error> {
        return encode(im, out, options{});
    }
}
