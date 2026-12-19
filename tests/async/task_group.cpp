//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace {
    using namespace std::chrono_literals;

    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        ~Node() { value = -1; --alive; }
        int value;
        inline static sgcl::atomic<int> alive = {0};
    };

    // A child that works for a while and counts itself off
    task<> child(int ms, sgcl::atomic<int>& finished) {
        co_await sgcl::async::sleep(std::chrono::milliseconds(ms));
        ++finished;
    }

    // A child that works until told to stop: counts whether it saw the
    // stop, and that it finished
    task<> obedient(sgcl::async::stop_token tok, sgcl::atomic<int>& stopped, sgcl::atomic<int>& finished) {
        co_await tok.stopped();   // a channel closed by the stop, or by the group's end
        if (tok.stop_requested()) {
            ++stopped;
        }
        ++finished;
    }

    task<> failing(int ms, sgcl::atomic<int>& finished) {
        co_await sgcl::async::sleep(std::chrono::milliseconds(ms));
        ++finished;
        throw std::runtime_error("failing");
    }

    task<int> number(int n) {
        co_await sgcl::async::yield();
        co_return n;
    }

    // A child holding a managed object in its frame across a yield
    task<> holder(int v, sgcl::atomic<long>& sum) {
        tracked_ptr node = make_tracked<Node>(v);
        co_await sgcl::async::yield();
        sum += node->value;
    }
}

TEST(TaskGroup_Tests, EightChildrenAllFinish) {
    sgcl::atomic<int> finished = {0};
    sgcl::async::task_group g;
    EXPECT_FALSE(g.stop_requested());
    EXPECT_TRUE(g.token().stop_possible());
    for (int i = 0; i < 8; ++i) {
        g.go(child(i, finished));
    }
    EXPECT_LE(g.count(), 8u);
    g.wait();                                  // from this thread
    EXPECT_EQ(finished.load(), 8);
    EXPECT_EQ(g.count(), 0u);
    EXPECT_FALSE(g.stop_requested());          // nobody threw
    g.wait();                                  // a second wait: nothing to wait for
    // a task of a value: its result dropped, the child counted
    g.go(number(5));
    g.wait();
    sgcl::async::scheduler::stop();
}

TEST(TaskGroup_Tests, OneThrowingStopsTheOthers) {
    sgcl::atomic<int> stopped = {0}, finished = {0};
    sgcl::async::task_group g;
    for (int i = 0; i < 7; ++i) {
        g.go(obedient(g.token(), stopped, finished));   // waiting for the stop: forever without it
    }
    g.go(failing(10, finished));
    EXPECT_THROW(g.wait(), std::runtime_error);            // the exception, once every child has finished
    EXPECT_EQ(finished.load(), 8);                         // every child finished before wait returned
    EXPECT_EQ(stopped.load(), 7);                          // the others saw the stop
    EXPECT_TRUE(g.stop_requested());
    EXPECT_TRUE(g.token().stop_requested());
    EXPECT_THROW(g.wait(), std::runtime_error);            // the same exception again, as errgroup.Wait gives its error again
    sgcl::async::scheduler::stop();
}

TEST(TaskGroup_Tests, TheFirstExceptionIsTheOneRethrown) {
    sgcl::atomic<int> finished = {0};
    sgcl::async::task_group g;
    g.go(failing(5, finished));
    g.go([](sgcl::async::stop_token tok, sgcl::atomic<int>& finished) -> task<> {
        co_await tok.stopped();
        ++finished;
        throw std::logic_error("second");                  // thrown because of the stop: not the one reported
    }(g.token(), finished));
    try {
        g.wait();
        FAIL() << "wait did not throw";
    } catch (const std::runtime_error& e) {
        EXPECT_STREQ(e.what(), "failing");
    }
    EXPECT_EQ(finished.load(), 2);
    sgcl::async::scheduler::stop();
}

TEST(TaskGroup_Tests, ANestedGroupUnderAStoppedParent) {
    sgcl::async::stop_source parent;
    parent.request_stop();
    sgcl::async::task_group g(parent.token());                    // made under a token stopped already: stopped at once
    EXPECT_TRUE(g.stop_requested());
    sgcl::atomic<int> stopped = {0}, finished = {0};
    g.go(obedient(g.token(), stopped, finished));       // sees the stop and leaves
    g.wait();
    EXPECT_EQ(stopped.load(), 1);
    EXPECT_EQ(finished.load(), 1);
    // a group inside a child, under the child's token: stopped with its parent group
    sgcl::async::stop_source outer;
    sgcl::async::task_group parent_group(outer.token());
    sgcl::atomic<int> inner_stopped = {0}, inner_finished = {0};
    parent_group.go([](sgcl::async::stop_token tok, sgcl::atomic<int>& stopped, sgcl::atomic<int>& finished) -> task<> {
        sgcl::async::task_group inner(tok);
        for (int i = 0; i < 4; ++i) {
            inner.go(obedient(inner.token(), stopped, finished));
        }
        co_await inner;                       // from a task: awaited
    }(parent_group.token(), inner_stopped, inner_finished));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(inner_finished.load(), 0);                   // waiting for the stop
    outer.request_stop();                                  // the root stops: the group, the child's group, its children
    parent_group.wait();
    EXPECT_EQ(inner_stopped.load(), 4);
    EXPECT_EQ(inner_finished.load(), 4);
    sgcl::async::scheduler::stop();
}

// The shape above with collections while every child waits: the child's
// frame, its group and the group's children are held by nothing but the
// inner token's channel, which only the parent group's stop closes. A
// parent that held its child source weakly let the collector take them
// all, the stop was lost and parent_group.wait() never returned
TEST(TaskGroup_Tests, ANestedGroupOutlivesACollectionWhileItWaits) {
    for (int round = 0; round < 20; ++round) {
        sgcl::async::stop_source outer;
        sgcl::async::task_group parent_group(outer.token());
        sgcl::atomic<int> waiting = {0}, stopped = {0}, finished = {0};
        parent_group.go([](sgcl::async::stop_token tok, sgcl::atomic<int>& waiting, sgcl::atomic<int>& stopped, sgcl::atomic<int>& finished) -> task<> {
            sgcl::async::task_group inner(tok);
            for (int i = 0; i < 4; ++i) {
                inner.go([](sgcl::async::stop_token t, sgcl::atomic<int>& waiting, sgcl::atomic<int>& stopped, sgcl::atomic<int>& finished) -> task<> {
                    ++waiting;
                    co_await t.stopped();
                    if (t.stop_requested()) {
                        ++stopped;
                    }
                    ++finished;
                }(inner.token(), waiting, stopped, finished));
            }
            co_await inner;
        }(parent_group.token(), waiting, stopped, finished));
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 4; }));
        settle_heap();                                     // every child waiting: the inner group reachable from the parent's source alone
        outer.request_stop();
        ASSERT_TRUE(test_wait::eventually([&] { return parent_group.count() == 0; })) << "round " << round << ": " << finished.load() << " of 4 finished";
        parent_group.wait();
        EXPECT_EQ(stopped.load(), 4);
        EXPECT_EQ(finished.load(), 4);
    }
    sgcl::async::scheduler::stop();
}

// A group under a source made in a child's frame, the source under the
// parent group's token: the group's hold holds the source in the parent
// group's state, the source's in turn (StopState::held, up the chain), so
// the collections while every child waits leave the chain whole and the
// root's stop reaches the leaves
TEST(TaskGroup_Tests, AGroupUnderASourceInAChildIsHeldUpTheChain) {
    for (int round = 0; round < 10; ++round) {
        sgcl::async::stop_source outer;
        sgcl::async::task_group parent_group(outer.token());
        sgcl::atomic<int> waiting = {0}, finished = {0};
        parent_group.go([](sgcl::async::stop_token tok, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> task<> {
            sgcl::async::stop_source mine(tok);           // a source of the child's own, in its frame only
            sgcl::async::task_group inner(mine.token());
            for (int i = 0; i < 3; ++i) {
                inner.go([](sgcl::async::stop_token t, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> task<> {
                    ++waiting;
                    co_await t.stopped();
                    ++finished;
                }(inner.token(), waiting, finished));
            }
            co_await inner;
        }(parent_group.token(), waiting, finished));
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 3; }));
        settle_heap();
        outer.request_stop();
        ASSERT_TRUE(test_wait::eventually([&] { return parent_group.count() == 0; })) << "round " << round << ": " << finished.load() << " of 3 finished";
        parent_group.wait();
        EXPECT_EQ(finished.load(), 3);
    }
    sgcl::async::scheduler::stop();
}

// A long-lived source with a group per request: the groups' children wait
// on nothing of the stop, so nothing holds the groups in the source, and
// the weak entries of groups gone go after a collection. A thousand groups
// leave the lists of the source a few entries long, not a thousand
TEST(TaskGroup_Tests, GroupsDoneLeaveNoHoldsBehind) {
    sgcl::async::stop_source server;
    sgcl::atomic<int> finished = {0};
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            sgcl::async::task_group g(server.token());
            g.go(child(0, finished));
            g.wait();
        }
    });
    EXPECT_EQ(finished.load(), 1000);
    const auto& state = sgcl::async::detail::StopAccess::state(server);
    // The groups' states gone after a collection: their weak entries dead,
    // dropped by a registration from the head of the list up to a live one
    // (the probe's). A live head goes back to the tail, so a registration
    // made after each collection leaves the live entries and about one dead
    // behind each: a handful, never the thousand groups'
    sgcl::async::stop_source probe(server.token());
    EXPECT_TRUE(test_wait::eventually([&] {
        settle_heap();
        off_frame([&] { sgcl::async::stop_source next(server.token()); });
        return state->children.size() <= 8u;
    })) << state->children.size();
    EXPECT_FALSE(probe.stop_requested());
    server.request_stop();
    EXPECT_TRUE(probe.stop_requested());
    sgcl::async::scheduler::stop();
}

TEST(TaskGroup_Tests, TheThreeWaysOfWaiting) {
    sgcl::atomic<int> finished = {0};
    // a thread blocks: wait(); a task co_awaits: wait(); a select takes it: on_done(f)
    sgcl::async::task_group g;
    for (int i = 0; i < 4; ++i) {
        g.go(child(5, finished));
    }
    auto t = sgcl::async::spawn([](sgcl::async::task_group& g) -> task<int> {
        co_await g;
        co_return g.count() == 0 ? 1 : 0;
    }(g));
    EXPECT_EQ(t.wait(), 1);
    EXPECT_EQ(finished.load(), 4);
    sgcl::async::task_group h;
    for (int i = 0; i < 4; ++i) {
        h.go(child(5, finished));
    }
    bool done = false;
    sgcl::async::channel<int> never;
    EXPECT_EQ(sgcl::async::select(never.on_receive([](int) {}), h.on_done([&] { done = true; })).wait(), 1u);
    EXPECT_TRUE(done);
    EXPECT_EQ(finished.load(), 8);
    h.wait();                                              // nothing to wait for; would rethrow
    // an exception awaited from a task
    sgcl::async::task_group f;
    f.go(failing(2, finished));
    auto u = sgcl::async::spawn([](sgcl::async::task_group& g) -> task<int> {
        try {
            co_await g;
        } catch (const std::runtime_error&) {
            co_return 1;
        }
        co_return 0;
    }(f));
    EXPECT_EQ(u.wait(), 1);
    sgcl::async::scheduler::stop();
}

TEST(TaskGroup_Tests, RequestStopByHand) {
    sgcl::atomic<int> stopped = {0}, finished = {0};
    sgcl::async::task_group g;
    for (int i = 0; i < 4; ++i) {
        g.go(obedient(g.token(), stopped, finished));
    }
    std::this_thread::sleep_for(10ms);
    EXPECT_EQ(finished.load(), 0);
    g.request_stop();
    g.wait();                                              // no exception: a stop is not an error
    EXPECT_EQ(stopped.load(), 4);
    EXPECT_EQ(finished.load(), 4);
    sgcl::async::scheduler::stop();
}

TEST(TaskGroup_Tests, AGroupThatEndsUnwaitedStopsItsChildren) {
    sgcl::atomic<int> stopped = {0}, finished = {0};
    sgcl::async::stop_token tok;
    {
        sgcl::async::task_group g;
        tok = g.token();
        for (int i = 0; i < 4; ++i) {
            g.go(obedient(g.token(), stopped, finished));
        }
    }                                                      // the scope ends with children running: stopped and let go of
    EXPECT_TRUE(tok.stop_requested());
    (void)test_wait::eventually([&] { return finished.load() >= 4; });
    EXPECT_EQ(stopped.load(), 4);
    EXPECT_EQ(finished.load(), 4);
    sgcl::async::scheduler::stop();
}

TEST(TaskGroup_Tests, AThousandChildren) {
    settle_heap();
    const int before = Node::alive.load();
    sgcl::atomic<long> sum = {0};
    off_frame([&] {
        sgcl::async::task_group g;
        for (int i = 0; i < 1000; ++i) {
            g.go(holder(i, sum));
            if (i % 100 == 0) {
                collector::force_collect(true);            // a cycle while the children run: their frames are roots
            }
        }
        collector::force_collect(true);
        g.wait();
    });
    EXPECT_EQ(sum.load(), 999L * 1000 / 2);
    sgcl::async::scheduler::stop();                               // the rings' slots let go of
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);                 // the frames reclaimed, the nodes in them gone
}

namespace {
    sgcl::async::task_local<int> group_id;
}

TEST(TaskGroup_Tests, ChildrenInheritTheTaskLocalsAndTheExecutor) {
    sgcl::atomic<int> seen = {0};
    sgcl::atomic<bool> on_this_thread = {false};
    std::thread::id me = std::this_thread::get_id();
    sgcl::async::executor ex;
    ex.run([](sgcl::atomic<int>& seen, sgcl::atomic<bool>& on_this_thread, std::thread::id me) -> sgcl::async::task<> {
        co_await group_id.set(42);
        sgcl::async::task_group g;
        g.go([](sgcl::atomic<int>& seen, sgcl::atomic<bool>& on_this_thread, std::thread::id me) -> sgcl::async::task<> {
            co_await sgcl::async::sleep(1ms);                       // a wait: the child comes back where its parent runs
            seen = group_id.get().value_or(-1);
            on_this_thread = std::this_thread::get_id() == me;
        }(seen, on_this_thread, me));
        co_await g;
    }(seen, on_this_thread, me));
    EXPECT_EQ(seen.load(), 42);
    EXPECT_TRUE(on_this_thread.load());
    sgcl::async::scheduler::stop();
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

    task<> until_stopped(sgcl::async::stop_token tok, sgcl::atomic<int>& stopped) {
        co_await tok.stopped();
        ++stopped;
    }
}

// A group ends with two children waiting for its stop and the workers
// stopped, which their wakes cannot start: the destructor throws nothing,
// wakes both (not the first alone), and the children run to their end when
// the workers next start
TEST(TaskGroup_Tests, AnEndWhoseStopCannotStartTheWorkersLosesNoChild) {
    sgcl::atomic<int> stopped = {0};
    {
        sgcl::async::task_group g;
        g.go(until_stopped(g.token(), stopped));
        g.go(until_stopped(g.token(), stopped));
        sgcl::async::detail::wait_for_idle_workers();          // both waiting for the stop
        sgcl::async::scheduler::stop();
        sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(stopped.load(), 0);
    (void)sgcl::async::scheduler::workers();
    ASSERT_TRUE(soon([&] { return stopped.load() == 2; }));
    sgcl::async::scheduler::stop();
}
