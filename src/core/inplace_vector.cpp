//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The throws of sgcl/core/inplace_vector.h, out of line (DESIGN 572)
#include <sgcl/core/aliases.h>
#include <sgcl/core/inplace_vector.h>

#include <new>

namespace sgcl::inline v1::detail {
    // No room: std::bad_alloc, as C++26 says for inplace_vector
    void throw_inplace_full() {
        throw std::bad_alloc();
    }

    void throw_inplace_at() {
        throw out_of_range("sgcl::inplace_vector::at");
    }
}
