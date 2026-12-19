//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/io/line_editor.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/line_editor.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <string>

namespace sgcl::inline v1::io {
    namespace detail {
        struct LineEditorState {
            io::reader in;
            io::writer out;
            int terminal = -1;   // the program's own terminal: raw mode for each read
            int columns = 80;
            line_editor_options options;
            vector<string> history;
            std::string pending;   // plain: one read's bytes not yet fed, at most 256 (DESIGN 886)
        };
    }
}
