//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): what the os layer of
// sgcl/core/detail/os.h tells the library's system calls and the programs
// never see (DESIGN 840)
#include <climits>
#include <cstddef>

namespace sgcl::inline v1::detail::os {
    // The most bytes one read or write system call is given (read, write,
    // pread, pwrite, send, recv, sendto, sendmsg, recvmsg; for a call of
    // several pieces, all of them together). macOS refuses a count above
    // INT_MAX with EINVAL before anything else, for a file, a device and a
    // socket alike (read(2), write(2)); Linux moves at most 0x7ffff000
    // bytes a call and returns the short count (read(2), write(2): the
    // kernel's MAX_RW_COUNT, a page under INT_MAX); Windows' calls take an
    // int (send, recv) or a DWORD (ReadFile, WriteFile). A whole-length
    // operation (write, write_at, read_full) goes on from a short count, an
    // up-to-n one (read, read_at) returns it; a datagram is never split: one
    // larger than this is EMSGSIZE
#if defined(__linux__)
    inline constexpr size_t MaxIoCount = 0x7ffff000;
#else
    inline constexpr size_t MaxIoCount = size_t(INT_MAX);
#endif

    // The count one call is given: n, at most MaxIoCount
    constexpr size_t io_count(size_t n) noexcept {
        return n < MaxIoCount ? n : MaxIoCount;
    }

    // Whether the calling thread is the process's main thread, as the
    // system tells it (os.cpp; DESIGN 1161): macOS pthread_main_np; Linux
    // the thread whose id is the process's id (gettid(2): the thread group's
    // leader); Windows the process's thread created first, found once when
    // the library is loaded (untested: the platform matrix). Never the
    // thread that loaded the library, which a dlopen from another thread
    // makes another one. Called at a registered thread's end (thread.cpp:
    // register_thread), a cold path
    bool is_main_thread() noexcept;
}
