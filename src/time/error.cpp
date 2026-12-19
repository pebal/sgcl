//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/error.h (DESIGN 570: the compiled library)
#include <sgcl/core/string.h>
#include <sgcl/time/error.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")

#include <cstddef>

namespace sgcl::inline v1::time {
    // The escape made once, where the sentence is stored: message() gives
    // it back as it is
    error::error(const string& message, size_t offset) noexcept
    : _message(sgcl::detail::needs_escape(message.as_string_view()) ? string(sgcl::detail::escape_controls(message.as_string_view())) : message)
    , _offset(offset) {
    }
}
