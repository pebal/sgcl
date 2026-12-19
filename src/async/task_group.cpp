//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/task_group.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/task_group.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cassert>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        void GroupState::fail(std::exception_ptr e) {
            bool claimed = false;
            if (failed.compare_exchange_strong(claimed, true, std::memory_order_acq_rel, std::memory_order_acquire)) {
                error = std::move(e);
            }
            source.request_stop();
        }

        void GroupState::rethrow() {
            if (failed.load(std::memory_order_acquire) && error) {
                std::rethrow_exception(error);
            }
        }
    }

    void task_group::wait() {
        assert(!detail::on_worker() && "wait() blocks the worker: co_await the group from a task");
        ::sgcl::detail::nonnull(_s)->running.wait();
        ::sgcl::detail::nonnull(_s)->rethrow();
    }

    auto task_group::_co_wait() -> task<> {
        tracked_ptr<detail::GroupState> s = _s;   // the frame's own hold: the state outlives the group object
        co_await s->running;
        s->rethrow();
    }
}
