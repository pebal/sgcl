//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The hold of an upstream exchange (NsExchangeHold) in a frame that is
// abandoned (DESIGN 597: the sweep that frees the frame runs its locals'
// destructors), together with the server's state (DESIGN 675, M1). The
// hold's destructor locked the state's mutex and unlinked itself from the
// state's list of exchanges: a state destroyed first in that sweep left the
// mutex destroyed (a lock of it EINVAL, a throw from a destructor), and the
// process ended. Now the hold leaves a dying state alone (dies_in_sweep):
// every frame linked into the list holds the state, so a dying state has
// nothing left linked that a live frame could reach. The hold in a frame of
// the test's own (as ns_ask_upstream, ns_iter_ask and ns_primary_serial
// hold it, the state by the frame's tracked_ptr), waiting on a channel
// dropped with it. Two cases: the state garbage with the frame, in a
// process of its own (the old code ended it), the states' pages made
// before the frames' (a Release build sweeps page after page; a Debug build
// names the state to the sweep first, collector_debug.h); and the state
// alive, where the abandoned hold unlinks itself as before, so that the
// server's stop walks no frame that is gone, and the frame's context is
// collected while the server lives.
//   A stop meeting an abandoned exchange in the sweep (DESIGN 1233, round
// 2): the stop ran on the thread of close(), took the exchange out of the
// list and made a tracked_ptr to its context; it skipped a context that
// dies in the sweep, but that test answers only on the thread that sweeps,
// so a stop on another thread held and cancelled a context the sweep was
// destroying. Now the list's links live in the state and hold the context
// by a weak_ptr, which a cycle clears before its sweep. The interleaving
// stepped: the context destroyed first (sweep_first, a build with
// assertions), the frame's last local waiting in the sweep for the test's
// stop, which the old code ended at the copy of the destroyed context (the
// assertion of a dangling pointer). A build without assertions has no
// order to fix: the case runs, without the old code's failure to show.
#include <tests/types.h>
#include <sgcl/async/async.h>
#include <sgcl/core/weak_ptr.h>
#include <src/net/dns_server/detail/server.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace nd = sgcl::net::detail;

    struct HoldProbe {
        ~HoldProbe() {
            ++destroyed;
        }
        inline static std::atomic<int> destroyed = 0;
    };

    struct StopsTheScheduler {
        ~StopsTheScheduler() {
            async::scheduler::stop();
        }
    };

    async::task<> holds_an_exchange(tracked_ptr<nd::NsState> st, async::channel<int> never, std::atomic<int>* reached) {
        tracked_ptr<nd::DnsContext> ctx = make_tracked<nd::DnsContext>(nd::DnsSettings(), st->stop.token());
        const nd::NsExchangeHold hold(*st, ctx);
        HoldProbe probe;
        ++*reached;
        (void)co_await never.receive();   // never: the channel is dropped, the frame abandoned with the hold linked
    }

    // A frame as holds_an_exchange's, its context recorded by a weak_ptr in
    // its own element of a vector the test holds
    async::task<> holds_a_recorded_exchange(tracked_ptr<nd::NsState> st, async::channel<int> never, std::atomic<int>* reached,
                                            tracked_ptr<vector<weak_ptr<nd::DnsContext>>> contexts, size_t index) {
        tracked_ptr<nd::DnsContext> ctx = make_tracked<nd::DnsContext>(nd::DnsSettings(), st->stop.token());
        const nd::NsExchangeHold hold(*st, ctx);
        HoldProbe probe;
        (*contexts)[index] = weak_ptr<nd::DnsContext>(ctx);
        ++*reached;
        (void)co_await never.receive();
    }

    SGCL_NOINLINE void abandon_recorded_holds(const tracked_ptr<nd::NsState>& st, int frames, std::atomic<int>* reached,
                                              const tracked_ptr<vector<weak_ptr<nd::DnsContext>>>& contexts) {
        async::channel<int> never;
        contexts->resize(size_t(frames));
        for (int i = 0; i < frames; ++i) {
            async::go(holds_a_recorded_exchange(st, never, reached, contexts, size_t(i)));
        }
        for (int i = 0; i < 30000 && reached->load() < frames; ++i) {
            std::this_thread::sleep_for(1ms);
        }
    }

    // The sweep of an abandoned frame, stepped: the frame's last local
    // (declared after the hold, so destroyed before it) says that the sweep
    // reached the frame and waits there for the test's stop to end. Plain
    // data, shared with the sweep's thread
    struct SweepStep {
        std::atomic<int> entered = 0;
        std::atomic<int> released = 0;
    };

    struct StepsTheSweep {
        SweepStep* step;
        ~StepsTheSweep() {
            step->entered.store(1);
            for (int i = 0; i < 30000 && !step->released.load(); ++i) {   // a net: the test releases it at once
                std::this_thread::sleep_for(1ms);
            }
        }
    };

    async::task<> holds_a_stepped_exchange(tracked_ptr<nd::NsState> st, async::channel<int> never, std::atomic<int>* reached,
                                           std::atomic<uintptr_t>* context, SweepStep* step) {
        tracked_ptr<nd::DnsContext> ctx = make_tracked<nd::DnsContext>(nd::DnsSettings(), st->stop.token());
        const nd::NsExchangeHold hold(*st, ctx);
        HoldProbe probe;
        const StepsTheSweep steps{step};
        context->store(hide(ctx.get()));
        ++*reached;
        (void)co_await never.receive();
    }

    SGCL_NOINLINE void abandon_a_stepped_hold(const tracked_ptr<nd::NsState>& st, std::atomic<int>* reached, SweepStep* step) {
        async::channel<int> never;
        std::atomic<uintptr_t> context = 0;
        async::go(holds_a_stepped_exchange(st, never, reached, &context, step));
        for (int i = 0; i < 30000 && reached->load() < 1; ++i) {
            std::this_thread::sleep_for(1ms);
        }
#if !defined(NDEBUG)
        sgcl::detail::sweep_first(unhide(context.load()));   // the context destroyed before the frame's locals
#endif
    }

    SGCL_NOINLINE void abandon_holds(const tracked_ptr<nd::NsState>& st, int frames, std::atomic<int>* reached, bool state_first) {
        async::channel<int> never;
        const int target = reached->load() + frames;
        for (int i = 0; i < frames; ++i) {
            async::go(holds_an_exchange(st, never, reached));
        }
        for (int i = 0; i < 30000 && reached->load() < target; ++i) {
            std::this_thread::sleep_for(1ms);
        }
#if !defined(NDEBUG)
        if (state_first) {
            sgcl::detail::sweep_first(st.get());
        }
#else
        (void)state_first;
#endif
    }

    // `states` servers' states, `frames` holds each, every one garbage
    SGCL_NOINLINE void abandon_holds_with_their_states(int states, int frames, std::atomic<int>* reached) {
        for (int i = 0; i < states; ++i) {
            abandon_holds(make_tracked<nd::NsState>(), frames, reached, i == 0);
        }
    }

    template<class P>
    SGCL_NOINLINE bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }

    // 0: the stop met the abandoned exchange in its sweep and touched
    // nothing of its context; 1: not reached; 2: the sweep never reached the
    // frame; 3: the frame not destroyed; 4: the context not destroyed first
    int a_stop_meets_an_abandoned_exchange_in_the_sweep() {
        StopsTheScheduler stops;
        tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
        const int before = HoldProbe::destroyed;
        std::atomic<int> reached = 0;
        SweepStep step;
        abandon_a_stepped_hold(st, &reached, &step);
        if (reached.load() != 1) {
            return 1;
        }
        collector::clear_stack(SIZE_MAX);
        // the collections on a thread of their own (plain data in its
        // closure): the sweep waits in the frame for this thread's stop
        std::atomic<bool> destroyed = false;
        std::thread collections([&] {
            destroyed = collect_until([&] { return HoldProbe::destroyed - before == 1; });
        });
        for (int i = 0; i < 30000 && !step.entered.load(); ++i) {
            std::this_thread::sleep_for(1ms);
        }
        const bool entered = step.entered.load();
        if (entered) {
            nd::ns_stop(*st);   // the old code: a tracked_ptr to the context the sweep destroyed
        }
        step.released.store(1);
        collections.join();
        if (!entered) {
            return 2;
        }
        if (!destroyed) {
            return 3;
        }
#if !defined(NDEBUG)
        if (!sgcl::detail::swept_first()) {
            return 4;
        }
#endif
        std::lock_guard g(st->exchanges_m);
        return st->exchanges == nullptr ? 0 : 5;
    }

    // 0: every round's frames destroyed; 1: not reached; 2: not destroyed
    int holds_dying_with_their_state(int rounds, int states, int frames) {
        StopsTheScheduler stops;
        (void)make_tracked<nd::NsState>();   // the states' pages first
        for (int round = 0; round < rounds; ++round) {
            const int before = HoldProbe::destroyed;
            std::atomic<int> reached = 0;
            abandon_holds_with_their_states(states, frames, &reached);
            if (reached.load() < states * frames) {
                return 1;
            }
            if (!collect_until([&] { return HoldProbe::destroyed - before == states * frames; })) {
                return 2;
            }
        }
        return 0;
    }
}

TEST(DnsServerAbandoned_Tests, AnAbandonedExchangesHoldDyingWithItsStateTouchesNothingOfIt) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    EXPECT_EXIT(std::_Exit(holds_dying_with_their_state(32, 4, 3)), ::testing::ExitedWithCode(0), "");
}

TEST(DnsServerAbandoned_Tests, AnAbandonedExchangesHoldUnlinksItself) {
    StopsTheScheduler stops;
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    const int before = HoldProbe::destroyed;
    std::atomic<int> reached = 0;
    abandon_holds(st, 3, &reached, false);
    ASSERT_EQ(reached.load(), 3) << "the tasks never got there";
    ASSERT_TRUE(collect_until([&] { return HoldProbe::destroyed - before == 3; })) << "the abandoned frames were not destroyed";
    {
        std::lock_guard g(st->exchanges_m);
        EXPECT_EQ(st->exchanges, nullptr) << "an abandoned hold left itself linked";
    }
    nd::ns_stop(*st);   // walks the list: nothing of the gone frames
}

TEST(DnsServerAbandoned_Tests, AnAbandonedExchangesContextIsCollectedWhileTheServerLives) {
    StopsTheScheduler stops;
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    auto contexts = tracked_ptr<vector<weak_ptr<nd::DnsContext>>>(make_tracked<vector<weak_ptr<nd::DnsContext>>>());
    std::atomic<int> reached = 0;
    abandon_recorded_holds(st, 3, &reached, contexts);
    ASSERT_EQ(reached.load(), 3) << "the tasks never got there";
    for (const auto& w : *contexts) {
        ASSERT_FALSE(w.expired()) << "a context gone before its frame was abandoned";
    }
    const auto expired = [&] {
        for (const auto& w : *contexts) {
            if (!w.expired()) {
                return false;
            }
        }
        return true;
    };
    EXPECT_TRUE(collect_until(expired)) << "the context of an abandoned exchange kept alive by the server's list";
    {
        std::lock_guard g(st->exchanges_m);
        EXPECT_EQ(st->exchanges, nullptr) << "an abandoned hold left itself linked";
    }
}

TEST(DnsServerAbandoned_Tests, AStopMeetingAnAbandonedExchangeInTheSweepTouchesNothingOfItsContext) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    EXPECT_EXIT(std::_Exit(a_stop_meets_an_abandoned_exchange_in_the_sweep()), ::testing::ExitedWithCode(0), "");
}
