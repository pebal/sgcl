//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/connection_buffer.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/sftp/types.h>
#include <sgcl/net/ssh/server.h>
#include <sgcl/io/virtual_fs.h>

// An SFTP server (version 3, OpenSSH's extensions) over a session of
// ssh::server: a directory (or any io::fs) served as the client's "/", every
// path the client names resolved within it (io::fs::resolve: no "..",
// absolute path or symlink leads out), read-only when asked, each request's
// name authorized when the program asks (server_options::authorize).
//
//   srv.handle([](net::ssh::server_session s) {
//       if (s.subsystem() == "sftp") {
//           (void)net::sftp::serve(s, "/srv/files");
//       }
//   });
namespace sgcl::inline v1::net::sftp {

    // The directory `root` served over the session as SFTP version 3, until
    // the client ends it: the client's "/" is the root, a relative path is
    // under options::home; every path is resolved within the root (a ".."
    // stops there, a symlink is followed within it, an absolute target from
    // the root), so that no request reaches a file outside it. Read-only,
    // every change is refused. The requests are served in turn, each file
    // operation the system's (pread, pwrite, rename …) on a thread of the
    // blocking pool, so a handler returning void calls serve, one returning
    // async::task<> awaits async_serve. An empty session throws
    // std::logic_error at the call (an async form's before its task)
    // `serve(...)` on this thread, `co_await async_serve(...)` in a task
    SGCL_API expected<void, io::error> serve(const ssh::server_session& s, const string& root, const server_options& o = {});

    SGCL_API async::task<expected<void, io::error>> async_serve(ssh::server_session s, string root, server_options o = {});

    // Any tree served (DESIGN 625): an io::fs — a dir_fs of the user's
    // home, a memory_fs, an overlay, a mapped_fs — as the client's "/";
    // serve(s, root) is serve(s, io::dir_fs(root)). The calls on the tree
    // never follow a link (a strict view): a link is followed only by the
    // walk of a client's path, within the tree. Per-user trees are one
    // line of the program: serve(s, io::dir_fs("/srv/home/" + s.user()).value()),
    // or one tree with server_options::authorize mapping a name to the
    // user's place in it (replace(io::path::join({"home", a.user, a.name})):
    // the user's links stay in her place); the library never maps the
    // user's name itself
    SGCL_API expected<void, io::error> serve(const ssh::server_session& s, const io::fs& tree, const server_options& o = {});

    SGCL_API async::task<expected<void, io::error>> async_serve(ssh::server_session s, io::fs tree, server_options o = {});
}
