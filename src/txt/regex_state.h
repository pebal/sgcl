//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/string.h>
#include <sgcl/txt/detail/regex_program.h>

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/regex.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)

namespace sgcl::inline v1::txt {
    namespace detail {
        struct RegexState {
            // the program in managed memory, which the collector's trigger
            // counts: a regex let go of makes a cycle due as any garbage does
            // (KeptProgram; DESIGN 1378). The compiler's own program, plain,
            // is the compile's and freed by it
            KeptProgram prog;
            string pattern;
        };
    }
}
