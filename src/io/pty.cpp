//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/pty.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/fork_lock.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/file.h>
#include <sgcl/io/pty.h>
#include <sgcl/io/detail/bind.h>   // used_empty
#include <sgcl/io/reader.h>
#include <sgcl/io/terminal.h>
#include <sgcl/io/writer.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <src/io/pty_state.h>

#include <cerrno>
#include <cstddef>
#include <shared_mutex>

namespace sgcl::inline v1::io {
    auto pty::read(span<byte> buffer) const -> expected<size_t, error> {
        return _get().read(buffer);
    }

    auto pty::async_read(const slice<byte>& buffer) const -> async::task<expected<size_t, error>> {
        return _get().async_read(buffer);
    }

    auto pty::write(span<const byte> data) const -> expected<size_t, error> {
        return _get().write(data);
    }

    auto pty::async_write(const slice<const byte>& data) const -> async::task<expected<size_t, error>> {
        return _get().async_write(data);
    }

    auto pty::close() const -> expected<void, error> {
        return _get().close();
    }

    bool pty::is_closed() const {
        return _get().is_closed();
    }

    auto pty::start(command& c) const -> expected<void, error> {
        return _get().start(c);
    }

    auto pty::resize(const terminal_size& size) const -> expected<void, error> {
        return _get().resize(size);
    }

    auto pty::size() const -> expected<terminal_size, error> {
        return _get().size();
    }

    auto pty::name() const -> const string& {
        return _get().name();
    }

    auto pty::terminal() const -> io::file {
        return _get().terminal();
    }

    int pty::fd() const {
        return _get().fd();
    }

    auto pty::_get() const -> detail::PtyState& {
        if (!_state) [[unlikely]] {
            detail::used_empty("io::pty");
        }
        return *_state;
    }

    expected<pty, error> open_pty(const terminal_size& size) noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::open_pty in a simulation run");
        }
#endif
        int m;
        int marked;
        {
            // no child forked between the open and the flag (detail/fork_lock.h)
            std::shared_lock made(detail::fork_lock());
            m = ::posix_openpt(O_RDWR | O_NOCTTY);
            marked = m < 0 ? -1 : ::fcntl(m, F_SETFD, FD_CLOEXEC);
        }
        if (m < 0) {
            return detail::fail(last_error("open_pty"));
        }
        auto failed = [m](const char* op) {
            error e = last_error(op);
            ::close(m);
            return detail::fail(e);
        };
        if (marked != 0) {
            return failed("open_pty");
        }
        if (::grantpt(m) != 0) {
            return failed("grantpt");
        }
        if (::unlockpt(m) != 0) {
            return failed("unlockpt");
        }
        char name[128];
        if (int rc = ::ptsname_r(m, name, sizeof name); rc != 0) {
            if (rc > 0) {
                errno = rc;
            }
            return failed("ptsname");
        }
        string path(name);
        auto terminal = detail::PtyState::_open_terminal(path);
        if (!terminal) {
            ::close(m);
            return detail::fail(terminal);
        }
        detail::tty::WindowSize w = detail::winsize_of(size);
        if (detail::ioctl_retry(m, detail::tty::SetWindowSize, &w) != 0) {
            error e = last_error("resize", path);
            (void)terminal->close();
            ::close(m);
            return detail::fail(e);
        }
        detail::set_nonblocking_fd(m);
        file master = from_fd(m, path);
        return detail::PtyAccess::make(make_tracked<detail::PtyState>(master, *terminal, path, size));
    }
}

namespace sgcl::inline v1::io::detail {
    // its dup for a child reached by detail::StreamDescriptor (stream.h), never fd()
    static_assert(StreamDescriptor::has_dup_for_child<PtyState>);

    template<>
    const ReaderTable& reader_table<PtyState>() noexcept {
        return make_reader_table<PtyState>();
    }

    template<>
    const WriterTable& writer_table<PtyState>() noexcept {
        return make_writer_table<PtyState>();
    }
}
