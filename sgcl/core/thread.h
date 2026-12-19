//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page_info.h>
#include <sgcl/core/detail/slot.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <functional>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    namespace detail {
        // What a thread runs: the callable and the arguments, copied as
        // std::thread copies them (decayed), called once as rvalues
        template<class F, class... Args>
        struct ThreadClosure {
            F f;
            std::tuple<Args...> args;

            template<class G, class... A>
            SGCL_INLINE_HOT ThreadClosure(G&& g, A&&... a) noexcept(std::is_nothrow_constructible_v<F, G> && std::is_nothrow_constructible_v<std::tuple<Args...>, A...>)
                : f(std::forward<G>(g))
                , args(std::forward<A>(a)...) {
            }

            SGCL_INLINE_HOT void operator()() noexcept(std::is_nothrow_invocable_v<F, Args...>) {
                std::apply([this](Args&... a) { std::invoke(std::move(f), std::move(a)...); }, args);
            }
        };
    }

    // The current thread of the standard library, under the library's
    // name; the thread itself is the library's own (below), its closure in
    // a managed node. Here, with the thread, not in aliases.h: <thread>
    // brings the standard library's streams and formatters (DESIGN 571
    // addendum).
    namespace this_thread = std::this_thread;   // yield, sleep_for, sleep_until, get_id

    // The thread of the standard library with the closure kept where a
    // tracked_ptr may live. std::thread copies the callable and its
    // arguments to the unmanaged heap, where a tracked_ptr among them is
    // seen by no one (README: The rules, 1), so a program had to capture
    // by reference or hand a root_ptr over. Here the callable and the
    // arguments go into a managed node of their own (a Slot, as function
    // keeps its closure: detail/value_storage.h), and what travels through
    // std::thread's state is a root_ptr to the node, which lives anywhere:
    // the node is a root from the constructor to the end of the function,
    // with no window in which the new thread has not taken it yet. The
    // new thread calls the closure in the node and destroys it the moment
    // the call returns, as a function drops its closure; the node goes to
    // the collector, the cell with std::thread's state. Otherwise the
    // standard's thread: join, detach, joinable, get_id, native_handle,
    // swap, hardware_concurrency, the destructor that ends the program on
    // a thread still joinable; the exception a function lets out ends the
    // program as it does with std::thread. What it costs beside
    // std::thread: one managed node and one root cell per thread started.
    class thread {
        std::thread _thread;

        template<class F>
        static constexpr bool NotThread = !std::is_same_v<std::remove_cvref_t<F>, thread>;

    public:
        using id = std::thread::id;
        using native_handle_type = std::thread::native_handle_type;

        thread() noexcept = default;

        thread(const thread&) = delete;
        thread& operator=(const thread&) = delete;

        thread(thread&& o) noexcept = default;

        SGCL_INLINE_HOT thread& operator=(thread&& o) noexcept {
            _thread = std::move(o._thread);   // ends the program when this one is joinable, as std does
            return *this;
        }

        template<class F, class... Args>
        requires NotThread<F> && std::is_invocable_v<std::decay_t<F>, std::decay_t<Args>...>
        explicit thread(F&& f, Args&&... args) {
            using Closure = detail::ThreadClosure<std::decay_t<F>, std::decay_t<Args>...>;
            using Node = detail::ValueNode<Closure>;
            static_assert(sizeof(Node) <= detail::PageDataSize, "a closure larger than a page is not supported");
            static_assert(detail::NoDestroyFunction<Node>, "a closure's node has no destructor (slot.h)");
            // The node made and the closure constructed in it first: a
            // constructor that throws leaves nothing behind but the node,
            // let go by its unique_ptr (no destroy function: nothing runs
            // on the closure never made, slot.h). The closure is the
            // thread's: destroyed when its function returns, or here when
            // no thread could be started (the node held by `held` then,
            // the lambda with the root gone with std::thread's state)
            unique_ptr<Node> node = make_tracked<Node>();
            node->construct(std::forward<F>(f), std::forward<Args>(args)...);
            root_ptr<Node> root(std::move(node));
            tracked_ptr<Node> held(root.get());
            try {
                _thread = std::thread([root = std::move(root)] {
                    root->value();
                    root->destroy();
                });
            } catch (...) {
                held->destroy();
                throw;
            }
        }

        ~thread() noexcept = default;

        SGCL_INLINE_HOT void swap(thread& o) noexcept {
            _thread.swap(o._thread);
        }

        SGCL_INLINE_HOT bool joinable() const noexcept {
            return _thread.joinable();
        }

        SGCL_INLINE_HOT void join() {
            _thread.join();
        }

        SGCL_INLINE_HOT void detach() {
            _thread.detach();
        }

        SGCL_INLINE_HOT id get_id() const noexcept {
            return _thread.get_id();
        }

        SGCL_INLINE_HOT native_handle_type native_handle() noexcept {
            return _thread.native_handle();
        }

        SGCL_INLINE_HOT static unsigned hardware_concurrency() noexcept {
            return std::thread::hardware_concurrency();
        }
    };

    SGCL_INLINE_HOT void swap(thread& a, thread& b) noexcept {
        a.swap(b);
    }
}
