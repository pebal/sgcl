//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/timeout.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timeout.h>
#include <sgcl/core/tracked_ptr.h>

#include <exception>

namespace sgcl::inline v1::async {
    namespace detail {
        void TimeoutSlot<void>::finish(task<>& t) {
            try {
                t.result();
            } catch (...) {
                error = std::current_exception();
            }
            done.close();
        }

        task<> finish_race(task<> t, tracked_ptr<TimeoutSlot<void>> slot) {
            try {
                co_await t;
            } catch (...) {
                slot->error = std::current_exception();
            }
            slot->done.close();
        }
    }
}
