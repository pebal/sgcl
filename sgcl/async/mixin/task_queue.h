//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/async/coroutine.h>

#include <utility>

namespace sgcl::inline v1::async::mixin {
    // The provider of a queue of tasks run by its own rule
    // (family::task_queue: executor, run by a thread of the program's
    // choosing; strand, run on the workers one task at a time): D's spawn(t)
    // starts a task there and gives its handle; `co_await on(q)` moves the
    // awaiting task onto the library's two. What it carries are the forms
    // over that spawn, the same for both: go(t), the task started and let go
    // of, and spawn(f) and go(f) of a coroutine function with captures
    // (sgcl::async::spawn's). A member brings spawn(f) back beside its own
    // spawn(t) with a using-declaration. In the form of MIXINS.md §6: D is
    // the final class, reached by self(); a public default constructor, a
    // protected copy; spawn(f)'s result is D's spawn(t)'s, computed at the
    // call (SpawnOf)
    template<class D>
    class task_queue {
        // What spawn(f) returns: D's spawn(t) of the function's task. A
        // member template, so that D, incomplete where the provider is a
        // base, is asked only at the call (hash's mixin::hasher does so)
        template<class F>
        struct SpawnOf {
            using type = decltype(std::declval<D&>().spawn(detail::task_of(std::declval<F>())));
        };

    public:
        task_queue() noexcept = default;

        // A task started here and let go of: it runs to its end, its frame
        // the collector's once it is done (sgcl::async::go)
        template<class T>
        SGCL_INLINE_HOT void go(task<T> t) {
            self().spawn(std::move(t)).detach();
        }

        // The same for a coroutine function with captures (sgcl::async::spawn)
        template<detail::TaskFactory F>
        [[nodiscard]] SGCL_INLINE_HOT auto spawn(F f) -> typename SpawnOf<F>::type {
            return self().spawn(detail::task_of(std::move(f)));
        }

        template<detail::TaskFactory F>
        SGCL_INLINE_HOT void go(F f) {
            self().spawn(detail::task_of(std::move(f))).detach();
        }

    protected:
        task_queue(const task_queue&) noexcept = default;
        task_queue& operator=(const task_queue&) noexcept = default;

    private:
        SGCL_INLINE_HOT D& self() noexcept {
            return static_cast<D&>(*this);
        }
    };
}
