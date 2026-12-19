//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/detail/regex_ast.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/txt/detail/regex_ast.h>
#include <src/core/detail/stack_guard.h>

#include <cstdio>
#include <exception>

namespace sgcl::inline v1::txt::detail {
    bool regex_stack_low() noexcept {
        return sgcl::detail::stack_low();
    }

    void regex_literal_past_stack() noexcept {
        std::fprintf(stderr, "sgcl::txt::regex: a literal pattern nested deeper than the thread's stack holds where it is read again: terminating\n");
        std::terminate();
    }
}
