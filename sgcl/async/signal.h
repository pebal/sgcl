//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <initializer_list>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
// IWYU pragma: no_include <signal.h> (POSIX's sigaction comes with <csignal>: no system header in a public header, lint_rules_grep I10)

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#define SGCL_SIGNALS_POSIX 1
#else
#define SGCL_SIGNALS_POSIX 0
#endif

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // The signals of the process as a channel, the way Go's os/signal has
    // them: `signals({SIGINT, SIGTERM})` is a channel that gets the number
    // of every signal of those delivered to the process from then on, so
    // that a task `co_await`s it, a thread receives on it, a select takes
    // it as a case: the shutdown of a server is `co_await
    // select(sigint->on_receive([&] { running = false; }), ...)`.
    // The delivery: the handler installed for the number does nothing but
    // write the number to a pipe (the one thing a handler may safely do),
    // and one thread of the module reads the pipe and sends the number on
    // every channel registered for it, without waiting: a channel that is
    // full drops the signal, so a burst is coalesced to the capacity of
    // the channel (one, by default, as Go recommends; the kernel coalesces
    // a burst of the same signal as well, a pending signal being one bit).
    // `reset_signals({...})` gives the numbers back their disposition
    // from before the first registration (Go's signal.Reset),
    // `ignore_signals({...})` sets them to be ignored (signal.Ignore);
    // both forget the channels registered for the numbers, which are not
    // closed, since a channel may serve other numbers still. The channel
    // is held by the registration until then: it lives while the process
    // listens. POSIX only for now (Windows, with the platform matrix).
    namespace detail {
        // One registration: the channel, through the object that holds it
        struct SignalWait {
            tracked_ptr<void> keep;
            ChannelState<int>* ch = nullptr;   // a raw word read by the signals' thread, its object kept by `keep` in this SignalWait for as long as the registration is (RULES 3.5)
        };

        class Signals {
        public:
            SGCL_INLINE_HOT ~Signals() {
                stop();
            }

            // The channel registered for the numbers: their handler
            // installed (the disposition saved once, for reset), the
            // thread and the pipe started on the first registration. A
            // pipe or a thread that cannot be made is a std::system_error,
            // thrown before any handler is installed. Not on Windows yet:
            // a std::system_error at the call (an assertion at compile
            // time would be one in every program that includes async.h)
            SGCL_API void notify(std::initializer_list<int> numbers, const tracked_ptr<void>& keep, ChannelState<int>* ch);

            // The disposition from before the first registration back
            // (every number registered, for an empty list), the channels
            // registered for the numbers forgotten
            // noexcept, as ignore: the std::mutex fails only when misused
            // (a lock taken twice), which this never does; a disposition
            // saved is memory, never thrown (DESIGN 356)
            SGCL_API void reset(std::initializer_list<int> numbers) noexcept;

            // One channel's registration dropped, for every number it was
            // registered for (Go's signal.Stop): a number no channel is
            // registered for any more gets back the disposition from
            // before the first registration; the channels of the others
            // stay as they are; noexcept, as reset: the std::mutex fails only
            // when misused, and the erases allocate nothing
            SGCL_API void forget(const ChannelState<int>* ch) noexcept;

            // The numbers ignored (the disposition before the first
            // registration still saved, for reset), their channels forgotten
            SGCL_API void ignore(std::initializer_list<int> numbers) noexcept;

            // The thread joined and the pipe closed, the dispositions
            // given back: the end of the program
            SGCL_API void stop();

            // The number of channels registered for the signal n now (0
            // where the signals are not POSIX): what a close or a watch's
            // end forgot, counted by the tests (DESIGN 1139). noexcept as
            // reset is
            SGCL_API size_t registered(int n) noexcept;

        private:
#if SGCL_SIGNALS_POSIX
            // The pipe and the thread, unless they are there; either that
            // cannot be made is a std::system_error, with nothing left
            // behind (the next registration tries again)
            SGCL_API void _start();

            // The disposition from before the first registration saved
            // once; its memory refused ends the program (os::memory_refused,
            // DESIGN 1145), as every other plain memory of the library does
            SGCL_API void _save(int n) noexcept;

            // The handler: async-signal-safe, the number as one byte on
            // the pipe, errno left as it was
            SGCL_API static void _handler(int n) noexcept;

            SGCL_API void _run();

            // The number sent on every channel registered for it, without
            // waiting; the registrations read under the lock, the sends
            // done without it (a send may wake a task)
            SGCL_API void _deliver(int n);

            SGCL_API static constinit std::atomic<int> _pipe;             // the write end, for the handler
            int _fd[2] = {-1, -1};
            std::map<int, std::vector<root_ptr<SignalWait>>> _waits;   // guarded by _m
            std::map<int, struct sigaction> _saved;                  // the dispositions before the first registration
#endif
            std::mutex _m;
            std::thread _thread;
        };

        SGCL_API Signals& signals_instance();
    }

    // A channel that gets the number of every signal of `numbers`
    // delivered to the process from now on; `capacity` elements held
    // for a receiver that is not there yet, the rest dropped
    SGCL_INLINE_HOT channel<int> signals(std::initializer_list<int> numbers, size_t capacity = 1) {
        tracked_ptr<detail::ChannelState<int>> ch = detail::make_linked_state<int>(capacity);
        detail::signals_instance().notify(numbers, ch, ch.get());
        return detail::ChannelAccess::make(std::move(ch));
    }

    // The disposition the numbers had before the first `signals` back,
    // the channels registered for them forgotten; every number, for an
    // empty list
    SGCL_INLINE_HOT void reset_signals(std::initializer_list<int> numbers = {}) noexcept {
        detail::signals_instance().reset(numbers);
    }

    // The numbers ignored by the process, the channels registered for
    // them forgotten; `reset_signals` undoes it
    SGCL_INLINE_HOT void ignore_signals(std::initializer_list<int> numbers) noexcept {
        detail::signals_instance().ignore(numbers);
    }
}
