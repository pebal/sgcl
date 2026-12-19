//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/shared_mutex.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/shared_mutex.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cstdint>
#include <system_error>

namespace sgcl::inline v1::async {
    bool shared_mutex::try_lock_shared() noexcept {
        auto w = _word.load(std::memory_order_acquire);
        while (!(w & Writer)) {
            if (_word.compare_exchange_weak(w, w + Reader, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return true;
            }
        }
        return false;
    }

    shared_mutex::shared_guard::~shared_guard() {
        if (_m && !detail::dies_in_sweep(_m)) {   // run by the sweep: a mutex dying with the guard left alone (README, rule 5)
            try {
                _m->unlock_shared();
            } catch (const std::system_error&) {
            }
        }
    }

    auto shared_mutex::_async_wait_shared(uint32_t writer) -> task<> {
        for (;;) {
            tracked_ptr<detail::ChannelState<void>> round = _round_or_new();
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (_writer_gone(writer)) {
                co_return;
            }
            co_await round->receive();
        }
    }

    auto shared_mutex::_async_wait(int stage) -> task<> {
        if (stage == 0) {
            co_await _writers.ch.receive();
            if (_claim()) {
                co_return;
            }
        }
        co_await _drained.receive();
    }
}

namespace sgcl::inline v1::async {
    auto shared_mutex::_round_or_new() noexcept -> tracked_ptr<detail::ChannelState<void>> {
        tracked_ptr<detail::ChannelState<void>> round = _round.load(std::memory_order_acquire);
        while (!round) {
            if (_round.compare_exchange_strong(round, detail::make_linked_state<void>(), std::memory_order_acq_rel, std::memory_order_acquire)) {
                round = _round.load(std::memory_order_acquire);
            }
        }
        return round;
    }

    void shared_mutex::_wait_shared(uint32_t writer) noexcept {
        for (;;) {
            tracked_ptr<detail::ChannelState<void>> round = _round_or_new();
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (_writer_gone(writer)) {
                return;
            }
            (void)round->receive().wait();
        }
    }
}

namespace sgcl::inline v1::async {
    bool shared_mutex::try_lock() {
        if (!_writers.try_lock()) {
            return false;
        }
        auto w = _word.load(std::memory_order_acquire);
        while (_readers(w) == 0) {
            if (_word.compare_exchange_weak(w, w + Generation + Writer, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return true;
            }
        }
        _writers.unlock();
        return false;
    }
}
