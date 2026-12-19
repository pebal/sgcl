//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/sim/options.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/buggify.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/crash_kind.h>
#include <sgcl/io/detail/bind.h>            // io::detail::held: an empty handle's logic_error
#include <sgcl/io/simulated_disk.h>
#include <sgcl/math/random.h>
#include <sgcl/net/simulated_network.h>

#include <coroutine>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::sim {
    class machine;

    namespace detail {
        struct WorldState;     // src/sim/world_state.h (the library's alone)
        struct MachineState;
        struct WorldAccess;

        // The calling frame put on a machine: its host, its disk and its
        // life become the task's (and the tasks' it starts)
        SGCL_API void enter_machine(sgcl::detail::FrameWord* frame, const tracked_ptr<MachineState>& m);

        struct MachineEnter {
            tracked_ptr<MachineState> m;

            SGCL_INLINE_HOT bool await_ready() const noexcept {
                return false;
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                enter_machine(async::detail::frame_of(h).get(), m);
                return false;   // set: the coroutine goes on at once
            }

            SGCL_INLINE_HOT void await_resume() const noexcept {
            }
        };

        template<class T>
        async::task<T> run_on(tracked_ptr<MachineState> m, async::task<T> t) {
            co_await MachineEnter{std::move(m)};
            co_return co_await t;
        }
    }

    // The run a test is in: its machines, its network, its clock, its own
    // stream of chance, and the checks that fail it. A handle of one word,
    // given to the test's function; copies are the same run (==). A
    // default-constructed world holds no run: every operation of it but
    // operator bool and == throws std::logic_error at the call
    class world {
    public:
        world() noexcept = default;

        // A machine of the run: a host of its network, a disk of its own,
        // an environment; the name is its host's and its hostname
        SGCL_API machine add_machine(const string& name);
        SGCL_API machine add_machine(const string& name, const machine_options& o);

        // The test's own machine: "main", 10.0.0.1, a disk of its own
        SGCL_API machine main_machine() const;

        // The run's network: links, partitions, heals
        SGCL_API net::simulated_network& network() const;

        SGCL_API uint64_t seed() const;
        SGCL_API time_point now() const;

        // A generator of the test's own stream of the seed, for its choices
        // (a crash's time); the program's draws do not move it
        SGCL_API math::random random() const;

        // The classes of faults that may fire from now on (a quiet setup)
        SGCL_API void set_faults(fault f) const;

        // false: the run fails (failure_kind::check, `what` its signature)
        // and the calling task ends here, by check_failed
        SGCL_API void check(bool ok, string_view what) const;

        // A property the run reached (true) or not: explore reports a
        // `what` never true over all its seeds. `what` is kept, the run's
        // name of the property
        SGCL_API void sometimes(bool happened, const string& what) const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_w;
        }

        // The same run
        SGCL_INLINE_HOT friend bool operator==(const world& a, const world& b) noexcept {
            return a._w == b._w;
        }

    private:
        friend struct detail::WorldAccess;

        SGCL_INLINE_HOT explicit world(tracked_ptr<detail::WorldState> w) noexcept
        : _w(std::move(w)) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT world(sgcl::detail::FromWord, const tracked_ptr<detail::WorldState>& w) noexcept
        : _w(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::WorldState>& _handle_word() noexcept {
            return _w;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::WorldState>& _handle_word() const noexcept {
            return _w;
        }

        tracked_ptr<detail::WorldState> _w;
    };

    // A machine of a run: a host of the network, a disk and an environment,
    // which a task runs on with run(). A handle of one word; copies are the
    // same machine (==). A default-constructed machine holds none: every
    // operation of it but operator bool and == throws std::logic_error at
    // the call
    class machine {
    public:
        machine() noexcept = default;

        SGCL_API string name() const;
        SGCL_API net::simulated_network::host host() const;
        SGCL_API io::simulated_disk& disk() const;

        // t run on this machine (its host, its disk, its environment), and
        // every task it starts
        template<class T>
        async::task<T> run(async::task<T> t) const {
            return detail::run_on(io::detail::held(_m, "sim::machine"), std::move(t));
        }

        // Every task of the machine stops where it is, for good (no
        // destructor, no code of it runs again); the network and the disk
        // as the kind says
        SGCL_API void crash(io::crash_kind k = io::crash_kind::power) const;

        // Up again, nothing running: the test starts its program anew
        SGCL_API void restart() const;
        SGCL_API bool is_up() const;

        // The signal sent to the async::signals channels of the machine's
        // tasks (SIGTERM), without waiting
        SGCL_API void signal(int number) const;

        // The classes of faults that may fire in this machine's tasks and devices
        SGCL_API void set_faults(fault f) const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_m;
        }

        SGCL_INLINE_HOT friend bool operator==(const machine& a, const machine& b) noexcept {
            return a._m == b._m;
        }

    private:
        friend struct detail::WorldAccess;

        SGCL_INLINE_HOT explicit machine(tracked_ptr<detail::MachineState> m) noexcept
        : _m(std::move(m)) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT machine(sgcl::detail::FromWord, const tracked_ptr<detail::MachineState>& m) noexcept
        : _m(m) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MachineState>& _handle_word() noexcept {
            return _m;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MachineState>& _handle_word() const noexcept {
            return _m;
        }

        tracked_ptr<detail::MachineState> _m;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::sim::world) == 8);
    static_assert(alignof(sgcl::sim::world) == 8);
    static_assert(sizeof(sgcl::sim::machine) == 8);
    static_assert(alignof(sgcl::sim::machine) == 8);
}
#endif
// ABI layout end
