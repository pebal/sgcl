//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <shared_mutex>

// Go's syscall.ForkLock (audit io-slog 6). A descriptor made by a call that
// cannot mark it close-on-exec itself (pipe and posix_openpt on macOS,
// which has no pipe2 and no O_CLOEXEC for posix_openpt) has no flag between
// that call and the fcntl after it; a child forked in that moment by
// another thread (io::command's fork path, which macOS takes for every
// child once the runtime raised the limit of open files) keeps the
// descriptor across its exec: a pipe's write end then held by an unrelated
// program, whose reader never sees the end (a start() waiting on its
// report pipe for as long as that program runs), a pty's master never
// closed. So the pair "make, then mark" holds this lock shared, and the
// fork holds it exclusively: a child is made either before a descriptor
// or after its flag. A posix_spawn on macOS needs no lock: its child keeps
// only the descriptors its actions name (POSIX_SPAWN_CLOEXEC_DEFAULT).
namespace sgcl::inline v1::io::detail {
    // The lock, never destroyed: a child started at the program's exit,
    // after the static destructors began, still finds it
    SGCL_API std::shared_mutex& fork_lock() noexcept;
}
