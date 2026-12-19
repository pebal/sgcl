//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/txt/detail/empty.h>

#include <stdexcept>
#include <string>

namespace sgcl::inline v1::txt::detail {
    void used_empty(const char* type) {
        throw std::logic_error(std::string("sgcl::") + type + ": an operation on an empty handle (default-constructed)");
    }

    void refused_empty(const char* type, const char* what) {
        throw std::invalid_argument(std::string("sgcl::") + type + ": an empty " + what);
    }
}
