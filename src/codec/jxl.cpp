//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/jxl.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/jxl.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/reader.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/jxl_apple.h>

namespace sgcl::inline v1::codec {
    auto jxl::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        return detail::jxl_decode_bytes(data, o);
    }

    auto jxl::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::jxl_decode_stream(source, o);
    }
}
