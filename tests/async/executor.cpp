//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The executor: a task on the thread that runs it, resumed there after
// every wait; run(task), poll from a loop of the program's own, stop and
// run again, an executor gone; on(ex) and on_workers round trips; the
// strand: tasks one at a time, in order, a wait leaving the strand.
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <chrono>
#include <coroutine>
#include <memory>
#include <optional>
#include <stdexcept>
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

    task<int> square(int v) {
        co_return v * v;
    }

    task<> throwing() {
        throw std::runtime_error("boom");
        co_return;
    }

    task<std::thread::id> where() {
        co_return std::this_thread::get_id();
    }

    // The thread after every kind of wait: a sleep (the timer thread wakes
    // it), a channel receive (a thread serves it), a task on the workers
    // (a worker finishes it), an event (a thread sets it), a yield
    task<int> waits(sgcl::async::channel<int>& ch, sgcl::async::event& ev, std::vector<std::thread::id>& ids) {
        ids.push_back(std::this_thread::get_id());
        co_await sgcl::async::sleep(1ms);
        ids.push_back(std::this_thread::get_id());
        auto v = co_await ch.receive();
        ids.push_back(std::this_thread::get_id());
        auto sq = co_await sgcl::async::spawn(square(*v));
        ids.push_back(std::this_thread::get_id());
        co_await ev;
        ids.push_back(std::this_thread::get_id());
        co_await sgcl::async::yield();
        ids.push_back(std::this_thread::get_id());
        auto sub = co_await where();   // an awaited task runs where its awaiter does
        ids.push_back(sub);
        co_return sq;
    }

    task<> round_trips(sgcl::async::executor& ex, std::vector<std::thread::id>& ids, std::vector<bool>& on_worker) {
        ids.push_back(std::this_thread::get_id());
        on_worker.push_back(sgcl::async::scheduler::on_worker());
        co_await sgcl::async::on(ex);
        ids.push_back(std::this_thread::get_id());
        on_worker.push_back(sgcl::async::scheduler::on_worker());
        co_await sgcl::async::on(ex);            // there already: no hop
        ids.push_back(std::this_thread::get_id());
        co_await sgcl::async::on_workers();
        ids.push_back(std::this_thread::get_id());
        on_worker.push_back(sgcl::async::scheduler::on_worker());
        co_await sgcl::async::on_workers();      // there already
        on_worker.push_back(sgcl::async::scheduler::on_worker());
        co_await sgcl::async::on(ex);
        ids.push_back(std::this_thread::get_id());
        on_worker.push_back(sgcl::async::scheduler::on_worker());
    }

    task<> yields(int n, sgcl::atomic<int>& steps, std::thread::id expected, sgcl::atomic<int>& wrong) {
        for (int i = 0; i < n; ++i) {
            if (std::this_thread::get_id() != expected) {
                ++wrong;
            }
            co_await sgcl::async::yield();
            ++steps;
        }
    }

    task<> stopper(sgcl::async::executor& ex, sgcl::atomic<int>& steps) {
        ++steps;
        ex.stop();
        co_await sgcl::async::yield();   // queued again: run when the executor runs again
        ++steps;
    }

    task<> holds(tracked_ptr<Node> node, sgcl::async::channel<void>& go, sgcl::atomic<int>& seen) {
        co_await go.receive();
        seen = node->value;
    }

    // The strand: a plain int, no lock, a yield now and then
    task<> incrementer(int& counter, sgcl::atomic<int>& inside, sgcl::atomic<int>& overlaps, int n) {
        for (int i = 0; i < n; ++i) {
            if (inside.fetch_add(1) != 0) {
                ++overlaps;
            }
            ++counter;
            inside.fetch_sub(1);
            if (i % 1000 == 999) {
                co_await sgcl::async::yield();
            }
        }
    }

    task<> ordered(int index, std::vector<int>& order) {
        order.push_back(index);
        co_await sgcl::async::yield();
        order.push_back(index);
    }

    task<> waits_on_strand(sgcl::async::channel<void>& go, sgcl::atomic<int>& phase) {
        phase = 1;
        co_await go.receive();   // leaves the strand to the next task
        phase = 3;
    }

    task<> runs_meanwhile(sgcl::atomic<int>& phase, sgcl::atomic<int>& seen) {
        seen = phase.load();
        co_return;
    }

    task<> to_strand(sgcl::async::strand& s, sgcl::atomic<int>& state) {
        co_await sgcl::async::on(s);
        state = (sgcl::async::scheduler::on_worker() ? 1 : 0) + (s.busy() ? 2 : 0);
        co_await sgcl::async::on_workers();
    }
}

TEST(Executor_Tests, RunReturnsTheResult) {
    sgcl::async::executor ex;
    EXPECT_EQ(ex.run(square(7)), 49);
    EXPECT_THROW(ex.run(throwing()), std::runtime_error);
    auto id = ex.run(where());
    EXPECT_EQ(id, std::this_thread::get_id());
    EXPECT_FALSE(ex.running());
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, ResumedOnTheExecutorsThreadAfterEveryWait) {
    sgcl::async::executor ex;
    sgcl::async::channel<int> ch;
    sgcl::async::event ev;
    std::vector<std::thread::id> ids;
    std::thread other([&] {
        ch.send(6).wait();
        std::this_thread::sleep_for(2ms);
        ev.set();
    });
    EXPECT_EQ(ex.run(waits(ch, ev, ids)), 36);
    other.join();
    ASSERT_EQ(ids.size(), 7u);
    for (auto id : ids) {
        EXPECT_EQ(id, std::this_thread::get_id());
    }
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, OnAndOnWorkersRoundTrips) {
    sgcl::async::executor ex;
    std::vector<std::thread::id> ids;
    std::vector<bool> on_worker;
    auto t = sgcl::async::spawn(round_trips(ex, ids, on_worker));   // starts on the workers
    ex.run_until(t);
    EXPECT_TRUE(t.done());
    ASSERT_EQ(ids.size(), 5u);
    auto me = std::this_thread::get_id();
    EXPECT_NE(ids[0], me);
    EXPECT_EQ(ids[1], me);
    EXPECT_EQ(ids[2], me);
    EXPECT_NE(ids[3], me);
    EXPECT_EQ(ids[4], me);
    ASSERT_EQ(on_worker.size(), 5u);
    EXPECT_TRUE(on_worker[0]);
    EXPECT_FALSE(on_worker[1]);
    EXPECT_TRUE(on_worker[2]);
    EXPECT_TRUE(on_worker[3]);
    EXPECT_FALSE(on_worker[4]);
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, PollFromALoopOfOnesOwn) {
    sgcl::async::executor ex;
    sgcl::atomic<int> steps = {0};
    sgcl::atomic<int> wrong = {0};
    EXPECT_EQ(ex.poll(), 0u);
    std::vector<task<>> tasks;
    for (int i = 0; i < 4; ++i) {
        tasks.push_back(ex.spawn(yields(10, steps, std::this_thread::get_id(), wrong)));
    }
    EXPECT_EQ(steps.load(), 0);          // nothing runs until the thread polls
    size_t passes = 0, ran = 0;
    while (steps.load() < 40) {
        ran += ex.poll();                // one pass: each task to its next yield
        ++passes;
    }
    EXPECT_EQ(passes, 11u);              // 4 tasks, 10 yields each, 4 resumes per pass: to the first yield, then a step per pass
    EXPECT_EQ(ran, 44u);
    for (auto& t : tasks) {
        EXPECT_TRUE(t.done());
    }
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_EQ(ex.poll(), 0u);
}

TEST(Executor_Tests, StopReturnsFromRunAndTheTasksStay) {
    sgcl::async::executor ex;
    sgcl::atomic<int> steps = {0};
    auto t = ex.spawn(stopper(ex, steps));
    ex.run();                            // returns at the stop, the task queued again by its yield
    EXPECT_EQ(steps.load(), 1);
    EXPECT_FALSE(t.done());
    ex.run_until(t);                     // the next run resumes it
    EXPECT_EQ(steps.load(), 2);
    EXPECT_TRUE(t.done());
    ex.stop();                           // with no run in progress: the next run returns at once
    ex.run();
    EXPECT_EQ(ex.run(square(3)), 9);     // and the one after runs
}

TEST(Executor_Tests, AnExecutorGoneLeavesItsTasksSuspended) {
    sgcl::async::channel<void> go;
    sgcl::atomic<int> seen = {0};
    off_frame([&] {
        sgcl::async::executor ex;
        ex.go(holds(make_tracked<Node>(5), go, seen));
        ex.poll();                       // to the receive
        EXPECT_EQ(Node::alive.load(), 1);
    });
    go.send().wait();                           // the wake lands on the queue nobody runs
    std::this_thread::sleep_for(5ms);
    EXPECT_EQ(seen.load(), 0);
    settle_heap();                       // the frame, the queue and the node: a cycle nothing holds
    EXPECT_EQ(Node::alive.load(), 0);
    sgcl::async::scheduler::stop();
}

// DESIGN 600: an executor kept in a coroutine's frame, the frame queued on
// that executor's own queue, which nobody runs: the frame holds the
// executor, the executor's queue the frame. The queue held through a
// box_ptr is a traced word in the frame, so the cycle is collected and the
// sweep destroys the abandoned frame with its locals; held through a
// root_ptr (the executor before) the root kept the queue, the queue the
// frame, and nothing was collected
namespace {
    task<> parks_on_its_own_executor() {
        Node node(7);
        sgcl::async::executor ex;
        co_await sgcl::async::on(ex);    // queued on ex, which nobody runs
        ADD_FAILURE() << "never resumed";
    }
}

TEST(Executor_Tests, AnExecutorInAFrameItsQueueHoldsIsCollected) {
    settle_heap();
    const int before = Node::alive.load();
    off_frame([&] {
        sgcl::async::executor outer;
        outer.go(parks_on_its_own_executor());
        outer.poll();                    // to the move onto its own executor
        EXPECT_EQ(Node::alive.load(), before + 1);
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// An executor destroyed inside a managed object that lives on (a
// std::optional reset): its queue, and the task queued on it, are the
// collector's (review box-2026-10-17 D1: the box_ptr's dead word kept the
// queue, and with it the frame, for the object's life)
namespace {
    struct OptionalExecutor {
        std::optional<sgcl::async::executor> ex;
    };

    task<> holds_a_node(tracked_ptr<Node> node) {   // the parameter in the frame from its making
        co_return;
    }
}

TEST(Executor_Tests, AnExecutorResetInAManagedObjectKeepsNothing) {
    settle_heap();
    const int before = Node::alive.load();
    tracked_ptr holder = make_tracked<OptionalExecutor>();
    off_frame([&] {
        holder->ex.emplace();
        holder->ex->go(holds_a_node(make_tracked<Node>(9)));   // queued, never run: the frame on the queue
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    const size_t queues = live_objects_named("ExecutorQueue");
    EXPECT_GE(queues, 1u);
    holder->ex.reset();
    settle_heap();
    EXPECT_EQ(live_objects_named("ExecutorQueue"), queues - 1);
    EXPECT_EQ(Node::alive.load(), before);
}

// DESIGN 645 (RULES section 11, point 10): an object of the program holds
// the executor, and the executor's state reaches back to it: the queue
// holds a task queued and never run, whose frame holds the object. The
// queue is a tracked word of the executor inside the object, so the cycle
// is the collector's: the object, its executor's queue and the frame die
// together, and the sweep destroys the abandoned frame with its parameter
namespace {
    struct ExecutorHolder {
        sgcl::async::executor ex;
        Node node{11};   // counted: alive while the holder is
    };

    task<> holds_its_holder(tracked_ptr<ExecutorHolder> h) {
        co_return;
    }
}

TEST(Executor_Tests, AnObjectHoldingAnExecutorWhoseQueueReachesBackIsCollected) {
    settle_heap();
    const int before = Node::alive.load();
    const size_t queues = live_objects_named("ExecutorQueue");
    off_frame([&] {
        tracked_ptr h = make_tracked<ExecutorHolder>();
        h->ex.go(holds_its_holder(h));   // queued on h's executor, which nobody runs
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
    EXPECT_EQ(live_objects_named("ExecutorQueue"), queues);
}

// The same for a strand. A strand hands its head to the workers at once,
// so a frame lies on its queue only while another of its tasks runs (the
// running frame names the queue from a worker's stack): at rest the
// strand's state is reached back to through a task of the strand, whose
// frame names the queue in its header. The object holds the strand and a
// channel; a task on the strand waits on the channel, holding the object:
// object -> channel -> frame -> object, and frame -> the strand's queue
namespace {
    struct StrandHolder {
        sgcl::async::strand s;
        sgcl::async::channel<void> ch;
        Node node{12};
    };

    task<> waits_on_its_holder(tracked_ptr<StrandHolder> h) {
        co_await h->ch.receive();
        ADD_FAILURE() << "never resumed";
    }
}

TEST(Executor_Tests, AnObjectHoldingAStrandWhoseTaskReachesBackIsCollected) {
    settle_heap();
    const int before = Node::alive.load();
    const size_t queues = live_objects_named("ExecutorQueue");
    off_frame([&] {
        tracked_ptr h = make_tracked<StrandHolder>();
        h->s.go(waits_on_its_holder(h));
        EXPECT_TRUE(test_wait::eventually([&] { return !h->s.busy(); }));   // its run ended: suspended on the receive
        EXPECT_EQ(Node::alive.load(), before + 1);
    });
    EXPECT_TRUE(test_wait::eventually([&] {
        for (int i = 0; i < 16; ++i) {   // the workers' stacks written over by other tasks
            sgcl::async::spawn([]() -> task<int> { co_return 1; }()).wait();
        }
        settle_heap();
        return Node::alive.load() == before;
    }));
    EXPECT_EQ(live_objects_named("ExecutorQueue"), queues);
    sgcl::async::scheduler::stop();
}

// An executor in unmanaged memory is held by a box (DESIGN 645): the
// executor in a managed object of its own, a root while the box lives, so
// its queue and the task queued on it outlive a collection; the box
// destroyed, the queue and the task are the collector's
TEST(Executor_Tests, AnExecutorInUnmanagedMemoryIsHeldByABox) {
    settle_heap();
    const int before = Node::alive.load();
    const size_t queues = live_objects_named("ExecutorQueue");
    auto held = std::make_unique<sgcl::box<sgcl::async::executor>>();
    off_frame([&] {
        (*held)->go(holds_a_node(make_tracked<Node>(13)));   // queued, never run
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    EXPECT_EQ(live_objects_named("ExecutorQueue"), queues + 1);
    held.reset();
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
    EXPECT_EQ(live_objects_named("ExecutorQueue"), queues);
}

TEST(Executor_Tests, SpawnedFromAWorkerAndAwaitedThere) {
    sgcl::async::executor ex;
    std::vector<std::thread::id> ids;
    auto outer = [](sgcl::async::executor& ex, std::vector<std::thread::id>& ids) -> task<> {
        ids.push_back(co_await sgcl::async::spawn(where(), ex));   // started on the executor from a worker
        ids.push_back(co_await sgcl::async::spawn(where()));       // on the workers
        ids.push_back(co_await where());                    // where the awaiter is: a worker
    };
    auto t = sgcl::async::spawn(outer(ex, ids));
    ex.run_until(t);
    ASSERT_EQ(ids.size(), 3u);
    EXPECT_EQ(ids[0], std::this_thread::get_id());
    EXPECT_NE(ids[1], std::this_thread::get_id());
    EXPECT_NE(ids[2], std::this_thread::get_id());
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, StrandRunsOneTaskAtATime) {
    sgcl::async::strand s;
    int counter = 0;
    sgcl::atomic<int> inside = {0};
    sgcl::atomic<int> overlaps = {0};
    std::vector<task<>> tasks;
    for (int i = 0; i < 8; ++i) {
        tasks.push_back(s.spawn(incrementer(counter, inside, overlaps, 100000)));
    }
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_EQ(counter, 800000);
    EXPECT_EQ(overlaps.load(), 0);
    (void)test_wait::eventually([&] { return !s.busy(); });   // the last run is counted until the worker's epilogue
    EXPECT_FALSE(s.busy());
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, StrandKeepsTheOrder) {
    sgcl::async::strand s;
    std::vector<int> order;
    // Spawned from a task on the strand, so that they queue behind it in
    // the order of the spawns (spawned from this thread, the first would
    // run and yield while the others are still being spawned, and its
    // yield would be an arrival among theirs)
    auto spawner = [](sgcl::async::strand& s, std::vector<int>& order) -> task<> {
        co_await sgcl::async::on(s);
        std::vector<task<>> tasks;
        for (int i = 0; i < 8; ++i) {
            tasks.push_back(s.spawn(ordered(i, order)));
        }
        for (auto& t : tasks) {
            co_await t;
        }
    };
    sgcl::async::spawn(spawner(s, order)).wait();
    ASSERT_EQ(order.size(), 16u);
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(order[i], i);          // the first runs, in the order of the spawns
        EXPECT_EQ(order[8 + i], i);      // the second, in the order of the yields
    }
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, AWaitLeavesTheStrandToTheNext) {
    sgcl::async::strand s;
    sgcl::async::channel<void> go;
    sgcl::atomic<int> phase = {0};
    sgcl::atomic<int> seen = {0};
    auto a = s.spawn(waits_on_strand(go, phase));
    auto b = s.spawn(runs_meanwhile(phase, seen));
    b.wait();
    EXPECT_EQ(seen.load(), 1);           // b ran while a waited: a waits off the strand (b's own run may still be counted here: busy() not asserted)
    go.send().wait();
    a.wait();
    EXPECT_EQ(phase.load(), 3);
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, OnStrandFromAWorker) {
    sgcl::async::strand s;
    sgcl::atomic<int> state = {0};
    sgcl::async::spawn(to_strand(s, state)).wait();
    EXPECT_EQ(state.load(), 3);          // on a worker, and the strand busy with it
    sgcl::async::scheduler::stop();
}

TEST(Executor_Tests, StrandFromAnExecutorAndBack) {
    sgcl::async::executor ex;
    sgcl::async::strand s;
    std::vector<std::thread::id> ids;
    auto t = [](sgcl::async::strand& s, sgcl::async::executor& ex, std::vector<std::thread::id>& ids) -> task<> {
        ids.push_back(std::this_thread::get_id());
        co_await sgcl::async::on(s);
        ids.push_back(std::this_thread::get_id());
        co_await sgcl::async::sleep(1ms);       // woken back onto the strand, on a worker
        ids.push_back(std::this_thread::get_id());
        co_await sgcl::async::on(ex);
        ids.push_back(std::this_thread::get_id());
    };
    ex.run(t(s, ex, ids));
    ASSERT_EQ(ids.size(), 4u);
    EXPECT_EQ(ids[0], std::this_thread::get_id());
    EXPECT_NE(ids[1], std::this_thread::get_id());
    EXPECT_NE(ids[2], std::this_thread::get_id());
    EXPECT_EQ(ids[3], std::this_thread::get_id());
    sgcl::async::scheduler::stop();
}
