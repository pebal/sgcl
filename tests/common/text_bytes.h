//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <span>
#include <string_view>

// The bytes of a text, for a test that gives text (a literal, a std::string)
// where a function takes bytes: a span<const byte> takes no literal, and text
// is not bytes without a conversion (DESIGN 826). A view: the text outlives
// the call
inline sgcl::span<const sgcl::byte> text_bytes(std::string_view s) noexcept {
    return std::as_bytes(std::span<const char>(s.data(), s.size()));
}

// The bytes of a text copied into a string of their own, for a field or a
// parameter that keeps bytes (a slice holds its owner, DESIGN 682, 826)
inline sgcl::slice<const sgcl::byte> kept_bytes(std::string_view s) {
    return sgcl::slice<const sgcl::byte>(sgcl::string(s));
}

// Bytes copied into a vector of their own, for the same use
inline sgcl::slice<const sgcl::byte> kept_bytes(sgcl::span<const sgcl::byte> b) {
    return sgcl::slice<const sgcl::byte>(sgcl::vector<sgcl::byte>(b.begin(), b.end()));
}
