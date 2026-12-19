//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/terminal.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/writer.h>

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#include <utility>

namespace sgcl::inline v1::io {
    // A pseudo-terminal: a pair of descriptors, the program's end (the
    // master) and the terminal end (the slave), that a program on the
    // terminal end takes for a terminal — what a terminal emulator, an SSH
    // server or `script` gives the shell it runs. What is written to the
    // master the program reads as typed (echoed, edited by the line
    // discipline, ^C its SIGINT); what it writes is read from the master.
    //
    // A child is started on the terminal by start(command&): the streams
    // the command leaves null are the terminal, the child leads a session
    // of its own and the terminal is its controlling terminal (its ^C, its
    // SIGWINCH, its /dev/tty). On Linux posix_spawn makes the session
    // (POSIX_SPAWN_SETSID) and opens the terminal in the child by its name,
    // which a session leader without a controlling terminal acquires by
    // opening it; on macOS, whose spawn opens it before the session is made,
    // and wherever the child gets back the limit of open files, a fork whose
    // child makes only system calls up to its exec, TIOCSCTTY among them
    // (exec.h: Spawn::_spawn_forked).
    //
    // The program's copy of the terminal end is kept from open_pty to the
    // start (a size set before a child opened the terminal stays) and
    // closed by it, so that a read of the master gives 0, the end of the
    // stream, once the child and whatever it left on the terminal let go
    // of it: macOS's read gives 0 then, Linux's EIO, which read takes for
    // the end as well.
    //
    // The state of a pseudo-terminal, the object its handles share
    // (io::pty below): the two ends and the terminal's name.
    namespace detail {
        class PtyState;   // src/io/pty_state.h (the library's alone)

        // its tables of methods, made by the library where the state is
        // complete (stream.h: make_reader_table; its dup for a child
        // reached by detail::StreamDescriptor, never fd(), asserted there)
        template<>
        SGCL_API const ReaderTable& reader_table<PtyState>() noexcept;

        template<>
        SGCL_API const WriterTable& writer_table<PtyState>() noexcept;

        struct PtyAccess;
    }

    // A pseudo-terminal as a handle: one tracked word to the state above,
    // copied and passed by value, the copies one pseudo-terminal. A stream
    // (Go's *os.File of creack/pty): read what the program on the terminal
    // writes, write what it reads, with the async forms on the reactor.
    // Made by open_pty; a default-constructed one holds none (`!p`):
    // operator bool and == work on it, every other operation throws
    // std::logic_error at the call (DESIGN 780).
    class pty final
    : public mixin::reader<pty>
    , public mixin::writer<pty> {
    public:
        using families = sgcl::families<family::closer, family::reader, family::writer>;

        using mixin::writer<pty>::write;
        using mixin::writer<pty>::async_write;

        pty() noexcept = default;

        // What the program on the terminal wrote; 0 once the terminal end
        // is held by nobody (the child and its descendants ended).
        // `read(...)` on this thread, `co_await async_read(...)` in a task
        SGCL_API expected<size_t, error> read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const;

        // What the program on the terminal reads, as typed (the terminal
        // echoes it, ^C is its SIGINT). `write(...)` on this thread,
        // `co_await async_write(...)` in a task
        SGCL_API expected<size_t, error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const;

        // The pseudo-terminal closed: the master (a child on the terminal
        // gets SIGHUP) and the program's terminal end
        SGCL_API expected<void, error> close() const;

        SGCL_API bool is_closed() const;

        // The command started on the terminal: the streams it leaves null
        // are the terminal, the child the leader of a session of its own
        // whose controlling terminal the terminal is; then the program's
        // copy of the terminal end closed. command::start's errors
        SGCL_API expected<void, error> start(command& c) const;

        // The size of the terminal (TIOCSWINSZ): the session's foreground
        // process group gets SIGWINCH; size() reads it (TIOCGWINSZ)
        SGCL_API expected<void, error> resize(const terminal_size& size) const;

        SGCL_API expected<terminal_size, error> size() const;

        // The terminal end's path ("/dev/ttys003", "/dev/pts/4"); the
        // terminal end itself, open until start() closes it; the master's
        // descriptor, -1 when closed
        SGCL_API const string& name() const;

        SGCL_API io::file terminal() const;

        SGCL_API int fd() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_state;
        }

        SGCL_INLINE_HOT friend bool operator==(const pty& a, const pty& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend struct detail::PtyAccess;
        friend struct detail::HandleAccess;

        SGCL_INLINE_HOT explicit pty(tracked_ptr<detail::PtyState> state) noexcept
        : _state(std::move(state)) {
        }

        SGCL_API detail::PtyState& _get() const;

        SGCL_INLINE_HOT const tracked_ptr<detail::PtyState>& _stream_state() const noexcept {
            return _state;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT pty(sgcl::detail::FromWord, const tracked_ptr<detail::PtyState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::PtyState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::PtyState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::PtyState> _state;
    };

    namespace detail {
        template<>
        inline constexpr bool IsStreamHandle<pty> = true;

        // The providers' forms on an empty handle throw at the call (DESIGN 780)
        template<>
        struct EmptyHandle<pty> {
            static constexpr const char* name = "io::pty";
        };

        struct PtyAccess {
            SGCL_INLINE_HOT static pty make(tracked_ptr<PtyState> state) noexcept {
                return pty(std::move(state));
            }
        };
    }

    // A new pseudo-terminal of the size given: the master (posix_openpt,
    // grantpt, unlockpt) non-blocking, served by the reactor; the terminal
    // end opened by its name (ptsname_r) and kept for start(); both
    // closed in children (close-on-exec) but for the child start() makes
    [[nodiscard]] SGCL_API expected<pty, error> open_pty(const terminal_size& size = {}) noexcept;
}
