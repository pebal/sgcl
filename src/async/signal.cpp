//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/signal.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/signal.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/channel.h>
#include <sgcl/async/scheduler.h>   // clear_dead_stack
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/async/thread_memory.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <new>
#include <signal.h>
#include <system_error>
#include <thread>
#include <vector>

namespace sgcl::inline v1::async {
    namespace detail {
#if (SGCL_SIGNALS_POSIX)
        constinit std::atomic<int> Signals::_pipe = {-1};
#endif

        Signals& signals_instance() {
            static Signals signals;
            return signals;
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void Signals::notify(std::initializer_list<int> numbers, const tracked_ptr<void>& keep, ChannelState<int>* ch) {
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::take_signals(numbers, keep, ch)) [[unlikely]] {
                return;   // the calling task's machine's (sim::machine::signal): no handler, no thread
            }
#endif
#if SGCL_SIGNALS_POSIX
            // the registration made before the lock (RULES 3.8, DESIGN 684:
            // forget, which a sweep's destructor reaches through
            // ~RunSignals, takes it)
            root_ptr<SignalWait> w = make_tracked<SignalWait>();
            w->keep = keep;
            w->ch = ch;
            std::lock_guard lock(_m);
            _start();
            try {
                for (int n : numbers) {
                    _save(n);
                    struct sigaction sa = {};
                    sa.sa_handler = _handler;
                    sigemptyset(&sa.sa_mask);
                    sa.sa_flags = SA_RESTART;   // a system call of the program interrupted by the signal is restarted, as Go does it
                    ::sigaction(n, &sa, nullptr);
                    _waits[n].push_back(w);
                }
            } catch (const std::bad_alloc&) {   // a node or a vector of the table: plain memory refused, the end (DESIGN 1145)
                sgcl::detail::os::memory_refused("the signals' table");
            }
#else
            (void)numbers; (void)keep; (void)ch;
            throw std::system_error(std::make_error_code(std::errc::function_not_supported), "signals: POSIX only for now (Windows is to come with the platform matrix)");
#endif
        }

        void Signals::reset(std::initializer_list<int> numbers) noexcept {
#if SGCL_SIGNALS_POSIX
            std::lock_guard lock(_m);
            if (numbers.size() == 0) {
                for (auto& [n, saved] : _saved) {
                    ::sigaction(n, &saved, nullptr);
                }
                _saved.clear();
                _waits.clear();
                return;
            }
            for (int n : numbers) {
                if (auto it = _saved.find(n); it != _saved.end()) {
                    ::sigaction(n, &it->second, nullptr);
                    _saved.erase(it);
                }
                _waits.erase(n);
            }
#else
            (void)numbers;
#endif
        }

        void Signals::forget(const ChannelState<int>* ch) noexcept {
#if SGCL_SIGNALS_POSIX
            std::lock_guard lock(_m);
            for (auto it = _waits.begin(); it != _waits.end();) {
                auto& ws = it->second;
                std::erase_if(ws, [ch](const root_ptr<SignalWait>& w) { return w->ch == ch; });
                if (!ws.empty()) {
                    ++it;
                    continue;
                }
                if (auto s = _saved.find(it->first); s != _saved.end()) {
                    ::sigaction(it->first, &s->second, nullptr);
                    _saved.erase(s);
                }
                it = _waits.erase(it);
            }
#else
            (void)ch;
#endif
        }

        void Signals::ignore(std::initializer_list<int> numbers) noexcept {
#if SGCL_SIGNALS_POSIX
            std::lock_guard lock(_m);
            for (int n : numbers) {
                _save(n);
                struct sigaction sa = {};
                sa.sa_handler = SIG_IGN;
                sigemptyset(&sa.sa_mask);
                ::sigaction(n, &sa, nullptr);
                _waits.erase(n);
            }
#else
            (void)numbers;
#endif
        }

        void Signals::stop() {
#if SGCL_SIGNALS_POSIX
            std::unique_lock lock(_m);
            if (!_thread.joinable()) {
                return;
            }
            for (auto& [n, saved] : _saved) {
                ::sigaction(n, &saved, nullptr);
            }
            _saved.clear();
            _waits.clear();
            _pipe.store(-1, std::memory_order_release);   // before the pipe is closed: a handler still running (a signal delivered before the dispositions went back, on another thread) writes nowhere rather than to a closed descriptor, or to whatever reused its number
            char zero = 0;                      // the thread's stop: a number no signal has
            while (::write(_fd[1], &zero, 1) < 0 && (errno == EINTR || errno == EAGAIN)) {   // EAGAIN: the pipe full of a burst the thread has not read yet; it drains
                if (errno == EAGAIN) {
                    std::this_thread::yield();
                }
            }
            lock.unlock();
            _thread.join();
            ::close(_fd[0]);
            ::close(_fd[1]);
            _fd[0] = _fd[1] = -1;
#endif
        }

        size_t Signals::registered(int n) noexcept {
#if SGCL_SIGNALS_POSIX
            std::lock_guard lock(_m);
            auto it = _waits.find(n);
            return it == _waits.end() ? 0 : it->second.size();
#else
            (void)n;
            return 0;
#endif
        }

#if (SGCL_SIGNALS_POSIX)
        void Signals::_save(int n) noexcept {
            if (!_saved.contains(n)) {
                struct sigaction old = {};
                ::sigaction(n, nullptr, &old);
                try {
                    _saved.emplace(n, old);
                } catch (const std::bad_alloc&) {
                    sgcl::detail::os::memory_refused("the signals' saved dispositions");
                }
            }
        }

        void Signals::_start() {
            if (_thread.joinable()) {
                return;
            }
            if (::pipe(_fd) < 0) {
                _fd[0] = _fd[1] = -1;
                throw std::system_error(errno, std::generic_category(), "signals: pipe");
            }
            ::fcntl(_fd[0], F_SETFD, FD_CLOEXEC);
            ::fcntl(_fd[1], F_SETFD, FD_CLOEXEC);
            ::fcntl(_fd[1], F_SETFL, ::fcntl(_fd[1], F_GETFL) | O_NONBLOCK);   // the handler never blocks: a full pipe drops the signal
            try {
                _thread = std::thread([this] { _run(); });
            } catch (...) {
                ::close(_fd[0]);
                ::close(_fd[1]);
                _fd[0] = _fd[1] = -1;
                refused_thread_memory("the signals' thread");   // std::bad_alloc ends here (thread_memory.h)
                throw;
            }
            _pipe.store(_fd[1], std::memory_order_release);   // after the thread: no handler is installed before this returns
        }

        void Signals::_handler(int n) noexcept {
            int saved = errno;
            int fd = _pipe.load(std::memory_order_relaxed);
            if (fd >= 0) {
                char b = (char)n;
                (void)!::write(fd, &b, 1);
            }
            errno = saved;
        }

        // The thread waits for the next signal as the library's other
        // threads wait (the reactor's, the blocking pool's): its dead stack
        // zeroed, then parked (park.h), so that the collector scans its
        // stack from the pointer published there, not whole. The frames of
        // a delivery (a channel's send, the wake of the task waiting on
        // it) leave copies of what they woke below the loop's frame: a
        // waiter, a frame; scanned whole while the thread waited in read(),
        // they kept the waiter alive until the next signal, and with it
        // what its words point to, a freed address included once something
        // else reused it (a frame kept: frame-retention)
        void Signals::_run() {
            const uintptr_t floor = dead_stack_floor();
            // The thread's wakes (a delivery handed to a waiting receiver)
            // are quiet for its whole life (QuietWakes): nobody called it,
            // so a wake whose start of the workers fails (std::system_error:
            // a process at its limit of threads) queues its task for their
            // next start and throws nothing; thrown, it left this function
            // and ended the program (DESIGN 1116)
            QuietWakes quiet;
            char buf[256];
            for (;;) {
                clear_dead_stack(floor);
                ssize_t n = 0;
                sgcl::detail::parked([&] { n = ::read(_fd[0], buf, sizeof buf); });
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    return;
                }
                if (n == 0) {
                    return;
                }
                for (auto i = 0; i < n; ++i) {
                    if (buf[i] == 0) {
                        return;
                    }
                    _deliver((unsigned char)buf[i]);
                }
            }
        }

        // Out of line on purpose: inlined into _run, its spills (the
        // waiters and frames a delivery wakes) would sit in _run's own
        // frame, above the pointer the parked wait publishes, where neither
        // the clearing of the dead stack nor the park keeps them from the
        // scan (frame-retention review)
        SGCL_NOINLINE void Signals::_deliver(int n) {
            std::vector<root_ptr<SignalWait>> waits;
            {
                std::lock_guard lock(_m);
                if (auto it = _waits.find(n); it != _waits.end()) {
                    try {
                        waits = it->second;
                    } catch (const std::bad_alloc&) {   // on the signals' thread: it left _run and ended the program with no word (DESIGN 1145)
                        sgcl::detail::os::memory_refused("a signal's delivery");
                    }
                }
            }
            for (auto& w : waits) {
                w->ch->try_send(n);
            }
        }
#endif
    }
}
