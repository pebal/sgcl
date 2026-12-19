//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/promise.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/promise.h>
#include <sgcl/core/detail/thread.h>

#include <atomic>
#include <cassert>
#include <exception>
#include <future>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        void throw_broken_promise() {
            throw std::future_error(std::future_errc::broken_promise);
        }

        bool PromiseBase::fail(std::exception_ptr e) {
            assert(e && "a promise is set with an exception, never with a null exception_ptr: result() would have neither");
            if (dies_in_sweep(this)) [[unlikely]] {   // run by the sweep, on a promise that dies with it: nothing set (README of core, rule 5)
                return false;
            }
            int s = Pending;
            if (!_state.compare_exchange_strong(s, Claimed, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return false;
            }
            _error = std::move(e);
            _publish();
            return true;
        }
    }
}
