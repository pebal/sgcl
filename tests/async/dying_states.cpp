//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Rule 5 of core, for every operation of the primitives it names (DESIGN 599,
// the sweep-flag review D1): in a destructor the collector runs, on a state
// that dies in the same sweep, an operation touches nothing of the state and
// answers what it answers for a closed state, a broken promise or a
// semaphore past its max; a blocking wait returns at once. Each test drops a
// managed object whose destructor runs one operation on a state that dies
// with it; a Debug build names the state to the sweep first
// (collector_debug.h: sweep_first), so the state is destroyed before the
// destructor runs, every round: a read of it meets what its destructor left
// (the head of a queue nulled: a crash; a value read from destroyed memory:
// the wrong answer). The operation runs only in the rounds where the state
// is dying when the destructor runs (dies_in_sweep, the library's own
// test): on a state a stale word kept one sweep longer a wait would wait
// for good. Each round waits for its garbage by collections and for the
// request to be taken. A Release build runs the same rounds in the sweep's
// own order.
#include <tests/types.h>
#include <sgcl/async/async.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header

#include <atomic>
#include <chrono>
#include <cstring>
#include <future>
#include <mutex>

using namespace sgcl::async;
using namespace std::chrono_literals;

namespace {
    struct StopsTheScheduler {
        ~StopsTheScheduler() {
            sgcl::async::scheduler::stop();
        }
    };

    struct Probe {
        Probe() noexcept {
            ++alive;
        }
        Probe(const Probe&) noexcept {
            ++alive;
        }
        ~Probe() {
            --alive;
        }
        inline static std::atomic<int> alive = 0;
    };

    template<class P>
    SGCL_ALWAYS_INLINE bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }

    // The state of a handle: its first word, the tracked word (a raw
    // address of the state)
    template<class H>
    const void* state_of(const H& h) noexcept {
        static_assert(sizeof(H) >= sizeof(void*));
        const void* p;
        std::memcpy(&p, reinterpret_cast<const unsigned char*>(&h), sizeof p);
        return p;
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

    std::atomic<int> dying_runs = 0;   // the operation ran on a dying state
    std::atomic<int> wrong = 0;        // and answered otherwise than documented

    // A managed object whose destructor runs `op` on `x`, whose state is at
    // `state`; the answer counted when the state was dying then
    template<class X>
    struct Runs {
        Runs(X&& x, const void* state, bool (*op)(X&)) noexcept
        : x(std::move(x))
        , state(state)
        , op(op) {
        }

        // Only on a dying state: on one a stale word kept, the operations
        // that wait would wait for good (nobody notifies, sets or sends)
        ~Runs() {
            if (sgcl::detail::dies_in_sweep(state)) {
                ++dying_runs;
                if (!op(x)) {
                    ++wrong;
                }
            }
        }

        X x;
        const void* state;
        bool (*op)(X&);
        Probe probe;
    };

    template<class X>
    SGCL_NOINLINE void drop(X (*make)(), const void* (*state)(const X&), bool (*op)(X&)) {
        X x = make();
        const void* s = state(x);
        tracked_ptr<Runs<X>> r = make_tracked<Runs<X>>(std::move(x), s, op);   // tracked: a unique_ptr would destroy it here
        name_first(s);
    }

    template<class X>
    void rounds(X (*make)(), const void* (*state)(const X&), bool (*op)(X&)) {
        dying_runs = 0;
        wrong = 0;
        for (int round = 0; round < 4; ++round) {
            settle_heap();
            const int alive = Probe::alive;
            drop<X>(make, state, op);
            // the request taken as well: a state kept one sweep longer than
            // its user (a stale word) dies in a later sweep, alone
            ASSERT_TRUE(collect_until([&] { return Probe::alive == alive && named_taken(); })) << "round " << round << ": " << Probe::alive - alive << " left";
        }
        EXPECT_EQ(wrong.load(), 0) << "an answer on a dying state other than the documented one";
#if !defined(NDEBUG)
        EXPECT_GE(dying_runs.load(), 1) << "the operation never ran on a dying state";
#endif
    }

    // The holders: what the destructor reaches the state by
    struct Sub {
        broadcast<int>::subscription sub;
    };

    Sub make_sub() {
        broadcast<int> b(8);
        Sub s{b.subscribe()};
        b.send(1);   // a value there: a look at the ring of a destroyed state reads its nulled slots
        return s;
    }

    const void* sub_state(const Sub& s) {
        return state_of(s.sub);
    }

    // A broadcast is an object, not a handle: a member of a managed box,
    // reached by a raw pointer, as the semaphore below
    struct BcBox {
        broadcast<int> b{8};
    };

    struct Bc {
        broadcast<int>* b;
        tracked_ptr<BcBox> keep;
    };

    Bc make_bc() {
        tracked_ptr<BcBox> box = make_tracked<BcBox>();
        return Bc{&box->b, box};
    }

    const void* bc_state(const Bc& h) {
        return state_of(*h.b);
    }

    struct Promised {
        promise<int> p;
    };

    Promised make_promised() {
        return Promised{};
    }

    const void* promised_state(const Promised& h) {
        return state_of(h.p);
    }

    bool broken(void (*f)(Promised&), Promised& h) {
        try {
            f(h);
        } catch (const std::future_error& e) {
            return e.code() == std::future_errc::broken_promise;
        } catch (...) {
        }
        return false;
    }

    // A semaphore and a condition variable are objects, not handles: here
    // members of a managed box, reached by a raw pointer (as a frame's
    // reference reaches one), the box kept by its user's tracked word so
    // that the two die together
    struct SemBox {
        semaphore s{1, 3};
    };

    struct Sem {
        semaphore* s;
        tracked_ptr<SemBox> keep;
    };

    Sem make_sem() {
        tracked_ptr<SemBox> box = make_tracked<SemBox>();
        return Sem{&box->s, box};
    }

    const void* sem_state(const Sem& h) {
        return h.s;
    }

    struct CvBox {
        condition_variable cv;
    };

    struct Cv {
        condition_variable* cv;
        tracked_ptr<CvBox> keep;
    };

    Cv make_cv() {
        tracked_ptr<CvBox> box = make_tracked<CvBox>();
        return Cv{&box->cv, box};
    }

    const void* cv_state(const Cv& h) {
        return h.cv;
    }

    struct Stop {
        stop_source src;
        stop_token tok;
    };

    Stop make_stop() {
        stop_source s;
        return Stop{s, s.token()};
    }

    const void* stop_state(const Stop& h) {
        return state_of(h.tok);
    }

    // A stop's channel kept apart from its token (stop_token::channel)
    struct StopCh {
        stop_source src;
        stop_channel ch;
    };

    StopCh make_stop_ch() {
        stop_source s;
        return StopCh{s, s.token().channel()};
    }

    const void* stop_ch_state(const StopCh& h) {
        return state_of(h.ch);
    }

    struct Group {
        wait_group g;
    };

    Group make_group() {
        Group h;
        h.g.add(1);   // not done: a wait on a live group would block
        return h;
    }

    const void* group_state(const Group& h) {
        return state_of(h.g);
    }

    struct Rcv {
        watch<int>::receiver r;
    };

    Rcv make_rcv() {
        watch<int> w(0);
        return Rcv{w.subscribe()};
    }

    const void* rcv_state(const Rcv& h) {
        return state_of(h.r);
    }

    struct Ch {
        channel<int> ch;
    };

    Ch make_ch() {
        return Ch{channel<int>(4)};
    }

    const void* ch_state(const Ch& h) {
        return state_of(h.ch);
    }

    struct Wt {
        watch<int> w;
    };

    Wt make_wt() {
        return Wt{watch<int>(0)};
    }

    const void* wt_state(const Wt& h) {
        return state_of(h.w);
    }

    struct Ev {
        event e;
    };

    Ev make_ev() {
        return Ev{};
    }

    const void* ev_state(const Ev& h) {
        return state_of(h.e);
    }
}

// broadcast subscription: nothing, as from a closed and drained broadcast
TEST(DyingStates_Tests, ASubscriptionsTryReceiveGivesNothing) {
    StopsTheScheduler stops;
    rounds<Sub>(make_sub, sub_state, [](Sub& h) { return !h.sub.try_receive(); });
}

TEST(DyingStates_Tests, ASubscriptionsBlockingReceiveGivesNothingAtOnce) {
    StopsTheScheduler stops;
    rounds<Sub>(make_sub, sub_state, [](Sub& h) { return !h.sub.receive().wait(); });
}

TEST(DyingStates_Tests, ASubscriptionsSelectCaseIsServedAsClosed) {
    StopsTheScheduler stops;
    rounds<Sub>(make_sub, sub_state, [](Sub& h) {
        bool nothing = false;
        size_t i = select(h.sub.on_receive([&](optional<int> v) { nothing = !v; }), otherwise([] {})).wait();
        return i == 0 && nothing;
    });
}

TEST(DyingStates_Tests, ASubscriptionsMoveAssignmentLeavesItsBroadcastAlone) {
    StopsTheScheduler stops;
    rounds<Sub>(make_sub, sub_state, [](Sub& h) {
        h.sub = broadcast<int>::subscription();
        return !h.sub;
    });
}

TEST(DyingStates_Tests, ABroadcastsSendIsFalse) {
    StopsTheScheduler stops;
    rounds<Bc>(make_bc, bc_state, [](Bc& h) { return !h.b->send(1); });
}

TEST(DyingStates_Tests, ABroadcastsCapacityIsZero) {
    StopsTheScheduler stops;
    rounds<Bc>(make_bc, bc_state, [](Bc& h) { return h.b->capacity() == 0; });
}

// promise: the broken promise
TEST(DyingStates_Tests, APromisesResultIsTheBrokenPromise) {
    StopsTheScheduler stops;
    rounds<Promised>(make_promised, promised_state, [](Promised& h) { return broken([](Promised& p) { (void)p.p.result(); }, h); });
}

TEST(DyingStates_Tests, APromisesWaitIsTheBrokenPromiseAtOnce) {
    StopsTheScheduler stops;
    rounds<Promised>(make_promised, promised_state, [](Promised& h) { return broken([](Promised& p) { (void)p.p.wait(); }, h); });
}

TEST(DyingStates_Tests, APromisesSelectCaseIsServedAsDone) {
    StopsTheScheduler stops;
    rounds<Promised>(make_promised, promised_state, [](Promised& h) {
        return select(h.p.on_done([] {}), otherwise([] {})).wait() == 0;
    });
}

// semaphore: nothing acquired, as past its max
TEST(DyingStates_Tests, ASemaphoresTryAcquireAcquiresNothing) {
    StopsTheScheduler stops;
    rounds<Sem>(make_sem, sem_state, [](Sem& h) { return !h.s->try_acquire(); });
}

TEST(DyingStates_Tests, ASemaphoresBlockingAcquireIsFalseAtOnce) {
    StopsTheScheduler stops;
    rounds<Sem>(make_sem, sem_state, [](Sem& h) { return !h.s->acquire().wait(); });
}

TEST(DyingStates_Tests, ASemaphoresSelectCaseIsNeverServed) {
    StopsTheScheduler stops;
    rounds<Sem>(make_sem, sem_state, [](Sem& h) {
        return select(h.s->on_acquire([] {}), otherwise([] {})).wait() == 1;
    });
}

TEST(DyingStates_Tests, ASemaphoresMaxIsZero) {
    StopsTheScheduler stops;
    rounds<Sem>(make_sem, sem_state, [](Sem& h) { return h.s->max() == 0; });
}

// stop: requested, as after the stop
TEST(DyingStates_Tests, ATokensStopRequestedIsTrue) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) { return h.tok.stop_requested(); });
}

TEST(DyingStates_Tests, ASourcesStopRequestedIsTrue) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) { return h.src.stop_requested(); });
}

TEST(DyingStates_Tests, AChildOfADyingTokenIsStoppedAtOnce) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) {
        stop_source child(h.tok);
        return child.stop_requested();
    });
}

TEST(DyingStates_Tests, ADyingSourcesStopAfterArmsNothing) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) {
        h.src.stop_after(1h);
        return true;
    });
}

TEST(DyingStates_Tests, ATokensBlockingStoppedReturnsAtOnce) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) {
        h.tok.stopped().wait();
        return true;
    });
}

TEST(DyingStates_Tests, ATokensSelectCaseIsServedAsStopped) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) {
        return select(h.tok.on_stop([] {}), otherwise([] {})).wait() == 0;
    });
}

// wait_group: done
TEST(DyingStates_Tests, AGroupsWaitReturnsAtOnce) {
    StopsTheScheduler stops;
    rounds<Group>(make_group, group_state, [](Group& h) {
        h.g.wait();
        return true;
    });
}

TEST(DyingStates_Tests, AGroupsSelectCaseIsServedAsDone) {
    StopsTheScheduler stops;
    rounds<Group>(make_group, group_state, [](Group& h) {
        return select(h.g.on_done([] {}), otherwise([] {})).wait() == 0;
    });
}

// watch receiver: no change, as on a closed watch
TEST(DyingStates_Tests, AReceiversBlockingChangedIsFalseAtOnce) {
    StopsTheScheduler stops;
    rounds<Rcv>(make_rcv, rcv_state, [](Rcv& h) { return !h.r.changed().wait(); });
}

TEST(DyingStates_Tests, AReceiversSelectCaseIsServedWithNoChange) {
    StopsTheScheduler stops;
    rounds<Rcv>(make_rcv, rcv_state, [](Rcv& h) {
        bool changed = true;
        size_t i = select(h.r.on_changed([&](bool c) { changed = c; }), otherwise([] {})).wait();
        return i == 0 && !changed;
    });
}

// condition_variable: at once, as a spurious wake, the lock held
TEST(DyingStates_Tests, AConditionVariablesWaitReturnsAtOnce) {
    StopsTheScheduler stops;
    rounds<Cv>(make_cv, cv_state, [](Cv& h) {
        std::mutex m;
        std::unique_lock lock(m);
        h.cv->wait(lock);
        return lock.owns_lock();
    });
}

TEST(DyingStates_Tests, AConditionVariablesWaitWithAPredicateReturnsAtOnce) {
    StopsTheScheduler stops;
    rounds<Cv>(make_cv, cv_state, [](Cv& h) {
        std::mutex m;
        std::unique_lock lock(m);
        h.cv->wait(lock, [] { return false; });
        return lock.owns_lock();
    });
}

TEST(DyingStates_Tests, AConditionVariablesWaitWithAGuardReturnsAtOnce) {
    StopsTheScheduler stops;
    rounds<Cv>(make_cv, cv_state, [](Cv& h) {
        async::mutex m;
        auto g = m.scoped_lock().wait();
        h.cv->wait(g).wait();
        h.cv->wait(g, [] { return false; }).wait();
        return g.owner().has_value();
    });
}

// channel and event
TEST(DyingStates_Tests, AChannelsTrySendIsFalse) {
    StopsTheScheduler stops;
    rounds<Ch>(make_ch, ch_state, [](Ch& h) { return !h.ch.try_send(1); });
}

TEST(DyingStates_Tests, AChannelsBlockingSendIsFalseAtOnce) {
    StopsTheScheduler stops;
    rounds<Ch>(make_ch, ch_state, [](Ch& h) { return !h.ch.send(1).wait(); });
}

TEST(DyingStates_Tests, AWatchsSendIsFalse) {
    StopsTheScheduler stops;
    rounds<Wt>(make_wt, wt_state, [](Wt& h) { return !h.w.send(1); });
}

// The operations that give a new handle: none copies the dying state's word
// (a copy is a store to the state); each gives the empty or closed one
TEST(DyingStates_Tests, AWatchsSubscribeGivesAnEmptyReceiver) {
    StopsTheScheduler stops;
    rounds<Wt>(make_wt, wt_state, [](Wt& h) {
        auto r = h.w.subscribe();
        bool changed = true;
        size_t i = select(r.on_changed([&](bool c) { changed = c; }), otherwise([] {})).wait();
        return r.closed() && !r.has_changed() && !r.load() && !r.changed().wait() && i == 0 && !changed;
    });
}

TEST(DyingStates_Tests, ASourcesTokenIsEmpty) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) {
        auto t = h.src.token();
        return !t.stop_possible();
    });
}

TEST(DyingStates_Tests, ATokensChannelIsClosed) {
    StopsTheScheduler stops;
    rounds<Stop>(make_stop, stop_state, [](Stop& h) {
        auto c = h.tok.channel();
        return !c.receive().wait();
    });
}

// A stop_channel on a dying source: a channel closed for good, its waits
// over at once, its case served, nothing held and nothing of the state read
TEST(DyingStates_Tests, AStopChannelIsClosed) {
    StopsTheScheduler stops;
    rounds<StopCh>(make_stop_ch, stop_ch_state, [](StopCh& h) {
        return h.ch.closed() && !h.ch.try_receive() && !h.ch.receive().wait() && h.ch.empty();
    });
}

TEST(DyingStates_Tests, AStopChannelsSelectCaseIsServedAsClosed) {
    StopsTheScheduler stops;
    rounds<StopCh>(make_stop_ch, stop_ch_state, [](StopCh& h) {
        bool served = false;
        return select(h.ch.on_receive([&] { served = true; })).wait() == 0 && served;
    });
}

TEST(DyingStates_Tests, AStopChannelConvertsToAClosedChannel) {
    StopsTheScheduler stops;
    rounds<StopCh>(make_stop_ch, stop_ch_state, [](StopCh& h) {
        return static_cast<receive_channel<void>>(h.ch).closed();
    });
}

TEST(DyingStates_Tests, AChannelsCapacityIsZero) {
    StopsTheScheduler stops;
    rounds<Ch>(make_ch, ch_state, [](Ch& h) { return h.ch.capacity() == 0; });
}

TEST(DyingStates_Tests, AChannelsSelectCaseIsServedAsClosed) {
    StopsTheScheduler stops;
    rounds<Ch>(make_ch, ch_state, [](Ch& h) {
        bool nothing = false;
        size_t i = select(h.ch.on_receive([&](optional<int> v) { nothing = !v; }), otherwise([] {})).wait();
        return i == 0 && nothing;
    });
}

TEST(DyingStates_Tests, AChannelsBlockingSelectReturnsAtOnce) {
    StopsTheScheduler stops;
    rounds<Ch>(make_ch, ch_state, [](Ch& h) {
        bool delivered = false;
        size_t i = select(h.ch.on_send(1, [&] { delivered = true; })).wait();   // no otherwise: a case not served would block
        return i == 0 && !delivered;
    });
}

TEST(DyingStates_Tests, AnEventsSelectCaseIsServedAsSet) {
    StopsTheScheduler stops;
    rounds<Ev>(make_ev, ev_state, [](Ev& h) {
        return select(h.e.on_set([] {}), otherwise([] {})).wait() == 0;
    });
}
