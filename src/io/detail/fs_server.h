//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): what the file servers (SFTP,
// WebDAV; DESIGN 625) and mapped_fs take from io's trees — a strict view (no
// link ever followed by a call), a walk below a directory of a tree as a
// root of its own, the walker each of the library's trees is walked by.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/virtual_fs.h>
#include <src/io/detail/dir_walk.h>

#include <string_view>

namespace sgcl::inline v1::io::detail {
    // The check every io::fs call makes of a name before the tree's own
    // method: 0, EINVAL for no valid name (valid_fs_name; "." too for a
    // change: fs_changeable_error), ENAMETOOLONG for a valid one longer than
    // FsMaxResolved or with a component longer than FsMaxComponent — refused
    // before any system call, as the system refuses it (review c1-g1 R2).
    // fs_name_fail: the error of a call for it (errc::invalid_path,
    // filename_too_long)
    SGCL_API int fs_name_error(std::string_view name) noexcept;

    SGCL_API int fs_changeable_error(std::string_view name) noexcept;

    SGCL_API unexpected<error> fs_name_fail(int e, const char* op, std::string_view name) noexcept;

    // The tree as a file server uses it: every call refuses a link on the
    // way of its name, or at its end where it follows the last element
    // (errc::insecure_path), instead of following it — names come from
    // resolve (which followed the links within the tree), and a link put
    // there since (another session, another process) is never followed.
    // dir_fs and memory_fs strict, sub and overlay over strict ones;
    // mapped_fs's base is strict already; a tree without links as it is
    SGCL_API fs strict_fs(const fs& f);

    // What is done with a walker a tree gives (with_walker): the walker
    // lives on the stack of with_walker's call, as long as run
    struct WalkerUse {
        virtual ~WalkerUse() = default;
        virtual int run(FsWalker& w) = 0;
    };

    // The walker of a tree given to use.run: dir_fs's by descriptors from
    // its root's, memory_fs's by nodes (the tree's lock taken a look at a
    // time), sub's below its directory, overlay's over both, any other's by
    // names (lstat and read_link; its own io error in `failure`, the run
    // answering -1). use.run's answer
    SGCL_API int with_walker(const fs& f, WalkerUse& use, optional<error>& failure);

    // The path walked in the tree below `root` (a valid name, "." for the
    // tree's root) as in a tree of its own: "/" and an absolute link's
    // target from root, ".." stopping at it; root itself reached with no
    // link on its way (one: errc::insecure_path). The result a name under
    // root ("." for root itself). O(the path's length): the tree's walker
    SGCL_API expected<string, error> resolve_within(const fs& tree, std::string_view root, std::string_view path, bool follow_last);
}
