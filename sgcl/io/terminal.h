//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/expected.h>
#include <sgcl/async/channel.h>

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <fcntl.h>
#include <unistd.h>

namespace sgcl::inline v1::io {
    // The terminal (Go's x/term): its size and its change, raw mode and the
    // echo turned off (crypto::read_password reads a password under it, into
    // secret bytes rather than a managed string). A terminal is a descriptor
    // (is_terminal(fd)); the functions here take one, as Go's take an fd:
    // the standard streams are 0, 1 and 2, a pty's terminal end gives its
    // own. Windows' console is written in detail/win_terminal.h, POSIX
    // here (io's files are POSIX until the platform matrix).

    // The size of a terminal: rows and columns of characters, and its
    // pixels when the terminal says them (0 when it does not)
    struct terminal_size {
        uint16_t rows = 24;
        uint16_t columns = 80;
        uint16_t width_pixels = 0;
        uint16_t height_pixels = 0;

        friend bool operator==(const terminal_size&, const terminal_size&) noexcept = default;
    };

    namespace detail {
        SGCL_INLINE_HOT terminal_size size_of(const tty::WindowSize& w) noexcept {
            return terminal_size{w.ws_row, w.ws_col, w.ws_xpixel, w.ws_ypixel};
        }

        SGCL_API tty::WindowSize winsize_of(const terminal_size& s) noexcept;

        SGCL_API int ioctl_retry(int fd, unsigned long request, void* arg) noexcept;
    }

    // The size of the terminal on the descriptor (TIOCGWINSZ): ENOTTY
    // when it is no terminal
    SGCL_API expected<terminal_size, error> get_terminal_size(int fd = 1) noexcept;

    // The size set (TIOCSWINSZ): the terminal's foreground process group
    // gets SIGWINCH when it changed
    SGCL_API expected<void, error> set_terminal_size(int fd, const terminal_size& size) noexcept;

    // A terminal's modes changed, as make_raw or disable_echo left them:
    // the modes from before given back by restore() or, failing that, by the
    // destructor, so that no return or exception leaves the terminal raw or
    // silent (Go's term.MakeRaw and term.Restore as one guard). Moved, not
    // copied: one guard restores. Holds no tracked word: a descriptor and
    // the saved modes.
    class terminal_mode {
    public:
        terminal_mode() noexcept = default;

        SGCL_API terminal_mode(terminal_mode&& other) noexcept;

        SGCL_API terminal_mode& operator=(terminal_mode&& other) noexcept;

        terminal_mode(const terminal_mode&) = delete;
        terminal_mode& operator=(const terminal_mode&) = delete;

        SGCL_INLINE_HOT ~terminal_mode() {
            (void)restore();
        }

        // The modes from before back (tcsetattr, TCSAFLUSH: what was typed
        // in raw mode and not read is dropped, as a shell does on its
        // return). Once: a second, or one of a guard that holds none, does
        // nothing and succeeds
        SGCL_API expected<void, error> restore() noexcept;

        // The terminal's descriptor, -1 when the guard holds none
        SGCL_INLINE_HOT int fd() const noexcept {
            return _fd;
        }

        // Whether it holds a terminal to restore
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _fd >= 0;
        }

    private:
        friend expected<terminal_mode, error> make_raw(int fd) noexcept;
        friend expected<terminal_mode, error> disable_echo(int fd) noexcept;

        SGCL_INLINE_HOT terminal_mode(int fd, const detail::tty::Termios& saved) noexcept
        : _fd(fd), _saved(saved) {
        }

        int _fd = -1;
        detail::tty::Termios _saved = {};
    };

    namespace detail {
        SGCL_API int tcsetattr_retry(int fd, int when, const detail::tty::Termios& t) noexcept;
    }

    // The terminal on the descriptor in raw mode: the bytes as they come,
    // one at a time — no echo, no line editing, no signal from ^C or ^Z, no
    // translation of the line ends either way (cfmakeraw's flags, VMIN 1,
    // VTIME 0: Go's term.MakeRaw). What an editor, a game or a key reader
    // needs; the guard returned gives the terminal back. ENOTTY when the
    // descriptor is no terminal
    SGCL_API expected<terminal_mode, error> make_raw(int fd = 0) noexcept;

    // The terminal on the descriptor with its echo off, by lines still: what
    // is typed is not shown, a line is read at its Enter (ICANON), ^C keeps
    // its signal (ISIG) and a "\r" ends a line as a "\n" (ICRNL). What a
    // password is read under: crypto::read_password reads one into secret
    // bytes this way. The guard gives the modes back; ENOTTY when the
    // descriptor is no terminal
    SGCL_API expected<terminal_mode, error> disable_echo(int fd = 0) noexcept;

    namespace detail {
        // The newest size in the channel: one not received yet replaced
        SGCL_API void offer_size(const async::channel<terminal_size>& out, const terminal_size& size);

        SGCL_API async::task<> follow_sizes(int fd, async::channel<int> winch, async::channel<terminal_size> out, async::stop_token stop) noexcept;
    }

    // The size of the terminal on the descriptor after every change of it,
    // which the terminal tells the process by SIGWINCH (async::signals): a
    // channel that a task co_awaits, a thread receives on, a select takes
    // as a case. It holds one size, and a newer one replaces a size not
    // received yet, so that a burst of resizes is one redraw. It ends,
    // closed and the signal's registration forgotten, when the stop is
    // requested, or at the first change after the program closed it.
    // std::system_error when the signal's thread cannot be made
    // (async::signals)
    SGCL_API async::channel<terminal_size> size_changes(int fd = 1, async::stop_token stop = {});
}
