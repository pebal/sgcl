//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A task made and waited for in one expression and destroyed in the same
// function: the shape clang may turn into an elided allocation (HALO,
// CoroElide), the frame put in the caller's stack frame instead of the
// operator new of the promise. A managed frame must never be elided: it is
// a buffer of the managed heap, which frame_ptr takes over, the collector
// traces and the sweep destroys (DESIGN 597). The pool fuzz harness crashed
// so (results-2026-10-17: pool.get(0).wait() through a static coroutine
// whose task the operation's lambda waited for and dropped: the frame at a
// stack address, Page::page_of on it). The coroutine checks where its own
// frame is, and the caller gets its value back only when it is managed.
// Whether clang elides is its inliner's call: these shapes are not elided by
// the Release build here (Apple clang, and Homebrew clang 23 at -O1 to -O3,
// with and without the sanitizers), so they pass on the code before the fix
// too; the crash itself is replayed by the harness's seed
// (tests/async/fuzz/seeds/pool/regression_elided_frame), which fails on that
// code under the fuzz build every run. frame_ptr checks, in every build,
// that a frame it takes over is in the managed heap, and ends the program
// otherwise (detail/maker.h: foreign_frame).
#include <tests/types.h>
#include <sgcl/async/async.h>

#include <coroutine>

using namespace sgcl::async;

namespace {
    // The awaiter that tells whether the awaiting coroutine's frame is in
    // the managed heap, without a suspension
    struct InTheHeap {
        bool managed = false;
        bool await_ready() const noexcept {
            return false;
        }
        template<class P>
        bool await_suspend(std::coroutine_handle<P> h) noexcept {
            managed = sgcl::detail::Heap::contains(h.address());
            return false;
        }
        bool await_resume() const noexcept {
            return managed;
        }
    };

    struct Getter {
        // static, its parameters by value, as pool::_get
        static task<int> answer(tracked_ptr<Int> v, bool make) {
            bool managed = co_await InTheHeap{};
            if (!make) {
                co_return -2;
            }
            co_return managed ? int(*v) : -1;
        }

        // the operation's form: a lambda that makes the task, waits for it
        // and drops it in one return statement
        int get(tracked_ptr<Int> v) const {
            auto block = [v]() -> int {
                return std::move(answer(v, true).wait());
            };
            return block();
        }
    };
}

TEST(FrameElision_Tests, ATaskMadeAndWaitedForInOneExpressionHasAManagedFrame) {
    Getter g;
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(g.get(make_tracked<Int>(i)), i) << "the frame was not in the managed heap";
    }
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(Getter::answer(make_tracked<Int>(i), true).wait(), i);
    }
    sgcl::async::scheduler::stop();
}

// The harness's own shape: a pool's get with no wait, which makes the
// resource through the get's coroutine, waited for by the blocking form of
// the operation (pool.h: _operation, Fast::make)
TEST(FrameElision_Tests, APoolsBlockingGetHasAManagedFrame) {
    int made = 0;
    pool<int> p([&]() -> expected<int, int> {
        return ++made;
    }, pool_options{.max_size = 4});
    for (int i = 0; i < 1000; ++i) {
        auto r = p.get(sgcl::duration::zero()).wait();
        ASSERT_TRUE(r);
    }
    p.close();
    sgcl::async::scheduler::stop();
}
