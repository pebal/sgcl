//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Coroutines whose frames live on the managed heap: tracked pointers in a
// suspended frame are roots.
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <coroutine>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>

namespace {
    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        ~Node() { value = -1; --alive; }
        int value;
        tracked_ptr<Node> next;
        inline static sgcl::atomic<int> alive = {0};
    };

    // A node made in the coroutine and held across a suspension
    task<int> hold(int v) {
        tracked_ptr<Node> local = make_tracked<Node>(v);
        co_await std::suspend_always{};
        co_return local->value;
    }

    // A node passed in: the parameter copy lives in the frame
    task<int> hold_parameter(tracked_ptr<Node> node) {
        co_await std::suspend_always{};
        co_return node->value;
    }

    task<int> throws() {
        tracked_ptr<Node> local = make_tracked<Node>(1);
        co_await std::suspend_always{};
        throw std::runtime_error("from the coroutine");
    }

    task<void> nothing() {
        co_return;
    }

    SGCL_NOINLINE task<int> make_resumed(int v) {
        task<int> t = hold(v);
        t.resume();
        return t;                        // moved out: the frame goes with the task
    }

    // What a program can reach of a task and of an operation
    template<class T>
    concept CanLetGo = requires (T& t) { t._let_go(); };

    template<class F>
    concept MakesAnOperation = std::is_constructible_v<sgcl::async::operation<F>, F>;

    auto a_callable = [](auto) { return 0; };
}

TEST(Coroutine_Tests, ALocalOfASuspendedFrameIsARoot) {
    settle_heap();                       // the garbage of the previous test, before the baseline
    const int before = Node::alive.load();
    task<int> t = hold(7);
    t.resume();                          // to the suspension: the node exists only in the frame
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    t.resume();
    EXPECT_TRUE(t.done());
    EXPECT_EQ(t.result(), 7);
    t.destroy();
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

TEST(Coroutine_Tests, AParameterOfASuspendedFrameIsARoot) {
    settle_heap();                       // the garbage of the previous test, before the baseline
    const int before = Node::alive.load();
    task<int> t;
    off_frame([&] {
        tracked_ptr<Node> node = make_tracked<Node>(42);
        t = hold_parameter(node);
        t.resume();
    });
    settle_heap();                       // the caller's copy is gone: the frame's copy keeps the node
    EXPECT_EQ(Node::alive.load(), before + 1);
    t.resume();
    EXPECT_EQ(t.result(), 42);
}

TEST(Coroutine_Tests, TheFrameGoesWithTheTask) {
    sgcl::async::detail::cell_allocator.release();   // the block of the cells of the earlier tasks' root_ptrs (root_ptr.h) let go of, before the baseline
    settle_heap();                       // the garbage of the previous test, before the baseline
    const int before = Node::alive.load();
    const size_t objects = collector::get_live_object_count();
    off_frame([&] {
        task<int> t = hold(1);
        t.resume();
        settle_heap();
        EXPECT_EQ(Node::alive.load(), before + 1);
    });                                  // the task destroys the coroutine: its local is gone
    sgcl::async::detail::cell_allocator.release();   // the block of the task's root_ptr cell let go of (root_ptr.h): freed once the cell is back
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
    EXPECT_EQ(collector::get_live_object_count(), objects);   // the frame too
}

TEST(Coroutine_Tests, AFrameOutlivesTheFunctionThatMadeIt) {
    settle_heap();                       // the garbage of the previous test, before the baseline
    const int before = Node::alive.load();
    task<int> t = make_resumed(9);
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    t.resume();
    EXPECT_EQ(t.result(), 9);
}

TEST(Coroutine_Tests, AnExceptionComesOutOfResult) {
    settle_heap();                       // the garbage of the previous test, before the baseline
    const int before = Node::alive.load();
    {
        task<int> t = throws();
        t.resume();
        settle_heap();
        EXPECT_EQ(Node::alive.load(), before + 1);
        t.resume();
        EXPECT_TRUE(t.done());
        EXPECT_THROW(t.result(), std::runtime_error);
    }
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
    task<void> n = nothing();
    n.resume();
    EXPECT_TRUE(n.done());
    EXPECT_NO_THROW(n.result());
}

TEST(Coroutine_Tests, ManySuspendedFramesWithCycles) {
    settle_heap();                       // the garbage of the previous test, before the baseline
    const int before = Node::alive.load();
    sgcl::vector<task<int>> tasks;        // tasks hold tracked pointers: a managed container
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            tasks.push_back(hold(i));
            tasks.back().resume();
        }
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1000);
    tasks.resize(500);                   // half destroyed
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 500);
    int sum = 0;
    for (auto& t : tasks) {
        t.resume();
        sum += t.result();
    }
    EXPECT_EQ(sum, 499 * 500 / 2);
    tasks.clear();
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// A frame in a managed object: a coroutine owned by another object
TEST(Coroutine_Tests, AFrameInsideAManagedObject) {
    settle_heap();                       // the garbage of the previous test, before the baseline
    struct Owner {
        task<int> t;
    };
    const int before = Node::alive.load();
    tracked_ptr<Owner> owner = make_tracked<Owner>();
    off_frame([&] {
        owner->t = hold(3);
        owner->t.resume();
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    owner->t.resume();
    EXPECT_EQ(owner->t.result(), 3);
    owner = nullptr;
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

namespace {
    // A coroutine type of its own over a managed frame: suspended at the
    // start and at the end, a frame_ptr its only member
    struct own_coroutine {
        struct promise_type : managed_frame {
            own_coroutine get_return_object() {
                return own_coroutine{frame_ptr<promise_type>(std::coroutine_handle<promise_type>::from_promise(*this))};
            }
            std::suspend_always initial_suspend() noexcept { return {}; }
            std::suspend_always final_suspend() noexcept { return {}; }
            void return_void() noexcept {}
            void unhandled_exception() { throw; }
        };
        frame_ptr<promise_type> frame;
    };

    own_coroutine count_once(int& n) {
        ++n;
        co_return;
    }
}

// release() gives the handle back, as unique_ptr::release gives the
// pointer: the frame_ptr empty, the coroutine not destroyed
TEST(Coroutine_Tests, AFramePtrsReleaseGivesTheHandleBack) {
    int n = 0;
    auto c = count_once(n);
    auto h = c.frame.release();
    EXPECT_FALSE(c.frame);
    ASSERT_TRUE(h);
    EXPECT_EQ(n, 0);
    h.resume();
    EXPECT_EQ(n, 1);
    EXPECT_TRUE(h.done());
    h.destroy();                         // the coroutine the frame_ptr let go of: its owner's to destroy
}

namespace {
    // The start of a worker's thread refused, as std::thread refuses one
    // (the scheduler's test hook)
    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    template<class F>
    bool soon(F&& f) {
        auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (!f()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }
}

// A co_await of a task nobody started, from a task run by hand with the
// workers stopped: the start of the awaited task has to start the workers,
// and when it cannot, the std::system_error comes out of the co_await, in
// the awaiting task, where its try catches it (not std::terminate)
TEST(Coroutine_Tests, AnAwaitThatCannotStartTheTaskThrowsAtTheAwait) {
    sgcl::async::scheduler::stop();
    auto outer = []() -> task<int> {
        try {
            co_return co_await []() -> task<int> { co_return 1; }();
        } catch (const std::system_error&) {
            co_return -1;
        }
    }();
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    outer.resume();                      // by hand: the await would start the workers
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    ASSERT_TRUE(outer.done());
    EXPECT_EQ(outer.result(), -1);
    sgcl::async::scheduler::stop();      // the inner task, queued, ran on the workers its let-go started
}

// A task that ends where the workers are stopped (run by hand) and cannot
// start them for the task that awaits it: the awaiting task is not lost
// (the end of a task is noexcept): queued, it runs when the workers next
// start
TEST(Coroutine_Tests, AnEndThatCannotStartTheWorkersLosesNoAwaiter) {
    sgcl::async::scheduler::stop();
    auto inner = []() -> task<int> {
        co_await std::suspend_always{};
        co_return 2;
    }();
    inner.resume();                      // by hand, to its suspension
    auto outer = [](task<int>& inner) -> task<int> {
        co_return co_await inner + 1;
    }(inner);
    outer.resume();                      // by hand: awaits inner, started already
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    inner.resume();                      // by hand to its end, which makes outer ready
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_TRUE(inner.done());
    EXPECT_FALSE(outer.done());
    (void)sgcl::async::scheduler::workers();
    ASSERT_TRUE(soon([&] { return outer.done(); }));
    EXPECT_EQ(outer.result(), 3);
    sgcl::async::scheduler::stop();
}

// A task's let-go is what its destructor and its assignment do, not a
// member of the interface
TEST(Coroutine_Tests, ATasksLetGoIsNotPublic) {
    static_assert(!CanLetGo<task<int>>);
    static_assert(!CanLetGo<task<>>);
    task<> t = nothing();
    t.resume();
    EXPECT_TRUE(t.done());
}

// An operation comes from the module's functions: its constructor from the
// callable, which the library calls with tags of its own, is not public;
// moving one is
TEST(Coroutine_Tests, AnOperationIsMadeOnlyByTheLibrary) {
    static_assert(!MakesAnOperation<decltype(a_callable)>);
    sgcl::async::channel<int> ch(1);
    auto send = ch.send(5);
    static_assert(std::is_move_constructible_v<decltype(send)>);
    auto kept = std::move(send);
    EXPECT_TRUE(std::move(kept).wait());
    EXPECT_EQ(*ch.receive().wait(), 5);
}

// A task let go of after it was seen done is destroyed by the drop, its
// parameters with it, when the drop returns (task/detach.md: a task
// detached after it is done is destroyed at once). Its end is held inside
// its final suspension, between the done it publishes and its last touch
// of the frame, by a continuation that waits on a gate there (the race's
// form of an awaiter, coroutine.h: Continuation, installed through the
// friendship a task gives detail::TimeoutRace, specialized here for a tag
// of this test). The drop came there and left the destruction to the
// worker, which ran it after the drop had returned: a broadcast still
// counted a subscription of a task dropped after its wait() (2 runs in
// 3000 of Broadcast_Test.ThreeSubscribersReceiveEveryValueInOrder).
namespace {
    struct EndGateTag {};

    // A parameter that counts its destruction; the moved-from counts nothing
    struct CountedEnd {
        explicit CountedEnd(std::atomic<int>* n) noexcept : ends(n) {}
        CountedEnd(CountedEnd&& o) noexcept : ends(std::exchange(o.ends, nullptr)) {}
        ~CountedEnd() {
            if (ends) {
                ends->fetch_add(1);
            }
        }
        std::atomic<int>* ends;
    };

    task<int> ends_after(CountedEnd counted, const sgcl::async::event& go) {
        co_await go;
        co_return counted.ends ? 7 : 0;
    }
}

namespace sgcl::inline v1::async::detail {
    template<>
    struct TimeoutRace<EndGateTag> : Continuation {
        TimeoutRace() noexcept : Continuation{&on_done} {}

        static void on_done(Continuation* c) noexcept {   // on the worker, in the task's final suspension
            auto& gate = *static_cast<TimeoutRace*>(c);
            gate.phase.store(1);
            gate.phase.notify_all();
            for (int v = gate.phase.load(); v != 2; v = gate.phase.load()) {
                gate.phase.wait(v);
            }
        }

        template<class T>
        bool install(task<T>& t) noexcept {
            return t._frame.promise().await(this, nullptr);
        }

        std::atomic<int> phase = {0};   // 1: the end is held at the gate; 2: it goes on
    };
}

TEST(Coroutine_Tests, ATaskDroppedAfterItsEndIsDestroyedByTheDrop) {
    std::atomic<int> ends = {0};
    sgcl::async::event go;
    sgcl::async::detail::TimeoutRace<EndGateTag> gate;
    std::atomic<bool> dropped = {false};
    int ends_at_drop = -1;
    {
        auto t = sgcl::async::spawn(ends_after(CountedEnd(&ends), go));
        ASSERT_TRUE(gate.install(t));      // the task waits for `go`: still running
        go.set();
        for (int v = gate.phase.load(); v != 1; v = gate.phase.load()) {
            gate.phase.wait(v);            // the end at the gate: done, its last touch not yet made
        }
        ASSERT_TRUE(t.done());
        EXPECT_EQ(t.result(), 7);
        EXPECT_EQ(ends.load(), 0);
        // The gate opens once the drop has returned (the old drop: at once,
        // the destruction left to the worker held here), or after a while
        // without it (the drop waits for the end's last touch, behind the
        // gate). The while only decides when the gate opens: a drop that
        // returns sooner is checked all the same, and a drop that waits is
        // never failed for it
        std::thread opener([&] {
            auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
            while (!dropped.load() && std::chrono::steady_clock::now() < until) {
                std::this_thread::yield();
            }
            gate.phase.store(2);
            gate.phase.notify_all();
        });
        t = task<int>();                    // the drop of a task seen done
        ends_at_drop = ends.load();
        dropped.store(true);
        opener.join();
    }
    EXPECT_EQ(ends_at_drop, 1) << "the parameter was destroyed after the drop returned";
    EXPECT_EQ(ends.load(), 1);
    sgcl::async::scheduler::stop();
}
