//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Abandoned tasks (DESIGN 597): a task that waits on what was dropped with
// it, or that never started, is unreachable; the sweep that frees its frame
// destroys its coroutine, so the destructors of its locals, parameters and
// promise run, once (a mutex's guard unlocks, a child task's frame goes
// with its parent's). A task object holds its frame by a traced word where
// the collector traces it, by a cell in unmanaged memory (a std::vector of
// tasks). Each test waits for the collector by collections, never by time;
// what it waits for to be reached is a counter the task raises.
#include <tests/types.h>
#include <sgcl/async/async.h>
#include <sgcl/core/detail/handle_word.h>   // a channel's state, named to the sweep
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header
#include <sgcl/core/detail/heap.h>   // the state of a slot (AGuardKeepsItsMutexStateThroughACycle)
#include <sgcl/core/detail/page.h>

#include <array>
#include <atomic>
#include <chrono>
#include <new>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl::async;
using namespace std::chrono_literals;

namespace {
    // Every test ends with the scheduler stopped, its workers joined, as
    // the module's tests do: a test after it in any order finds it as the
    // program started (pitfall 19: AsyncGenerator_Test.SchedulerStatistics
    // reads no workers)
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
        Probe(Probe&&) noexcept {
            ++alive;
        }
        ~Probe() {
            ++destroyed;
            --alive;
        }
        inline static std::atomic<int> alive = 0;
        inline static std::atomic<int> destroyed = 0;
    };

    // Until the task has raised the counter to n (a generous net of 30 s:
    // the wait is on the counter, the time only ends a hung run)
    void reach(const std::atomic<int>& counter, int n) {
        for (int i = 0; i < 30000 && counter.load() < n; ++i) {
            std::this_thread::sleep_for(1ms);
        }
        ASSERT_GE(counter.load(), n) << "the task never got there";
    }

    // Full collections until pred holds, at most 30, each waited for (the
    // sweep and the destructors it runs are done by its return)
    template<class P>
    SGCL_ALWAYS_INLINE bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }

    // The test's own handle of a channel dropped in a frame of its own
    // (its word gone from the stack the collector scans)
    template<class F>
    SGCL_NOINLINE void with_channel(F f) {
        channel<int> ch;
        f(ch);
    }

    task<> locker(async::mutex m, channel<int> ch, std::atomic<int>* reached) {
        auto g = co_await m.scoped_lock();
        ++*reached;
        (void)co_await ch.receive();   // never: the channel is dropped, the task abandoned with the lock held
    }

    task<> shared_locker(shared_mutex* m, channel<int> ch, std::atomic<int>* reached) {
        auto g = co_await m->scoped_lock();
        ++*reached;
        (void)co_await ch.receive();
    }

    // A frame with a mutex of its own and its guard: both die together, and
    // the guard's destructor, run by the sweep, leaves the dying mutex alone
    task<> own_mutex(channel<int> ch, std::atomic<int>* reached) {
        async::mutex m;
        auto g = co_await m.scoped_lock();
        Probe probe;
        ++*reached;
        (void)co_await ch.receive();
    }

    struct Marker {
        ~Marker() {
            ++destroyed;
        }
        inline static std::atomic<int> destroyed = 0;
    };

    // fix-http-idle's case: a child task awaited to its end and kept in its
    // parent's frame, the parent then waiting on a channel dropped with it
    task<> marked_child(tracked_ptr<Marker> m) {
        (void)m;
        co_return;
    }

    task<> marked_parent(channel<int> ch, std::atomic<int>* reached) {
        auto t = marked_child(make_tracked<Marker>());
        co_await t;
        ++*reached;
        (void)co_await ch.receive();
    }

    // A parent awaiting a child that hangs on a dropped channel: the child's
    // continuation is the parent's frame, the parent's task the child's
    task<> hanging_child(channel<int> ch, std::atomic<int>* reached) {
        Probe probe;
        ++*reached;
        (void)co_await ch.receive();
    }

    task<> awaiting_parent(channel<int> ch, std::atomic<int>* reached) {
        Probe probe;
        co_await hanging_child(ch, reached);
    }

    // A task that never starts, kept in the frame of one abandoned
    task<> never_started(Probe p) {
        (void)p;
        co_return;
    }

    task<> keeps_unstarted(channel<int> ch, std::atomic<int>* reached) {
        auto t = never_started(Probe());
        ++*reached;
        (void)co_await ch.receive();
        (void)t;
    }

    task<int> value_of(int v, Probe p) {
        (void)p;
        co_return v;
    }

    // An async generator that waits on a dropped channel before its first
    // value, its consumer waiting for that value
    async::generator<int> waiting_generator(channel<int> ch, std::atomic<int>* reached) {
        Probe probe;
        ++*reached;
        auto v = co_await ch.receive();
        co_yield v.value_or(0);
    }

    task<> consumer(channel<int> ch, std::atomic<int>* reached) {
        Probe probe;
        auto g = waiting_generator(ch, reached);
        (void)co_await g.next();
    }
}

TEST(AbandonedTasks_Tests, AnAbandonedTaskUnlocksItsMutex) {
    StopsTheScheduler stops;
    async::mutex m;
    std::atomic<int> reached = 0;
    with_channel([&](channel<int>& ch) {
        go(locker(m, ch, &reached));
        reach(reached, 1);
    });
    ASSERT_FALSE(m.try_lock()) << "taken by the task";
    ASSERT_TRUE(collect_until([&] {
        if (m.try_lock()) {
            m.unlock();
            return true;
        }
        return false;
    })) << "the abandoned task's guard never unlocked the mutex";
    // a second locker gets it
    auto again = [](async::mutex m) -> task<int> {
        auto g = co_await m.scoped_lock();
        co_return 7;
    };
    EXPECT_EQ(spawn(again(m)).wait(), 7);
}

TEST(AbandonedTasks_Tests, AnAbandonedTaskUnlocksItsSharedMutex) {
    StopsTheScheduler stops;
    struct Box {
        shared_mutex m;
    };
    tracked_ptr<Box> box = make_tracked<Box>();   // live: the guard in the frame points into it
    shared_mutex* m = &box->m;
    std::atomic<int> reached = 0;
    with_channel([&](channel<int>& ch) {
        go(shared_locker(m, ch, &reached));
        reach(reached, 1);
    });
    EXPECT_TRUE(collect_until([&] {
        if (m->try_lock()) {
            m->unlock();
            return true;
        }
        return false;
    })) << "the abandoned task's guard never unlocked the shared mutex";
}

TEST(AbandonedTasks_Tests, AGuardOfAMutexDyingWithItLeavesItAlone) {
    StopsTheScheduler stops;
    settle_heap();
    const int alive = Probe::alive;
    std::atomic<int> reached = 0;
    with_channel([&](channel<int>& ch) {
        go(own_mutex(ch, &reached));
        reach(reached, 1);
    });
    EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; }));
}

namespace {
    struct MutexHolder {
        async::mutex m;
    };

    // Whether the slot at p is free or its object destroyed: the engine's
    // own state of the slot (the static build's tests read it by address)
    bool slot_gone(const void* p) {
        using namespace sgcl::detail;
        auto page = Heap::page_of_checked_acquire(p);
        if (!page) {
            return true;
        }
        auto index = page->index_of(p);
        if (index >= page->object_count) {
            return true;
        }
        auto state = page->states()[index].load(std::memory_order_acquire);
        return (state & State::FreeMask) || state == State::Destroyed || state == State::BadAlloc;
    }

    // Rounds of: a mutex in a managed object found by a cycle's stack scan
    // and not yet traced, a guard of it taken on this stack after the scan
    // (or, the control, before it), the object's word to the state replaced
    // so that only the guard holds the state, the cycle finished. The count
    // of rounds whose state the sweep freed under the guard; such a guard
    // is left undestroyed, its unlock would write into the freed slot
    SGCL_NOINLINE int guards_losing_their_state(bool before_scan) {
        int lost = 0;
        alignas(async::mutex::guard) unsigned char room[sizeof(async::mutex::guard)];   // on this stack
        for (int r = 0; r < 30; ++r) {
            tracked_ptr<MutexHolder> h = make_tracked<MutexHolder>();
            volatile uintptr_t hidden = ~(uintptr_t)sgcl::detail::HandleWord::word(h->m).get();   // the test's own look, hidden from the scan
            collector::force_collect(true);
            {
                collector::stepper st(true);
                if (before_scan) {
                    ::new (room) async::mutex::guard(h->m.scoped_lock().wait());
                }
                st.advance_to(collector::stepper::phase::roots);   // the stacks scanned, the holder found, not traced
                if (!before_scan) {
                    ::new (room) async::mutex::guard(h->m.scoped_lock().wait());   // `auto g = m.scoped_lock().wait();`
                }
                h->m = async::mutex();   // the holder's word to the old state replaced: the guard's alone holds it
                st.finish_cycle();
            }
            if (slot_gone((const void*)~hidden)) {
                ++lost;
            } else {
                std::launder(reinterpret_cast<async::mutex::guard*>(room))->~guard();
            }
        }
        return lost;
    }
}

// A mutex's guard holds the state by a tracked word: taken after a cycle's
// stack scan, its mutex's last handle replaced before the marking reaches
// the holder, it keeps the state through the cycle. With the raw word it
// held, the sweep freed the state under the guard in 30 of 30 rounds
// (audit async-io M1), and its end unlocked freed memory
TEST(AbandonedTasks_Tests, AGuardKeepsItsMutexStateThroughACycle) {
    EXPECT_EQ(guards_losing_their_state(false), 0) << "the state freed under a guard taken after the stack scan";
    EXPECT_EQ(guards_losing_their_state(true), 0) << "the state freed under a guard taken before the stack scan";
    async::scheduler::stop();
}

TEST(AbandonedTasks_Tests, TheChildOfAnAbandonedTaskIsCollected) {
    StopsTheScheduler stops;
    settle_heap();
    const int markers = Marker::destroyed;
    std::atomic<int> reached = 0;
    with_channel([&](channel<int>& ch) {
        go(marked_parent(ch, &reached));
        reach(reached, 1);
    });
    EXPECT_TRUE(collect_until([&] { return Marker::destroyed == markers + 1; })) << "the child's parameter, held by the child's frame, which the parent's frame held";
    settle_heap();
    EXPECT_EQ(Marker::destroyed, markers + 1);
}

TEST(AbandonedTasks_Tests, AParentAwaitingAHangingChildGoesWithIt) {
    StopsTheScheduler stops;
    settle_heap();
    const int alive = Probe::alive;
    std::atomic<int> reached = 0;
    with_channel([&](channel<int>& ch) {
        go(awaiting_parent(ch, &reached));
        reach(reached, 1);
    });
    EXPECT_EQ(Probe::alive, alive + 2);
    EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; })) << Probe::alive - alive << " of the two frames' locals live";
}

TEST(AbandonedTasks_Tests, ANeverStartedTaskDestroysItsParametersOnce) {
    StopsTheScheduler stops;
    settle_heap();
    const int alive = Probe::alive;
    std::atomic<int> reached = 0;
    with_channel([&](channel<int>& ch) {
        go(keeps_unstarted(ch, &reached));
        reach(reached, 1);
    });
    const int destroyed = Probe::destroyed;
    EXPECT_EQ(Probe::alive, alive + 1);   // the parameter's copy in the unstarted frame
    EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; }));
    EXPECT_EQ(Probe::destroyed, destroyed + 1);
    settle_heap();
    EXPECT_EQ(Probe::destroyed, destroyed + 1);
}

TEST(AbandonedTasks_Tests, AFinishedTaskDestroyedByItsOwnerRunsEachDestructorOnce) {
    StopsTheScheduler stops;
    settle_heap();
    const int alive = Probe::alive;
    const int destroyed = Probe::destroyed;
    {
        auto t = spawn(value_of(3, Probe()));
        EXPECT_EQ(t.wait(), 3);
    }
    EXPECT_EQ(Probe::alive, alive);
    const int after = Probe::destroyed;
    EXPECT_GT(after, destroyed);
    settle_heap();
    settle_heap();
    EXPECT_EQ(Probe::destroyed, after);
}

// Tasks in a std::vector (unmanaged memory) hold their frames by cells:
// nothing else holds the unstarted ones, and collections keep them; moved
// from the stack to the vector, into a managed object and back, the task
// runs at the end
TEST(AbandonedTasks_Tests, TasksInAStdVectorKeepTheirFrames) {
    StopsTheScheduler stops;
    struct Holder {
        task<int> t;
    };
    settle_heap();
    const int alive = Probe::alive;
    auto* v = new std::vector<task<int>>();
    off_frame([&] {
        for (int i = 0; i < 8; ++i) {
            v->push_back(value_of(i, Probe()));
        }
    });
    settle_heap();
    settle_heap();
    EXPECT_EQ(Probe::alive, alive + 8);
    off_frame([&] {
        task<int> t = std::move((*v)[0]);
        settle_heap();
        tracked_ptr<Holder> h = make_tracked<Holder>(Holder{std::move(t)});
        settle_heap();
        (*v)[0] = std::move(h->t);
        h = nullptr;
        settle_heap();
        task<int> back = std::move((*v)[0]);
        settle_heap();
        EXPECT_EQ(spawn(std::move(back)).wait(), 0);
        for (int i = 1; i < 8; ++i) {
            EXPECT_EQ((*v)[i].wait(), i);
        }
    });
    delete v;
    EXPECT_EQ(Probe::alive, alive);
}

TEST(AbandonedTasks_Tests, AnAbandonedGeneratorAndItsConsumerAreCollected) {
    StopsTheScheduler stops;
    settle_heap();
    const int alive = Probe::alive;
    std::atomic<int> reached = 0;
    with_channel([&](channel<int>& ch) {
        go(consumer(ch, &reached));
        reach(reached, 1);
    });
    EXPECT_EQ(Probe::alive, alive + 2);
    EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; })) << Probe::alive - alive << " of the two frames' locals live";
}

// Every destruction of a coroutine goes through one claim (core/coroutine.h:
// claim_destroy): its owner's (a task dropped: frame_ptr::destroy), its
// own end (a detached task), the sweep's (an abandoned frame), and one
// dying in a sweep beside the task that holds it (the holder's destructor
// on one helper of the sweep, the frame's on another). Four threads make
// tasks of every kind while a fifth collects without pause; every frame's
// parameter, numbered, is destroyed exactly once: none twice, none never
namespace {
    constexpr int RaceThreads = 4;
    constexpr int RacePerThread = 5000;
    std::atomic<uint8_t> race_destroyed[RaceThreads * RacePerThread];

    // Numbered; the moved-from one is no longer the number's
    struct Numbered {
        explicit Numbered(int n) noexcept
        : id(n) {
        }
        Numbered(Numbered&& o) noexcept
        : id(std::exchange(o.id, -1)) {
        }
        Numbered(const Numbered&) = delete;
        ~Numbered() {
            if (id >= 0) {
                ++race_destroyed[id];
            }
        }
        int id;
    };

    // The go'ed tasks that reached their end or their wait: the test waits
    // for all of them before it collects, so that what it checks never
    // depends on how soon the workers ran them
    std::atomic<int> race_reached = 0;

    task<> race_unstarted(Numbered n) {
        (void)n;
        co_return;
    }

    task<> race_ends(Numbered n) {
        (void)n;
        ++race_reached;
        co_return;
    }

    task<> race_waits(Numbered n, channel<int> ch) {
        (void)n;
        ++race_reached;
        (void)co_await ch.receive();
    }

    task<> race_holds(Numbered n, channel<int> ch) {
        auto child = race_unstarted(std::move(n));   // dies with this frame, in the same sweep
        ++race_reached;
        (void)co_await ch.receive();
    }
}

TEST(AbandonedTasks_Tests, EveryFrameIsDestroyedOnceWhateverRaces) {
    StopsTheScheduler stops;
    for (auto& d : race_destroyed) {
        d = 0;
    }
    race_reached = 0;
    std::atomic<bool> stop = false;
    std::thread collecting([&] {
        while (!stop) {
            collector::force_collect(true);
        }
    });
    std::vector<std::thread> makers;
    for (int t = 0; t < RaceThreads; ++t) {
        makers.emplace_back([t] {
            for (int i = 0; i < RacePerThread; ++i) {
                const int id = t * RacePerThread + i;
                switch (i % 4) {
                case 0: {   // dropped unstarted: its owner destroys it
                    auto task = race_unstarted(Numbered(id));
                    break;
                }
                case 1:   // detached, ends at once: destroys itself
                    go(race_ends(Numbered(id)));
                    break;
                case 2: {   // waits on a channel dropped with it: the sweep's
                    channel<int> ch;
                    go(race_waits(Numbered(id), ch));
                    break;
                }
                default: {   // holds an unstarted child, waits on a channel dropped with it
                    channel<int> ch;
                    go(race_holds(Numbered(id), ch));
                    break;
                }
                }
            }
        });
    }
    for (auto& m : makers) {
        m.join();
    }
    reach(race_reached, RaceThreads * RacePerThread / 4 * 3);   // every go'ed task ran to its end or its wait
    stop = true;
    collecting.join();
    auto all_once = [] {
        for (auto& d : race_destroyed) {
            if (d.load() != 1) {
                return false;
            }
        }
        return true;
    };
    collect_until(all_once);
    int never = 0, twice = 0;
    for (auto& d : race_destroyed) {
        never += d.load() == 0;
        twice += d.load() > 1;
    }
    EXPECT_EQ(twice, 0) << "frames destroyed more than once";
    EXPECT_EQ(never, 0) << "frames never destroyed";
}

// A wake from a destructor the sweep runs reaches nothing that dies in the
// same sweep (DESIGN 597, README of core rule 5): an abandoned frame whose
// local closes, at its end, a channel that dies with it, and a frame that
// waits on that channel in the same garbage. The close does nothing, so the
// waiting frame is never queued: it is destroyed by the sweep like the
// other. Woken, it would be queued while the sweep destroys and frees it,
// and run on destroyed memory: what the tests count is a frame resumed
// after its destruction (its local Intact cleared by its destructor). A
// receiver the collector kept (a stale word of a worker's stack names its
// frame) is not garbage, and its wake by the send is right: that is not
// counted, since whether it happens is the scan's, not a guarantee. Forty
// rounds: the sweep destroys the two frames in an order of its own
namespace {
    // Set while its frame lives, cleared by its destructor
    struct Intact {
        static constexpr uint64_t Live = 0x5ec0'1d5a'fe11'ba11;
        std::atomic<uint64_t> magic = Live;
        ~Intact() {
            magic.store(0, std::memory_order_relaxed);
        }
        bool live() const noexcept {
            return magic.load(std::memory_order_relaxed) == Live;
        }
    };

    std::atomic<int> woken_after_close = 0;

    struct ClosesAtItsEnd {
        channel<int> ch;
        ~ClosesAtItsEnd() {
            ch.close();
        }
    };

    task<> waits_for_a_close(channel<int> ch, std::atomic<int>* reached) {
        Probe probe;
        Intact intact;
        ++*reached;
        (void)co_await ch.receive();
        if (!intact.live()) {
            ++woken_after_close;
        }
    }

    task<> closes_at_its_end(channel<int> ch, channel<int> never, std::atomic<int>* reached) {
        ClosesAtItsEnd closer{ch};
        Probe probe;
        ++*reached;
        (void)co_await never.receive();
    }
}

TEST(AbandonedTasks_Tests, AWakeFromTheSweepReachesNoDyingFrame) {
    StopsTheScheduler stops;
    woken_after_close = 0;
    for (int round = 0; round < 40; ++round) {
        settle_heap();
        const int alive = Probe::alive;
        std::atomic<int> reached = 0;
        with_channel([&](channel<int>& ch) {
            with_channel([&](channel<int>& never) {
                go(waits_for_a_close(ch, &reached));
                go(closes_at_its_end(ch, never, &reached));
                reach(reached, 2);
            });
        });
        ASSERT_TRUE(collect_until([&] { return Probe::alive == alive; })) << "round " << round;
    }
    for (int i = 0; i < 3; ++i) {   // the workers run what was queued before these
        spawn([]() -> task<> { co_return; }).wait();
    }
    EXPECT_EQ(woken_after_close.load(), 0) << "a frame was resumed after its destruction";
}

// The same for a send (DESIGN 597): an abandoned frame whose local sends, at
// its end, into a channel that dies with it, a frame of the same garbage
// waiting to receive on it. A rendezvous hands the element to the waiter
// directly; a channel of one slot puts it in the slot and hands it on to the
// waiter found after the push. Neither wakes a dying waiter: it is destroyed
// by the sweep, its code past the receive never run. Forty rounds, half of
// each kind
namespace {
    std::atomic<int> woken_after_send = 0;

    struct SendsAtItsEnd {
        channel<int> ch;
        ~SendsAtItsEnd() {
            (void)ch.try_send(7);
        }
    };

    task<> waits_for_a_send(channel<int> ch, std::atomic<int>* reached) {
        Probe probe;
        Intact intact;
        ++*reached;
        (void)co_await ch.receive();
        if (!intact.live()) {
            ++woken_after_send;
        }
    }

    task<> sends_at_its_end(channel<int> ch, channel<int> never, std::atomic<int>* reached) {
        SendsAtItsEnd sender{ch};
        Probe probe;
        ++*reached;
        (void)co_await never.receive();
    }

    template<class F>
    SGCL_NOINLINE void with_channels(size_t capacity, F f) {
        channel<int> ch(capacity);
        channel<int> never;
        f(ch, never);
    }
}

TEST(AbandonedTasks_Tests, ASendFromTheSweepReachesNoDyingFrame) {
    StopsTheScheduler stops;
    woken_after_send = 0;
    for (int round = 0; round < 40; ++round) {
        settle_heap();
        const int alive = Probe::alive;
        std::atomic<int> reached = 0;
        with_channels(round % 2, [&](channel<int>& ch, channel<int>& never) {
            go(waits_for_a_send(ch, &reached));
            go(sends_at_its_end(ch, never, &reached));
            reach(reached, 2);
        });
        ASSERT_TRUE(collect_until([&] { return Probe::alive == alive; })) << "round " << round;
    }
    for (int i = 0; i < 3; ++i) {   // the workers run what was queued before these
        spawn([]() -> task<> { co_return; }).wait();
    }
    EXPECT_EQ(woken_after_send.load(), 0) << "a frame was resumed after its destruction";
}

// The state dies first (frame-roots-fix): the sweep destroys the objects of
// one page after another, in an order of its own, and the destructor of a
// channel's state runs before the destructor of the frame that sends into
// it when the state's page comes first. A send that looks at the state's
// waiters before its test of a dying state then reads the queue the state's
// destructor emptied: a crash on the collector's thread (tests_async
// --gtest_shuffle --gtest_random_seed=636, the queue's first node at
// 0x18). A send into the ring of a destroyed state constructs its element
// in memory nothing destroys again: the element leaks. Two thousand senders
// in one sweep, each with a channel of its own and a receiver waiting on
// it, on as many pages of states and of frames, so that the sweep meets
// states before frames; the element counts its live copies: none may be
// left, nor any receiver woken. A rendezvous in one half, a channel of one
// slot in the other. A receiver kept by a stale word is woken rightly, as
// above; only a resume after destruction counts
namespace {
    std::atomic<int> elements_alive = 0;
    std::atomic<int> woken_in_order = 0;

    // An element that counts its live copies (a moved-from one is none)
    struct Counted {
        bool real = true;
        Counted() noexcept {
            ++elements_alive;
        }
        Counted(Counted&& o) noexcept
        : real(std::exchange(o.real, false)) {
        }
        Counted(const Counted& o) noexcept
        : real(o.real) {
            if (real) {
                ++elements_alive;
            }
        }
        Counted& operator=(Counted&& o) noexcept {
            if (real) {
                --elements_alive;
            }
            real = std::exchange(o.real, false);
            return *this;
        }
        ~Counted() {
            if (real) {
                --elements_alive;
            }
        }
    };

    struct SendsCountedAtItsEnd {
        channel<Counted> ch;
        ~SendsCountedAtItsEnd() {
            (void)ch.try_send(Counted());
        }
    };

    task<> waits_for_counted(channel<Counted> ch, std::atomic<int>* reached) {
        Intact intact;
        ++*reached;
        (void)co_await ch.receive();
        if (!intact.live()) {
            ++woken_in_order;
        }
    }

    task<> sends_counted_at_its_end(channel<Counted> ch, channel<int> never, std::atomic<int>* reached) {
        SendsCountedAtItsEnd sender{ch};
        ++*reached;
        (void)co_await never.receive();
    }

    SGCL_NOINLINE void abandon_counted_pair(size_t capacity, std::atomic<int>* reached) {
        channel<Counted> ch(capacity);
        channel<int> never;
        go(waits_for_counted(ch, reached));
        go(sends_counted_at_its_end(ch, never, reached));
    }
}

TEST(AbandonedTasks_Tests, ASendIntoAStateDestroyedFirstTouchesNothingOfIt) {
    StopsTheScheduler stops;
    constexpr int Pairs = 2000;
    woken_in_order = 0;
    settle_heap();
    const int before = elements_alive;
    std::atomic<int> reached = 0;
    for (int i = 0; i < Pairs; ++i) {
        abandon_counted_pair(size_t(i % 2), &reached);
    }
    reach(reached, 2 * Pairs);
    EXPECT_TRUE(collect_until([&] { return elements_alive.load() == before; })) << elements_alive.load() - before << " elements left in destroyed states";
    for (int i = 0; i < 3; ++i) {
        spawn([]() -> task<> { co_return; }).wait();
    }
    EXPECT_EQ(woken_in_order.load(), 0) << "a frame was resumed after its destruction";
}

// The operations a select, a watch's update and the queries reach (the
// frame-roots-fix review: D1-D3), from the local of an abandoned frame, on
// a state that dies with it, beside a frame of the same garbage waiting on
// it: nothing of the state is touched, so nothing is woken and nothing read
// of a state its destructor emptied. Two thousand pairs in one sweep each, as
// above (the order of the sweep is its own); what counts is a frame resumed
// after its destruction and the locals destroyed once
namespace {
    std::atomic<int> resumed_destroyed = 0;

    // A receive case of a select that does not wait (otherwise), at the end
    struct SelectsAtItsEnd {
        channel<int> ch;
        ~SelectsAtItsEnd() {
            (void)select(ch.on_receive([](optional<int>) {}), otherwise([] {})).wait();
        }
    };

    // A change of a watch, at the end
    struct UpdatesAtItsEnd {
        watch<int> w;
        ~UpdatesAtItsEnd() {
            (void)w.update([](int& v) { ++v; });
        }
    };

    // The queries of a channel, at the end
    struct AsksAtItsEnd {
        channel<int> ch;
        ~AsksAtItsEnd() {
            volatile bool all = ch.empty() && ch.size() == 0 && ch.closed();
            (void)all;
        }
    };

    // A sender waiting on a rendezvous: what a receive would release
    task<> sends_and_waits(channel<int> ch, std::atomic<int>* reached) {
        Probe probe;
        Intact intact;
        ++*reached;
        (void)co_await ch.send(1);
        if (!intact.live()) {
            ++resumed_destroyed;
        }
    }

    task<> waits_for_a_change(watch<int> w, std::atomic<int>* reached) {
        Probe probe;
        Intact intact;
        auto r = w.subscribe();
        ++*reached;
        (void)co_await r.changed();
        if (!intact.live()) {
            ++resumed_destroyed;
        }
    }

    template<class Local, class H>
    task<> does_at_its_end(H h, channel<int> never, std::atomic<int>* reached) {
        Local local{h};
        Probe probe;
        ++*reached;
        (void)co_await never.receive();
    }

    template<class H, class Waiter, class Local>
    SGCL_NOINLINE void abandon_pair(Waiter waiter, std::atomic<int>* reached) {
        H h;
        channel<int> never;
        go(waiter(h, reached));
        go(does_at_its_end<Local>(h, never, reached));
    }

    template<class H, class Local, class Waiter>
    void pairs_in_one_sweep(Waiter waiter) {
        constexpr int Pairs = 2000;
        resumed_destroyed = 0;
        settle_heap();
        const int alive = Probe::alive;
        std::atomic<int> reached = 0;
        for (int i = 0; i < Pairs; ++i) {
            abandon_pair<H, Waiter, Local>(waiter, &reached);
        }
        reach(reached, 2 * Pairs);
        EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; })) << Probe::alive - alive << " locals left";
        for (int i = 0; i < 3; ++i) {
            spawn([]() -> task<> { co_return; }).wait();
        }
        EXPECT_EQ(resumed_destroyed.load(), 0) << "a frame was resumed after its destruction";
    }
}

TEST(AbandonedTasks_Tests, ASelectFromTheSweepTouchesNoDyingChannel) {
    StopsTheScheduler stops;
    pairs_in_one_sweep<channel<int>, SelectsAtItsEnd>([](channel<int> ch, std::atomic<int>* reached) { return sends_and_waits(ch, reached); });
}

TEST(AbandonedTasks_Tests, AnUpdateFromTheSweepTouchesNoDyingWatch) {
    StopsTheScheduler stops;
    pairs_in_one_sweep<watch<int>, UpdatesAtItsEnd>([](watch<int> w, std::atomic<int>* reached) { return waits_for_a_change(w, reached); });
}

TEST(AbandonedTasks_Tests, TheQueriesFromTheSweepTouchNoDyingChannel) {
    StopsTheScheduler stops;
    pairs_in_one_sweep<channel<int>, AsksAtItsEnd>([](channel<int> ch, std::atomic<int>* reached) { return sends_and_waits(ch, reached); });
}

// The state destroyed first, by choice (DESIGN 599). The tests above leave
// the order to the sweep, which destroys the objects of one page after
// another, on several threads; a Debug build names the channel's state to
// the sweep (collector_debug.h: sweep_first), so that its destructor runs
// before every other of that sweep, and an operation of a later destructor
// meets the state destroyed every time: a look at its queue of waiters
// reads the head its destructor nulled (a crash), a send into its slot
// constructs an element nothing destroys again (a leak the element
// counts). A Release build runs the same rounds in an order of the sweep's
// own. Two cases, each with a send into a rendezvous and into a channel of
// one slot, a close, a select's receive case and the queries:
//   - the local of an abandoned frame (DESIGN 597), a frame of the same
//     garbage waiting on the channel;
//   - the member of a managed object whose destructor does the same
//     (DESIGN 599: the dying check covers every destructor the sweep runs,
//     not only a frame's), nothing else of that garbage a frame: no
//     coroutine is destroyed in its sweep.
// Each round waits for its garbage by collections and checks that the
// request was taken, so that the order did happen
namespace {
    // The channel's state named to the sweep (a Debug build), from a frame
    // of its own: the address leaves no word on the test's stack
    template<class T>
    SGCL_NOINLINE void destroy_first(const channel<T>& ch) {
#if !defined(NDEBUG)
        sgcl::detail::sweep_first(sgcl::detail::HandleWord::word(ch).get());
#else
        (void)ch;
#endif
    }

    bool destroyed_first() {
#if !defined(NDEBUG)
        return sgcl::detail::swept_first();
#else
        return true;
#endif
    }

    // What a destructor does to a channel<int> at its end, beside the
    // send of a counted element (SendsCountedAtItsEnd)
    enum class Op { SendRendezvous, SendSlot, Close, Select, Ask };

    // The waiter of the frame case: a receiver for a send or a close, a
    // sender on a rendezvous for a select's receive and the queries
    task<> waits_on(channel<int> ch, bool sender, std::atomic<int>* reached) {
        Probe probe;
        Intact intact;
        ++*reached;
        if (sender) {
            (void)co_await ch.send(1);
        } else {
            (void)co_await ch.receive();
        }
        if (!intact.live()) {
            ++resumed_destroyed;
        }
    }

    template<class Local, class T>
    SGCL_NOINLINE void abandon_state_first(size_t capacity, bool counted_waiter, bool sender, std::atomic<int>* reached) {
        channel<T> ch(capacity);
        channel<int> never;
        if constexpr (std::is_same_v<T, Counted>) {
            (void)counted_waiter;
            (void)sender;
            go(waits_for_counted(ch, reached));
        } else {
            go(waits_on(ch, sender, reached));
        }
        go(does_at_its_end<Local>(ch, never, reached));
        reach(*reached, 2);
        destroy_first(ch);
    }

    // A managed object holding the channel, its destructor the Local's
    template<class Local, class T>
    struct Holds {
        Local local;
        Probe probe;
        explicit Holds(const channel<T>& ch)
        : local{ch} {
        }
    };

    template<class Local, class T>
    SGCL_NOINLINE void drop_holder_state_first(size_t capacity) {
        channel<T> ch(capacity);
        tracked_ptr<Holds<Local, T>> h = make_tracked<Holds<Local, T>>(ch);   // tracked: a unique_ptr would destroy it here
        destroy_first(ch);
    }

    void state_first_rounds(bool frames, Op op) {
        constexpr int Rounds = 4;
        resumed_destroyed = 0;
        woken_in_order = 0;
        for (int round = 0; round < Rounds; ++round) {
            settle_heap();
            const int alive = Probe::alive;
            const int elements = elements_alive;
            std::atomic<int> reached = 0;
            if (frames) {
                switch (op) {
                case Op::SendRendezvous: abandon_state_first<SendsCountedAtItsEnd, Counted>(0, true, false, &reached); break;
                case Op::SendSlot: abandon_state_first<SendsCountedAtItsEnd, Counted>(1, true, false, &reached); break;
                case Op::Close: abandon_state_first<ClosesAtItsEnd, int>(0, false, false, &reached); break;
                case Op::Select: abandon_state_first<SelectsAtItsEnd, int>(0, false, true, &reached); break;
                case Op::Ask: abandon_state_first<AsksAtItsEnd, int>(0, false, true, &reached); break;
                }
            } else {
                switch (op) {
                case Op::SendRendezvous: drop_holder_state_first<SendsCountedAtItsEnd, Counted>(0); break;
                case Op::SendSlot: drop_holder_state_first<SendsCountedAtItsEnd, Counted>(1); break;
                case Op::Close: drop_holder_state_first<ClosesAtItsEnd, int>(0); break;
                case Op::Select: drop_holder_state_first<SelectsAtItsEnd, int>(0); break;
                case Op::Ask: drop_holder_state_first<AsksAtItsEnd, int>(0); break;
                }
            }
            // the request taken as well: a state kept one sweep longer than
            // its users (a stale word) dies in a later sweep, alone, and is
            // destroyed first there (the sweep-flag review, low)
            ASSERT_TRUE(collect_until([&] { return Probe::alive == alive && destroyed_first(); })) << "round " << round << ": " << Probe::alive - alive << " locals left, the state " << (destroyed_first() ? "" : "not ") << "destroyed";
            EXPECT_EQ(elements_alive.load(), elements) << "round " << round << ": an element left in a destroyed state";
        }
        for (int i = 0; i < 3; ++i) {   // the workers run what was queued before these
            spawn([]() -> task<> { co_return; }).wait();
        }
        EXPECT_EQ(resumed_destroyed.load() + woken_in_order.load(), 0) << "a frame was resumed after its destruction";
    }
}

TEST(AbandonedTasks_Tests, AFramesLocalMeetsItsChannelsStateDestroyedFirst) {
    StopsTheScheduler stops;
    for (auto op : {Op::SendRendezvous, Op::SendSlot, Op::Close, Op::Select, Op::Ask}) {
        SCOPED_TRACE(int(op));
        state_first_rounds(true, op);
    }
}

TEST(AbandonedTasks_Tests, AManagedObjectsDestructorMeetsItsChannelsStateDestroyedFirst) {
    StopsTheScheduler stops;
    for (auto op : {Op::SendRendezvous, Op::SendSlot, Op::Close, Op::Select, Op::Ask}) {
        SCOPED_TRACE(int(op));
        state_first_rounds(false, op);
    }
}
