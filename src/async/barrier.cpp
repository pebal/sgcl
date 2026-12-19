//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/barrier.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/barrier.h>
#include <sgcl/async/coroutine.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/async/watch.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/async/barrier_state.h>
#include <sgcl/core/detail/park.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::async {
    barrier::barrier(size_t n, function<void()> completion)
    : _s(make_tracked<State>(_checked(n), std::move(completion))) {
    }

    void barrier::arrive_and_drop() {
        tracked_ptr<detail::WatchRound> r = _s->round.load(std::memory_order_seq_cst);
        if (_s->drop()) {
            _s->complete(r);
        }
    }

    uint64_t barrier::phase() const noexcept {
        return _s->phase.load(std::memory_order_acquire);
    }

    size_t barrier::expected() const noexcept {
        return (size_t)State::expected(_s->word.load(std::memory_order_acquire));
    }

    bool barrier::wait_op::await_ready() {
        tracked_ptr<detail::WatchRound> r = _s->round.load(std::memory_order_seq_cst);
        if (_s->arrive()) {
            _leader = true;
            _s->complete(r);
            return true;
        }
        _round = std::move(r);
        return _round->closed();
    }

    size_t barrier::_checked(size_t n) {
        if (n == 0 || n > State::Mask) {
            throw invalid_argument("sgcl::async::barrier: 1 to 2097151 participants");
        }
        return n;
    }

    bool barrier::_block() {
        assert(!detail::on_worker() && "wait() blocks the worker: co_await arrive_and_wait() from a task");
        tracked_ptr<detail::WatchRound> r = _s->round.load(std::memory_order_seq_cst);
        if (_s->arrive()) {
            _s->complete(r);
            return true;
        }
        tracked_ptr<detail::WatchWaiter> me = make_tracked<detail::WatchWaiter>();
        if (r->push(me)) {
            sgcl::detail::parked([&] { me->park.wait(0, std::memory_order_acquire); });
        }
        return false;
    }
}
