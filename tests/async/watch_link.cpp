//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::detail::WatchLink (watch.h, DESIGN 1034): what a watch keeps for a
// library task that serves it (io::watch_text_files' reading task), set once
// by WatchAccess::link_on_end. The watch's close() requests the link's stop,
// once, by the closer that put the close in; the link's end (the collector
// sweeping the watch's state and its link) requests it as well; the link
// holds the source's state across collections. Its destructor runs in the
// sweep: the stop's state read through if_alive(), null when it dies in the
// same sweep (a Debug build names the state to the sweep first, so that it is
// destroyed before the destructor runs). A close whose wake cannot start the
// workers still stops the link, the wake's error rethrown after it; a stop
// that cannot start them is rethrown after the close; with both, the wake's
// (the first) is the one
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/watch.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <system_error>

using namespace sgcl;
using test_wait::eventually;

namespace {
    namespace ad = sgcl::async::detail;

    tracked_ptr<ad::WatchLink> link_to(const async::stop_source& s) {
        return make_tracked<ad::WatchLink>(tracked_ptr<void>(ad::StopAccess::state(s)));
    }

    void collect() {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }

    template<class P>
    bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collect();
        }
        return pred();
    }

    void name_first(const void* p) noexcept {
#if !defined(NDEBUG)
        sgcl::detail::sweep_first(p);
#else
        (void)p;
#endif
    }

    bool named_taken() noexcept {
#if !defined(NDEBUG)
        return sgcl::detail::swept_first();
#else
        return true;
#endif
    }

    // A watch linked to `s` and let go of without close(): its state and
    // link are garbage once this frame is gone
    SGCL_NOINLINE void drop_linked_watch(const async::stop_source& s) {
        async::watch<int> w(1);
        ad::WatchAccess::link_on_end(w, link_to(s));
    }

    // A link and the stop's state it holds, both garbage together, the
    // state named to the sweep first
    SGCL_NOINLINE void drop_link_and_state() {
        async::stop_source s;
        tracked_ptr<ad::WatchLink> l = link_to(s);
        name_first(ad::StopAccess::state(s).get());
    }

    bool refuse_worker(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    // The start hook's refusals, counted (set to 0 by each test that
    // installs it). Every refusal is the library's one std::system_error
    // (DESIGN 1500), so which wake's error a close kept is not told apart
    std::atomic<int> refusals{0};

    bool refuse_counted(unsigned) noexcept {
        refusals.fetch_add(1, std::memory_order_relaxed);
        return true;   // refused: the start throws what std::thread throws
    }

    // A task waiting on a stop: true once the stop came
    async::task<bool> on_stop(async::stop_token t) {
        co_await t.stopped();
        co_return true;
    }

    async::task<bool> on_change(async::watch<int>::receiver r) {
        co_return co_await r.changed();
    }
}

// close() requests the link's stop, through a copy as through the watch (a
// copy shares the state and its link); a send does not; a second close finds
// the close in and touches nothing
TEST(AsyncWatchLink_Tests, TheCloseStopsTheLink) {
    async::stop_source s;
    async::watch<int> w(1);
    ad::WatchAccess::link_on_end(w, link_to(s));
    async::watch<int> copy = w;
    EXPECT_TRUE(w.send(2));
    EXPECT_FALSE(s.stop_requested()) << "a send stops nothing";
    copy.close();
    EXPECT_TRUE(s.stop_requested());
    EXPECT_TRUE(w.closed());
    EXPECT_NO_THROW(w.close());
    EXPECT_NO_THROW(copy.close());
    EXPECT_TRUE(s.stop_requested());
    EXPECT_EQ(*w.load(), 2) << "the last value stays readable";
}

// A watch without a link closes as before, and a link's stop already
// requested by its source is requested again by nobody's harm
TEST(AsyncWatchLink_Tests, AWatchWithoutALinkAndAStoppedLink) {
    async::watch<int> plain(1);
    EXPECT_NO_THROW(plain.close());
    EXPECT_TRUE(plain.closed());
    async::stop_source s;
    async::watch<int> w(1);
    ad::WatchAccess::link_on_end(w, link_to(s));
    s.request_stop();
    EXPECT_NO_THROW(w.close());
    EXPECT_TRUE(s.stop_requested());
}

// The link's end: a watch let go of without close() (its state and link
// collected) requests the stop of a source the program still holds
TEST(AsyncWatchLink_Tests, TheLinksEndRequestsTheStop) {
    async::stop_source s;
    drop_linked_watch(s);
    EXPECT_TRUE(collect_until([&] { return s.stop_requested(); })) << "the collected link never requested the stop";
}

// The watch's state holds the link and the link the source's state: a
// source whose handle the program dropped (its token kept) is still stopped
// by the close after a collection
TEST(AsyncWatchLink_Tests, TheLinkHoldsTheSourceAcrossACollection) {
    async::watch<int> w(1);
    async::stop_token token;
    {
        async::stop_source s;
        token = s.token();
        ad::WatchAccess::link_on_end(w, link_to(s));
    }
    collect();
    EXPECT_FALSE(token.stop_requested());
    w.close();
    EXPECT_TRUE(token.stop_requested());
}

// ~WatchLink in the sweep with the stop's state dying in the same sweep,
// destroyed first (a Debug build's sweep_first): the destructor finds it
// through if_alive() null and touches nothing of it. Every round's garbage
// collected and, in Debug, the naming taken in at least one round
TEST(AsyncWatchLink_Tests, ALinkDyingWithItsStopsStateTouchesNothingOfIt) {
    int taken = 0;
    for (int round = 0; round < 8; ++round) {
        collect();
        drop_link_and_state();
        bool was = false;
        ASSERT_TRUE(collect_until([&] { return was = was || named_taken(); })) << "round " << round << ": the state named first was never swept";
        taken += was;
    }
    EXPECT_EQ(taken, 8);
}

// review D4 of DESIGN 1034: a close whose wake of a waiting task has to start
// the workers and cannot still stops the link (each task queued for the
// workers' next start) and rethrows the wake's std::system_error after it.
// The wake's throw left close() before the stop, and a second close returns
// at the close already in: the task serving the watch ran on
TEST(AsyncWatchLink_Tests, ACloseThatCannotStartTheWorkersStillStopsTheLink) {
    async::scheduler::stop();
    async::stop_source s;
    async::watch<int> w(0);
    ad::WatchAccess::link_on_end(w, link_to(s));
    auto waiter = [](async::watch<int>::receiver r) -> async::task<bool> {
        co_return co_await r.changed();
    }(w.subscribe());
    waiter.resume();   // by hand, on this thread, to its wait
    ASSERT_FALSE(waiter.done());
    async::detail::scheduler_start_test_hook.store(&refuse_worker);
    EXPECT_THROW(w.close(), std::system_error);
    async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_TRUE(w.closed());
    EXPECT_TRUE(s.stop_requested()) << "the wake's throw skipped the link's stop";
    (void)async::scheduler::workers();   // started: the waiter queued runs
    ASSERT_TRUE(eventually([&] { return waiter.done(); })) << "the waiter woken by the failed close never ran";
    EXPECT_FALSE(waiter.result());
    async::scheduler::stop();
}

// review D7 of DESIGN 1034: the link's stop wakes a task waiting on the
// source, and that wake cannot start the workers: close() rethrows the
// stop's std::system_error once, after the close is in (the watch closed,
// the source stopped); a second close, the hook still refusing, returns at
// the close already in and tries no start; the waiter, queued, runs at the
// workers' start. The form before round 2 swallowed the stop's error
TEST(AsyncWatchLink_Tests, AStopThatCannotStartTheWorkersIsRethrownByTheClose) {
    async::scheduler::stop();
    async::stop_source s;
    async::watch<int> w(0);
    ad::WatchAccess::link_on_end(w, link_to(s));
    auto stopped = on_stop(s.token());
    stopped.resume();   // by hand, on this thread, to its wait
    ASSERT_FALSE(stopped.done());
    refusals.store(0);
    async::detail::scheduler_start_test_hook.store(&refuse_counted);
    int thrown = 0;
    try {
        w.close();
    } catch (const std::system_error&) {
        ++thrown;
    }
    const int tried = refusals.load();
    EXPECT_NO_THROW(w.close());
    const int again = refusals.load();
    async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(thrown, 1) << "the stop's error was not rethrown";
    EXPECT_GE(tried, 1);
    EXPECT_EQ(again, tried) << "the second close tried a start";
    EXPECT_TRUE(w.closed());
    EXPECT_TRUE(s.stop_requested());
    (void)async::scheduler::workers();   // started: the waiter queued runs
    ASSERT_TRUE(eventually([&] { return stopped.done(); })) << "the task waiting on the stop never ran";
    EXPECT_TRUE(stopped.result());
    async::scheduler::stop();
}

// review D7 of DESIGN 1034: both the wake of a receiver and the link's
// stop (a task waiting on the source) fail to start the workers: close()
// throws once, the stop still requested; a second close throws nothing;
// both waiters run at the workers' start. Which of the two errors it kept
// is not told apart since every refusal is the library's one error (DESIGN
// 1500: the start's hook answers, the start throws)
TEST(AsyncWatchLink_Tests, AWakeAndAStopThatCannotStartTheWorkersRethrowTheWakes) {
    async::scheduler::stop();
    async::stop_source s;
    async::watch<int> w(0);
    ad::WatchAccess::link_on_end(w, link_to(s));
    auto changed = on_change(w.subscribe());
    auto stopped = on_stop(s.token());
    changed.resume();
    stopped.resume();
    ASSERT_FALSE(changed.done());
    ASSERT_FALSE(stopped.done());
    refusals.store(0);
    async::detail::scheduler_start_test_hook.store(&refuse_counted);
    int thrown = 0;
    std::string kept;
    try {
        w.close();
    } catch (const std::system_error& e) {
        ++thrown;
        kept = e.what();
    }
    const int tried = refusals.load();
    EXPECT_NO_THROW(w.close());
    const int again = refusals.load();
    async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(thrown, 1);
    EXPECT_NE(kept.find("thread"), std::string::npos) << "kept: " << kept;   // a refused start's (DESIGN 1500: every refusal the same error, the first not told apart)
    EXPECT_GE(tried, 2) << "the stop's wake tried no start: the stop skipped";
    EXPECT_EQ(again, tried) << "the second close tried a start";
    EXPECT_TRUE(w.closed());
    EXPECT_TRUE(s.stop_requested());
    (void)async::scheduler::workers();
    ASSERT_TRUE(eventually([&] { return changed.done() && stopped.done(); })) << "a waiter woken by the failed close never ran";
    EXPECT_FALSE(changed.result());
    EXPECT_TRUE(stopped.result());
    async::scheduler::stop();
}
