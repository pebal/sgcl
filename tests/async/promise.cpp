//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// promise<T>: a one-shot completion set by any thread or a C callback,
// awaited by a task, blocked on by a thread, a case of a select.
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        ~Node() { value = -1; --alive; }
        int value;
        inline static sgcl::atomic<int> alive = {0};
    };

    // A C API with a callback and a void* context, completing on a thread
    // of its own: what a promise adapts to co_await
    void c_api_start(void (*callback)(void*, int), void* context) {
        std::thread([=] {
            std::this_thread::sleep_for(10ms);
            callback(context, 99);
        }).detach();
    }

    struct Context {
        sgcl::root_ptr<sgcl::async::promise<int>> done;   // the promise held from unmanaged memory: a root
    };

    void on_complete(void* context, int result) {
        auto ctx = static_cast<Context*>(context);
        ctx->done->set_value(result);
        delete ctx;
    }

    // A promise inside a managed object, set with an object
    struct Holder {
        sgcl::async::promise<sgcl::tracked_ptr<Node>> node;
    };
}

TEST(Promise_Tests, SetFromAnotherThreadAwaitedByATask) {
    sgcl::async::promise<int> p;
    EXPECT_FALSE(p.done());
    auto t = sgcl::async::spawn([](sgcl::async::promise<int>& p) -> sgcl::async::task<int> {
        co_return co_await p;                              // suspended until the set
    }(p));
    std::thread th([&] {
        std::this_thread::sleep_for(10ms);
        p.set_value(42);
    });
    EXPECT_EQ(t.wait(), 42);
    th.join();
    EXPECT_TRUE(p.done());
    EXPECT_EQ(p.result(), 42);
    sgcl::async::scheduler::stop();
}

TEST(Promise_Tests, SetBeforeTheAwait) {
    sgcl::async::promise<int> p;
    p.set_value(7);
    EXPECT_TRUE(p.done());
    auto t = sgcl::async::spawn([](sgcl::async::promise<int>& p) -> sgcl::async::task<int> {
        co_return co_await p;                              // ready: no suspension
    }(p));
    EXPECT_EQ(t.wait(), 7);
    EXPECT_EQ(p.result(), 7);                                 // a wait after the set does not wait
    sgcl::async::scheduler::stop();
}

TEST(Promise_Tests, SetWithAnException) {
    sgcl::async::promise<int> p;
    auto t = sgcl::async::spawn([](sgcl::async::promise<int>& p) -> sgcl::async::task<int> {
        try {
            co_await p;
        } catch (const std::runtime_error& e) {
            co_return std::string(e.what()) == "failed" ? 1 : 0;
        }
        co_return -1;
    }(p));
    p.set_exception(std::make_exception_ptr(std::runtime_error("failed")));
    EXPECT_EQ(t.wait(), 1);
    EXPECT_TRUE(p.done());
    EXPECT_THROW(p.wait(), std::runtime_error);            // from a thread too
    EXPECT_THROW(p.result(), std::runtime_error);
    sgcl::async::scheduler::stop();
}

// fix-x X1: a promise's state keeps the exception it was set with (an
// exception_ptr: the exception object, unmanaged memory), and
// bad_expected_access<E> keeps its error by a root there (box_ptr in
// unmanaged memory). An error that reaches
// the promise back (here through the object that holds the promise) put
// the state in a cycle through that root, which no collection breaks:
// the object, the state and the error were never collected, a leak per
// failed promise. The state now keeps such an error traced
// (core/detail/stored_exception.h): an ordinary cycle, collected; result()
// throws a new bad_expected_access over the same error.
namespace {
    struct PromiseKeeper {
        PromiseKeeper() { ++alive; }
        ~PromiseKeeper() { --alive; }
        sgcl::async::promise<int> p;
        inline static sgcl::atomic<int> alive = {0};
    };

    struct KeeperError {
        tracked_ptr<PromiseKeeper> keeper;
    };

    SGCL_NOINLINE void fail_with_the_keeper() {
        tracked_ptr keeper = make_tracked<PromiseKeeper>();
        sgcl::expected<int, KeeperError> e = sgcl::unexpected(KeeperError{keeper});
        try {
            (void)e.value();
        } catch (...) {
            keeper->p.set_exception(std::current_exception());
        }
        e = 0;
        for (int i = 0; i < 2; ++i) {   // thrown again on every read, over the same error
            try {
                (void)keeper->p.result();
                ADD_FAILURE() << "no exception";
            } catch (const sgcl::bad_expected_access<KeeperError>& x) {
                EXPECT_TRUE(x.error().keeper == keeper);
            }
        }
    }

    SGCL_NOINLINE void fail_without_the_keeper() {
        tracked_ptr keeper = make_tracked<PromiseKeeper>();
        keeper->p.set_exception(std::make_exception_ptr(std::runtime_error("failed")));
        EXPECT_THROW((void)keeper->p.result(), std::runtime_error);
    }
}

TEST(Promise_Tests, AnErrorThatReachesItsPromiseIsCollected) {
    settle_heap();                       // the garbage of the tests before, before the baseline
    const int before = PromiseKeeper::alive.load();
    off_frame([] {
        fail_without_the_keeper();
    });
    settle_heap();
    EXPECT_EQ(PromiseKeeper::alive.load(), before) << "a plain exception";
    off_frame([] {
        fail_with_the_keeper();
    });
    settle_heap();
    EXPECT_EQ(PromiseKeeper::alive.load(), before) << "an error holding the promise's keeper";
}

// A program's class derived from bad_expected_access<E>, kept by a
// promise, comes back as itself with its own members (kept whole, not as
// the plain bad_expected_access<E> a traced error is thrown again as);
// a bad_expected_access whose error was moved out, kept, is thrown again
// as it was, with no error to share (the traced form would root a null
// error: an assertion in Debug at every read, fix-x review L2, L3)
namespace {
    struct OwnAccessError : sgcl::bad_expected_access<int> {
        OwnAccessError(int e, int detail_)
        : sgcl::bad_expected_access<int>(e), detail(detail_) {
        }

        int detail;
    };
}

TEST(Promise_Tests, ADerivedBadExpectedAccessComesBackAsItself) {
    sgcl::async::promise<int> p;
    p.set_exception(std::make_exception_ptr(OwnAccessError(5, 42)));
    for (int i = 0; i < 2; ++i) {
        try {
            (void)p.result();
            ADD_FAILURE() << "no exception";
        } catch (const OwnAccessError& x) {
            EXPECT_EQ(x.detail, 42);
            EXPECT_EQ(x.error(), 5);
        } catch (...) {
            ADD_FAILURE() << "not the program's class";
        }
    }
}

TEST(Promise_Tests, AMovedFromBadExpectedAccessIsKeptAsItIs) {
    sgcl::async::promise<int> p;
    try {
        throw sgcl::bad_expected_access<KeeperError>(KeeperError{});
    } catch (sgcl::bad_expected_access<KeeperError>& x) {
        auto moved = std::move(x);   // the caught one holds no error now
        EXPECT_TRUE(moved.error().keeper == nullptr);
        p.set_exception(std::current_exception());
    }
    for (int i = 0; i < 2; ++i) {
        EXPECT_THROW((void)p.result(), sgcl::bad_expected_access<KeeperError>);
    }
}

TEST(Promise_Tests, GetFromAThread) {
    sgcl::async::promise<std::string> p;
    std::string got;
    std::thread waiter([&] { got = p.result(); });            // blocks until the set
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(p.done());
    p.set_value(std::string("hello"));
    waiter.join();
    EXPECT_EQ(got, "hello");
    // the value stays in the promise for every reader
    EXPECT_EQ(p.result(), "hello");
}

TEST(Promise_Tests, ATrackedPtrValueKeepsItsObject) {
    settle_heap();
    const int before = Node::alive.load();
    sgcl::tracked_ptr holder = sgcl::make_tracked<Holder>();
    off_frame([&] {
        holder->node.set_value(sgcl::make_tracked<Node>(5));   // the only pointer to the node is the promise's value
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    auto t = sgcl::async::spawn([](sgcl::tracked_ptr<Holder> h) -> sgcl::async::task<int> {
        sgcl::tracked_ptr<Node> n = co_await h->node;
        co_return n->value;
    }(holder));
    EXPECT_EQ(t.wait(), 5);
    holder = nullptr;
    t.destroy();
    sgcl::async::scheduler::stop();                               // the workers' rings let go of the frame's word
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);                 // the promise gone with its holder, the node with the promise
}

TEST(Promise_Tests, ACCallbackWithAVoidContext) {
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        sgcl::tracked_ptr p = sgcl::make_tracked<sgcl::async::promise<int>>();   // a managed object: the frame holds it here, the context holds it through a root
        c_api_start(on_complete, new Context{p});
        co_return co_await *p;
    }());
    EXPECT_EQ(t.wait(), 99);
    sgcl::async::scheduler::stop();
}

TEST(Promise_Tests, ManyWaitersOneValue) {
    sgcl::async::promise<int> p;
    std::vector<sgcl::async::task<int>> tasks;
    for (int i = 0; i < 20; ++i) {
        tasks.push_back(sgcl::async::spawn([](sgcl::async::promise<int>& p, int i) -> sgcl::async::task<int> {
            co_return co_await p + i;
        }(p, i)));
    }
    std::vector<std::thread> threads;
    std::atomic<int> sum = {0};
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&] { sum += p.result(); });
    }
    std::this_thread::sleep_for(10ms);
    p.set_value(100);
    int total = 0;
    for (auto& t : tasks) {
        total += t.wait();
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(total, 20 * 100 + 190);
    EXPECT_EQ(sum, 400);
    sgcl::async::scheduler::stop();
}

TEST(Promise_Tests, ACaseOfASelect) {
    sgcl::async::promise<int> p;
    // a thread's select: the promise against a timeout
    EXPECT_EQ(sgcl::async::select(p.on_done([] {}), sgcl::async::timeout(5ms, [] {})).wait(), 1u);
    // a task's select: served by the set
    auto t = sgcl::async::spawn([](sgcl::async::promise<int>& p) -> sgcl::async::task<int> {
        int seen = 0;
        co_await sgcl::async::select(
            p.on_done([&] { seen = p.result(); }),
            sgcl::async::timeout(1s, [&] { seen = -1; })
        );
        co_return seen;
    }(p));
    std::this_thread::sleep_for(5ms);
    p.set_value(3);
    EXPECT_EQ(t.wait(), 3);
    EXPECT_EQ(sgcl::async::select(p.on_done([] {})).wait(), 0u);    // ready: served at once
    sgcl::async::scheduler::stop();
}

TEST(Promise_Tests, APromiseOfNothing) {
    sgcl::async::promise<> p;
    EXPECT_FALSE(p.done());
    auto t = sgcl::async::spawn([](sgcl::async::promise<>& p) -> sgcl::async::task<int> {
        co_await p;
        co_return 1;
    }(p));
    std::thread th([&] { p.set_value(); });
    EXPECT_EQ(t.wait(), 1);
    th.join();
    EXPECT_TRUE(p.done());
    p.wait();
    // an exception in a promise of nothing
    sgcl::async::promise<> q;
    q.set_exception(std::make_exception_ptr(std::logic_error("no")));
    EXPECT_THROW(q.wait(), std::logic_error);
    sgcl::async::scheduler::stop();
}

TEST(Promise_Tests, TheFirstSetterWins) {
    sgcl::async::promise<int> p;
    p.set_value(1);
#ifdef NDEBUG
    p.set_value(2);                                        // ignored: the first value stands (asserted in debug builds)
    p.set_exception(std::make_exception_ptr(std::runtime_error("late")));
#endif
    EXPECT_EQ(p.result(), 1);
}

// The guard of a promise the library's code took over (singleflight's
// call, a cache's load): set through it, set with what a copy of the value
// threw, set with what the code failed with, and set with a runtime_error
// when the code left it unset
namespace {
    struct Brittle {
        explicit Brittle(int v)
        : v(v) {
        }

        Brittle(const Brittle& o)
        : v(o.v) {
            if (o.v < 0) {
                throw std::runtime_error("the copy of a value");
            }
        }

        Brittle(Brittle&&) noexcept = default;

        int v;
    };
}

TEST(Promise_Tests, AGuardSetsThePromiseOnEveryPath) {
    sgcl::async::promise<int> set;
    {
        sgcl::async::detail::PromiseGuard<int> g(set);
        g.set_value(5);
    }
    EXPECT_EQ(set.result(), 5);
    sgcl::async::promise<int> left;
    {
        sgcl::async::detail::PromiseGuard<int> g(left);
    }
    EXPECT_TRUE(left.done());
    EXPECT_THROW((void)left.result(), std::runtime_error);
    sgcl::async::promise<int> failed;
    {
        sgcl::async::detail::PromiseGuard<int> g(failed);
        EXPECT_TRUE(g.fail(std::make_exception_ptr(std::logic_error("the code's own"))));
        EXPECT_FALSE(g.fail(std::make_exception_ptr(std::runtime_error("a second"))));   // set already: nothing asserted
    }
    EXPECT_THROW((void)failed.result(), std::logic_error);
    sgcl::async::promise<Brittle> copied;
    {
        sgcl::async::detail::PromiseGuard<Brittle> g(copied);
        Brittle bad(-1);
        EXPECT_THROW(g.set_value(bad), std::runtime_error);   // the copy threw before the claim: the promise set with it
    }
    EXPECT_TRUE(copied.done());
    EXPECT_THROW((void)copied.result(), std::runtime_error);
    sgcl::async::promise<> nothing;
    {
        sgcl::async::detail::PromiseGuard<void> g(nothing);
        g.set_value();
    }
    EXPECT_NO_THROW(nothing.result());
}

namespace {
    bool refuse_worker(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }
}

// The guard's set with an exception, from a destructor or the code's catch,
// where the wake of a waiting task has to start the workers and cannot: it
// throws nothing (a throw there would end the program from the destructor,
// or skip the cleanup after the catch's set: a cache's flight left in its
// table), and the task is not lost: queued, it runs at the next start
TEST(Promise_Tests, AGuardsFailThrowsNothingWhenTheWakeCannotStartTheWorkers) {
    sgcl::async::scheduler::stop();
    sgcl::async::promise<int> p;
    auto t = [](sgcl::async::promise<int> p) -> sgcl::async::task<int> {
        try {
            co_return co_await p;
        } catch (const std::logic_error&) {
            co_return -1;
        }
    }(p);
    t.resume();   // by hand, on this thread, to its wait
    {
        sgcl::async::detail::PromiseGuard<int> g(p);
        sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker);
        bool set = false;
        EXPECT_NO_THROW(set = g.fail(std::make_exception_ptr(std::logic_error("the code's own"))));
        sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
        EXPECT_TRUE(set);
    }
    EXPECT_TRUE(p.done());
    EXPECT_FALSE(t.done());
    (void)sgcl::async::scheduler::workers();   // started: the task queued runs
    (void)test_wait::eventually([&] { return t.done(); });
    ASSERT_TRUE(t.done());
    EXPECT_EQ(t.result(), -1);
    sgcl::async::scheduler::stop();
}
