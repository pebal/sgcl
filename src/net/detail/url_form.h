//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): a value as
// application/x-www-form-urlencoded writes it (src/net/url.cpp, what
// query_params::to_string uses): its size, and its characters written into a
// buffer of that size. For a caller that must write the escaped form into
// memory of its own (a secret into a wiping buffer, DESIGN 773) rather than
// into a string
#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    // The escaped length of s: every byte outside the form's set (and not a space) is three characters
    size_t url_form_size(std::string_view s) noexcept;

    // s escaped into at (url_form_size(s) characters: a space as '+', a byte outside the set as %XX); the end
    char* url_form_write(char* at, std::string_view s) noexcept;
}
