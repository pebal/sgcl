//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own forms of the escapes of sgcl/core/detail/text_checks.h
// (DESIGN 1034): into a StringBuilder (a text made once at its size). One
// body serves both sinks (text_checks.cpp), so the escaping is defined once;
// the form that kept printable ASCII alone went with io::error's message,
// which escapes as every error does (DESIGN 1036).
#pragma once

#include <sgcl/core/detail/api.h>
#include <src/core/detail/string_builder.h>

#include <string_view>

namespace sgcl::inline v1::detail {
    // escape_controls' escape appended to a StringBuilder: the same bytes
    // as into a std::string
    SGCL_API void append_escaped_controls(StringBuilder& out, std::string_view s);
}
