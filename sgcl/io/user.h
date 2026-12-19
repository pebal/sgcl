//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>

#include <cstdint>

namespace sgcl::inline v1::io {
    // The accounts of the system (Go's os/user): a user and a group as the
    // system's database knows them (the password and group files, Directory
    // Services on macOS, NSS on Linux), looked up by name or by id with the
    // reentrant calls of the C library; the ids of the process. Ids are
    // numbers, as file_info's uid and gid and chown's are. In a run of
    // sgcl::sim, on its thread, every function here answers the machine's
    // accounts (sim::machine_options::users and groups) on every platform,
    // never the system's nor the process's (DESIGN 1585)
    struct user {
        uint32_t uid = 0;
        uint32_t gid = 0;     // the primary group
        string name;          // the login
        string full_name;     // the GECOS field up to its first comma
        string home;          // the home directory
        string shell;         // the login shell
    };

    struct group {
        uint32_t gid = 0;
        string name;
    };

    // The ids of the process: real and effective, the user's and the
    // group's (uint32_t(-1) on Windows, Go's -1)
    SGCL_API uint32_t uid() noexcept;

    SGCL_API uint32_t euid() noexcept;

    SGCL_API uint32_t gid() noexcept;

    SGCL_API uint32_t egid() noexcept;

    // The mask of the permissions a file is made without: sets it and
    // returns the one before (umask(2), Go's syscall.Umask); the process's,
    // shared by every thread
    SGCL_API permissions umask(permissions mask) noexcept;

    // A user by the login name or by the id: errc::unknown_user when the
    // database has none, the name or the number in the error's path. The
    // process's own user is looked up once and kept (Go's os/user does the
    // same): a change of its entry later is not seen
    SGCL_API expected<user, error> lookup_user(string_view name) noexcept;

    SGCL_API expected<user, error> lookup_user(uint32_t uid) noexcept;

    // A group by name or by id: errc::unknown_group when there is none
    SGCL_API expected<group, error> lookup_group(string_view name) noexcept;

    SGCL_API expected<group, error> lookup_group(uint32_t gid) noexcept;

    // The user the process runs as (its real id), Go's user.Current: the
    // database's entry; when it has none (a container's arbitrary id), the
    // ids with $USER and $HOME, as Go fills them, and errc::unknown_user
    // when either is unset
    SGCL_API expected<user, error> current_user() noexcept;

    // The groups a user is a member of, the primary first (getgrouplist,
    // Go's User.GroupIds); no repeats
    SGCL_API expected<vector<uint32_t>, error> group_ids(const user& u) noexcept;

    // The supplementary groups of the process (getgroups), the effective
    // group first
    SGCL_API expected<vector<uint32_t>, error> group_ids() noexcept;
}
