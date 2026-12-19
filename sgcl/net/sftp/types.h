//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/io/family.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/mixin/file_status.h>

#include <cstddef>
#include <cstdint>

// The values SFTP's client and server share: what a stat says about a remote
// file, the attributes a set_stat changes, what statvfs says about a file
// system, the server's limits, the options of a server.
namespace sgcl::inline v1::net::sftp {
    // What the server says about a file (SFTP v3's attributes,
    // draft-ietf-secsh-filexfer-02 §5): its name (the last element of the
    // path, or a listing's entry), size, type and mode, owner, times. A field
    // the server did not send is zero
    struct file_info
    : public io::mixin::file_status<file_info> {
    public:
        using families = sgcl::families<io::family::file_status>;

        string name;
        uint64_t size = 0;
        io::file_type type = io::file_type::unknown;
        io::permissions mode = io::permissions::none;
        uint32_t uid = 0;
        uint32_t gid = 0;
        io::file_time accessed;
        io::file_time modified;

        // is_regular(), is_directory(), is_symlink(): from io::mixin::file_status
    };

    // The attributes a set_stat changes: each one set is sent, the rest left
    // as they are. The times go in whole seconds (SFTP v3), both together:
    // one set alone takes the other from the file
    struct attributes {
        optional<uint64_t> size;             // truncated or extended to it
        optional<uint32_t> uid;              // with gid: both go together
        optional<uint32_t> gid;
        optional<io::permissions> mode;
        optional<io::file_time> accessed;
        optional<io::file_time> modified;
    };

    // What statvfs@openssh.com says about the file system of a path
    // (statvfs(3)'s fields)
    struct file_system_info {
        uint64_t block_size = 0;
        uint64_t fragment_size = 0;
        uint64_t blocks = 0;
        uint64_t blocks_free = 0;
        uint64_t blocks_available = 0;
        uint64_t files = 0;
        uint64_t files_free = 0;
        uint64_t files_available = 0;
        uint64_t id = 0;
        uint64_t flags = 0;                  // 1: read-only, 2: no set-id
        uint64_t max_name_length = 0;
    };

    // The server's limits (limits@openssh.com): the largest packet, the
    // largest read and write, the handles a client may hold open; zero for
    // no limit given
    struct limits {
        uint64_t max_packet_length = 0;
        uint64_t max_read_length = 0;
        uint64_t max_write_length = 0;
        uint64_t max_open_handles = 0;
    };

    // What a request wants (server_options::authorize): who, what, where —
    // the client's path as a valid name of io::fs ("." for the root),
    // cleaned as text against the home (".." takes the element before it),
    // or the name a link on its way led to (asked again: see authorize)
    struct access {
        string user;          // the SSH session's user (never mapped: DESIGN 534)
        io::fs_op op = io::fs_op::stat;
        string name;
    };

    // How a server serves a tree
    struct server_options {
        bool read_only = false;              // every change refused (SSH_FX_PERMISSION_DENIED)
        uint32_t max_handles = 256;          // files and directories open at once
        string home = "/";                   // what home-directory and expand-path take "~" for, a path under the root
        // A client's owner and group set (chown): refused unless true
        // (SSH_FX_PERMISSION_DENIED); the files belong to the server's user
        bool allow_chown = false;
        // setuid, setgid and sticky kept in the modes a client gives (open,
        // mkdir, set_stat); false: the permission bits alone, a
        // directory's sticky bit kept (a set-id file would run as the
        // server's user, root's when it runs as root)
        bool keep_special_bits = false;
        // Each operation's name mapped and authorized (DESIGN 534: the
        // mapping first, the authorization of what it maps to), before the
        // tree is looked at: allow (the name in the tree as it is), deny
        // (SSH_FX_PERMISSION_DENIED with the reason as the status message),
        // replace (the tree's name for it, e.g. io::path::join({"home",
        // a.user, a.name})). The name is then walked below the root the
        // answer maps it under — the tree's root for allow, the replacement
        // with the name taken off its end — links followed there and never
        // out of it (an absolute target from that root, ".." stopping at
        // it), so that a user's own link cannot reach another's files. A
        // name a link changed is asked again; its answer must map it under
        // the same root, else the request is refused. A replacement that
        // does not end with the name (a rename) is the tree's name as it
        // is, no link followed on its way. A handle's reads and writes
        // were decided at its OPEN; REALPATH and expand-path answer the
        // client's view (the hook asked with fs_op::stat; a deny answers
        // the path's text). Runs on the session's thread for every
        // request: return quickly, never block. A hook that throws fails
        // the request (SSH_FX_FAILURE "internal error", nothing of the
        // exception sent) and on_error is told; the session goes on. Empty:
        // every one allowed, the path resolved within the whole tree
        function<decision<string>(const sftp::access& a)> authorize;
        // The bytes the names of a session's open directory handles may hold
        // together (each name and its separator, counted as allocated): an
        // OPENDIR whose listing would pass it is refused (SSH_FX_FAILURE
        // "the session's listing budget ..."), never cut; CLOSE and the
        // session's end give them back. 16 MiB admits one directory of about
        // 650 000 entries of 24-byte names at a time; the server's worst is
        // this times its sessions at once (ssh::server's max_sessions per
        // connection, times its connections). 0 is taken as 1: every
        // listing but an empty directory's refused
        size_t max_listing_bytes = size_t(16) << 20;
        // authorize's exception (that request then failed); a line on
        // stderr by default
        function<void(const string&)> on_error;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::sftp::file_info) == 48);
    static_assert(alignof(sgcl::net::sftp::file_info) == 8);
    static_assert(sizeof(sgcl::net::sftp::attributes) == 72);
    static_assert(alignof(sgcl::net::sftp::attributes) == 8);
    static_assert(sizeof(sgcl::net::sftp::file_system_info) == 88);
    static_assert(alignof(sgcl::net::sftp::file_system_info) == 8);
    static_assert(sizeof(sgcl::net::sftp::limits) == 32);
    static_assert(alignof(sgcl::net::sftp::limits) == 8);
    static_assert(sizeof(sgcl::net::sftp::access) == 24);
    static_assert(alignof(sgcl::net::sftp::access) == 8);
    static_assert(sizeof(sgcl::net::sftp::server_options) == 96);
    static_assert(alignof(sgcl::net::sftp::server_options) == 8);
}
#endif
// ABI layout end
