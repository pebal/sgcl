//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/executor.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/executor.h>
#include <sgcl/async/scheduler.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::async {
    size_t executor::poll() noexcept {
        [[maybe_unused]] bool was = _q->running.exchange(true, std::memory_order_acq_rel);
        assert(!was && "an executor is run by one thread at a time");
        size_t n = 0;
        auto left = _q->pushes.load(std::memory_order_acquire) - _q->taken;
        if (int32_t(left) < 0) {   // a push linked and popped by a run() before its count landed: nothing owed
            left = 0;
        }
        for (; left > 0; --left) {
            auto f = _q->take();
            if (!f) {
                break;   // the rest is a push under way: the next pass
            }
            // rules-lint: ok E7: resume_frame rethrows only through a strand's run_ended, and a frame popped from an executor's own queue carries that executor, never a strand
            detail::resume_frame(std::move(f));
            ++n;
        }
        _q->running.store(false, std::memory_order_release);
        return n;
    }
}
