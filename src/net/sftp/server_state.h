//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the declarations of sgcl/net/sftp/server.h
// the library alone uses (DESIGN 571 addenda)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/sftp/types.h>
#include <sgcl/net/ssh/server.h>

#include <string>
#include <string_view>
#include <sys/stat.h>

namespace sgcl::inline v1::net::sftp {
    namespace detail {
        inline io::error serve_error(error_code code, const string& root, std::string_view what) noexcept {
            return io::error(code, "sftp serve", string(std::string(root.as_string_view()) + ": " + std::string(what)));
        }

        // The requests of a session served in turn, on the calling thread
        // (a thread of the blocking pool: the blocking forms of the
        // session's streams), until the client's end of its input
        SGCL_API expected<void, io::error> serve_session(const ssh::server_session& s, const io::fs& tree, const server_options& o, const string& root);
    }
}
