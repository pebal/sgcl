//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/expected.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>

// What iCalendar and vCard share past one line: the text unfolded and its
// BEGIN:x ... END:x read into a tree of components
namespace sgcl::inline v1::encoding::detail {
    // A component as read: its name, its lines, the indexes of the
    // components inside it (in ContentTree::nodes)
    struct ContentNode {
        string name;
        vector<content_line> lines;
        vector<size_t> children;
    };

    struct ContentTree {
        vector<ContentNode> nodes;
        vector<size_t> roots;   // the top components, in order
    };

    struct ContentLimits {
        uint32_t max_depth = 64;
        size_t max_size = size_t(64) << 20;
    };

    // The text's components: lines unfolded (CRLF or LF, then one space or
    // tab), every line inside a BEGIN/END, blank lines passed over. The
    // place of an error is the start of its physical line, or the
    // character within it on the first physical line
    SGCL_API expected<ContentTree, error> content_read(string_view text, bool vcard, const ContentLimits& limits) noexcept;
}
