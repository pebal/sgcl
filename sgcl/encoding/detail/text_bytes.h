//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/family.h>      // req::declares, family::bytes
#include <sgcl/core/slice.h>       // sgcl::detail::TextArgument

#include <cstddef>
#include <string>
#include <type_traits>

namespace sgcl::inline v1::encoding::detail {
    // The bytes of a text that a string and bytes are both made from (a
    // literal or another array of char, a std::string_view, a text slice, a
    // std::string: sgcl::detail::TextArgument), where they lie: a view for
    // the call, no owner and no copy (DESIGN 825). An array of char is read
    // up to its first NUL or its end, never past it. The forms of encoding
    // and compress that take such a text as bytes read it so
    //
    // An object of the bytes family (what declares family::bytes) is read
    // through its as_span(); no caller uses that half today (the public
    // forms take span<const byte> for bytes), it is kept for a form that
    // takes bytes and their text alike
    template<class T>
    concept BytesArgument = sgcl::detail::TextArgument<T> || sgcl::req::declares<T, sgcl::family::bytes>;

    template<class T>
    requires BytesArgument<T>
    SGCL_INLINE_HOT span<const byte> text_bytes(const T& text) noexcept {
        if constexpr (!sgcl::detail::TextArgument<T>) {
            return text.as_span();
        } else if constexpr (std::is_array_v<T>) {
            constexpr size_t N = std::extent_v<T>;
            const char* nul = std::char_traits<char>::find(text, N, '\0');
            return span<const byte>(reinterpret_cast<const byte*>(text), nul ? size_t(nul - text) : N);
        } else {
            return span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size());
        }
    }
}
