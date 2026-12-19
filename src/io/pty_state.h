//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/io/pty.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/error.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/file.h>
#include <sgcl/io/pty.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/terminal.h>
#include <sgcl/io/writer.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <system_error>

namespace sgcl::inline v1::io {
    namespace detail {
        class PtyState final {
        public:
            SGCL_INLINE_HOT PtyState(const file& master, const file& terminal, const string& name, const terminal_size& size) noexcept
            : _master(master), _terminal(terminal), _name(name), _size(size) {
            }

            expected<size_t, error> read(span<byte> buffer) const {
                return _ended(_master.read(buffer));
            }

            SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const noexcept {
                return _co_read(_master, buffer);
            }

            SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> data) const {
                return _master.write(data);
            }

            SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const noexcept {
                return _master.async_write(data);
            }

            // The master closed (a child on the terminal gets SIGHUP), and
            // the program's terminal end when start() has not closed it
            SGCL_INLINE_HOT expected<void, error> close() const noexcept {
                if (_terminal && !_terminal.is_closed()) {
                    (void)_terminal.close();
                }
                return _master.close();
            }

            SGCL_INLINE_HOT bool is_closed() const noexcept {
                return _master.is_closed();
            }

            SGCL_INLINE_HOT int fd() const noexcept {
                return _master.fd();
            }

            // The master's descriptor for a child process
            // (detail::StreamDescriptor): FileState::dup_for_child, made
            // while it is held, put in blocking mode, the master served by
            // the blocking pool from then on
            SGCL_INLINE_HOT int dup_for_child() const noexcept {
                return FileAccess::dup_for_child(_master);
            }

            SGCL_INLINE_HOT const string& name() const noexcept {
                return _name;
            }

            SGCL_INLINE_HOT const file& terminal() const noexcept {
                return _terminal;
            }

            expected<void, error> start(command& c) {
                if (_master.is_closed()) {
                    return detail::fail(error(errc::closed, "start", _name));
                }
                if (!_terminal || _terminal.is_closed()) {   // a second start: the terminal end opened again by its name
                    auto t = _open_terminal(_name);
                    if (!t) {
                        return detail::fail(t);
                    }
                    _terminal = *t;
                    // the size the pty was last given: a terminal nobody held
                    // any more was reset by its last close (macOS: 0 by 0)
                    detail::tty::WindowSize w = detail::winsize_of(_size.load(std::memory_order_relaxed));
                    (void)detail::ioctl_retry(_terminal.fd(), detail::tty::SetWindowSize, &w);
                }
                const bool set_in = !c.in, set_out = !c.out, set_err = !c.err;
                if (set_in) {
                    c.in = _terminal;
                }
                if (set_out) {
                    c.out = _terminal;
                }
                if (set_err) {
                    c.err = set_out ? c.out : io::writer(_terminal);   // one writer for both: one open, a dup for the other
                }
                c._terminal = _name;
                c._terminal_fd = _terminal.fd();
                auto r = c.start();
                c._terminal = string();
                c._terminal_fd = -1;
                if (!r) {
                    if (set_in) {
                        c.in = io::reader();
                    }
                    if (set_out) {
                        c.out = io::writer();
                    }
                    if (set_err) {
                        c.err = io::writer();
                    }
                    return r;
                }
                (void)_terminal.close();   // the child holds the terminal now: the master's reads end with it
                return {};
            }

            // the ioctls on the master's descriptor held (FileState::with_fd:
            // no close meanwhile gives its number to another file)
            SGCL_INLINE_HOT expected<void, error> resize(const terminal_size& size) const noexcept {
                detail::tty::WindowSize w = detail::winsize_of(size);
                int failed = 0;   // the ioctl's errno, read before the hold ends (its release may close)
                if (!detail::FileAccess::with_fd(_master, [&](int fd) noexcept { failed = detail::ioctl_retry(fd, detail::tty::SetWindowSize, &w) != 0 ? errno : 0; })) {
                    return detail::fail(error(errc::closed, "resize", _name));
                }
                if (failed != 0) {
                    return detail::fail(error(error_code(failed, std::system_category()), "resize", _name));
                }
                _size.store(size, std::memory_order_relaxed);
                return {};
            }

            SGCL_INLINE_HOT expected<terminal_size, error> size() const noexcept {
                detail::tty::WindowSize w = {};
                int failed = 0;   // the ioctl's errno, read before the hold ends (its release may close)
                if (!detail::FileAccess::with_fd(_master, [&](int fd) noexcept { failed = detail::ioctl_retry(fd, detail::tty::GetWindowSize, &w) != 0 ? errno : 0; })) {
                    return detail::fail(error(errc::closed, "size", _name));
                }
                if (failed != 0) {
                    return detail::fail(error(error_code(failed, std::system_category()), "size", _name));
                }
                return detail::size_of(w);
            }

            // The terminal end opened by its name: never the controlling
            // terminal of this process (O_NOCTTY), closed in its children
            static expected<file, error> _open_terminal(const string& name) noexcept {
                int fd;
                do {
                    fd = ::open(name.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC);
                } while (fd < 0 && errno == EINTR);
                if (fd < 0) {
                    return detail::fail(last_error("open", name));
                }
                return from_fd(fd, name);
            }

        private:
            // The end of the child is the end of the stream: Linux's EIO
            // after the last holder of the terminal end let go of it
            SGCL_INLINE_HOT static expected<size_t, error> _ended(expected<size_t, error> r) noexcept {
                if (!r && r.error().code() == std::errc::io_error) {
                    return size_t(0);
                }
                return r;
            }

            static async::task<expected<size_t, error>> _co_read(file master, slice<byte> buffer) noexcept {   // by value: a task is lazy
                co_return _ended(co_await master.async_read(buffer));
            }

            file _master;
            file _terminal;
            string _name;
            mutable std::atomic<terminal_size> _size;   // the size last given, for a terminal end opened again
        };
    }
}
