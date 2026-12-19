//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/keys.h (DESIGN 570: the compiled library)
#include <sgcl/crypto/detail/keys.h>

#include <cstddef>
#include <string>

namespace sgcl::inline v1::crypto::detail {
    std::string key_size_message(const char* type, size_t n) noexcept {
        std::string m = type;
        m += ": a key of ";
        m += std::to_string(n);
        m += " bytes";
        return m;
    }
}
