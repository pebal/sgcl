//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/concurrent/counter.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/concurrent/counter.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::concurrent {
    int64_t counter::value() const noexcept {
        int64_t sum = _base.load(std::memory_order_relaxed);
        if (Cells* cells = _cells_ptr.load(std::memory_order_acquire)) {
            for (auto& c : *cells) {
                sum = detail::counter_wrap(sum, uint64_t(c.value.load(std::memory_order_relaxed)));
            }
        }
        return sum;
    }

    int64_t counter::reset() noexcept {
        int64_t sum = _base.exchange(0, std::memory_order_relaxed);
        if (Cells* cells = _cells_ptr.load(std::memory_order_acquire)) {
            for (auto& c : *cells) {
                sum = detail::counter_wrap(sum, uint64_t(c.value.exchange(0, std::memory_order_relaxed)));
            }
        }
        return sum;
    }
}

namespace sgcl::inline v1::concurrent {
    auto counter::_grow() noexcept -> Cells* {
        tracked_ptr<Cells> fresh = make_tracked<Cells>(detail::counter_cells());
        tracked_ptr<Cells> none;
        if (_cells.compare_exchange_strong(none, fresh, std::memory_order_acq_rel, std::memory_order_acquire)) {
            _cells_ptr.store(fresh.get(), std::memory_order_release);
            return fresh.get();
        }
        // The exchange that failed loaded the winner's cells into `none`
        // (they are never taken back): no spin for the winner's store of
        // the raw pointer, which a preempted winner left a loser burning
        // its core on (audit conc-imm 7). The loser stores the same
        // pointer itself before its add, so its own value() after the
        // add sees the cells even while the winner has not stored yet
        Cells* cells = none.get();
        _cells_ptr.store(cells, std::memory_order_release);
        return cells;
    }
}
