//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The timers' shard lock and the sweep (RULES 3.8, DESIGN 684, 1243, 1523).
// A timer lives in its shard's heap by a root_ptr, and making a root_ptr
// (its move into the heap, a growth of the heap that moves every root, a
// move out of it into the pass's own heap) takes a cell; a thread's cells
// come from a managed block of a cache line of them, so one root in so
// many makes a block, and at the memory ceiling that allocation waits for
// a full collection (collect_for_allocation: wait_for_allocation,
// force_collect(true)). When a destructor of that collection's sweep arms
// a timer (an insert of an element not due into a delay queue: the
// queue's new timer, Timers::add_keeping), the sweep waits for the shard's
// lock, and the thread that holds it waits for the sweep.
//
// The wait at the ceiling is stood in by the same call at the same point:
// the library's hook where the timers make their roots' cells
// (async::detail::timers_room_test_hook) first leaves the thread's cell
// allocator with no block, so the root made next makes one (a managed
// allocation, core's CellAllocator::take), and then runs the full
// collection that allocation would wait for, whose sweep destroys a holder
// that inserts an element due in an hour into a live delay queue. A net
// (RingNet) ends the process with the report of where each side stands,
// never a hang of the test program. On the base the hook stood under the
// shard's lock (the push's move, the pass's move out) and each test ended
// by the net; the roots are made with the lock let go now
#include <tests/types.h>

#include <sgcl/async/delay_queue.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/root_ptr.h>
#include <src/async/timer_state.h>

#include <sgcl/async/coroutine.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <unistd.h>
#include <vector>

#include <sys/resource.h>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    constexpr unsigned HangSeconds = 20;   // a net: the collection takes milliseconds, a ring never ends
    constexpr unsigned Last = async::detail::Timers::ShardCount - 1;   // the shard of every thread that is no worker: the test's, the sweep's

    // The two sides of the ring, counted where each enters and leaves the
    // call the report names
    std::atomic<int> sweep_in = {0};    // the swept holder's insert
    std::atomic<int> sweep_out = {0};
    std::atomic<int> waiter_in = {0};   // the thread that makes a root inside the collection its block's allocation asked for
    std::atomic<int> waiter_out = {0};

    // The hook: on its first call after it is armed (on a thread other than
    // the test's, when `other_thread_only`), the holder the test keeps
    // dropped and one full collection; every other call passes
    std::atomic<bool> collect_armed = {false};
    std::atomic<bool> other_thread_only = {false};
    std::atomic<std::thread::id> test_thread;
    tracked_ptr<void>* to_drop = nullptr;   // a local of the test's frame, published by collect_armed

    // The thread's cell allocator left with no block: the cells of the one
    // it holds taken (and freed at once: a freed cell goes back to its block,
    // the allocator's index does not), so the next root this thread makes
    // makes a block, a managed allocation
    void drain_cells() noexcept {
        while (sgcl::detail::cell_allocator.block != nullptr) {
            root_ptr<int> r;
        }
    }

    // Called inside the timers' call the test makes (the push of its add) or
    // on the timers' thread (its pass): the holder only *to_drop reaches,
    // nulled before the collection
    void room_collect() noexcept {
        if (other_thread_only.load() && std::this_thread::get_id() == test_thread.load()) {
            return;
        }
        if (!collect_armed.exchange(false)) {
            return;
        }
        drain_cells();
        ++waiter_in;
        *to_drop = nullptr;
        collector::force_collect(true);
        ++waiter_out;
    }

    // Armed for the holder `h`, its stale copies below the test's frame
    // cleared: forced inline, so that the clearing runs from the test's own
    // frame (DESIGN 1115, 1121, rules_lint W3)
    SGCL_ALWAYS_INLINE void arm(tracked_ptr<void>& h, bool other_thread) {
        collector::clear_stack(SIZE_MAX);
        to_drop = &h;
        test_thread = std::this_thread::get_id();
        other_thread_only = other_thread;
        collect_armed = true;
    }

    // A holder of a live delay queue that inserts an element due in an hour
    // when the sweep destroys it: the queue, empty, arms a new timer for it
    // (DelayCore::arm_new: Timers::add_keeping, the shard's lock), its wake
    // quiet (rule 5 of async)
    struct SweptInsert {
        explicit SweptInsert(const async::delay_queue<int>& q)
        : q(q) {
        }

        ~SweptInsert() {
            async::detail::QuietWakes quiet;
            ++sweep_in;
            q.insert(1, 1h);
            ++sweep_out;
        }

        async::delay_queue<int> q;
    };

    SGCL_NOINLINE tracked_ptr<void> swept_insert(const async::delay_queue<int>& q) {
        return make_tracked<SweptInsert>(q);
    }

    // The net: the test's step ends within HangSeconds, else the report of
    // where each side stands and exit 3
    struct RingNet {
        RingNet(const char* sweep, const char* waiter)
        : t([this, sweep, waiter] {
            for (unsigned i = 0; i < 100 * HangSeconds && !done.load(); ++i) {
                std::this_thread::sleep_for(10ms);
            }
            if (!done.load()) {
                std::fprintf(stderr, "the ring stood %u s: the sweep's %s %s (in %d, out %d); %s %s (in %d, out %d)\n", HangSeconds, sweep,
                             sweep_in.load() > sweep_out.load() ? "waits inside its call" : "is not inside its call", sweep_in.load(), sweep_out.load(), waiter,
                             waiter_in.load() > waiter_out.load() ? "waits inside the collection its block asked for" : "is not inside a collection", waiter_in.load(), waiter_out.load());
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

    // The last shard filled to its room with timers due in an hour, so that
    // the next add there grows its heap (where the base made a root under the
    // lock at every push, the fix makes the room with the lock let go)
    void fill_to_room(async::detail::Timers& timers) {
        while (timers.shard_sizes()[Last] < timers.shard_room()[Last]) {
            (void)async::after(1h);
        }
    }

    // The test's add into the last shard (an after: Timers::add; an insert
    // into a delay queue of the test's: its timer, Timers::add_keeping)
    // grows the heap, and the hook's collection sweeps the holder, whose
    // insert arms a timer in the same shard. Exit 0 when the add and the
    // sweep's insert ended and both timers are armed, 4 when otherwise
    [[noreturn]] void ring_of_a_push(bool keeping) {
        alarm(3 * HangSeconds);
        auto& timers = async::detail::timers_instance();
        async::delay_queue<int> q;
        async::delay_queue<int> own;
        tracked_ptr<void> holder = swept_insert(q);
        fill_to_room(timers);
        RingNet net("insert into a delay queue (its new timer's push, the shard's lock)", keeping ? "the test's insert (its new timer's push)" : "the test's after (its timer's push)");
        async::detail::timers_room_test_hook.store(room_collect);
        arm(holder, false);
        async::event e;
        if (keeping) {
            (void)own.insert(7, 2h);
        } else {
            e = async::after(2h);
        }
        net.done = true;
        async::detail::timers_room_test_hook.store(nullptr);
        if (collect_armed || sweep_out.load() != 1 || q.size() != 1 || q.try_receive() || (keeping ? own.size() != 1 : e.is_set()) || !timers.heaps_valid()) {
            std::fprintf(stderr, "armed %d swept %d queue %zu own %zu set %d valid %d\n", (int)collect_armed.load(), sweep_out.load(), q.size(), own.size(), (int)(!keeping && e.is_set()), (int)timers.heaps_valid());
            std::_Exit(4);
        }
        std::_Exit(0);
    }

    // A timer due now, fired by the timers' thread: its pass moves it out of
    // the last shard into the pass's own heap (on the base under the shard's
    // lock), and the hook's collection, run on that thread, sweeps the
    // holder, whose insert arms a timer in the same shard. The test runs in a
    // process of its own, so the pass's heap has no room yet and the fix
    // makes it there. Exit 0 when the timer fired and the sweep's insert
    // ended with its timer armed, 4 when otherwise
    [[noreturn]] void ring_of_a_pass() {
        alarm(3 * HangSeconds);
        auto& timers = async::detail::timers_instance();
        async::delay_queue<int> q;
        tracked_ptr<void> holder = swept_insert(q);
        RingNet net("insert into a delay queue (its new timer's push, the shard's lock)", "the timers' thread (its pass, a due timer moved out of its shard)");
        async::detail::timers_room_test_hook.store(room_collect);
        arm(holder, true);
        async::event e = async::after(0ms);
        e.wait();
        net.done = true;
        async::detail::timers_room_test_hook.store(nullptr);
        if (collect_armed || sweep_out.load() != 1 || q.size() != 1 || q.try_receive() || !timers.heaps_valid()) {
            std::fprintf(stderr, "armed %d swept %d queue %zu valid %d\n", (int)collect_armed.load(), sweep_out.load(), q.size(), (int)timers.heaps_valid());
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(TimersRing_DeathTest, AnAftersPushMakesNoRootUnderTheShardsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(ring_of_a_push(false), ::testing::ExitedWithCode(0), "");
}

TEST(TimersRing_DeathTest, ADelayQueuesTimerPushMakesNoRootUnderTheShardsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(ring_of_a_push(true), ::testing::ExitedWithCode(0), "");
}

TEST(TimersRing_DeathTest, APassMakesNoRootUnderTheShardsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(ring_of_a_pass(), ::testing::ExitedWithCode(0), "");
}

// The many-thread scenario (DESIGN 1122): twice as many plain threads as
// the machine has cores (all of them on the one shard every thread that is
// no worker shares) and half as many tasks as cores on the workers' shards
// arm, move, fire and cancel timers, while a thread forces collections whose
// sweeps arm timers too: an after and an at of up to 300 us each waited for
// (fired once), a delay queue's timer armed for an element due in an hour,
// moved earlier by an element due within 300 us, fired for it and cancelled
// by the queue's close, and holders let go of whose sweep inserts an
// element due in 200 us into a queue the test holds; each thread keeps
// HeldPerThread deadlines an hour away through its rounds, so the shared
// shard grows by the one-growth path under all the threads (DESIGN 1523,
// round 1). Counted: every timer waited for fired, every element received
// once, the swept inserts all received, the shard's room grown for the
// deadlines held, and at the end no timer of the scenario left armed and
// every heap in order. In a process of its own, so that the heaps hold the
// scenario's timers alone
namespace {
    // The rooms the timers make (timers_room_test_hook: every _grow, a
    // shard's or the pass's own heap's), those of a sweeping thread apart
    std::atomic<long> rooms_made = {0};
    std::atomic<long> rooms_sweeping = {0};

    void count_room() noexcept {
        ++rooms_made;
        if (sgcl::detail::sweeping) {
            ++rooms_sweeping;
        }
    }

    void never_fires(void*) {
    }

    long peak_mb() {
        struct rusage u;
        getrusage(RUSAGE_SELF, &u);
        return long(u.ru_maxrss >> 20);
    }

    // A test's figures, on stderr (the death test's match) and on stdout,
    // which the test program shows when the test passes
    void say(const char* format, ...) {
        std::va_list args;
        va_start(args, format);
        std::va_list again;
        va_copy(again, args);
        std::vfprintf(stderr, format, args);
        std::vfprintf(stdout, format, again);
        std::fflush(stdout);
        va_end(again);
        va_end(args);
    }

    std::atomic<long> fired = {0};
    std::atomic<long> wrong = {0};
    std::atomic<long> swept_made = {0};
    std::atomic<long> task_waits = {0};
    std::atomic<size_t> room_reached = {0};   // the last shard's room seen by the threads once their deadlines are armed

    // Deadlines an hour away a thread keeps through its rounds: twice the
    // cores of threads arming them at once grow the last shard through ten
    // doublings and more (16 to 16 384 and past) by the one-growth path,
    // the pushes that find a growth in flight waiting for it, while
    // collections sweep arms there
    constexpr int HeldPerThread = 256;

    struct SweptLater {
        explicit SweptLater(const async::delay_queue<int>& q)
        : q(q) {
        }

        ~SweptLater() {
            async::detail::QuietWakes quiet;
            q.insert(1, 200us);
        }

        async::delay_queue<int> q;
    };

    SGCL_NOINLINE void let_go_of_a_swept_later(const async::delay_queue<int>& q) {
        tracked_ptr<void> h = make_tracked<SweptLater>(q);   // garbage at the return: a sweep inserts
        ++swept_made;
    }

    void timers_on_a_thread(const async::delay_queue<int>& swept, unsigned seed, int rounds) {
        uint32_t x = seed * 2654435761u + 1;
        auto next = [&x] {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            return x;
        };
        sgcl::vector<async::stop_source> held;
        for (int i = 0; i < HeldPerThread; ++i) {
            async::stop_source s;
            s.stop_after(1h);
            held.push_back(s);
        }
        const size_t room = async::detail::timers_instance().shard_room()[Last];
        size_t seen = room_reached.load();
        while (room > seen && !room_reached.compare_exchange_weak(seen, room)) {
        }
        for (int r = 0; r < rounds; ++r) {
            async::event e = (r & 1) ? async::after(std::chrono::microseconds(next() % 300)) : async::at(clock::now() + std::chrono::microseconds(next() % 300));
            async::delay_queue<int> q;
            (void)q.insert(1, 1h);
            (void)q.insert(2, std::chrono::microseconds(next() % 300));
            optional<int> v = q.receive().wait();
            if (v != 2) {
                ++wrong;
            }
            q.close();   // the element due in an hour dropped, its timer cancelled
            if (!q.closed() || q.size() != 0) {
                ++wrong;
            }
            e.wait();
            ++fired;
            if (r % 8 == 0) {
                let_go_of_a_swept_later(swept);
            }
        }
        for (auto& s : held) {
            s.request_stop();   // its deadline's timer cancelled
        }
    }

    async::task<long> timers_in_a_task(unsigned seed, int rounds) {
        uint32_t x = seed * 40503u + 7;
        long n = 0;
        for (int r = 0; r < rounds; ++r) {
            x = x * 1103515245u + 12345u;
            co_await async::sleep(std::chrono::microseconds((x >> 8) % 300));
            co_await async::after(std::chrono::microseconds((x >> 16) % 300));
            n += 2;
            ++task_waits;
        }
        co_return n;
    }

    [[noreturn]] void many_threads_arm_fire_and_cancel() {
        alarm(300);
        auto& timers = async::detail::timers_instance();
        const size_t armed_before = timers.armed();
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
        const unsigned threads = 2 * cores;
        const unsigned tasks = std::max(1u, cores / 2);
        constexpr int Rounds = 200;
        async::delay_queue<int> swept;
        async::detail::timers_room_test_hook.store(count_room);
        std::atomic<bool> done = {false};
        std::atomic<long> collections = {0};
        std::thread collecting([&done, &collections] {
            while (!done.load()) {
                collector::force_collect(true);
                ++collections;
                std::this_thread::sleep_for(1ms);
            }
        });
        sgcl::vector<async::task<long>> in_tasks;
        for (unsigned i = 0; i < tasks; ++i) {
            in_tasks.push_back(async::spawn(timers_in_a_task(i + 1, Rounds)));
        }
        std::vector<std::thread> on_threads;
        for (unsigned i = 0; i < threads; ++i) {
            on_threads.emplace_back([&swept, i] { timers_on_a_thread(swept, i + 1, Rounds); });
        }
        for (auto& t : on_threads) {
            t.join();
        }
        long task_sum = 0;
        for (auto& t : in_tasks) {
            task_sum += t.wait();
        }
        // every holder let go of swept: its element received once
        long received = 0;
        for (int i = 0; i < 30000 && received < swept_made.load(); ++i) {   // a net of 30 s: each collection sweeps them
            if (swept.try_receive()) {
                ++received;
            } else {
                collector::force_collect(true);
                std::this_thread::sleep_for(1ms);
            }
        }
        done = true;
        collecting.join();
        const long made = swept_made.load();
        swept.close();   // a timer it may still hold armed, for an element already taken: cancelled
        size_t armed_after = timers.armed();
        for (int i = 0; i < 1000 && armed_after != armed_before; ++i) {   // a timer firing into a queue just served leaves its heap at its time
            std::this_thread::sleep_for(1ms);
            armed_after = timers.armed();
        }
        async::detail::timers_room_test_hook.store(nullptr);
        const long want = long(threads) * Rounds;
        const size_t held_all = size_t(threads) * HeldPerThread;
        if (fired.load() != want || wrong.load() != 0 || task_sum != 2L * tasks * Rounds || received != made || made != long(threads) * ((Rounds + 7) / 8) || armed_after != armed_before || !timers.heaps_valid() || collections.load() == 0 || room_reached.load() < held_all / 2) {
            std::fprintf(stderr, "fired %ld of %ld wrong %ld tasks %ld of %ld swept %ld of %ld armed %zu before %zu valid %d collections %ld room %zu for %zu held\n", fired.load(), want, wrong.load(), task_sum, 2L * tasks * Rounds, received, made, armed_after, armed_before, (int)timers.heaps_valid(), collections.load(), room_reached.load(), held_all);
            std::_Exit(4);
        }
        say("threads %u tasks %u: fired %ld, task waits %ld, swept inserts %ld, collections %ld, the last shard's room %zu for %zu deadlines held, rooms made %ld (by a sweep %ld)\n", threads, tasks, fired.load(), task_sum, made, collections.load(), room_reached.load(), held_all, rooms_made.load(), rooms_sweeping.load());
        std::_Exit(0);
    }
}

TEST(TimersRing_DeathTest, ManyThreadsArmMoveFireAndCancelWhileCollectionsSweepArms) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(many_threads_arm_fire_and_cancel(), ::testing::ExitedWithCode(0), "threads [0-9]+ tasks");
}

// The heaps' room (DESIGN 1523, round 1). A heap grows by doubling, its
// roots made with the shard's lock let go of; one growth at a time, so the
// rooms made by threads that are not sweeping are at most the doublings
// from the room before to the room after: each growth starts from the room
// in place, and none starts while another runs (a sweeping thread, which
// never waits, would make its own: none sweeps arms here). Without it every
// push that found the heap full made a room of its own: twice the cores of
// threads, 2^20 timers, 167 to 178 rooms where 16 doublings were needed
// and a peak 5.8 to 6.4 times the base's
namespace {
    [[noreturn]] void growers_one_at_a_time() {
        alarm(200);
        auto& timers = async::detail::timers_instance();
        (void)async::after(1h);   // the thread started, the last shard's first room made
        const size_t room0 = timers.shard_room()[Last];
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
        const unsigned threads = 2 * cores;
        const size_t per = (size_t(1) << 20) / threads;
        async::detail::timers_room_test_hook.store(count_room);
        std::atomic<unsigned> ready = {0};
        std::atomic<bool> go = {false};
        std::vector<std::thread> ts;
        for (unsigned i = 0; i < threads; ++i) {
            ts.emplace_back([&ready, &go, per] {
                ++ready;
                while (!go.load()) {
                    std::this_thread::yield();
                }
                const auto when = clock::now() + 1h;
                for (size_t k = 0; k < per; ++k) {
                    (void)async::detail::add_timer_keeping(when, tracked_ptr<void>(), never_fires);
                }
            });
        }
        while (ready.load() != threads) {
            std::this_thread::yield();
        }
        const auto t0 = std::chrono::steady_clock::now();
        go = true;
        for (auto& t : ts) {
            t.join();
        }
        const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        async::detail::timers_room_test_hook.store(nullptr);
        const size_t room1 = timers.shard_room()[Last];
        const size_t n = timers.shard_sizes()[Last];
        long doublings = 0;
        for (size_t r = room0; r < room1; r *= 2) {
            ++doublings;
        }
        const long plain = rooms_made.load() - rooms_sweeping.load();
        say("growers: threads %u timers %zu room %zu from %zu, rooms made %ld (by a sweep %ld), doublings %ld, peak %ld MB, %lld ms\n", threads, n, room1, room0, rooms_made.load(), rooms_sweeping.load(), doublings, peak_mb(), ms);
        if (plain > doublings || n != 1 + threads * per || room1 < n) {
            std::_Exit(4);
        }
        std::_Exit(0);
    }

    // 2^20 timers due at once from one thread, all fired (the pass's own
    // heap held them, the last shard emptied by firing, which no push
    // sweeps): the roots of both rooms given back by the pass that leaves
    // them so, so the root cells come back to their count before but for
    // the two rooms' floor (a room of four times MinRoom, 64 roots, is never
    // trimmed: 128 over the count before at most). Without it the rooms kept their
    // cells for good: 1 048 576 root cells where the base leaves none, 8.8
    // MB live and every full collection 9 times slower. The pass gives them
    // back at its end, after it fired the last timer: waited for, a full
    // collection a look, with a net of 10 s. Printed beside: the mean time
    // of ten full collections before the burst and after it
    double mean_cycle_ms() {
        double ms = 0;
        for (int i = 0; i < 10; ++i) {
            collector::force_collect(true);
            ms += collector::get_statistics().last_cycle_ms;
        }
        return ms / 10;
    }

    [[noreturn]] void burst_gives_its_room_back() {
        alarm(200);
        auto& timers = async::detail::timers_instance();
        async::event first = async::after(0ms);
        first.wait();
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
        const auto before = collector::get_statistics();
        const double cycle0 = mean_cycle_ms();
        {
            const auto when = clock::now() + 20ms;
            for (int k = 0; k < (1 << 20); ++k) {
                (void)async::detail::add_timer_keeping(when, tracked_ptr<void>(), never_fires);
            }
            async::event last = async::after(60ms);
            last.wait();
        }
        constexpr size_t Floor = 128;   // two heaps, each at most 4 * MinRoom roots (a room of 64 is never trimmed)
        const auto net = std::chrono::steady_clock::now() + 10s;
        auto after = collector::get_statistics();
        while (std::chrono::steady_clock::now() < net) {
            collector::force_collect(true);
            after = collector::get_statistics();
            if (timers.size() == 0 && after.root_cells <= before.root_cells + Floor) {
                break;
            }
            std::this_thread::sleep_for(1ms);
        }
        const double cycle1 = mean_cycle_ms();
        say("burst: timers left %zu, the last shard's room %zu, root cells %zu (before %zu), live bytes %zu (before %zu), a full collection %.3f ms (before %.3f), peak %ld MB\n", timers.size(), timers.shard_room()[Last], after.root_cells, before.root_cells, after.live_bytes, before.live_bytes, cycle1, cycle0, peak_mb());
        if (timers.size() != 0 || after.root_cells > before.root_cells + Floor) {
            std::_Exit(4);
        }
        std::_Exit(0);
    }

    // The sweep's trim: 4096 deadlines an hour away in the last shard,
    // cancelled, then adds until one sweeps them out: the room past four
    // times what is left is trimmed to twice it (MinRoom at least)
    [[noreturn]] void sweep_trims_the_room() {
        alarm(100);
        auto& timers = async::detail::timers_instance();
        constexpr size_t N = 4096;
        size_t room_full = 0;
        {
            sgcl::vector<async::stop_source> sources;
            for (size_t i = 0; i < N; ++i) {
                async::stop_source s;
                s.stop_after(1h);
                sources.push_back(s);
            }
            room_full = timers.shard_room()[Last];
            for (auto& s : sources) {
                s.request_stop();
            }
        }
        size_t was = timers.shard_sizes()[Last];
        bool swept = false;
        sgcl::vector<async::event> kept;
        for (size_t i = 0; i < 2 * N && !swept; ++i) {
            kept.push_back(async::after(1h));
            const size_t now = timers.shard_sizes()[Last];
            swept = now < was;
            was = now;
        }
        const size_t room = timers.shard_room()[Last];
        const size_t size = timers.shard_sizes()[Last];
        say("sweep: room %zu at %zu deadlines, after their sweep %zu for %zu timers\n", room_full, N, room, size);
        if (!swept || room_full < N || room > 2 * std::max<size_t>(16, size) || room < size || !timers.heaps_valid()) {
            std::_Exit(4);
        }
        std::_Exit(0);
    }
}

TEST(TimersRing_DeathTest, ThreadsThatFindTheHeapFullGrowItOneAtATime) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(growers_one_at_a_time(), ::testing::ExitedWithCode(0), "growers: ");
}

TEST(TimersRing_DeathTest, ABurstsRoomIsGivenBackByThePassThatFiredIt) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(burst_gives_its_room_back(), ::testing::ExitedWithCode(0), "burst: ");
}

TEST(TimersRing_DeathTest, ASweepTrimsTheRoomItsCancelledTimersLeft) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(sweep_trims_the_room(), ::testing::ExitedWithCode(0), "sweep: ");
}
