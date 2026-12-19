//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The names of the 16-bit floats (core/float16.h) and their text, for a
// header that only names them: txt::format's formatter, a template that the
// program instantiates where it has float16.h
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1 {
    class float16;
    class bfloat16;

    namespace detail {
        // The shortest text that reads back as the value (to_string, {}),
        // into out (HalfTextSize bytes): its length
        inline constexpr size_t HalfTextSize = 32;
        SGCL_API size_t binary16_text(uint16_t bits, char* out) noexcept;
        SGCL_API size_t bfloat16_text(uint16_t bits, char* out) noexcept;
    }
}
