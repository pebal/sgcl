//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/wait_group.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

namespace sgcl::inline v1::async {
    namespace detail {
        void WaitGroupState::_wait() noexcept {
#if SGCL_SIMULATION
            if (sim::detail::running() && _count.load(std::memory_order_acquire) > 0) [[unlikely]] {
                sim::detail::blocking_wait("a wait group's (or a task group's) wait() on the run's thread");
            }
#endif
            if (dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a group that dies with it: at once, as for a group done, nothing read (README of core, rule 5)
                return;
            }
            while (_count.load(std::memory_order_acquire) > 0) {
                tracked_ptr<detail::ChannelState<void>> round = _round.load(std::memory_order_acquire);
                if (_count.load(std::memory_order_acquire) == 0) {
                    return;
                }
                (void)round->receive().wait();
            }
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        auto WaitGroupState::_co_wait() -> task<> {
            while (_count.load(std::memory_order_acquire) > 0) {
                tracked_ptr<detail::ChannelState<void>> round = _round.load(std::memory_order_acquire);
                if (_count.load(std::memory_order_acquire) == 0) {
                    co_return;
                }
                co_await round->receive();
            }
        }
    }
}
