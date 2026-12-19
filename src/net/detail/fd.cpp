//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/detail/fd.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/detail/fd.h>
#include <fcntl.h>
#include <unistd.h>

namespace sgcl::inline v1::net::detail {
    bool prepare_socket(int fd) noexcept {
        int fl = ::fcntl(fd, F_GETFL);
        if (fl < 0 || ::fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0) {
            return false;
        }
        if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
            return false;
        }
#ifdef SO_NOSIGPIPE
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
        return true;
    }
}
