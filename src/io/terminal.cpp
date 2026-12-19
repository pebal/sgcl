//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/terminal.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/error.h>
#include <sgcl/io/terminal.h>
#include <sgcl/async/select.h>
#include <sgcl/async/signal.h>

#include <cerrno>

namespace sgcl::inline v1::io {
    expected<terminal_mode, error> make_raw(int fd) noexcept {
        namespace tty = detail::tty;
        tty::Termios saved;
        if (tty::sgcl_tcgetattr(fd, &saved) != 0) {
            return detail::fail(last_error("make_raw"));
        }
        tty::Termios raw = saved;
        raw.c_iflag &= ~(tty::IgnoreBreak | tty::BreakInterrupt | tty::MarkParity | tty::StripInput | tty::NewlineToReturn | tty::IgnoreReturn | tty::ReturnToNewline | tty::OutputFlowControl);
        raw.c_oflag &= ~tty::PostProcess;
        raw.c_lflag &= ~(tty::Echo | tty::EchoNewline | tty::Canonical | tty::Signals | tty::Extended);
        raw.c_cflag &= ~(tty::CharacterSize | tty::ParityEnable);
        raw.c_cflag |= tty::CharacterSize8;
        raw.c_cc[tty::MinimumIndex] = 1;
        raw.c_cc[tty::TimeIndex] = 0;
        if (detail::tcsetattr_retry(fd, tty::Now, raw) != 0) {
            return detail::fail(last_error("make_raw"));
        }
        return terminal_mode(fd, saved);
    }

    expected<terminal_mode, error> disable_echo(int fd) noexcept {
        namespace tty = detail::tty;
        tty::Termios saved;
        if (tty::sgcl_tcgetattr(fd, &saved) != 0) {
            return detail::fail(last_error("disable_echo"));
        }
        tty::Termios quiet = saved;
        quiet.c_lflag &= ~tty::Echo;
        quiet.c_lflag |= tty::Canonical | tty::Signals;
        quiet.c_iflag |= tty::ReturnToNewline;
        if (detail::tcsetattr_retry(fd, tty::Now, quiet) != 0) {
            return detail::fail(last_error("disable_echo"));
        }
        return terminal_mode(fd, saved);
    }

    namespace detail {
        async::task<> follow_sizes(int fd, async::channel<int> winch, async::channel<terminal_size> out, async::stop_token stop) noexcept {
            for (;;) {
                bool ended = false;
                if (stop.stop_possible()) {
                    co_await async::select(winch.on_receive([&](optional<int> n) { ended = !n; }), stop.on_stop([&] { ended = true; }));
                } else {
                    ended = !(co_await winch.receive());
                }
                if (ended || out.closed()) {
                    break;
                }
                if (auto size = get_terminal_size(fd)) {
                    try {
                        offer_size(out, *size);
                    } catch (...) {
                        break;
                    }
                }
            }
            async::detail::signals_instance().forget(async::detail::ChannelAccess::state(winch).get());
            out.close();
        }
    }

    async::channel<terminal_size> size_changes(int fd, async::stop_token stop) {
        async::channel<int> winch = async::signals({SIGWINCH});
        async::channel<terminal_size> out(1);
        async::go(detail::follow_sizes(fd, winch, out, stop));
        return out;
    }
}

namespace sgcl::inline v1::io {
    auto terminal_mode::restore() noexcept -> expected<void, error> {
        if (_fd < 0) {
            return {};
        }
        int fd = _fd;
        _fd = -1;
        int r;
        do {
            r = detail::tty::sgcl_tcsetattr(fd, detail::tty::Flush, &_saved);
        } while (r < 0 && errno == EINTR);
        if (r != 0) {
            return detail::fail(last_error("restore"));
        }
        return {};
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        tty::WindowSize winsize_of(const terminal_size& s) noexcept {
            tty::WindowSize w = {};
            w.ws_row = s.rows;
            w.ws_col = s.columns;
            w.ws_xpixel = s.width_pixels;
            w.ws_ypixel = s.height_pixels;
            return w;
        }

        int ioctl_retry(int fd, unsigned long request, void* arg) noexcept {
            int r;
            do {
                r = tty::sgcl_ioctl(fd, request, arg);
            } while (r < 0 && errno == EINTR);
            return r;
        }
    }

    expected<terminal_size, error> get_terminal_size(int fd) noexcept {
        detail::tty::WindowSize w = {};
        if (detail::ioctl_retry(fd, detail::tty::GetWindowSize, &w) != 0) {
            return detail::fail(last_error("get_terminal_size"));
        }
        return detail::size_of(w);
    }

    expected<void, error> set_terminal_size(int fd, const terminal_size& size) noexcept {
        detail::tty::WindowSize w = detail::winsize_of(size);
        if (detail::ioctl_retry(fd, detail::tty::SetWindowSize, &w) != 0) {
            return detail::fail(last_error("set_terminal_size"));
        }
        return {};
    }

    namespace detail {
        int tcsetattr_retry(int fd, int when, const detail::tty::Termios& t) noexcept {
            int r;
            do {
                r = tty::sgcl_tcsetattr(fd, when, &t);
            } while (r < 0 && errno == EINTR);
            return r;
        }

        void offer_size(const async::channel<terminal_size>& out, const terminal_size& size) {
            if (!out.try_send(size)) {
                (void)out.try_receive();
                (void)out.try_send(size);
            }
        }
    }
}

namespace sgcl::inline v1::io {
    terminal_mode::terminal_mode(terminal_mode&& other) noexcept
    : _fd(other._fd), _saved(other._saved) {
        other._fd = -1;
    }

    terminal_mode& terminal_mode::operator=(terminal_mode&& other) noexcept {
        if (this != &other) {
            (void)restore();
            _fd = other._fd;
            _saved = other._saved;
            other._fd = -1;
        }
        return *this;
    }
}
