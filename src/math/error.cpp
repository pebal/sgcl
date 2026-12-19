//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/error.h (DESIGN 1015)
#include <sgcl/core/string.h>
#include <sgcl/math/error.h>

#include <string_view>

namespace sgcl::inline v1::math {
    string error::message() const {
        return string(std::string_view(_text));
    }
}
