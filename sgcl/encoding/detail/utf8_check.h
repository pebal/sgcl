//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/utf8.h>

#include <cstddef>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    // Whether the bytes are UTF-8, each sequence well-formed (no overlong
    // form, no surrogate, nothing past U+10FFFF), as the text strings of
    // CBOR, MessagePack, YAML and TOML must be: utf8::valid's check
    // (src/core/text_simd.cpp, sixteen bytes a step)
    SGCL_INLINE_HOT bool utf8_text_valid(const char* p, const char* end) noexcept {
        return sgcl::detail::utf8_valid(p, size_t(end - p));
    }
}
