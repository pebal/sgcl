//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The wait for a non-blocking descriptor's readiness inside its call
// (FileState::_polling, src/io/file_state.h; DESIGN 922). On macOS by
// select(2): its kqueue and poll(2) tell neither a FIFO's reader that the
// last writer closed nor its writer that the last reader did (probes of
// plain calls on macOS 26.5.2: none of 800 such ends seen by either, all
// 800 by select), so the wait is select's. A descriptor numbered FD_SETSIZE
// or more is given a set of its own size: _DARWIN_UNLIMITED_SELECT, which
// select(2) names for it (without it such a call is EINVAL), before any
// header. Elsewhere poll(2), whose readiness epoll's systems report in full
#if defined(__APPLE__)
#define _DARWIN_UNLIMITED_SELECT 1
#endif

#if !defined(_WIN32)
#include <sgcl/core/detail/os.h>
#include <sgcl/io/detail/descriptor.h>
#include <src/io/file_state.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <poll.h>
#include <sys/select.h>
#include <sys/time.h>

namespace sgcl::inline v1::io::detail {
    void wait_ready(int fd, int dir, int ms) noexcept {
#if defined(__APPLE__)
        static_assert(sizeof(fd_set) * 8 == FD_SETSIZE, "fd_set: a bit a descriptor");
        static_assert(sizeof(fd_mask) * 8 == NFDBITS, "fd_set: words of NFDBITS bits");
        // the set as select(2) reads it: words of NFDBITS bits, the bit of
        // `fd` in word fd / NFDBITS; on the stack below FD_SETSIZE, else
        // plain memory of its size, given back before the return
        const size_t words = size_t(fd) / NFDBITS + 1;
        fd_set own;
        fd_mask* set = own.fds_bits;
        void* large = nullptr;
        if (words > sizeof(own.fds_bits) / sizeof(fd_mask)) [[unlikely]] {
            large = std::calloc(words, sizeof(fd_mask));
            if (!large) {
                sgcl::detail::os::memory_refused("a descriptor set", words * sizeof(fd_mask));
            }
            set = static_cast<fd_mask*>(large);
        } else {
            FD_ZERO(&own);
        }
        set[size_t(fd) / NFDBITS] |= fd_mask(uint32_t(1) << (unsigned(fd) % NFDBITS));
        timeval tv{ms / 1000, (ms % 1000) * 1000};
        fd_set* s = reinterpret_cast<fd_set*>(set);
        (void)(dir == Descriptor::Read ? ::select(fd + 1, s, nullptr, nullptr, &tv) : ::select(fd + 1, nullptr, s, nullptr, &tv));
        std::free(large);
#else
        pollfd p{fd, short(dir == Descriptor::Read ? POLLIN : POLLOUT), 0};
        (void)::poll(&p, 1, ms);
#endif
    }
}
#endif
