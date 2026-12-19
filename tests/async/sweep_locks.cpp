//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The locks of async that a destructor run by the sweep takes: no managed
// memory is allocated while one is held (RULES 3.8, DESIGN 686). Each test
// forces a full collection at the point where the code used to allocate
// under the lock, through the library's test hook, while a destructor in
// that collection's sweep wants the same lock: under the lock the two
// waited for each other for good. Each runs in a process of its own with
// an alarm, so a hang ends the process and fails the test.
#include <tests/types.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <unistd.h>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    // A lease kept by a managed object nothing holds: garbage, ended by the
    // sweep of the next full collection (a pool of plain data: the lease
    // gives its resource back, through put and the pool's lock)
    struct LeaseHolder {
        explicit LeaseHolder(async::pool<long>::lease l)
        : l(std::move(l)) {
        }

        ~LeaseHolder() {
            ++destroyed;
        }

        async::pool<long>::lease l;
        inline static std::atomic<int> destroyed = {0};
    };

    SGCL_NOINLINE tracked_ptr<void> lease_holder(async::pool<long>::lease l) {
        return make_tracked<LeaseHolder>(std::move(l));
    }

    // The hook: on its first call after it is armed, the holder the test
    // keeps dropped (garbage from that moment only: a cycle of the
    // collector's own sweeps it while the hook waits, as the hook's does)
    // and one full collection; the sweep's own call of the hook passes
    std::atomic<bool> collect_armed = {false};
    tracked_ptr<void>* to_drop = nullptr;   // a local of the test's frame

    // rules-lint: ok W3: called inside the operation the test makes (the library's room hooks, the select's stall case, an element's move) or on a fresh thread of its own, never from the counting frame: its frame lies over that operation's live frames, and the dead ones below it are of calls made after arm cleared the stack, none holding the holder, which only *to_drop reaches and this nulls before the collection
    void collect_once() noexcept {
        if (collect_armed.exchange(false)) {
            *to_drop = nullptr;
            collector::force_collect(true);
        }
    }

    // Armed for the holder `h`, its stale copies below the test's frame
    // cleared: forced inline, so that the clearing runs from the test's own
    // frame (a frame of its own would lie on the dead frame of the call
    // that made the holder just before, lease_holder's or guard_holder's,
    // and keep the words of it that it never writes; DESIGN 1115, 1121,
    // rules_lint W3)
    SGCL_ALWAYS_INLINE void arm(tracked_ptr<void>& h) {
        collector::clear_stack(SIZE_MAX);
        to_drop = &h;
        collect_armed = true;
    }

    // A mutex's guard kept by a managed object nothing holds: its end in the
    // sweep unlocks the mutex and wakes the task waiting for it
    struct GuardHolder {
        explicit GuardHolder(async::mutex::guard g)
        : g(std::move(g)) {
        }

        ~GuardHolder() {
            ++destroyed;
        }

        async::mutex::guard g;
        inline static std::atomic<int> destroyed = {0};
    };

    SGCL_NOINLINE tracked_ptr<void> guard_holder(const async::mutex& m) {
        return make_tracked<GuardHolder>(m.scoped_lock().wait());
    }

    async::task<> lock_waiter(async::mutex m, std::atomic<int>* got) {
        auto g = co_await m.scoped_lock();
        ++*got;
    }

    // A runner of a singleflight call whose f waits on a channel that only
    // a managed holder keeps, with the runner's task: the holder dropped,
    // the runner's frame is abandoned (DESIGN 597) and the sweep ends its
    // call, through the shard's lock
    std::atomic<int> runner_waits = {0};
    std::atomic<int> runner_gone = {0};

    struct RunnerMark {
        ~RunnerMark() {
            ++runner_gone;
        }
    };

    struct ChannelHolder {
        async::channel<int> ch;
        async::task<> runner;   // the runner's frame, held until the holder is dropped
    };

    async::task<int> hang_on(async::channel<int> ch) {
        ++runner_waits;
        auto v = co_await ch.receive();
        co_return v.value_or(0);
    }

    async::task<> abandoned_runner(async::singleflight flights, string key, async::channel<int> ch) {
        RunnerMark mark;
        (void)co_await flights.run(key, [ch] { return hang_on(ch); });
    }

    SGCL_NOINLINE tracked_ptr<void> start_runner(const async::singleflight& flights, const string& key) {
        tracked_ptr<ChannelHolder> h = make_tracked<ChannelHolder>();
        h->runner = async::spawn(abandoned_runner(flights, key, h->ch));
        return h;
    }


    async::task<int> long_call() {
        co_await async::sleep(1h);
        co_return 1;
    }

    async::task<int> long_caller(async::singleflight flights, string key) {
        co_return co_await flights.run(key, [] { return long_call(); });
    }

    // Keys whose calls lie in the shard of `of` (FlightTable::shard)
    string key_in_shard_of(const string& of, int& next) {
        auto shard = [](const string& k) {
            size_t h = async::detail::flight_hash(k);
            return (h ^ (h >> 17)) & (async::detail::FlightTable::Shards - 1);
        };
        for (;;) {
            string k = to_string(next++);
            if (shard(k) == shard(of)) {
                return k;
            }
        }
    }

    constexpr unsigned HangSeconds = 20;   // a net: the collection takes milliseconds, a deadlock never ends
}

// A lease's end grows the idle list (empty: no room): the room was made
// under the pool's lock, and at the memory ceiling that allocation waits for
// a full collection whose sweep ends another lease of the pool, which takes
// the same lock (fix-async-sweep, DESIGN 676 point 5). The room is made
// before the lock now: the sweep's return goes through, then this one
TEST(SweepLocks_DeathTest, APoolsIdleListGrowsOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        long n = 0;
        async::pool<long> p([&n] { return ++n; }, async::pool_options{.max_size = 4, .max_idle = 4});
        auto a = p.get().wait();
        auto b = p.get().wait();
        if (!a || !b) {
            std::_Exit(2);
        }
        tracked_ptr<void> holder = lease_holder(std::move(*b));
        arm(holder);
        async::detail::pool_room_test_hook.store(collect_once);
        {
            auto last = std::move(*a);   // its end: the idle list grows, the hook's collection sweeps the other lease
        }
        async::detail::pool_room_test_hook.store(nullptr);
        if (collect_armed || LeaseHolder::destroyed != 1) {
            std::fprintf(stderr, "armed %d destroyed %d idle %zu\n", (int)collect_armed.load(), LeaseHolder::destroyed.load(), p.idle());
            std::_Exit(3);   // the hook not reached, or the garbage lease not swept by its collection
        }
        if (p.idle() != 2 || p.size() != 2) {
            std::_Exit(4);
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// A get of a timed pool finds expired resources to drop: the room for them
// was made under the pool's lock; the same wait as above with a lease swept
// meanwhile (its resource expired too: dropped, its permit freed). The room
// is made before the lock now, and the get takes the lock again
TEST(SweepLocks_DeathTest, APoolsRoomForTheExpiredIsMadeOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        async::manual_clock clock;
        clock.install();
        long n = 0;
        async::pool<long> p([&n] { return ++n; }, async::pool_options{.max_size = 4, .max_idle = 4, .max_lifetime = 1h});
        auto a = p.get().wait();
        auto b = p.get().wait();
        auto c = p.get().wait();
        if (!a || !b || !c) {
            std::_Exit(2);
        }
        {
            auto la = std::move(*a);
            auto lb = std::move(*b);
        }   // two idle
        tracked_ptr<void> holder = lease_holder(std::move(*c));
        clock.advance(2h);   // all three past their lifetime
        arm(holder);
        async::detail::pool_room_test_hook.store(collect_once);
        auto d = p.get().wait();   // the two expired dropped: room for them, the hook's collection sweeps c's lease
        async::detail::pool_room_test_hook.store(nullptr);
        if (!d || collect_armed || LeaseHolder::destroyed != 1) {
            std::_Exit(3);
        }
        if (**d != 4 || p.idle() != 0 || p.size() != 1) {
            std::_Exit(4);   // a new resource: the expired dropped, the swept one too
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// A start of the workers with more of them than rings (a set_workers after a
// stop) made the rings under the scheduler's lifecycle lock; at the memory
// ceiling that allocation waits for a full collection whose sweep ends a
// guard, whose unlock wakes a task, and the wake of a task with the workers
// stopped starts them: the same lock. The rings are made before the lock
// now: the sweep's start goes through, and this one finds the workers running
TEST(SweepLocks_DeathTest, ASchedulersStartMakesItsRingsOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        async::scheduler::set_workers(1);
        async::mutex m;
        tracked_ptr<void> holder = guard_holder(m);   // locked, by a guard the holder keeps
        std::atomic<int> got = {0};
        async::go(lock_waiter(m, &got));
        async::detail::wait_for_idle_workers();   // the task waits for the mutex
        async::scheduler::stop();                  // the task stays suspended
        async::scheduler::set_workers(2);          // the next start makes a ring
        arm(holder);
        async::detail::scheduler_room_test_hook.store(collect_once);
        unsigned workers = async::scheduler::workers();   // the start: the hook's collection sweeps the guard
        async::detail::scheduler_room_test_hook.store(nullptr);
        if (collect_armed || GuardHolder::destroyed != 1 || workers != 2) {
            std::fprintf(stderr, "armed %d destroyed %d workers %u\n", (int)collect_armed.load(), GuardHolder::destroyed.load(), workers);
            std::_Exit(3);
        }
        for (int i = 0; i < 2000 && got.load() == 0; ++i) {
            std::this_thread::sleep_for(10ms);   // a net of 20 s: the woken task runs on a worker at once
        }
        if (got.load() != 1) {
            std::_Exit(4);
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// A call that fills its shard's buckets (eight calls in flight there) grows
// them: the buckets are made before the shard's lock, as the call itself
// is, and the end of a call in a sweep takes that lock as any end does
// (DESIGN 686). The full collection forced where the buckets are made
// sweeps an abandoned runner of the same shard, whose end takes the lock:
// were anything allocated under it, the two would wait for each other. The
// base made the map's node under the lock and kept its end in a sweep off
// the lock (DESIGN 676): it does not hang, but leaves the runner's entry in
// the table (exit 4: 8 calls linked, not 7)
TEST(SweepLocks_DeathTest, ASingleflightShardGrowsOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        async::manual_clock clock;
        clock.install();
        async::singleflight flights;
        const string k = "k";
        tracked_ptr<void> holder = start_runner(flights, k);
        for (int i = 0; i < 20000 && runner_waits.load() == 0; ++i) {
            std::this_thread::sleep_for(1ms);
        }
        int next = 0;
        vector<async::task<int>> held;
        for (int i = 0; i < 7; ++i) {   // with the runner's, eight calls in its shard: its buckets full
            held.push_back(async::spawn(long_caller(flights, key_in_shard_of(k, next))));
        }
        async::detail::wait_for_idle_workers();
        if (runner_waits.load() != 1 || async::detail::FlightAccess::calls(flights) != 8) {
            std::_Exit(2);
        }
        if (runner_gone.load() != 0) {
            std::_Exit(5);
        }
        arm(holder);   // the runner abandoned in the hook: a sweep then ends it
        async::detail::flight_room_test_hook.store(collect_once);
        int v = flights.run(key_in_shard_of(k, next), [] { return 5; }).wait();   // the ninth: the buckets grow, the hook's collection sweeps the runner
        async::detail::flight_room_test_hook.store(nullptr);
        if (v != 5 || collect_armed || runner_gone.load() != 1) {
            std::fprintf(stderr, "v %d armed %d gone %d\n", v, (int)collect_armed.load(), runner_gone.load());
            std::_Exit(3);
        }
        if (async::detail::FlightAccess::calls(flights) != 7) {
            std::_Exit(4);   // the runner's call out by its end in the sweep, the ninth by its own
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// async::delay_queue's lock (DESIGN 1509): a destructor the sweep runs that
// closes a queue it holds takes the queue's lock (http::uploads' state does:
// its queue lives on while the sweeper task holds it). The queue made
// managed memory under that lock: its values' larger table (an element that
// may hold a tracked word: a managed vector), the room for the elements a
// close drops, a new timer. Each is made with the lock let go now
// (async::detail::delay_room_test_hook stands there); the hook's collection
// sweeps a holder that closes the queue, which goes through, and the
// operation finds the queue closed at its next hold. On the base the
// allocation lay under the lock: the same collection there waited for the
// sweep, which waited for the lock (the old code's run: the hooks at the
// base's allocations, under the lock, killed by the alarm)
namespace {
    // A queue's holder that closes it when the sweep destroys it, as
    // http::uploads' state does (its wake quiet: rule 5 of async)
    template<class T>
    struct QueueCloser {
        explicit QueueCloser(const async::delay_queue<T>& q)
        : q(q) {
        }

        ~QueueCloser() {
            async::detail::QuietWakes quiet;
            q.close();
            ++destroyed;
        }

        async::delay_queue<T> q;
        inline static std::atomic<int> destroyed = {0};
    };

    template<class T>
    SGCL_NOINLINE tracked_ptr<void> queue_closer(const async::delay_queue<T>& q) {
        return make_tracked<QueueCloser<T>>(q);
    }
}

// The first insert of an element holding a tracked word grows the values'
// table (a managed vector): made before the lock now
TEST(SweepLocks_DeathTest, ADelayQueuesValuesGrowOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        async::delay_queue<string> q;
        tracked_ptr<void> holder = queue_closer(q);
        arm(holder);
        async::detail::delay_room_test_hook.store(collect_once);
        auto k = q.insert(string("a"), 1h);   // the table grows: the hook's collection sweeps the holder, which closes the queue
        async::detail::delay_room_test_hook.store(nullptr);
        if (collect_armed || QueueCloser<string>::destroyed != 1) {
            std::fprintf(stderr, "armed %d destroyed %d\n", (int)collect_armed.load(), QueueCloser<string>::destroyed.load());
            std::_Exit(3);
        }
        if (k != async::delay_queue<string>::key() || !q.closed() || q.size() != 0) {
            std::_Exit(4);   // the insert's next hold found the queue closed: the value dropped
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// A close that drops elements not due, each holding a tracked word, makes
// room for them (a managed vector) before the lock now; the holder's close
// in the hook's sweep closes first, and this one finds the queue closed
TEST(SweepLocks_DeathTest, ADelayQueuesCloseMakesItsRoomOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        async::delay_queue<string> q;
        for (int i = 0; i < 3; ++i) {
            q.insert(to_string(i), 1h);
        }
        tracked_ptr<void> holder = queue_closer(q);
        arm(holder);
        async::detail::delay_room_test_hook.store(collect_once);
        q.close();   // room for the three: the hook's collection sweeps the holder, whose close drops them
        async::detail::delay_room_test_hook.store(nullptr);
        if (collect_armed || QueueCloser<string>::destroyed != 1) {
            std::fprintf(stderr, "armed %d destroyed %d\n", (int)collect_armed.load(), QueueCloser<string>::destroyed.load());
            std::_Exit(3);
        }
        if (!q.closed() || q.size() != 0 || q.next()) {
            std::_Exit(4);
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// An insert of the first element not due arms the queue's timer: a managed
// Timer, made before the lock now, and never put in a heap when the queue
// closed meanwhile
TEST(SweepLocks_DeathTest, ADelayQueuesTimerIsMadeOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        async::delay_queue<int> q;   // plain values: the timer alone is managed memory
        tracked_ptr<void> holder = queue_closer(q);
        arm(holder);
        async::detail::delay_room_test_hook.store(collect_once);
        auto k = q.insert(1, 1h);   // inserted, then the timer made: the hook's collection sweeps the holder, which closes the queue
        async::detail::delay_room_test_hook.store(nullptr);
        if (collect_armed || QueueCloser<int>::destroyed != 1) {
            std::fprintf(stderr, "armed %d destroyed %d\n", (int)collect_armed.load(), QueueCloser<int>::destroyed.load());
            std::_Exit(3);
        }
        if (k == async::delay_queue<int>::key() || !q.closed() || q.size() != 0) {
            std::_Exit(4);   // inserted before the close, dropped by it
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// The way of http::uploads' sweeper: a take of a due element arms the timer
// for the next one (a receive's look on a worker, try_receive here), while
// the queue's last other holder is swept and closes it. The timer is made
// after the take's lock now
TEST(SweepLocks_DeathTest, ADelayQueuesTakeArmsItsTimerOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        alarm(HangSeconds);
        async::delay_queue<int> q;
        q.insert(1, 0ms);   // due: no timer
        q.insert(2, 1h);    // behind a due one: no timer either
        tracked_ptr<void> holder = queue_closer(q);
        arm(holder);
        async::detail::delay_room_test_hook.store(collect_once);
        auto v = q.try_receive();   // takes 1, arms for 2: the hook's collection sweeps the holder, which closes the queue
        async::detail::delay_room_test_hook.store(nullptr);
        if (collect_armed || QueueCloser<int>::destroyed != 1) {
            std::fprintf(stderr, "armed %d destroyed %d\n", (int)collect_armed.load(), QueueCloser<int>::destroyed.load());
            std::_Exit(3);
        }
        if (v != optional<int>(1) || !q.closed() || q.size() != 0) {
            std::_Exit(4);
        }
        std::exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

// A serving hold met a select's case it could not claim at once: a select
// still registering (its next case's push makes a node of that waiters'
// list, managed memory) or a case another channel's taker holds (which may
// allocate before it lets the case go: a new timer, a stored exception).
// The hold waited for it with the queue's lock held (DESIGN 1509, the
// review's D2): at the memory ceiling the select's allocation waits for a
// full collection, whose sweep runs a holder that closes the queue and waits
// for that lock. The hold now ends its batch and waits with the lock let
// go of. The select's step is held by the test itself (a SelectState left in
// that state, its case pushed onto the queue's list through Select's
// friendship, a test device), and the collection it would wait for is run
// while the serving thread waits; on the base the sweep's close waited for
// the lock until the net
namespace sgcl::inline v1::async::detail {
    struct SweepLocksSelectTag {};

    template<>
    class Select<SweepLocksSelectTag> {
    public:
        // A channel's waiter, private to its state (Select is its friend)
        template<class T>
        using ChannelWaiter = typename ChannelState<T>::Waiter;

        template<class S, class W>
        static void push(S& s, const W& w) {
            s._receivers.push(w);
        }

        template<class S, class W>
        static void push_sender(S& s, const W& w) {
            s._senders.push(w);
        }
    };
}

namespace {
    // The serving thread meets a case left in `state`; 0 when the sweep's
    // close went through while it waited, 3 when the close waited for the
    // lock until the net
    [[noreturn]] void a_serve_meets_a_case(int state) {
        alarm(3 * HangSeconds);
        async::delay_queue<int> q;
        tracked_ptr<void> holder = queue_closer(q);
        auto& word = sgcl::detail::HandleWord::word(q);   // the queue's state
        using State = std::remove_reference_t<decltype(*word)>;
        tracked_ptr<async::detail::SelectState> st = make_tracked<async::detail::SelectState>();
        st->state.store(state, std::memory_order_relaxed);
        tracked_ptr<typename State::Waiter> w = make_tracked<typename State::Waiter>();
        w->select = st;
        w->index = 0;
        async::detail::Select<async::detail::SweepLocksSelectTag>::push(*word, w);
        if (async::detail::DelayAccess::receiver_entries(q) != 1) {
            std::_Exit(5);
        }
        std::thread server([&q] {
            q.insert(1, 0ms);   // due: the serve pops the case and cannot claim it
        });
        for (int i = 0; i < 2000 && async::detail::DelayAccess::receiver_entries(q) != 0; ++i) {
            std::this_thread::sleep_for(1ms);
        }
        if (async::detail::DelayAccess::receiver_entries(q) != 0) {
            std::_Exit(6);   // the serve never took the case
        }
        std::this_thread::sleep_for(50ms);   // into the wait (not the verdict)
        arm(holder);
        std::atomic<bool> done{false};
        std::thread collecting([&done] {
            collect_once();   // the holder dropped, a full collection: its sweep closes the queue
            done = true;
        });
        for (unsigned i = 0; i < 100 * HangSeconds && !done.load(); ++i) {
            std::this_thread::sleep_for(10ms);
        }
        if (!done.load()) {
            std::fprintf(stderr, "the sweep's close waited %u s for the lock a serving hold keeps\n", HangSeconds);
            std::_Exit(3);
        }
        st->state.store(async::detail::SelectState::Cancelled, std::memory_order_release);   // the select gives up its case: the serve drops it
        server.join();
        collecting.join();
        if (QueueCloser<int>::destroyed != 1 || !q.closed() || q.size() != 1) {
            std::fprintf(stderr, "destroyed %d closed %d size %zu\n", QueueCloser<int>::destroyed.load(), (int)q.closed(), q.size());
            std::_Exit(4);   // closed by the sweep, the due element kept for a receiver after the close
        }
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, AServeWaitsForARegisteringSelectWithItsLockLetGo) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_serve_meets_a_case(async::detail::SelectState::Registering), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, AServeWaitsForACaseInAnotherTakersHandWithItsLockLetGo) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_serve_meets_a_case(async::detail::SelectState::Claimed), ::testing::ExitedWithCode(0), "");
}

// A select still registering, or a select's case in another taker's hand,
// met by an operation a destructor of the sweep runs (package 1518). A
// select pushes one waiter a case, each push a node of that list (managed
// memory), and its state stays Registering from the first push to its
// publication after the look; a claim that finds a case Registering waited
// for the publication with no bound (channel.h, _claim_registering), and a
// close that finds a case Claimed waited for the taker (_close_claimed_case).
// At the memory ceiling the select's next push, or the taker's allocation,
// waits for a full collection (collect_for_allocation: wait_for_allocation,
// force_collect(true)); when that collection's sweep runs a destructor that
// closes the select's queue, or inserts a due element into it, the sweep
// waits for the select and the select for the sweep. No lock is in the ring.
//
// The wait at the ceiling is stood in by the same call at the same point:
// a case of the test's own (StallCase) whose channel's push runs the full
// collection (collect_once) where the node's allocation would wait for it,
// the second case of the select, after a real queue's; for the taker, its
// element's move, inside the window where the taker held the case. A net
// (RingNet) ends the process with the report of where each side stands,
// never a hang of the test program
namespace {
    // The two sides of a ring, counted where each enters and leaves the
    // call the report names
    std::atomic<int> sweep_in = {0};    // the swept holder's call (a close, an insert)
    std::atomic<int> sweep_out = {0};
    std::atomic<int> waiter_in = {0};   // the select's or the taker's thread inside the collection its step asked for
    std::atomic<int> waiter_out = {0};
    std::atomic<const async::detail::SelectState*> select_state = {nullptr};   // the select's state, read by the report

    // collect_once from the waiting side, counted
    void collect_counted() noexcept {
        ++waiter_in;
        collect_once();
        ++waiter_out;
    }

    // A receive case nothing ever comes on and nobody closes, whose push
    // stands for a push at the memory ceiling (on_push) and whose look
    // runs a step of the test (on_look) between the select's look at the
    // cases before it and its publication; what select.h asks of a
    // receive case's channel
    struct StallChannel {
        using value_type = int;
        using Waiter = async::detail::Select<async::detail::SweepLocksSelectTag>::ChannelWaiter<int>;
        using WaiterPtr = tracked_ptr<Waiter>;

        struct Receivers {
            void push(const WaiterPtr& w) noexcept {
                select_state.store(w->select.get());
                if (!first) {
                    first = w;   // the first round's case: a taker's entry of that round (the stale entry of a later round)
                }
                if (on_push) {
                    on_push();
                }
            }

            void died(uint32_t = 1) noexcept {
            }

            void (*on_push)() noexcept = nullptr;
            WaiterPtr first;   // on the stack of the select's thread, with the channel
        };

        optional<int> _try_receive() noexcept {
            return nullopt;
        }

        bool _something_to_receive() const noexcept {
            if (on_look) {
                on_look();
            }
            return false;
        }

        bool _is_closed() const noexcept {
            return false;
        }

        optional<int> _receive_closed() noexcept {
            return nullopt;
        }

        Receivers _receivers;
        void (*on_look)() noexcept = nullptr;
    };

    struct StallCase {
        using channel_type = StallChannel;
        static constexpr bool is_send = false;

        explicit StallCase(StallChannel& c) noexcept
        : c(&c) {
        }

        StallChannel& ch() const noexcept {
            return *c;
        }

        void run(optional<int>&&) noexcept {
        }

        StallChannel::WaiterPtr waiter;
        StallChannel* c;
    };

    static_assert(async::detail::SelectCase<StallCase>);

    // A holder of a queue (a delay queue or a channel) that closes it when
    // the sweep destroys it, its wake quiet (rule 5 of async)
    template<class Q>
    struct SweptClose {
        explicit SweptClose(const Q& q)
        : q(q) {
        }

        ~SweptClose() {
            async::detail::QuietWakes quiet;
            ++sweep_in;
            q.close();
            ++sweep_out;
        }

        Q q;
    };

    template<class Q>
    SGCL_NOINLINE tracked_ptr<void> swept_close(const Q& q) {
        return make_tracked<SweptClose<Q>>(q);
    }

    // A holder of a live delay queue that inserts an element due now when
    // the sweep destroys it (the review of package 1509, R1-O1)
    struct SweptInsert {
        explicit SweptInsert(const async::delay_queue<int>& q)
        : q(q) {
        }

        ~SweptInsert() {
            async::detail::QuietWakes quiet;
            ++sweep_in;
            q.insert(1, std::chrono::milliseconds(0));
            ++sweep_out;
        }

        async::delay_queue<int> q;
    };

    SGCL_NOINLINE tracked_ptr<void> swept_insert(const async::delay_queue<int>& q) {
        return make_tracked<SweptInsert>(q);
    }

    // The net: the waiting side ends its call within HangSeconds, else the
    // report of where each side stands and exit 3
    struct RingNet {
        explicit RingNet(const char* sweep, const char* waiter)
        : t([this, sweep, waiter] {
            for (unsigned i = 0; i < 100 * HangSeconds && !done.load(); ++i) {
                std::this_thread::sleep_for(10ms);
            }
            if (!done.load()) {
                const async::detail::SelectState* st = select_state.load();
                std::fprintf(stderr, "the ring stood %u s: the sweep's %s %s (in %d, out %d); %s %s (in %d, out %d); the select's state %d (3 Registering, 1 Claimed, 4 Served)\n", HangSeconds, sweep,
                             sweep_in.load() > sweep_out.load() ? "waits inside its call" : "is not inside its call", sweep_in.load(), sweep_out.load(), waiter,
                             waiter_in.load() > waiter_out.load() ? "waits inside the collection its step asked for" : "is not inside a collection", waiter_in.load(), waiter_out.load(),
                             st ? st->state.load() : -1);
                std::_Exit(3);
            }
        }) {
        }

        ~RingNet() {
            done = true;
            t.join();
        }

        std::atomic<bool> done = {false};
        std::thread t;
    };

    // A select of a queue's case and the stall case, the stall's push the
    // collection: the holder `make(q)` made swept in it, its call (a close
    // or an insert) on the queue the select registers on; `expected` what
    // the queue's case is served with. Exit 0 when the select ended so, 4
    // when it ended otherwise. The holder is made in this frame, which arm
    // clears below (its maker's dead frame among it)
    template<class Q, class Make>
    [[noreturn]] void ring_of_a_registering_select(const Q& q, Make make, const char* what, optional<int> expected) {
        tracked_ptr<void> holder = make(q);
        StallChannel stall;
        stall._receivers.on_push = collect_counted;
        RingNet net(what, "the select's thread (its second case's push)");
        arm(holder);
        bool ran = false;
        optional<int> got = -1;
        size_t i = async::select(q.on_receive([&](optional<int> v) {
                                     ran = true;
                                     got = v;
                                 }),
                                 StallCase(stall))
                       .wait();
        net.done = true;
        if (i != 0 || !ran || got != expected || collect_armed || sweep_out.load() != 1) {
            std::fprintf(stderr, "case %zu ran %d got %d armed %d swept %d\n", i, (int)ran, got ? *got : -1, (int)collect_armed.load(), sweep_out.load());
            std::_Exit(4);
        }
        std::_Exit(0);
    }

    [[noreturn]] void a_swept_close_of_a_delay_queue() {
        alarm(3 * HangSeconds);
        async::delay_queue<int> q;
        ring_of_a_registering_select(q, [](const auto& q) { return swept_close(q); }, "close of the delay queue", nullopt);
    }

    [[noreturn]] void a_swept_close_of_a_channel() {
        alarm(3 * HangSeconds);
        async::channel<int> ch;
        ring_of_a_registering_select(ch, [](const auto& q) { return swept_close(q); }, "close of the channel", nullopt);
    }

    [[noreturn]] void a_swept_insert_into_a_delay_queue() {
        alarm(3 * HangSeconds);
        async::delay_queue<int> q;
        ring_of_a_registering_select(q, [](const auto& q) { return swept_insert(q); }, "insert of an element due now", optional<int>(1));
    }

    // An element whose move, once armed, runs the collection at its last
    // armed move: the taker's step inside the window where it held the case
    struct Heavy {
        explicit Heavy(int v) noexcept
        : v(v) {
        }

        Heavy(const Heavy&) = default;
        Heavy& operator=(const Heavy&) = default;

        Heavy(Heavy&& o) noexcept
        : v(o.v) {
            if (moves_left.load() > 0 && moves_left.fetch_sub(1) == 1) {
                collect_counted();
            }
        }

        Heavy& operator=(Heavy&& o) noexcept {
            v = o.v;
            return *this;
        }

        int v;
        inline static std::atomic<int> moves_left = {0};
    };

    // A select of a send on a rendezvous `a` and a receive on `b`, published;
    // a receive on `a` claims the send case (the first waiting sender moved
    // into the ring, held until the receive has popped it: channel.h,
    // _refill) and pops the element, its move the collection, whose sweep
    // closes `b`: the close meets the case Claimed
    [[noreturn]] void a_swept_close_meets_a_claimed_case() {
        alarm(3 * HangSeconds);
        async::channel<Heavy> a;
        async::channel<int> b;
        tracked_ptr<void> holder = swept_close(b);
        std::atomic<size_t> served = {99};
        std::thread selecting([&a, &b, &served] {
            served = async::select(a.on_send(Heavy(5)), b.on_receive([](optional<int>) {})).wait();
        });
        for (int i = 0; i < 20000 && (async::detail::ChannelAccess::state(a)->waiter_entries() != 1 || async::detail::ChannelAccess::state(b)->waiter_entries() != 1); ++i) {
            std::this_thread::sleep_for(1ms);
        }
        if (async::detail::ChannelAccess::state(a)->waiter_entries() != 1 || async::detail::ChannelAccess::state(b)->waiter_entries() != 1) {
            std::_Exit(5);   // the select never registered
        }
        RingNet net("close of the select's other channel", "the receive's thread (the case in its hand)");
        arm(holder);
        Heavy::moves_left = 2;   // the move into the ring, then the receive's move out of it: the second runs the collection
        optional<Heavy> v = a.try_receive();
        net.done = true;
        selecting.join();
        if (!v || v->v != 5 || served.load() != 0 || collect_armed || sweep_out.load() != 1 || !b.closed()) {
            std::fprintf(stderr, "got %d served %zu armed %d swept %d closed %d\n", v ? v->v : -1, served.load(), (int)collect_armed.load(), sweep_out.load(), (int)b.closed());
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, ASweptCloseOfADelayQueueMeetsARegisteringSelect) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_swept_close_of_a_delay_queue(), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ASweptCloseOfAChannelMeetsARegisteringSelect) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_swept_close_of_a_channel(), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ASweptInsertIntoADelayQueueMeetsARegisteringSelect) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_swept_insert_into_a_delay_queue(), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ASweptCloseMeetsACaseInAnotherTakersHand) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_swept_close_meets_a_claimed_case(), ::testing::ExitedWithCode(0), "");
}

// The close and a select's publication (package 1518): a close never waits
// for a select registering; it marks the select's state Missed and the
// select, whose publication is a compare-exchange from Registering, looks
// again. Each moment forced by the stall case's hooks, the close made by a
// thread of the program that the select's step hands it to and waits for:
// before the select's look (its push), between its look at the queue's case
// and its publication (its look, which comes after the queue's), and after
// its publication (the select parked). On the base the first two waited for
// each other for good: the close for the publication, the select's step for
// the close
namespace {
    std::atomic<int> handed = {0};   // 1: the select's step hands the close over; 2: the close returned

    // The select's step: the close handed to the closing thread, its end
    // waited for (past the net, which reports first)
    void close_elsewhere() noexcept {
        ++waiter_in;
        handed.store(1);
        for (unsigned i = 0; i < 200 * HangSeconds && handed.load() != 2; ++i) {
            std::this_thread::sleep_for(10ms);
        }
        ++waiter_out;
    }

    enum class At { Push, Look, Parked };

    // The close of `q` at `at` of a thread's select over q's case and the
    // stall case: the select served q's case with nothing (0), or exit 4
    template<class Q>
    [[noreturn]] void a_close_at(const Q& q, At at) {
        alarm(3 * HangSeconds);
        StallChannel stall;
        if (at == At::Push) {
            stall._receivers.on_push = close_elsewhere;
        } else if (at == At::Look) {
            stall.on_look = close_elsewhere;
        }
        std::thread closer([&q, at] {
            for (unsigned i = 0; i < 200 * HangSeconds; ++i) {
                if (at == At::Parked) {
                    const async::detail::SelectState* st = select_state.load();
                    if (st && st->state.load() == async::detail::SelectState::Pending) {
                        break;   // published: the select parks
                    }
                } else if (handed.load() == 1) {
                    break;
                }
                std::this_thread::sleep_for(1ms);
            }
            ++sweep_in;
            q.close();
            ++sweep_out;
            handed.store(2);
        });
        RingNet net("close on a thread of the program", "the select's thread (its step waits for the close)");
        bool ran = false;
        optional<int> got = -1;
        size_t i = async::select(q.on_receive([&](optional<int> v) {
                                     ran = true;
                                     got = v;
                                 }),
                                 StallCase(stall))
                       .wait();
        net.done = true;
        closer.join();
        if (i != 0 || !ran || got || sweep_out.load() != 1) {
            std::fprintf(stderr, "case %zu ran %d got %d closed %d\n", i, (int)ran, got ? *got : -1, sweep_out.load());
            std::_Exit(4);
        }
        std::_Exit(0);
    }

    template<class Q>
    [[noreturn]] void a_close_of(At at) {
        Q q;
        a_close_at(q, at);
    }

    // A task's select over a channel's case and the stall case, the close
    // handed over at the stall's look: the select's publication in the
    // awaiter (await_suspend) fails on the mark, and the task looks again
    async::task<size_t> select_in_task(async::channel<int> ch, StallChannel* stall, optional<int>* got) {
        co_return co_await async::select(ch.on_receive([got](optional<int> v) { *got = v; }), StallCase(*stall));
    }

    [[noreturn]] void a_close_at_a_tasks_look() {
        alarm(3 * HangSeconds);
        async::channel<int> ch;
        StallChannel stall;
        stall.on_look = close_elsewhere;
        std::thread closer([&ch] {
            for (unsigned i = 0; i < 200 * HangSeconds && handed.load() != 1; ++i) {
                std::this_thread::sleep_for(1ms);
            }
            ++sweep_in;
            ch.close();
            ++sweep_out;
            handed.store(2);
        });
        RingNet net("close on a thread of the program", "the task's select (its look waits for the close)");
        optional<int> got = -1;
        size_t i = async::spawn(select_in_task(ch, &stall, &got)).wait();
        net.done = true;
        closer.join();
        if (i != 0 || got || sweep_out.load() != 1) {
            std::fprintf(stderr, "case %zu got %d closed %d\n", i, got ? *got : -1, sweep_out.load());
            std::_Exit(4);
        }
        std::_Exit(0);
    }

    // A sweep's insert between the select's look and its publication: the
    // look found nothing due, the sweep's serve marks the state, the
    // select's publication fails and its look again takes the element
    [[noreturn]] void a_swept_insert_at_the_look() {
        alarm(3 * HangSeconds);
        async::delay_queue<int> q;
        tracked_ptr<void> holder = swept_insert(q);
        StallChannel stall;
        stall.on_look = collect_counted;
        RingNet net("insert of an element due now", "the select's thread (its look)");
        arm(holder);
        optional<int> got = -1;
        size_t i = async::select(q.on_receive([&](optional<int> v) { got = v; }), StallCase(stall)).wait();
        net.done = true;
        if (i != 0 || got != optional<int>(1) || collect_armed || sweep_out.load() != 1 || q.size() != 0) {
            std::fprintf(stderr, "case %zu got %d armed %d swept %d size %zu\n", i, got ? *got : -1, (int)collect_armed.load(), sweep_out.load(), q.size());
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, AChannelsCloseBeforeTheSelectsLook) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_close_of<async::channel<int>>(At::Push), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, AChannelsCloseBetweenTheSelectsLookAndItsPublication) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_close_of<async::channel<int>>(At::Look), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, AChannelsCloseAfterTheSelectsPublication) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_close_of<async::channel<int>>(At::Parked), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ADelayQueuesCloseBeforeTheSelectsLook) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_close_of<async::delay_queue<int>>(At::Push), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ADelayQueuesCloseBetweenTheSelectsLookAndItsPublication) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_close_of<async::delay_queue<int>>(At::Look), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ADelayQueuesCloseAfterTheSelectsPublication) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_close_of<async::delay_queue<int>>(At::Parked), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, AChannelsCloseBetweenATasksLookAndItsPublication) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_close_at_a_tasks_look(), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ASweptInsertBetweenTheSelectsLookAndItsPublication) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_swept_insert_at_the_look(), ::testing::ExitedWithCode(0), "");
}

// The scenario of RULES 7 "Concurrent algorithms" (DESIGN 1122) for the
// select's publication and the close (package 1518): as many selects on
// threads as cores and half as many in tasks, over a rendezvous, a buffered
// channel, a delay queue and a send case, with senders, inserters and
// receivers on every queue, all at once, round after round; each round
// ends by closes, two of the four queues closed by the destructors of their
// holders in a collection's sweep (a thread of its own forces it while the
// selects register), two by the test's thread. Every select ends (it meets a
// close: a receive case served with nothing, or the send case not
// delivered), counted; a select left waiting holds the round past its net
namespace {
    struct ManyCounts {
        std::atomic<long> ended = {0};    // selects that met a close
        std::atomic<long> served = {0};   // cases served with an element or delivered
    };

    // One select's loop until it meets a close; the queues by reference
    // (a thread's frame, the round's handles outlive it)
    void select_until_closed(const async::channel<int>& a, const async::channel<int>& b, const async::delay_queue<int>& d, const async::channel<int>& c, ManyCounts& n) {
        for (;;) {
            bool closed = false;
            bool delivered = false;
            auto f = [&](optional<int> v) {
                closed = !v;
            };
            size_t i = async::select(a.on_receive(f), b.on_receive(f), d.on_receive(f), c.on_send(1, [&] { delivered = true; })).wait();
            if (closed || (i == 3 && !delivered)) {
                ++n.ended;
                return;
            }
            ++n.served;
        }
    }

    async::task<> select_until_closed_in_task(async::channel<int> a, async::channel<int> b, async::delay_queue<int> d, async::channel<int> c, ManyCounts* n) {
        for (;;) {
            bool closed = false;
            bool delivered = false;
            auto f = [&closed](optional<int> v) {
                closed = !v;
            };
            size_t i = co_await async::select(a.on_receive(f), b.on_receive(f), d.on_receive(f), c.on_send(1, [&delivered] { delivered = true; }));
            if (closed || (i == 3 && !delivered)) {
                ++n->ended;
                co_return;
            }
            ++n->served;
        }
    }

    // The holders the sweep closes, in a managed list the round's frame
    // holds by one word: its clearing makes them garbage
    struct SweptHolders {
        vector<tracked_ptr<void>> list;
    };

    SGCL_NOINLINE tracked_ptr<SweptHolders> swept_holders(const async::channel<int>& a, const async::delay_queue<int>& d) {
        tracked_ptr<SweptHolders> h = make_tracked<SweptHolders>();
        h->list.push_back(swept_close(a));
        h->list.push_back(swept_close(d));
        return h;
    }

    [[noreturn]] void many_at_once() {
        alarm(300);
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
        const unsigned threads = cores;                // selects on threads
        const unsigned tasks = std::max(1u, cores / 2);   // selects in tasks
        constexpr int Rounds = 12;
        ManyCounts n;
        int swept_rounds = 0;   // rounds whose two closes the sweep made
        for (int round = 0; round < Rounds; ++round) {
            async::channel<int> a;      // a rendezvous
            async::channel<int> b(4);   // buffered
            async::delay_queue<int> d;
            async::channel<int> c;      // the send cases' rendezvous
            tracked_ptr<SweptHolders> holders = swept_holders(a, d);
            collector::clear_stack(SIZE_MAX);   // the maker's dead frame: the holders reached by `holders` alone
            const long ended_before = n.ended.load();
            std::vector<std::thread> ts;
            for (unsigned i = 0; i < threads; ++i) {
                ts.emplace_back([&] { select_until_closed(a, b, d, c, n); });
            }
            std::vector<async::task<>> spawned;
            for (unsigned i = 0; i < tasks; ++i) {
                spawned.push_back(async::spawn(select_until_closed_in_task(a, b, d, c, &n)));
            }
            ts.emplace_back([&a] {
                for (int v = 0; a.send(v).wait(); ++v) {
                }
            });
            ts.emplace_back([&b] {
                for (int v = 0; b.send(v).wait(); ++v) {
                }
            });
            ts.emplace_back([&d] {
                for (int v = 0; d.insert(v, std::chrono::milliseconds(v % 3 == 0 ? 1 : 0)) != async::delay_queue<int>::key(); ++v) {
                    if (v % 64 == 0) {
                        std::this_thread::yield();
                    }
                }
            });
            ts.emplace_back([&c] {
                while (c.receive().wait()) {
                }
            });
            ts.emplace_back([&c] {
                while (c.receive().wait()) {
                }
            });
            std::this_thread::sleep_for(20ms);   // the selects at work, registering and served
            holders->list.clear();               // a and d now held by their closers alone, garbage
            std::thread sweeping([] {
                collector::force_collect(true);   // its sweep closes a and d while the selects register
            });
            sweeping.join();
            b.close();   // after the sweep: its closes meet the selects at work
            c.close();
            if (a.closed() && d.closed()) {
                ++swept_rounds;
            } else {
                // a holder kept past the collection by a stale word (a
                // build with assertions keeps more of them): the round's
                // closes by the test, the round not counted as swept
                std::fprintf(stderr, "round %d: the sweep closed a %d d %d\n", round, (int)a.closed(), (int)d.closed());
                a.close();
                d.close();
            }
            for (auto& t : spawned) {
                t.wait();
            }
            for (auto& t : ts) {
                t.join();
            }
            if (n.ended.load() - ended_before != long(threads + tasks)) {
                std::fprintf(stderr, "round %d: %ld of %u selects ended\n", round, n.ended.load() - ended_before, threads + tasks);
                std::_Exit(4);
            }
        }
        std::printf("selects %ld ended, %ld cases served, %d of %d rounds closed by the sweep\n", n.ended.load(), n.served.load(), swept_rounds, Rounds);
        if (swept_rounds == 0) {
            std::_Exit(5);   // no round tested the sweep's close
        }
        std::_Exit(n.served.load() > 0 ? 0 : 6);
    }
}

TEST(SweepLocks_DeathTest, SelectsSendsReceivesAndSweptClosesAtOnceAllEnd) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(many_at_once(), ::testing::ExitedWithCode(0), "");
}

// A select whose round was marked Missed registers again with a state of its
// own (select.h: a SelectState made a round, and a waiter a case a round,
// _prepare), so an entry of the missed round is never served through the
// next one (the coordinator's A1, package 1518). Forced: a taker on a thread
// of the program pops the select's entry on `a` while the round registers
// (its claim waits for the publication); a sweep's try_send on `c` meets the
// round, marks it Missed and gives up (false: the select was the only
// receiver, a sweeping thread's stated difference); the taker gives up as
// well. The select's look again finds nothing and registers a second round,
// in which the first round's entry is claimed by a thread of the program
// while the select is Registering anew (the stall case's entry of the first
// round, claimed at the second round's look): refused at once, dead. The
// select is then served by a send on `a`
namespace {
    std::atomic<int> looks = {0};
    std::atomic<int> taker_said = {-1};   // the taker's try_send on a: 0 false, 1 true
    std::atomic<int> sweep_said = {-1};   // the sweep's try_send on c
    std::atomic<int> stale_said = {-1};   // the first round's entry claimed in the second: 0 refused and dead, 1 claimed, 2 refused and live
    std::atomic<int> popped = {-1};       // the taker popped a's entry before the sweep: 1, else 0
    std::atomic<const async::detail::SelectState*> first_round = {nullptr};
    async::channel<int>* the_a = nullptr;   // the test's handles and objects, on its stack
    StallChannel* the_stall = nullptr;
    std::thread* the_taker = nullptr;

    struct SweptTrySend {
        explicit SweptTrySend(const async::channel<int>& c)
        : c(c) {
        }

        ~SweptTrySend() {
            async::detail::QuietWakes quiet;
            ++sweep_in;
            sweep_said = c.try_send(9) ? 1 : 0;
            ++sweep_out;
        }

        async::channel<int> c;
    };

    SGCL_NOINLINE tracked_ptr<void> swept_try_send(const async::channel<int>& c) {
        return make_tracked<SweptTrySend>(c);
    }

    // The stall case's look, after the looks at a and c: the first round's
    // steps, then the stale claim in the second
    void two_rounds_look() noexcept {
        const int k = ++looks;
        if (k == 1) {
            first_round = select_state.load();
            *the_taker = std::thread([] {
                taker_said = the_a->try_send(7) ? 1 : 0;
            });
            for (int i = 0; i < 20000 && async::detail::ChannelAccess::state(*the_a)->waiter_entries() != 0; ++i) {
                std::this_thread::sleep_for(100us);
            }
            popped = async::detail::ChannelAccess::state(*the_a)->waiter_entries() == 0 ? 1 : 0;
            collect_counted();   // the sweep's try_send on c meets the round registering
            for (unsigned i = 0; i < 100 * HangSeconds && taker_said.load() == -1; ++i) {
                std::this_thread::sleep_for(10ms);
            }
        } else if (k == 2) {
            const auto& stale = the_stall->_receivers.first;
            const bool claimed = stale->claim();
            stale_said = claimed ? 1 : stale->dead() ? 0 : 2;
        }
    }

    [[noreturn]] void a_missed_rounds_entry_after_the_next_round() {
        alarm(3 * HangSeconds);
        async::channel<int> a;
        async::channel<int> c;
        tracked_ptr<void> holder = swept_try_send(c);
        StallChannel stall;
        stall.on_look = two_rounds_look;
        std::thread taker;
        the_a = &a;
        the_stall = &stall;
        the_taker = &taker;
        std::thread sender([&a] {
            for (unsigned i = 0; i < 1000 * HangSeconds; ++i) {
                const async::detail::SelectState* st = select_state.load();
                if (st && st != first_round.load() && st->state.load() == async::detail::SelectState::Pending) {
                    break;   // the second round published
                }
                std::this_thread::sleep_for(1ms);
            }
            a.send(11).wait();
        });
        RingNet net("try_send on the select's other channel", "the select's thread (its first round's look)");
        arm(holder);
        optional<int> got = -1;
        size_t i = async::select(a.on_receive([&](optional<int> v) { got = v; }), c.on_receive([](optional<int>) {}), StallCase(stall)).wait();
        net.done = true;
        sender.join();
        if (taker.joinable()) {
            taker.join();
        }
        if (i != 0 || got != optional<int>(11) || taker_said.load() != 0 || sweep_said.load() != 0 || stale_said.load() != 0 || popped.load() != 1 || looks.load() != 2 || collect_armed || sweep_out.load() != 1) {
            std::fprintf(stderr, "case %zu got %d taker %d sweep %d stale %d popped %d looks %d armed %d swept %d\n", i, got ? *got : -1, taker_said.load(), sweep_said.load(), stale_said.load(), popped.load(), looks.load(),
                         (int)collect_armed.load(), sweep_out.load());
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, AMissedRoundsEntryIsNeverServedThroughTheNextRound) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_missed_rounds_entry_after_the_next_round(), ::testing::ExitedWithCode(0), "");
}

// The coordinator's observed (2), package 1518: a send into a buffered
// channel whose only receiver is a select's case that another channel's
// taker holds (Claimed) puts the case back and leaves its element in the ring
// (_take: the second sight of the same entry ends the take); the taker then
// lets the case go (unclaim, as _requeue does: the select Pending again) and
// looks at its own channel alone. Forced: the select over `x` and the stall
// case published, the stall case's entry claimed by the test (the other
// channel's taker; it stands for a send whose move into the case throws,
// _try_send_slow, a send finding the ring emptied by another receive,
// _serve_receivers, a receive finding the ring filled by another send,
// _refill_from, a delay queue's serve finding nothing due left, _put_back),
// the send on x by a thread of its own, then the let go. Exit 0 when the select is
// served with the element; 3 when it stays parked with the element in x
namespace {
    [[noreturn]] void a_case_let_go_after_a_send_passed_it() {
        alarm(3 * HangSeconds);
        async::channel<int> x(1);
        std::atomic<StallChannel*> stall_of = {nullptr};
        std::atomic<size_t> served = {99};
        std::atomic<int> got = {-1};
        std::thread selecting([&x, &stall_of, &served, &got] {
            StallChannel stall;
            stall_of = &stall;
            optional<int> v;
            size_t i = async::select(x.on_receive([&v](optional<int> o) { v = o; }), StallCase(stall)).wait();
            got = v ? *v : -2;
            served = i;
        });
        for (unsigned i = 0; i < 1000 * HangSeconds; ++i) {
            const async::detail::SelectState* st = select_state.load();
            if (st && st->state.load() == async::detail::SelectState::Pending) {
                break;   // published: the select parks
            }
            std::this_thread::sleep_for(1ms);
        }
        StallChannel* stall = stall_of.load();
        if (!stall || !stall->_receivers.first->claim()) {
            std::_Exit(5);   // never published, or the claim refused
        }
        std::atomic<int> sent = {-1};
        std::thread sender([&x, &sent] { sent = x.try_send(5) ? 1 : 0; });   // meets the case in the test's hand: on the base it put the case back and left
        std::this_thread::sleep_for(50ms);    // the send at the case (not the verdict)
        stall->_receivers.first->unclaim();   // the other taker lets the case go, its own channel looked at alone
        sender.join();
        if (sent.load() != 1) {
            std::_Exit(6);
        }
        for (unsigned i = 0; i < 100 * HangSeconds && served.load() == 99; ++i) {
            std::this_thread::sleep_for(10ms);
        }
        if (served.load() == 99) {
            std::fprintf(stderr, "the select stayed parked %u s, Pending (state %d), with the element in the ring of its other case's channel (x empty %d)\n", HangSeconds, select_state.load()->state.load(), (int)x.empty());
            std::_Exit(3);
        }
        selecting.join();
        if (served.load() != 0 || got.load() != 5) {
            std::fprintf(stderr, "case %zu got %d\n", served.load(), got.load());
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, ASendThatPassedACaseInAnotherTakersHandIsNotLost) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_case_let_go_after_a_send_passed_it(), ::testing::ExitedWithCode(0), "");
}

// Observed (2) by two real operations on two channels: a try_send on `y` (a
// rendezvous) claims a select's case and moves its element into it, the move
// held at a gate of the test and then throwing, so that the send puts the
// case back (_try_send_slow: _requeue); while it is held, a try_send on `x`
// (buffered) meets the case in the first send's hand. On the base the second
// send put the case back and left its element in x's ring, and the select
// stayed parked once the first send let the case go; now the second send
// waits for the hold and serves the select
namespace {
    struct Gated {
        explicit Gated(int v) noexcept
        : v(v) {
        }

        Gated(Gated&& o)
        : v(o.v) {
            if (armed.exchange(false)) {
                in_move = true;
                for (unsigned i = 0; i < 1000 * HangSeconds && !open.load(); ++i) {
                    std::this_thread::sleep_for(1ms);
                }
                throw std::runtime_error("gated move");
            }
        }

        Gated& operator=(Gated&& o) noexcept {
            v = o.v;
            return *this;
        }

        int v;
        inline static std::atomic<bool> armed = {false};
        inline static std::atomic<bool> in_move = {false};
        inline static std::atomic<bool> open = {false};
    };

    [[noreturn]] void a_case_put_back_by_a_real_send_while_another_passed() {
        alarm(3 * HangSeconds);
        async::channel<int> x(1);
        async::channel<Gated> y;
        std::atomic<size_t> served = {99};
        std::atomic<int> got = {-1};
        std::thread selecting([&x, &y, &served, &got] {
            optional<int> v;
            size_t i = async::select(x.on_receive([&v](optional<int> o) { v = o; }), y.on_receive([](optional<Gated>) {})).wait();
            got = v ? *v : -2;
            served = i;
        });
        for (int i = 0; i < 20000 && (async::detail::ChannelAccess::state(x)->waiter_entries() != 1 || async::detail::ChannelAccess::state(y)->waiter_entries() != 1); ++i) {
            std::this_thread::sleep_for(1ms);
        }
        if (async::detail::ChannelAccess::state(x)->waiter_entries() != 1 || async::detail::ChannelAccess::state(y)->waiter_entries() != 1) {
            std::_Exit(5);   // the select never registered
        }
        std::this_thread::sleep_for(20ms);   // past the publication (not the verdict: the second send needs a case published or in a hand)
        std::atomic<int> first_threw = {-1};
        Gated::armed = true;
        std::thread first([&y, &first_threw] {
            try {
                (void)y.try_send(Gated(1));
                first_threw = 0;
            } catch (const std::runtime_error&) {
                first_threw = 1;   // its move threw: the case put back
            }
        });
        for (unsigned i = 0; i < 1000 * HangSeconds && !Gated::in_move.load(); ++i) {
            std::this_thread::sleep_for(1ms);
        }
        if (!Gated::in_move.load()) {
            std::_Exit(6);
        }
        std::atomic<int> second_said = {-1};
        std::thread second([&x, &second_said] { second_said = x.try_send(5) ? 1 : 0; });
        std::this_thread::sleep_for(50ms);   // the second send at the case in the first's hand (not the verdict)
        Gated::open = true;
        first.join();
        second.join();
        for (unsigned i = 0; i < 100 * HangSeconds && served.load() == 99; ++i) {
            std::this_thread::sleep_for(10ms);
        }
        if (served.load() == 99) {
            std::fprintf(stderr, "the select stayed parked %u s with the element in x's ring (x empty %d; first threw %d, second said %d)\n", HangSeconds, (int)x.empty(), first_threw.load(), second_said.load());
            std::_Exit(3);
        }
        selecting.join();
        if (served.load() != 0 || got.load() != 5 || first_threw.load() != 1 || second_said.load() != 1) {
            std::fprintf(stderr, "case %zu got %d first threw %d second said %d\n", served.load(), got.load(), first_threw.load(), second_said.load());
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, ASendThatMetACaseARealSendPutBackIsNotLost) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_case_put_back_by_a_real_send_while_another_passed(), ::testing::ExitedWithCode(0), "");
}

// The scenario of RULES 7 "Concurrent algorithms" for _take's wait for a case
// in another taker's hand (package 1518, observed (2)): selects over two and
// over three buffered channels on as many threads as cores, plain receives
// and try_receives beside them, and on each channel a sender by send().wait()
// and one by try_send, every element numbered. Every element sent is received
// once; once all are, the channels close and every receiver ends (counted); a
// select left parked with an element in a ring holds the run past its net
namespace {
    [[noreturn]] void selects_over_buffered_channels() {
        alarm(300);
        const unsigned cores = std::max(2u, std::thread::hardware_concurrency());
        constexpr long PerSender = 20000;
        async::channel<long> x0(2);
        async::channel<long> x1(3);
        async::channel<long> x2(1);
        const long total = 6 * PerSender;
        std::vector<std::atomic<unsigned char>> seen(static_cast<size_t>(total));
        std::atomic<long> got = {0};
        std::atomic<long> twice = {0};
        std::atomic<long> ended = {0};
        auto take = [&](long v) {
            if (seen[size_t(v)].fetch_add(1) != 0) {
                ++twice;
            }
            ++got;
        };
        std::vector<std::thread> receivers;
        for (unsigned r = 0; r < cores; ++r) {
            receivers.emplace_back([&, r] {
                for (;;) {
                    bool closed = false;
                    auto f = [&](optional<long> v) {
                        if (v) {
                            take(*v);
                        } else {
                            closed = true;
                        }
                    };
                    switch (r % 4) {
                    case 0:
                        async::select(x0.on_receive(f), x1.on_receive(f)).wait();
                        break;
                    case 1:
                        async::select(x0.on_receive(f), x1.on_receive(f), x2.on_receive(f)).wait();
                        break;
                    case 2:
                        f((r & 4 ? x1 : x2).receive().wait());
                        break;
                    default:
                        if (auto v = x0.try_receive()) {
                            take(*v);
                        } else if (x0.closed() && x0.empty()) {
                            closed = true;
                        } else {
                            async::select(x1.on_receive(f), x2.on_receive(f)).wait();
                        }
                        break;
                    }
                    if (closed) {
                        ++ended;
                        return;
                    }
                }
            });
        }
        std::vector<std::thread> senders;
        async::channel<long>* xs[3] = {&x0, &x1, &x2};
        for (int k = 0; k < 6; ++k) {
            senders.emplace_back([&xs, k] {
                async::channel<long>& ch = *xs[k / 2];
                for (long i = 0; i < PerSender; ++i) {
                    const long v = k * PerSender + i;
                    if (k % 2 == 0) {
                        ch.send(v).wait();
                    } else {
                        while (!ch.try_send(v)) {
                            std::this_thread::yield();
                        }
                    }
                }
            });
        }
        for (auto& t : senders) {
            t.join();
        }
        for (unsigned i = 0; i < 100 * HangSeconds && got.load() < total; ++i) {
            std::this_thread::sleep_for(10ms);
        }
        if (got.load() != total) {
            std::fprintf(stderr, "%ld of %ld received %u s after the last send (x0 empty %d, x1 empty %d, x2 empty %d)\n", got.load(), total, HangSeconds, (int)x0.empty(), (int)x1.empty(), (int)x2.empty());
            std::_Exit(3);
        }
        x0.close();
        x1.close();
        x2.close();
        for (auto& t : receivers) {
            t.join();
        }
        if (twice.load() != 0 || ended.load() != long(cores)) {
            std::fprintf(stderr, "twice %ld ended %ld of %u\n", twice.load(), ended.load(), cores);
            std::_Exit(4);
        }
        std::printf("%ld elements received once by %u receivers, all ended\n", total, cores);
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, SelectsOverBufferedChannelsReceiveEveryElementOnce) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(selects_over_buffered_channels(), ::testing::ExitedWithCode(0), "");
}

// What a waiter reads once it is Served is in place before Served (the
// coordinator's B, package 1518): the exception of a move that threw, stored
// by the taker before it marks the waiter Served (no managed memory under the
// claim: channel.h, Waiter::error). A waiter of the test's own, on the list
// of a real channel or delay queue, read by a poller that spins on its state
// and, the moment it reads Served, looks at the exception and at the signal:
// an exception missing is the order broken. Nothing of the program runs
// between the two stores, so the poller's moment is not forced: each path
// runs Rounds times, and the rounds in which the poller read Served before
// the signal (inside the window that the order alone protects) are counted
// and reported. The three takers: a send serving a receiver from the ring
// (_serve_receivers: _fail), a receive moving a waiting sender's element into
// the ring (_refill_from), a delay queue's serve (_serve). The delay queue
// marks its receivers Served under its lock and wakes them after it, a window
// of the lock's release, the timer's arming and the table's let go, which
// the poller reads in some round: asserted there, so that the order is seen
// tested where it is not protected by the wake's own order
namespace {
    // An element whose move throws at the throw_at-th move after it is set
    struct Brittle {
        explicit Brittle(int v) noexcept
        : v(v) {
        }

        Brittle(Brittle&& o)
        : v(o.v) {
            if (throw_at.load() > 0 && throw_at.fetch_sub(1) == 1) {
                throw std::runtime_error("move");
            }
        }

        Brittle& operator=(Brittle&& o) noexcept {
            v = o.v;
            return *this;
        }

        int v;
        inline static std::atomic<int> throw_at = {0};
    };

    struct PollCounts {
        std::atomic<int> in_place = {0};   // Served read, the exception there
        std::atomic<int> missing = {0};    // Served read, no exception: the order broken
        std::atomic<int> early = {0};      // Served read before the signal
        std::atomic<int> unserved = {0};   // never Served within the net
    };

    template<class W>
    void poll_until_served(const tracked_ptr<W>& w, PollCounts& n) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(HangSeconds);
        for (unsigned i = 0;; ++i) {
            if (w->state.load(std::memory_order_acquire) == W::Served) {
                const bool signalled = w->signal.load(std::memory_order_acquire) != 0;
                ++(w->error ? n.in_place : n.missing);
                if (!signalled) {
                    ++n.early;
                }
                return;
            }
            if ((i & 1023) == 0 && std::chrono::steady_clock::now() > end) {
                ++n.unserved;
                return;
            }
        }
    }

    constexpr int PollRounds = 300;

    void expect_in_place(const PollCounts& n, const char* path) {
        EXPECT_EQ(n.missing.load(), 0) << path << ": a waiter read Served without its exception";
        EXPECT_EQ(n.missing.load() + n.in_place.load() + n.unserved.load(), PollRounds) << path;
        EXPECT_EQ(n.unserved.load(), 0) << path;
        EXPECT_EQ(n.in_place.load(), PollRounds) << path;
        std::printf("%s: %d rounds, %d read Served before the signal\n", path, PollRounds, n.early.load());
    }
}

TEST(SweepLocks_Tests, AServedReceiverFindsTheExceptionOfItsElementsMoveInPlace) {
    async::channel<Brittle> ch(2);
    const auto& state = async::detail::ChannelAccess::state(ch);
    using W = async::detail::Select<async::detail::SweepLocksSelectTag>::ChannelWaiter<Brittle>;
    PollCounts n;
    for (int r = 0; r < PollRounds; ++r) {
        ASSERT_TRUE(ch.try_send(Brittle(r)));   // the ring's head, no receiver yet
        tracked_ptr<W> w = make_tracked<W>();
        async::detail::Select<async::detail::SweepLocksSelectTag>::push(*state, w);
        std::thread poller([&w, &n] { poll_until_served(w, n); });
        Brittle::throw_at = 2;                  // the send's element into the ring, then the head out of it for the receiver: the second throws
        EXPECT_TRUE(ch.try_send(Brittle(-r)));  // _serve_receivers: the head's move fails, the receiver woken with it (_fail)
        poller.join();
        Brittle::throw_at = 0;
        while (ch.try_receive()) {
        }
    }
    expect_in_place(n, "_serve_receivers");
}

TEST(SweepLocks_Tests, AServedSenderFindsTheExceptionOfItsElementsMoveInPlace) {
    async::channel<Brittle> ch;   // a rendezvous: a receive moves the waiting sender's element into the ring
    const auto& state = async::detail::ChannelAccess::state(ch);
    using W = async::detail::Select<async::detail::SweepLocksSelectTag>::ChannelWaiter<Brittle>;
    PollCounts n;
    for (int r = 0; r < PollRounds; ++r) {
        tracked_ptr<W> w = make_tracked<W>();
        w->value.emplace(Brittle(r));
        async::detail::Select<async::detail::SweepLocksSelectTag>::push_sender(*state, w);
        std::thread poller([&w, &n] { poll_until_served(w, n); });
        Brittle::throw_at = 1;   // the sender's element into the ring
        EXPECT_FALSE(ch.try_receive());   // _refill_from: the move fails, the sender woken with it
        poller.join();
        Brittle::throw_at = 0;
    }
    expect_in_place(n, "_refill_from");
}

TEST(SweepLocks_Tests, AReceiverADelayQueueServesFindsTheExceptionOfItsElementsMoveInPlace) {
    async::manual_clock c;
    c.install();
    async::delay_queue<Brittle> q;
    auto& word = sgcl::detail::HandleWord::word(q);
    using W = typename std::remove_reference_t<decltype(*word)>::Waiter;
    PollCounts n;
    for (int r = 0; r < PollRounds; ++r) {
        q.insert(Brittle(r), 10ms);   // not due: no serve at the insert
        tracked_ptr<W> w = make_tracked<W>();
        async::detail::Select<async::detail::SweepLocksSelectTag>::push(*word, w);
        std::thread poller([&w, &n] { poll_until_served(w, n); });
        Brittle::throw_at = 1;   // the element out of the table into the receiver
        c.advance(20ms);         // the timer's serve: the move fails, the receiver woken with it
        poller.join();
        Brittle::throw_at = 0;
    }
    EXPECT_EQ(q.size(), 0u);
    expect_in_place(n, "delay _serve");
    EXPECT_GT(n.early.load(), 0) << "no round read Served before the wake: the poll showed nothing of the order";
}

// The order of a buffered channel's elements with the receiver served from
// the ring before the refill from the waiting senders (package 1518,
// _serve_receivers): many senders, each sending its own numbers in order,
// into a channel of two slots; one receiver, by turns a blocking receive and
// a select, so that it parks and the senders serve it from the ring. Each
// sender's numbers come in their order, all of them once
TEST(SweepLocks_Tests, ABufferedChannelKeepsEachSendersOrderUnderManySenders) {
    const unsigned senders = std::max(4u, std::thread::hardware_concurrency());
    constexpr long PerSender = 4000;
    async::channel<long> ch(2);
    std::vector<std::thread> ts;
    for (unsigned s = 0; s < senders; ++s) {
        ts.emplace_back([&ch, s] {
            for (long i = 0; i < PerSender; ++i) {
                ch.send(long(s) * PerSender + i).wait();
            }
        });
    }
    std::vector<long> next(senders, 0);
    long got = 0;
    long out_of_order = 0;
    for (long k = 0; k < long(senders) * PerSender; ++k) {
        optional<long> v;
        if (k % 2 == 0) {
            v = ch.receive().wait();
        } else {
            async::select(ch.on_receive([&v](optional<long> o) { v = o; })).wait();
        }
        ASSERT_TRUE(v);
        const long s = *v / PerSender;
        const long i = *v % PerSender;
        ASSERT_LT(s, long(senders));
        if (i != next[s]) {
            ++out_of_order;
        }
        next[s] = i + 1;
        ++got;
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(out_of_order, 0);
    EXPECT_EQ(got, long(senders) * PerSender);
    for (unsigned s = 0; s < senders; ++s) {
        EXPECT_EQ(next[s], PerSender);
    }
    EXPECT_FALSE(ch.try_receive());
}

// The waiting senders of a buffered channel are moved in in the order they
// came: each sender parked on the full ring before the next one starts
TEST(SweepLocks_Tests, ABufferedChannelMovesItsWaitingSendersInInTheirOrder) {
    constexpr int Senders = 6;
    async::channel<int> ch(1);
    ASSERT_TRUE(ch.try_send(0));
    std::vector<std::thread> ts;
    for (int k = 1; k <= Senders; ++k) {
        ts.emplace_back([&ch, k] { ch.send(k).wait(); });
        for (int i = 0; i < 20000 && async::detail::ChannelAccess::state(ch)->waiter_entries() != size_t(k); ++i) {
            std::this_thread::sleep_for(100us);
        }
        ASSERT_EQ(async::detail::ChannelAccess::state(ch)->waiter_entries(), size_t(k));
    }
    for (int k = 0; k <= Senders; ++k) {
        auto v = ch.receive().wait();
        ASSERT_TRUE(v);
        EXPECT_EQ(*v, k);
    }
    for (auto& t : ts) {
        t.join();
    }
}

// The silent thread of DESIGN 1414 (package 1518): a thread's select made its
// waiters and its state, its last act on them a push (still registering) or
// its publication (parked), and then the thread stays silent; a sweep's close
// on another thread claims the case (marks it Missed, or claims it Pending)
// and the select's thread, let go on, finds the close. Run under the thread
// sanitizer once (agent-tsan): the sweep's thread reads and writes records the
// select's thread made, with no other step of that thread between
namespace {
    std::atomic<int> silent_phase = {0};   // 1: the select's thread silent at its look; 2: let go on

    void stay_silent() noexcept {
        silent_phase.store(1);
        for (unsigned i = 0; i < 1000 * HangSeconds && silent_phase.load() != 2; ++i) {
            std::this_thread::sleep_for(1ms);
        }
    }

    [[noreturn]] void a_swept_close_of_a_silent_threads_case(bool registering) {
        alarm(3 * HangSeconds);
        async::channel<int> ch;
        tracked_ptr<void> holder = swept_close(ch);
        std::atomic<size_t> served = {99};
        std::atomic<int> got = {-1};
        std::thread selecting([&ch, &served, &got, registering] {
            StallChannel stall;
            if (registering) {
                stall.on_look = stay_silent;   // its pushes done, the state Registering
            }
            optional<int> v = -1;
            size_t i = async::select(ch.on_receive([&v](optional<int> o) { v = o; }), StallCase(stall)).wait();
            got = v ? *v : -2;
            served = i;
        });
        for (unsigned i = 0; i < 1000 * HangSeconds; ++i) {
            const async::detail::SelectState* st = select_state.load();
            if (registering ? silent_phase.load() == 1 : st && st->state.load() == async::detail::SelectState::Pending) {
                break;
            }
            std::this_thread::sleep_for(1ms);
        }
        arm(holder);
        std::thread sweeping([] { collect_once(); });   // the holder garbage, a full collection: its sweep closes ch
        sweeping.join();
        silent_phase.store(2);
        selecting.join();
        if (served.load() != 0 || got.load() != -2 || sweep_out.load() != 1 || collect_armed) {
            std::fprintf(stderr, "case %zu got %d swept %d armed %d\n", served.load(), got.load(), sweep_out.load(), (int)collect_armed.load());
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(SweepLocks_DeathTest, ASweptCloseMarksTheCaseOfASilentRegisteringThread) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_swept_close_of_a_silent_threads_case(true), ::testing::ExitedWithCode(0), "");
}

TEST(SweepLocks_DeathTest, ASweptCloseClaimsTheCaseOfASilentParkedThread) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(a_swept_close_of_a_silent_threads_case(false), ::testing::ExitedWithCode(0), "");
}
