//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/stored_exception.h>   // traced store of a caught exception (fix-x X1)

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A once: the first caller runs the function, the others wait for it
    // to finish. An operation, as every wait of the module: `co_await
    // o.call(f)` in a task (the others' tasks wait holding no worker),
    // `o.call(f).wait()` on a thread; `co_await o.call(t)` runs the task t
    // once, and so does a coroutine function with captures. A call that
    // throws has been made all the same, as a promise set with an
    // exception is set: the first caller gets the exception, every other
    // caller, then and later, gets it again, and called() is true
    // rules-lint: ok neither copied nor moved (its page): call(t) of a task or of a coroutine
    // function with captures runs from a task on a once in its frame, or on a once make_tracked
    // made or a managed object holds; a thread calls call(f).wait() (H1, DESIGN 866, 873)
    class once {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(once) == 744);
            static_assert(alignof(once) == 8);
            static_assert(offsetof(once, _state) == 0);
            static_assert(offsetof(once, _error) == 8);
            static_assert(offsetof(once, _done) == 16);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        once() noexcept = default;
        once(const once&) = delete;
        once& operator=(const once&) = delete;

        template<class F> requires (!detail::TaskFactory<F>)
        SGCL_INLINE_HOT auto call(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            return detail::make_operation([this, f = std::move(f)](auto how) mutable -> decltype(auto) {
                if constexpr (detail::is_awaited<decltype(how)>) {
                    return _co_call(std::move(f));
                } else {
                    _call(f);
                }
            });
        }

        // The same for a task: `co_await o.call(t)`
        template<class T>
        task<> call(task<T> t) {
            if (_claim()) {
                try {
                    co_await t;
                } catch (...) {
                    _fail();
                    throw;
                }
                _done.close();
            } else {
                co_await _done.receive();
                _rethrow();
            }
        }

        // And for a coroutine function with captures, which a function's
        // form would call and drop the task it gave, never started
        template<detail::TaskFactory F>
        SGCL_INLINE_HOT task<> call(F f) {
            return call(detail::task_of(std::move(f)));
        }

        SGCL_INLINE_HOT bool called() const noexcept {
            return _done.closed();
        }

    private:
        // the two halves of call(f): a thread's and a task's
        template<class F>
        SGCL_INLINE_HOT void _call(F& f) {
            assert(!detail::on_worker() && "call(f).wait() blocks the worker: co_await o.call(f) from a task");
            if (_claim()) {
                _run(f);
            } else {
                (void)_done.receive().wait();
                _rethrow();
            }
        }

        template<class F>
        task<> _co_call(F f) {
            if (_claim()) {
                _run(f);
            } else {
                co_await _done.receive();
                _rethrow();
            }
        }

        // The first caller's run: done when f returns or throws
        template<class F>
        void _run(F& f) {
            try {
                f();
            } catch (...) {
                _fail();
                throw;
            }
            _done.close();
        }

        // f threw: kept for the others, and the once done (the close is
        // the release the waiters' receive pairs with)
        SGCL_API void _fail() noexcept;

        SGCL_API void _rethrow() const;

        SGCL_INLINE_HOT bool _claim() noexcept {
            int e = 0;
            return _state.compare_exchange_strong(e, 1, std::memory_order_acq_rel, std::memory_order_acquire);
        }

        std::atomic<int> _state = {0};
        sgcl::detail::StoredException _error;   // traced (core/detail/stored_exception.h)
        detail::ChannelState<void> _done;
    };
}
