//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <string_view>

namespace sgcl::inline v1::io::detail {
    // Whether a name (of an archive, of a request) may be joined to a directory without
    // leaving it, as Go's filepath.IsLocal has it: not empty, not
    // absolute, no NUL, no backslash (a separator on Windows, and not one
    // in zip or tar), and no ".." that climbs above the start once the
    // path is taken lexically ("a/../b" is local, "a/../.." is not)
    SGCL_API bool is_local_path(std::string_view p) noexcept;

    // Where a symbolic link's target lands, the link's name's directory
    // (the name up to its last '/') joined to it: inside the directory
    // extracted to, by the rule of is_local_path on the joined name; an
    // absolute target and an empty one never are. The text only: every
    // part taken for a directory. A part that is a link (another entry of
    // the same archive, or one on disk) takes the kernel elsewhere: the
    // archives check the chains among their own links
    // (compress/detail/files.h, ArchiveLinks) and the disk's at the making
    // (beneath.h, link_resolves_beneath)
    SGCL_API bool link_stays_inside(std::string_view name, std::string_view target) noexcept;
}
