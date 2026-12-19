//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A path whose reads and writes wait on the reactor, and its descriptor
// (DESIGN 1151). On macOS one end of a socket pair, named /dev/fd/N: an open
// of that path gives the same socket, which io::open serves by the reactor
// (no terminal, no FIFO: those stay in their calls there, DESIGN 911); the
// other end is held and never read or written. Elsewhere a FIFO in the
// test's directory, this object holding both ends (O_RDWR: an open of the
// path for reading or writing does not wait for the other side), which
// io::open makes non-blocking and the reactor's (a socket's /dev/fd/N does
// not open on Linux). Nothing written: a read waits; fill() writes the
// buffer full: a write waits. The descriptor itself, non-blocking, put in
// place of a standard stream is the reactor's too (io::stdout, io::stderr).
// Use it with the reactor stopped and its start refused
// (RefusedReactorStart), or the wait has nothing to end it.
// descriptors_open() counts the process's open descriptors, for a test that
// asserts a refused call leaves none behind
#pragma once

#if !defined(_WIN32)

#include <cerrno>
#include <filesystem>
#include <string>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace sgcl_test {
    // The descriptors open in the process now: each number below the
    // process's limit (at most 4096) that F_GETFD answers
    inline int descriptors_open() {
        long most = ::sysconf(_SC_OPEN_MAX);
        if (most <= 0 || most > 4096) {
            most = 4096;
        }
        int n = 0;
        for (int fd = 0; fd < int(most); ++fd) {
            if (::fcntl(fd, F_GETFD) != -1) {
                ++n;
            }
        }
        return n;
    }

    class WaitingPath {
    public:
        explicit WaitingPath(const std::filesystem::path& dir) {
#if defined(__APPLE__)
            (void)dir;
            int pair[2];
            if (::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0) {
                _fd = pair[0];
                _other = pair[1];
                _path = "/dev/fd/" + std::to_string(_fd);
            }
#else
            _path = (dir / "waits").string();
            if (::mkfifo(_path.c_str(), 0600) == 0) {
                _fd = ::open(_path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            }
#endif
        }

        WaitingPath(const WaitingPath&) = delete;
        WaitingPath& operator=(const WaitingPath&) = delete;

        ~WaitingPath() {
            if (_fd >= 0) {
                ::close(_fd);
            }
#if defined(__APPLE__)
            if (_other >= 0) {
                ::close(_other);
            }
#else
            ::unlink(_path.c_str());
#endif
        }

        // Whether the path was made
        bool ok() const noexcept {
            return _fd >= 0;
        }

        const std::string& path() const noexcept {
            return _path;
        }

        // The descriptor this object holds (the socket's end, the FIFO's
        // both ends), for a test that puts it in place of a standard one
        int fd() const noexcept {
            return _fd;
        }

        // A write through the path made to wait: the socket's buffer (the
        // FIFO's) written full, nobody reading it; the bytes written
        size_t fill() {
            const int flags = ::fcntl(_fd, F_GETFL);
            ::fcntl(_fd, F_SETFL, flags | O_NONBLOCK);
            char block[512] = {};
            size_t total = 0;
            for (size_t size = sizeof block; size > 0; size /= 8) {   // 512, 64, 8, 1: no room left for even a byte
                for (;;) {
                    const ssize_t n = ::write(_fd, block, size);
                    if (n > 0) {
                        total += size_t(n);
                    } else if (n < 0 && errno == EINTR) {
                        continue;
                    } else {
                        break;   // EAGAIN: full for this size
                    }
                }
            }
            ::fcntl(_fd, F_SETFL, flags);
            return total;
        }

    private:
        std::string _path;
        int _fd = -1;
#if defined(__APPLE__)
        int _other = -1;
#endif
    };
}

#endif
