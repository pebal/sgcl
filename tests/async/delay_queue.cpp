//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::delay_queue (DESIGN 625) at its boundaries (DESIGN 408), on the
// manual clock (no sleeping: the time moves when a test moves it): times in
// the past and at the end of time, equal times in their order, reset and
// remove of keys gone, of the empty key, of another queue's; receive
// waiting, woken by a time come and by the close; select; the one timer;
// elements whose move throws, move-only, holding a tracked word; the
// memory of n elements and after a drain; tasks and threads at once.
// Expected values from the queue's specification (the sketch's: a sorted
// multiset by (time, insertion)), never from the code.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/detail/memory_counters.h>   // debug_thread_allocations
#include <sgcl/core/detail/array_base.h>   // the header of a table's block
#include <sgcl/core/detail/maker.h>        // buffer_classes: a block as allocated
#include <sgcl/core/vector.h>
#include <src/async/timer_state.h>   // timers_instance().counts(): the queue's timer moved, not made again
#include <sgcl/async/delay_queue.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;
    using sgcl::optional;
    using sgcl::time_point;
    using sgcl::duration;
    using sgcl::clock;

    template<class P>
    bool until(P p) {
        return test_wait::eventually([&] { return p(); });
    }

    // The entries on q's receivers' list (detail::DelayAccess, live and
    // dead): a blocking receive's or a select's waiter, pushed when its
    // first look found nothing
    template<class T>
    size_t entries(const async::delay_queue<T>& q) {
        return async::detail::DelayAccess::receiver_entries(q);
    }

    // A waiter of q's on its list since `before` entries were counted: the
    // receiver past its push, so a close or a time come reaches it through
    // the list, whether it has parked yet or not (the interleavings:
    // TheCloseWithAMoveThatThrows)
    template<class T>
    bool waiting_after(const async::delay_queue<T>& q, size_t before) {
        return until([&] { return entries(q) > before; });
    }

    // An element whose destructions are counted
    struct Counted {
        int v = 0;
        static inline std::atomic<int> alive{0};

        explicit Counted(int v) noexcept
        : v(v) {
            ++alive;
        }

        Counted(Counted&& o) noexcept
        : v(o.v) {
            ++alive;
        }

        Counted& operator=(Counted&&) noexcept = default;

        ~Counted() {
            --alive;
        }
    };

    // An element whose move throws when asked to, once
    struct Touchy {
        int v = 0;
        static inline bool fail = false;

        explicit Touchy(int v) noexcept
        : v(v) {
        }

        Touchy(Touchy&& o)
        : v(o.v) {
            if (std::exchange(fail, false)) {
                throw std::runtime_error("move");
            }
        }

        Touchy& operator=(Touchy&& o) {
            v = o.v;
            return *this;
        }
    };
}

// The constructors throw nothing whatever T is (fix-g1-small): no T is made
// there, only the state (managed memory refused ends the process); a T whose
// move throws (Touchy) or that holds a tracked word (a string) the same
static_assert(std::is_nothrow_default_constructible_v<async::delay_queue<int>>);
static_assert(std::is_nothrow_default_constructible_v<async::delay_queue<Touchy>>);
static_assert(std::is_nothrow_default_constructible_v<async::delay_queue<sgcl::string>>);
static_assert(std::is_nothrow_default_constructible_v<async::delay_queue<std::string>>);
static_assert(std::is_nothrow_copy_constructible_v<async::delay_queue<Touchy>>);
static_assert(std::is_nothrow_copy_assignable_v<async::delay_queue<Touchy>>);

TEST(DelayQueue_Tests, PastAndEndOfTime) {
    async::manual_clock c;
    c.install();
    async::delay_queue<int> q;
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.next());
    auto past = q.insert(1, c.now() - 1s);
    auto never = q.insert(2, time_point::max());
    EXPECT_NE(past, never);
    EXPECT_EQ(q.size(), 2u);
    EXPECT_EQ(q.next(), optional<time_point>(c.now() - 1s));
    EXPECT_EQ(q.try_receive(), optional<int>(1));   // due at once
    EXPECT_FALSE(q.try_receive());                  // the other never due
    EXPECT_EQ(q.next(), optional<time_point>(time_point::max()));   // held, at the end of time
    c.advance(24h);
    EXPECT_FALSE(q.try_receive());
    EXPECT_EQ(q.deadline(never), optional<time_point>(time_point::max()));
    EXPECT_FALSE(q.deadline(past));                 // came out
    q.close();
    EXPECT_TRUE(q.empty());                         // the not-due one dropped at close
    EXPECT_FALSE(q.receive().wait());
}

TEST(DelayQueue_Tests, EqualTimesInTheirOrder) {
    async::manual_clock c;
    c.install();
    async::delay_queue<int> q;
    const time_point t = c.now() + 10ms;
    for (int i = 0; i < 100; ++i) {
        q.insert(i, t);
    }
    q.insert(-1, t - 1ms);
    c.advance(10ms);
    EXPECT_EQ(q.try_receive(), optional<int>(-1));
    for (int i = 0; i < 100; ++i) {
        ASSERT_EQ(q.try_receive(), optional<int>(i));
    }
    EXPECT_FALSE(q.try_receive());
}

TEST(DelayQueue_Tests, ResetAndRemove) {
    async::manual_clock c;
    c.install();
    async::delay_queue<int> q;
    auto a = q.insert(1, 30ms);
    auto b = q.insert(2, 20ms);
    auto d = q.insert(3, 10ms);
    EXPECT_TRUE(q.reset(a, 5ms));                  // earlier
    EXPECT_TRUE(q.reset(d, 40ms));                 // later
    EXPECT_TRUE(q.reset(b, c.now() + 20ms));       // the same time
    EXPECT_EQ(q.deadline(a), optional<time_point>(c.now() + 5ms));
    EXPECT_EQ(q.remove(b), optional<int>(2));
    EXPECT_FALSE(q.remove(b));                     // gone
    EXPECT_FALSE(q.reset(b, 1ms));
    EXPECT_FALSE(q.deadline(b));
    c.advance(5ms);
    EXPECT_EQ(q.try_receive(), optional<int>(1));
    EXPECT_FALSE(q.reset(a, 1ms));                 // came out
    EXPECT_FALSE(q.remove(a));
    // the empty key, another queue's key: refused, never another element's
    async::delay_queue<int>::key none;
    EXPECT_FALSE(q.remove(none));
    EXPECT_FALSE(q.reset(none, 1ms));
    EXPECT_FALSE(q.deadline(none));
    // a key of a slot reused: the generation differs
    auto x = q.insert(5, 1h);
    EXPECT_EQ(q.remove(x), optional<int>(5));
    auto y = q.insert(6, 1h);      // takes x's slot
    EXPECT_NE(x, y);
    EXPECT_FALSE(q.remove(x));
    EXPECT_EQ(q.remove(y), optional<int>(6));
    c.advance(40ms);
    EXPECT_EQ(q.try_receive(), optional<int>(3));
}

// A key of another queue: its slot out of this queue's range is refused;
// one in range names a slot of this queue only when its generation is
// that slot's, which the queues' first keys share (the generations start
// alike): refused once the slot moved on
TEST(DelayQueue_Tests, AnotherQueuesKey) {
    async::delay_queue<int> a, b;
    auto ka = a.insert(1, 1h);
    for (int i = 0; i < 4; ++i) {
        (void)b.insert(i, 1h);
    }
    auto far = b.insert(9, 1h);   // slot 4: none in a
    EXPECT_FALSE(a.remove(far));
    EXPECT_FALSE(a.reset(far, 1ms));
    EXPECT_EQ(a.size(), 1u);
    EXPECT_EQ(a.remove(ka), optional<int>(1));
}

// 2^20 inserts and removes on one slot: every key refused once used
TEST(DelayQueue_Tests, TheGenerationStepsEveryReuse) {
    async::delay_queue<int> q;
    auto keep = q.insert(0, 1h);   // the table never let go of
    auto prev = q.insert(1, 1h);
    ASSERT_TRUE(q.remove(prev));
    for (int i = 0; i < (1 << 20); ++i) {
        auto k = q.insert(i, 1h);
        ASSERT_FALSE(q.remove(prev));
        ASSERT_TRUE(q.remove(k));
        prev = k;
    }
    EXPECT_TRUE(q.remove(keep));
}

TEST(DelayQueue_Tests, AReceiveWaitsForTheTime) {
    async::manual_clock c;
    c.install();
    async::delay_queue<std::string> q;
    std::atomic<int> got{0};
    std::string value;
    std::thread t([&] {
        auto v = q.receive().wait();
        value = v ? *v : "<none>";
        got = 1;
    });
    q.insert("later", 50ms);
    c.advance(49ms);
    std::this_thread::sleep_for(20ms);   // a receiver that took it early would be seen by now (not the assertion)
    EXPECT_EQ(got.load(), 0);
    c.advance(1ms);
    ASSERT_TRUE(until([&] { return got.load() == 1; }));
    t.join();
    EXPECT_EQ(value, "later");
}

TEST(DelayQueue_Tests, ATaskWaits) {
    async::manual_clock c;
    c.install();
    async::delay_queue<int> q;
    auto task = [](async::delay_queue<int> q) -> async::task<int> {
        int sum = 0;
        while (auto v = co_await q.receive()) {
            sum += *v;
        }
        co_return sum;
    }(q);
    auto running = async::spawn(std::move(task));
    for (int i = 1; i <= 10; ++i) {
        q.insert(i, std::chrono::milliseconds(i));
    }
    c.advance(10ms);
    ASSERT_TRUE(until([&] { return q.empty(); }));
    q.close();
    EXPECT_EQ(running.wait(), 55);
}

TEST(DelayQueue_Tests, TheClose) {
    async::manual_clock c;
    c.install();
    async::delay_queue<Counted> q;
    // a waiting receiver woken with nothing
    std::atomic<int> state{0};
    const size_t entries0 = entries(q);
    std::thread t([&] {
        state = q.receive().wait() ? 2 : 1;
    });
    EXPECT_TRUE(waiting_after(q, entries0));   // the close finds it on the list
    q.close();
    ASSERT_TRUE(until([&] { return state.load() != 0; }));
    t.join();
    EXPECT_EQ(state.load(), 1);
    // inserted after: dropped, the empty key back
    const int before = Counted::alive.load();
    auto k = q.insert(Counted(1), 1ms);
    EXPECT_EQ(k, async::delay_queue<Counted>::key());
    EXPECT_EQ(Counted::alive.load(), before);
    EXPECT_TRUE(q.closed());
    q.close();   // twice: nothing more
    // due elements come first, the rest is dropped at the close
    async::delay_queue<Counted> r;
    r.insert(Counted(1), c.now());
    r.insert(Counted(2), c.now());
    r.insert(Counted(3), 1h);
    const int with = Counted::alive.load();
    r.close();
    EXPECT_EQ(Counted::alive.load(), with - 1);   // the one not due, destroyed by the close
    EXPECT_EQ(r.receive().wait()->v, 1);
    EXPECT_EQ(r.try_receive()->v, 2);
    EXPECT_FALSE(r.receive().wait());
    // a range-for ends at the close
    async::delay_queue<int> s;
    s.insert(1, c.now());
    s.insert(2, c.now());
    s.close();
    int n = 0;
    for (int v : s) {
        n += v;
    }
    EXPECT_EQ(n, 3);
}

TEST(DelayQueue_Tests, Select) {
    async::manual_clock c;
    c.install();
    async::delay_queue<int> q;
    async::channel<int> ch(1);
    q.insert(7, 10ms);
    // the channel's element wins while nothing is due; the queue's stays
    ASSERT_TRUE(ch.try_send(1));
    int got = 0;
    size_t i = async::select(q.on_receive([&](int v) { got = v; }), ch.on_receive([&](int v) { got = 100 + v; })).wait();
    EXPECT_EQ(i, 1u);
    EXPECT_EQ(got, 101);
    EXPECT_EQ(q.size(), 1u);
    // a select waiting on both: the queue's element when its time comes
    std::atomic<int> picked{-1};
    const size_t before_t = entries(q);
    std::thread t([&] {
        int v = 0;
        size_t w = async::select(q.on_receive([&](int x) { v = x; }), ch.on_receive([&](int x) { v = 100 + x; })).wait();
        picked = int(w) * 1000 + v;
    });
    EXPECT_TRUE(waiting_after(q, before_t));   // its case on the queue's list: the time comes to a waiting select (7 either way)
    c.advance(10ms);
    ASSERT_TRUE(until([&] { return picked.load() != -1; }));
    t.join();
    EXPECT_EQ(picked.load(), 7);
    EXPECT_TRUE(q.empty());
    // a select whose other case won leaves the element in the queue
    q.insert(8, 1h);
    ASSERT_TRUE(ch.try_send(2));
    std::thread u([&] {
        (void)async::select(q.on_receive([](int) {}), ch.on_receive([](int) {})).wait();
    });
    u.join();
    EXPECT_EQ(q.size(), 1u);
    // the close serves a select's case with nothing (f(optional))
    std::atomic<int> closed_seen{0};
    const size_t before_v = entries(q);
    std::thread v([&] {
        (void)async::select(q.on_receive([&](optional<int> x) { closed_seen = x ? 2 : 1; }), ch.on_receive([](int) {})).wait();
    });
    EXPECT_TRUE(waiting_after(q, before_v));   // its case on the queue's list: the close serves a waiting select (1 either way)
    q.close();
    ASSERT_TRUE(until([&] { return closed_seen.load() != 0; }));
    v.join();
    EXPECT_EQ(closed_seen.load(), 1);
}

// One timer per queue: inserts at later times arm once, ever earlier ones
// each time; a reset to later never arms again (the armed timer fires
// early, finds nothing due and arms the next)
TEST(DelayQueue_Tests, OneTimer) {
    async::manual_clock c;
    c.install();
    async::delay_queue<int> q;
    const uint64_t a0 = async::detail::delay_timer_arms.load();
    for (int i = 0; i < 10000; ++i) {
        q.insert(i, std::chrono::milliseconds(1 + i));
    }
    EXPECT_EQ(async::detail::delay_timer_arms.load() - a0, 1u);
    async::delay_queue<int> e;
    const uint64_t a1 = async::detail::delay_timer_arms.load();
    for (int i = 0; i < 100; ++i) {
        e.insert(i, std::chrono::milliseconds(1000 - i));
    }
    EXPECT_EQ(async::detail::delay_timer_arms.load() - a1, 100u);
    async::delay_queue<int> r;
    auto k = r.insert(1, 10ms);
    const uint64_t a2 = async::detail::delay_timer_arms.load();
    EXPECT_TRUE(r.reset(k, 20ms));
    EXPECT_TRUE(r.reset(k, 30ms));
    EXPECT_EQ(async::detail::delay_timer_arms.load() - a2, 0u);
    // the early one fires, finds nothing due, arms the next
    std::atomic<int> got{0};
    std::thread t([&] {
        got = r.receive().wait().value_or(-1);
    });
    c.advance(10ms);
    std::this_thread::sleep_for(10ms);
    EXPECT_EQ(got.load(), 0);
    c.advance(20ms);
    ASSERT_TRUE(until([&] { return got.load() == 1; }));
    t.join();
}

// An insert earlier than the armed time moves the queue's timer to it in
// its heap (DESIGN 1046): no new Timer, the earliest point of the timers no
// later than the new one (what manual_clock::run moves the time to; the
// cancelled timers of other tests count too), and a move of the clock to it
// hands the element to a waiting receiver, not before; the timer armed anew
// after it fired (a new Timer: the fired one is out of its heap) moves the
// same way for the next earlier insert
TEST(DelayQueue_Tests, AnEarlierInsertMovesTheTimer) {
    async::manual_clock c;
    c.install();
    auto& timers = async::detail::timers_instance();
    async::delay_queue<int> q;
    q.insert(1, 1h);
    const auto c0 = timers.counts();
    for (int i = 0; i < 100; ++i) {
        q.insert(2, std::chrono::milliseconds(200 - i));
    }
    const auto c1 = timers.counts();
    EXPECT_EQ(c1.moved - c0.moved, 100u);
    EXPECT_EQ(c1.added - c0.added, 0u);
    EXPECT_LE(async::detail::timers_earliest(), c.now() + 101ms);
    std::atomic<int> got{0};
    std::thread t([&] {
        got = q.receive().wait().value_or(-1);
    });
    ASSERT_TRUE(waiting_after(q, 0));
    c.advance(100ms);
    std::this_thread::sleep_for(10ms);   // a receiver served early would be seen by now (not the assertion)
    EXPECT_EQ(got.load(), 0);
    c.advance(1ms);
    ASSERT_TRUE(until([&] { return got.load() == 2; }));
    t.join();
    c.advance(99ms);                     // the other 99 due
    for (int i = 0; i < 99; ++i) {
        EXPECT_EQ(q.try_receive().value_or(-1), 2);
    }
    EXPECT_EQ(q.size(), 1u);             // the hour's, its timer armed anew by the last take
    const auto c2 = timers.counts();
    q.insert(3, 50ms);
    EXPECT_EQ(timers.counts().moved - c2.moved, 1u);
    EXPECT_EQ(timers.counts().added - c2.added, 0u);
    c.advance(50ms);
    EXPECT_EQ(q.receive().wait().value_or(-1), 3);
}

// A queue's new timer is made after its lock, published under it, and put
// into the timers' heaps after it (DESIGN 1509): a hold made between the
// publication and the push meets it on its way in. The hook stands there
// and makes that hold once, on the same thread: an insert earlier than it
// (the timer on its way cannot be moved: a new one replaces it, the old one
// pushed cancelled), an insert later than it (nothing to arm: the one on its
// way is marked in its heap and fires), a close (it is pushed cancelled and
// never fires into the queue). Each case's elements come out at their time
// as the manual clock passes it, no sooner, and the timers' heaps stay valid
namespace {
    async::delay_queue<int>* on_the_way = nullptr;   // the test's queue, on its stack
    int on_the_way_insert = 0;                       // the inner insert's time in ms; 0: a close
    std::atomic<int> on_the_way_calls{0};

    void meet_the_timer_on_its_way() {
        if (on_the_way_calls.fetch_add(1) != 0) {
            return;   // the inner call's own new timer goes in untouched
        }
        if (on_the_way_insert == 0) {
            on_the_way->close();
        } else {
            on_the_way->insert(2, std::chrono::milliseconds(on_the_way_insert));
        }
    }

    // The elements a thread took, in order
    struct Taken {
        std::atomic<int> n{0};
        int value[2] = {};
    };
}

TEST(DelayQueue_Tests, ATimerOnItsWayIntoTheHeapsIsReplacedOrServed) {
    async::manual_clock c;
    c.install();
    auto& timers = async::detail::timers_instance();
    struct Case {
        int inner;          // the inner insert's ms, 0 for a close
        int first, second;  // what comes out, in order (0: nothing)
        int added;          // timers pushed into the heaps by the two inserts (the later one arms nothing)
    };
    for (Case k : {Case{100, 2, 1, 2}, Case{300, 1, 2, 1}, Case{0, 0, 0, 1}}) {
        SCOPED_TRACE(k.inner);
        async::delay_queue<int> q;
        on_the_way = &q;
        on_the_way_insert = k.inner;
        on_the_way_calls = 0;
        const auto c0 = timers.counts();
        async::detail::delay_timer_push_test_hook.store(&meet_the_timer_on_its_way);
        q.insert(1, 200ms);   // its new timer meets the hook's hold on its way in
        async::detail::delay_timer_push_test_hook.store(nullptr);
        EXPECT_GE(on_the_way_calls.load(), 1);
        const auto c1 = timers.counts();
        EXPECT_EQ(c1.added - c0.added, uint64_t(k.added));
        EXPECT_EQ(c1.moved - c0.moved, 0u);
        EXPECT_TRUE(timers.heaps_valid());
        if (k.inner == 0) {
            EXPECT_TRUE(q.closed());
            EXPECT_EQ(q.size(), 0u);
            c.advance(400ms);   // the cancelled timer fires into nothing
            EXPECT_FALSE(q.receive().wait().has_value());
            continue;
        }
        Taken taken;
        std::thread t([&] {
            for (int i = 0; i < 2; ++i) {
                taken.value[i] = q.receive().wait().value_or(-1);
                taken.n.fetch_add(1);
            }
        });
        ASSERT_TRUE(waiting_after(q, 0));
        const int early = std::min(k.inner, 200);
        const int late = std::max(k.inner, 200);
        c.advance(std::chrono::milliseconds(early - 1));
        std::this_thread::sleep_for(10ms);   // a receiver served early would be seen by now (not the assertion)
        EXPECT_EQ(taken.n.load(), 0);
        c.advance(1ms);
        ASSERT_TRUE(until([&] { return taken.n.load() == 1; }));
        c.advance(std::chrono::milliseconds(late - early - 1));
        std::this_thread::sleep_for(10ms);
        EXPECT_EQ(taken.n.load(), 1);
        c.advance(1ms);   // the timer armed anew after the first fired
        ASSERT_TRUE(until([&] { return taken.n.load() == 2; }));
        t.join();
        EXPECT_EQ(taken.value[0], k.first);
        EXPECT_EQ(taken.value[1], k.second);
        EXPECT_TRUE(timers.heaps_valid());
        q.close();
    }
    on_the_way = nullptr;
}

namespace {
    async::task<size_t> stopped_receiver(async::delay_queue<int> q, async::stop_token token, std::atomic<int>* resumed) {
        const size_t i = co_await async::select(q.on_receive([](int) {}), token.on_stop([] {}));
        resumed->fetch_add(1);
        co_return i;
    }
}

// A receiver stopped by its token while another thread's inserts, each
// earlier than the last, move the queue's timer in its heap (DESIGN 1046;
// package 1086, the stop racing the moves): the receive ends once, by the
// stop; no insert makes a new timer; no element comes out before its time,
// none is lost: past their times every one comes out, in their order. On
// the manual clock: no time comes while the rounds run
TEST(DelayQueue_Tests, AStoppedReceiverWhileInsertsMoveTheTimer) {
    async::manual_clock c;
    c.install();
    auto& timers = async::detail::timers_instance();
    const time_point t0 = c.now();
    async::delay_queue<int> q;
    q.insert(-1, 2h);   // the queue's timer armed
    constexpr int Rounds = 50;
    constexpr int Inserts = 200;
    const auto c0 = timers.counts();
    for (int round = 0; round < Rounds; ++round) {
        async::stop_source source;
        std::atomic<int> resumed{0};
        const size_t before = entries(q);
        auto r = async::spawn(stopped_receiver(q, source.token(), &resumed));
        ASSERT_TRUE(waiting_after(q, before));
        std::atomic<int> done{0};
        std::thread inserter([&] {
            for (int i = 0; i < Inserts; ++i) {
                const int n = round * Inserts + i;
                q.insert(n, t0 + 1h - std::chrono::microseconds(n + 1));
                done.store(i + 1);
            }
        });
        const int at = (round * 37) % Inserts;   // the stop at a step of the inserts the round names
        ASSERT_TRUE(until([&] { return done.load() >= at; }));
        source.request_stop();
        inserter.join();
        EXPECT_EQ(r.wait(), 1u) << "round " << round << ": ended by the stop";
        EXPECT_EQ(resumed.load(), 1);
    }
    const auto c1 = timers.counts();
    EXPECT_EQ(c1.moved - c0.moved, uint64_t(Rounds * Inserts));   // each insert earlier than the last: the timer moved
    EXPECT_EQ(c1.added - c0.added, 0u);
    c.advance_to(t0 + 1h - std::chrono::microseconds(Rounds * Inserts + 1));
    EXPECT_FALSE(q.try_receive()) << "an element out before its time";
    c.advance_to(t0 + 1h);
    for (int n = Rounds * Inserts - 1; n >= 0; --n) {
        EXPECT_EQ(q.try_receive().value_or(-2), n);
    }
    EXPECT_FALSE(q.try_receive());
    c.advance_to(t0 + 2h);
    EXPECT_EQ(q.try_receive().value_or(-2), -1);
    EXPECT_TRUE(q.empty());
}

// An element whose move throws: the basic guarantee (it stays, or it is
// lost; never given twice), the queue as consistent as before
TEST(DelayQueue_Tests, AMoveThatThrows) {
    async::manual_clock c;
    c.install();
    async::delay_queue<Touchy> q;
    Touchy::fail = true;
    EXPECT_THROW(q.insert(Touchy(1), c.now()), std::runtime_error);   // the move into the slot: nothing inserted
    EXPECT_EQ(q.size(), 0u);
    q.insert(Touchy(2), c.now());
    Touchy::fail = true;
    EXPECT_THROW((void)q.try_receive(), std::runtime_error);         // the move out: the element lost
    EXPECT_EQ(q.size(), 0u);
    EXPECT_FALSE(q.try_receive());
    auto k = q.insert(Touchy(3), 1h);
    Touchy::fail = true;
    EXPECT_THROW((void)q.remove(k), std::runtime_error);             // the move out of remove: the element stays
    EXPECT_EQ(q.size(), 1u);
    auto back = q.remove(k);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->v, 3);
    q.insert(Touchy(4), c.now());
    EXPECT_EQ(q.try_receive()->v, 4);                                // the queue goes on
}

// An element whose moves on the closing thread are counted (`counting`, set
// there alone) and throw at the moves named (counted from 0); its lives
// counted, one destroyed twice seen in `twice`
namespace {
    struct Tally {
        int v = 0;
        bool alive = true;
        static inline std::atomic<long> live{0};
        static inline std::atomic<long> moves{0};
        static inline std::atomic<long> twice{0};
        static inline long throw_at[2] = {-1, -1};
        static inline thread_local bool counting = false;

        explicit Tally(int v) noexcept
        : v(v) {
            live.fetch_add(1);
        }

        Tally(Tally&& o)
        : v(o.v) {
            if (!o.alive) {
                twice.fetch_add(1);   // moved from after its destruction
            }
            if (counting) {
                const long m = moves.fetch_add(1);
                if (m == throw_at[0] || m == throw_at[1]) {
                    throw std::runtime_error("move " + std::to_string(m));
                }
            }
            live.fetch_add(1);
        }

        Tally(const Tally&) = delete;

        ~Tally() {
            if (!alive) {
                twice.fetch_add(1);
            }
            alive = false;
            live.fetch_sub(1);
        }
    };
}

// The close with a move that throws while a receiver waits (module
// review C1, DESIGN 1005; RULES 7 "Boundaries", DESIGN 1050): the close
// finishes all the same — the timer disarmed, the state published, the
// waiting receiver woken with nothing — and the first move's exception comes
// out after it; the element whose move threw is destroyed in its slot, the
// other not-due ones dropped as usual, each moved once. The move throws at
// the first, a middle and the last of the close's moves, and at two (the
// first of them comes out). The receiver takes the due element, then waits:
// the close comes once its waiter is on the queue's list (waiting_after),
// which admits three interleavings, each ending in the asserted state —
// the close after the receiver's park: it pops the waiter, claims it and
// wakes it, park returns, the loop finds the queue closed and nothing due;
// the close's store of `closed` before the receiver's last look (the
// exchange and the look seq_cst, the push's fence between push and look):
// the look sees it, and the receiver's cancel either wins (the close then
// pops a dead entry and skips it) or loses to the close's claim (the
// signal already set, park returns at once), either way the loop reaches
// the closed path; the store after the look: the look saw nothing, the
// close's pop, after its store, finds the waiter pushed before the test
// saw it, claims and wakes it, park returns at once or wakes. In each the
// receive returns nothing and the close's wake goes through the list
// (_close_receivers). Before: the exception left the close with `closed`
// already set, so the receiver waited for good
TEST(DelayQueue_Tests, TheCloseWithAMoveThatThrows) {
    async::manual_clock c;
    c.install();
    constexpr long N = 1000;   // the elements not due at the close
    struct Case {
        long at[2];
        const char* what;
    };
    const Case cases[] = {
        {{0, -1}, "move 0"},
        {{N / 2, -1}, "move 500"},
        {{N - 1, -1}, "move 999"},
        {{N / 2, N - 1}, "move 500"},
    };
    for (const Case& k : cases) {
        SCOPED_TRACE(k.what);
        Tally::twice = 0;
        {
            async::delay_queue<Tally> q;
            for (long i = 0; i < N; ++i) {
                q.insert(Tally(int(i)), 1h + std::chrono::seconds(i));
            }
            q.insert(Tally(-1), c.now());   // due: the receiver's first
            std::atomic<int> first{0};      // 1: nothing, 2: the due element, 3: another
            std::atomic<int> second{0};     // 1: nothing, 2: a value
            std::thread t([&] {
                auto a = q.receive().wait();
                first = a ? (a->v == -1 ? 2 : 3) : 1;
                second = q.receive().wait() ? 2 : 1;
            });
            EXPECT_TRUE(waiting_after(q, 0));   // the second receive's waiter on the list (the first took the due one without one)
            EXPECT_EQ(first.load(), 2);
            Tally::moves = 0;
            Tally::throw_at[0] = k.at[0];
            Tally::throw_at[1] = k.at[1];
            Tally::counting = true;
            std::string what;
            try {
                q.close();
            } catch (const std::runtime_error& e) {
                what = e.what();
            }
            Tally::counting = false;
            EXPECT_EQ(what, k.what);                 // the first move that threw
            EXPECT_EQ(Tally::moves.load(), N);       // one move an element not due, the ones that threw included
            const bool woken = until([&] { return second.load() != 0; });
            EXPECT_TRUE(woken);
            if (!woken) {
                std::_Exit(1);   // the old code: the receiver waits for good, the thread cannot be joined
            }
            t.join();
            EXPECT_EQ(second.load(), 1);
            EXPECT_TRUE(q.closed());
            EXPECT_EQ(q.size(), 0u);
            EXPECT_FALSE(q.next());
            q.close();   // twice: nothing more
            EXPECT_FALSE(q.receive().wait());
            EXPECT_EQ(q.insert(Tally(3), c.now()), async::delay_queue<Tally>::key());
        }
        EXPECT_EQ(Tally::live.load(), 0);    // every element destroyed: the dropped, the thrown, the received
        EXPECT_EQ(Tally::twice.load(), 0);   // none twice
    }
}

// A dropped queue holding an element far ahead is collected with it (module
// review D1, DESIGN 1005): its timer holds it weakly (RULES 3.4). Before:
// the timer held the state strongly until the element's time, so none of
// 100 dropped queues' elements was destroyed by two full collections
namespace {
    std::atomic<int> far_destroyed{0};

    struct Big {
        int x[64] = {};

        ~Big() {
            far_destroyed.fetch_add(1);
        }
    };
}

TEST(DelayQueue_Tests, ADroppedQueueWithAFarElementIsCollected) {
    constexpr int N = 100;
    collector::force_collect(true);
    const int before = far_destroyed.load();
    off_frame([] {
        for (int i = 0; i < N; ++i) {
            off_frame([] {
                async::delay_queue<sgcl::tracked_ptr<Big>> q;
                q.insert(sgcl::make_tracked<Big>(), 1h);   // the queue's one timer armed for it
            });
        }
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(far_destroyed.load() - before, N);
}

// The same for a queue a receiver waits on: the waiting frame holds the
// queue (receive's operation), so the weak timer still fires for it
TEST(DelayQueue_Tests, AWeakTimerStillServesAWaitingReceiver) {
    async::manual_clock c;
    c.install();
    std::atomic<int> got{0};
    std::atomic<bool> inserted{false};
    // the queue shown to this thread while it waits for the receiver's
    // waiter, in a managed slot (a handle written by another thread lives
    // in managed memory, pitfall 11), let go of before the collection
    sgcl::tracked_ptr<sgcl::atomic<async::delay_queue<int>>> shown = sgcl::make_tracked<sgcl::atomic<async::delay_queue<int>>>();
    sgcl::atomic<async::delay_queue<int>>& slot = *shown;
    std::thread t([&] {
        async::delay_queue<int> q;
        q.insert(7, 1h);
        slot.store(q);
        inserted = true;
        got = q.receive().wait().value_or(-1);   // the only handle: on this thread's stack
    });
    ASSERT_TRUE(until([&] { return inserted.load(); }));
    off_frame([&] {
        const async::delay_queue<int> q = slot.load();
        EXPECT_TRUE(waiting_after(q, 0));   // the receiver's waiter on the list: past its push (a time come before its look is taken by the look)
        slot.store(async::delay_queue<int>());   // let go: the queue held by the receiving thread alone
    });
    collector::clear_stack();
    collector::force_collect(true);
    c.advance(1h);
    ASSERT_TRUE(until([&] { return got.load() != 0; }));
    t.join();
    EXPECT_EQ(got.load(), 7);
}

TEST(DelayQueue_Tests, MoveOnlyElements) {
    async::manual_clock c;
    c.install();
    async::delay_queue<std::unique_ptr<int>> q;
    auto k = q.insert(std::make_unique<int>(5), 1h);
    auto back = q.remove(k);
    ASSERT_TRUE(back && *back);
    EXPECT_EQ(**back, 5);
    q.insert(std::make_unique<int>(6), c.now());
    EXPECT_EQ(*q.try_receive().value(), 6);
}

// An element holding a tracked word: removed, it is garbage (the table's
// slot let go of it). The element is made, inserted and removed only inside
// off_frame and its death is checked from this frame (RULES §7, "Counting
// objects"): done here, the removal left the element's word in this frame
// in the optimized build with assertions, which kept it through the check
// (DESIGN 1292).
TEST(DelayQueue_Tests, AnElementHoldingATrackedWordDies) {
    struct Box {
        int v = 3;
    };
    async::delay_queue<sgcl::tracked_ptr<Box>> q;
    sgcl::weak_ptr<Box> seen;
    bool removed = false;
    off_frame([&] {
        sgcl::tracked_ptr<Box> b = sgcl::make_tracked<Box>();
        seen = b;
        auto k = q.insert(b, 1h);
        q.insert(sgcl::make_tracked<Box>(), 1h);   // the table stays
        b = nullptr;
        removed = q.remove(k).has_value();
    });
    ASSERT_TRUE(removed);
    sgcl::collector::force_collect(true);
    sgcl::collector::force_collect(true);
    EXPECT_FALSE(seen.lock());
}

// What an element costs (review c1-g1 M2): its heap entry (16 B), its
// slot (position and generation, 8 B) and its value's bytes (8 B for a
// uint64_t: a trivially copyable value needs no flag beside it, the slot
// says whether it holds one) — 32 B, each table grown by doubling from 16
// entries, so at 2^16 elements every table is exactly full. Counted by the
// tables' own counter (plain memory on pages of its own past 256 KiB, which
// neither the meter's operator new nor malloc's statistics see). Before:
// 40 B (an optional<uint64_t> of 16 B a slot), and std::vector's growth
// holding two blocks
TEST(DelayQueue_Tests, MemoryPerElement) {
    constexpr size_t N = size_t(1) << 16;
    const time_point start = clock::now() + std::chrono::hours(1);
    const int64_t before = async::detail::delay_table_bytes.load();
    {
        async::delay_queue<uint64_t> q;
        for (size_t i = 0; i < N; ++i) {
            q.insert(i, start + std::chrono::nanoseconds(i));
        }
        ASSERT_EQ(q.size(), N);
        EXPECT_EQ(async::detail::delay_table_bytes.load() - before, int64_t(N * 32));
    }
    async::delay_queue<int> small;   // (the queue above is let go of when the collector frees it)
    const int64_t before_small = async::detail::delay_table_bytes.load();
    small.insert(1, start);
    EXPECT_EQ(async::detail::delay_table_bytes.load() - before_small, int64_t(16 * (16 + 8 + 4)));   // the first blocks: 16 entries
}

// After a burst drained, the tables are let go of: the queue keeps no peak
TEST(DelayQueue_Tests, ADrainLetsTheTablesGo) {
    async::manual_clock c;
    c.install();
    async::delay_queue<int> q;
    const int64_t before = async::detail::delay_table_bytes.load();
    for (int i = 0; i < 100000; ++i) {
        q.insert(i, c.now() + std::chrono::microseconds(i % 1000));
    }
    EXPECT_EQ(async::detail::delay_table_bytes.load() - before, int64_t(131072 * (16 + 8 + 4)));   // 2^17 entries a table
    c.advance(1s);
    size_t n = 0;
    while (q.try_receive()) {
        ++n;
    }
    EXPECT_EQ(n, 100000u);
    EXPECT_EQ(async::detail::delay_table_bytes.load(), before);   // the heap, the slots, the values: gone
}

// A value that is not trivially copyable (a string): an optional a slot, the
// elements destroyed with the queue and at the close
TEST(DelayQueue_Tests, ValuesNotTriviallyCopyable) {
    const time_point far = clock::now() + std::chrono::hours(1);
    {
        async::delay_queue<std::string> q;
        auto k = q.insert(std::string(100, 'a'), far);
        q.insert(std::string(100, 'b'), far);
        EXPECT_EQ(q.remove(k).value(), std::string(100, 'a'));
        q.close();
        EXPECT_EQ(q.size(), 0u);
    }
    async::delay_queue<std::string> kept;
    kept.insert(std::string(100, 'c'), far);   // destroyed with the queue (the collector's sweep)
    EXPECT_EQ(kept.size(), 1u);
}

// Tasks and threads at once: 8 inserting, 8 receiving, a resetter; every
// element received exactly once
TEST(DelayQueue_Tests, ManyAtOnce) {
    async::delay_queue<int> q;
    constexpr int PerSender = 2000;
    constexpr int Senders = 8;
    std::vector<std::atomic<int>> seen(PerSender * Senders);
    std::atomic<int> received{0};
    std::vector<std::thread> threads;
    for (int s = 0; s < Senders; ++s) {
        threads.emplace_back([&, s] {
            for (int i = 0; i < PerSender; ++i) {
                auto k = q.insert(s * PerSender + i, std::chrono::microseconds(i % 50));
                if (i % 7 == 0) {
                    (void)q.reset(k, std::chrono::microseconds(10));
                }
            }
        });
    }
    std::vector<async::task<>> receivers;
    for (int r = 0; r < Senders; ++r) {
        receivers.push_back(async::spawn([](async::delay_queue<int> q, std::vector<std::atomic<int>>* seen, std::atomic<int>* received) -> async::task<> {
            while (auto v = co_await q.receive()) {
                (*seen)[size_t(*v)].fetch_add(1);
                received->fetch_add(1);
            }
        }(q, &seen, &received)));
    }
    for (auto& t : threads) {
        t.join();
    }
    ASSERT_TRUE(until([&] { return received.load() == PerSender * Senders; }));
    q.close();
    for (auto& r : receivers) {
        r.wait();
    }
    for (auto& s : seen) {
        ASSERT_EQ(s.load(), 1);
    }
}

namespace {
    std::atomic<int> timer_thread_refusals = {0};   // counted from each test's own start

    bool refuse_timer_thread() noexcept {
        timer_thread_refusals.fetch_add(1, std::memory_order_relaxed);
        return true;   // refused: the start throws what std::thread throws
    }

    // A receiver on a thread of its own, counting what it takes until the
    // queue is closed
    struct CountingReceiver {
        std::atomic<int> got = {0};
        std::thread thread;

        explicit CountingReceiver(async::delay_queue<int>& q)
        : thread([this, &q] {
            while (q.receive().wait()) {
                got.fetch_add(1);
            }
        }) {
        }
    };
}

// The start of the timer thread refused (std::system_error: the process at
// its limit of threads) while an earlier insert moves the queue's timer: the
// insert throws nothing and the timer stays armed, moved, for the next start
// of the thread, so both elements come out to a waiting receiver after it
// (DESIGN 1090, the re-review's R1-D1: the timer cancelled by the refused
// move, 0 of 2 delivered; before the package the insert threw and the first
// element stalled)
TEST(DelayQueue_Tests, AnEarlierInsertWithTheThreadsStartRefusedKeepsTheTimer) {
    auto& timers = async::detail::timers_instance();
    async::delay_queue<int> q;
    q.insert(1, 300ms);                       // armed, the thread running
    async::scheduler::stop();                 // the thread joined
    async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    EXPECT_NO_THROW(q.insert(2, 30ms));       // earlier: the queue's timer moved, the start refused
    async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_FALSE(timers.thread_running());
    async::sleep(1ms).wait();                 // the next start of the thread, by another timer
    CountingReceiver r(q);
    EXPECT_TRUE(test_wait::eventually([&] { return r.got.load() == 2; }));   // a net: the defect is never
    q.close();
    r.thread.join();
    EXPECT_EQ(r.got.load(), 2);
    EXPECT_TRUE(timers.heaps_valid());
    async::scheduler::stop();
}

// The start refused while an insert adds the queue's first timer (the
// thread stopped): the insert throws nothing, the timer waits in its heap
// for the next start, and the element comes out to a waiting receiver after
// it (before: the insert threw std::system_error with its element left in
// the queue and nothing armed for it)
TEST(DelayQueue_Tests, AnInsertWithTheThreadsStartRefusedArmsForTheNextStart) {
    auto& timers = async::detail::timers_instance();
    async::delay_queue<int> q;
    async::scheduler::stop();
    async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    EXPECT_NO_THROW(q.insert(1, 30ms));
    async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_FALSE(timers.thread_running());
    async::sleep(1ms).wait();
    CountingReceiver r(q);
    EXPECT_TRUE(test_wait::eventually([&] { return r.got.load() == 1; }));
    q.close();
    r.thread.join();
    EXPECT_EQ(r.got.load(), 1);
    EXPECT_TRUE(timers.heaps_valid());
    async::scheduler::stop();
}

// A take that arms the queue's timer for the next element (try_receive,
// noexcept for an int) with the timer thread stopped and its start refused:
// nothing passes through the noexcept, and the next element comes out after
// the next start (before: the arm's std::system_error through the noexcept
// ended the program, std::terminate)
TEST(DelayQueue_Tests, ATakeWithTheThreadsStartRefusedArmsForTheNextStart) {
    auto& timers = async::detail::timers_instance();
    async::delay_queue<int> q;
    q.insert(1, 5ms);
    EXPECT_EQ(q.receive().wait(), optional<int>(1));   // served by the timer's call: no timer armed now
    async::scheduler::stop();
    q.insert(2, 0ms);                         // due: nothing armed for it
    q.insert(3, 500ms);                       // behind a due element: nothing armed either; far enough that a preemption before the take leaves it not due (else the take arms nothing)
    const int refusals = timer_thread_refusals.load(std::memory_order_relaxed);
    async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    EXPECT_EQ(q.try_receive(), optional<int>(2));   // takes 2, arms for 3: the start refused
    async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_GE(timer_thread_refusals.load(std::memory_order_relaxed) - refusals, 1) << "the take's arm never reached the refused start: nothing tested";
    EXPECT_FALSE(timers.thread_running());
    async::sleep(1ms).wait();
    CountingReceiver r(q);
    EXPECT_TRUE(test_wait::eventually([&] { return r.got.load() == 1; }));
    q.close();
    r.thread.join();
    EXPECT_EQ(r.got.load(), 1);
    EXPECT_TRUE(timers.heaps_valid());
    async::scheduler::stop();
}

namespace {
    // The workers' start refused (async::detail::scheduler_start_test_hook),
    // as std::thread refuses one in a process at its limit of threads; both
    // hooks cleared on every way out of the test
    bool refuse_workers(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    struct ClearedStartHooks {
        ClearedStartHooks() = default;
        ClearedStartHooks(const ClearedStartHooks&) = delete;

        ~ClearedStartHooks() {
            async::detail::scheduler_start_test_hook.store(nullptr);
            async::detail::timers_start_test_hook.store(nullptr);
        }
    };

    // A receiving task, -1 for a closed queue
    async::task<int> receive_one(async::delay_queue<int>& q, std::atomic<bool>& receiving) {
        receiving = true;
        auto v = co_await q.receive();
        co_return v ? *v : -1;
    }
}

// DESIGN 1119: an insert that finds elements due hands them to the waiting
// receivers and wakes them after the lock, in their order. Where the workers
// cannot start, the first wake throws to the caller (rule 5 of the module);
// the walk used to stop there, and the receivers served after it, each with
// its element, were never woken. Now every served receiver is woken and the
// first error rethrown. Two due at once: the first left due by a timer
// thread that could not start, the second inserted due
TEST(DelayQueue_Tests, AnInsertWhereTheWorkersCannotStartWakesEveryServedReceiver) {
    ClearedStartHooks cleared;
    auto& timers = async::detail::timers_instance();
    async::delay_queue<int> q;
    async::scheduler::stop();
    std::atomic<bool> receiving_first = {false};
    std::atomic<bool> receiving_second = {false};
    auto first = async::spawn(receive_one(q, receiving_first));
    ASSERT_TRUE(test_wait::eventually([&] { return receiving_first.load(); }));
    auto second = async::spawn(receive_one(q, receiving_second));
    ASSERT_TRUE(test_wait::eventually([&] { return receiving_second.load(); }));
    async::detail::scheduler_instance().stop();   // the workers alone: both receivers suspended in their receive
    async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    EXPECT_NO_THROW(q.insert(1, 20ms));   // its timer waits for the thread's next start
    ASSERT_FALSE(timers.thread_running()) << "the test's premise: nothing serves the first element when it falls due";
    std::this_thread::sleep_for(40ms);    // the first element due, unserved
    async::detail::scheduler_start_test_hook.store(&refuse_workers);
    int threw = 0;
    try {
        q.insert(2, 0ms);                 // due: both elements served, both receivers woken
    } catch (const std::system_error&) {
        ++threw;
    }
    async::detail::scheduler_start_test_hook.store(nullptr);
    async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_EQ(q.size(), 0u);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return first.done() && second.done(); })) << "a served receiver was never woken";
    if (first.done() && second.done()) {
        const int a = first.wait();
        const int b = second.wait();
        EXPECT_EQ(std::min(a, b), 1);   // one element each, in the order the receivers registered (the flags are set before it)
        EXPECT_EQ(std::max(a, b), 2);
    }
    q.close();
    async::scheduler::stop();
}

// DESIGN 1509: the queue's lock is taken by a destructor the sweep runs (a
// holder that closes its queue), so a hold makes no managed memory. The
// receivers a timer's call serves were gathered in a managed vector under
// the lock (its first element allocated the vector's buffer); they are
// gathered on the stack now. Seen through the element's move, which runs
// under the lock: the managed allocations of the serving thread counted at
// the first element's move and at the second's (the library's count of a
// thread's allocations, kept by a build with assertions alone:
// memory_counters.h). On the base: 1 between them; now 0
namespace {
    struct ProbeSeen {
        std::thread::id who;
        size_t count = 0;
    };

    struct Probe {
        using Seen = ProbeSeen;

        int v = 0;

        static inline std::atomic<bool> recording{false};
        static inline Seen seen[16];
        static inline std::atomic<int> n{0};

        explicit Probe(int v) noexcept
        : v(v) {
        }

        Probe(Probe&& o) noexcept
        : v(o.v) {
            if (recording.load()) {
                const int i = n.fetch_add(1);
                if (i < 16) {
                    seen[i] = Seen{std::this_thread::get_id(), sgcl::detail::debug_thread_allocations.count};
                }
            }
        }

        Probe& operator=(Probe&&) noexcept = default;
    };
}

TEST(DelayQueue_Tests, ServingTheReceiversMakesNothingManagedUnderTheLock) {
#if defined(NDEBUG)
    GTEST_SKIP() << "the count of a thread's managed allocations is kept by a build with assertions alone";
#else
    async::manual_clock c;
    c.install();
    async::delay_queue<Probe> q;
    q.insert(Probe(1), 10ms);
    q.insert(Probe(2), 10ms);
    std::atomic<int> got{0};
    std::thread r1([&] {
        got += q.receive().wait() ? 1 : 0;
    });
    std::thread r2([&] {
        got += q.receive().wait() ? 1 : 0;
    });
    ASSERT_TRUE(waiting_after(q, 1));   // both receivers' waiters on the list
    Probe::n = 0;
    Probe::recording = true;
    c.advance(20ms);                    // the timer's call serves both in one hold
    ASSERT_TRUE(until([&] { return got.load() == 2; }));
    Probe::recording = false;
    r1.join();
    r2.join();
    const int n = std::min(Probe::n.load(), 16);
    ASSERT_GE(n, 2);
    // the serving thread's two moves, under one hold (the receivers' moves
    // out of their waiters come after, on their threads)
    const std::thread::id server = Probe::seen[0].who;
    int second = -1;
    for (int i = 1; i < n; ++i) {
        if (Probe::seen[i].who == server) {
            second = i;
            break;
        }
    }
    ASSERT_GT(second, 0) << "one hold served the two receivers: the case was not reached";
    EXPECT_EQ(Probe::seen[second].count - Probe::seen[0].count, 0u) << "a managed allocation under the queue's lock, between the two elements served";
#endif
}

// An element holding a tracked word keeps the values in a managed table,
// grown with the lock let go and the elements moved into the new one under
// it (DESIGN 1509): a move or copy that throws there leaves the queue as it
// was (the insert's value dropped, every element held before still there,
// each coming out at its time with its value). The second of an insert's
// moves throws (an insert that grows the table makes more than one), at
// each growth's first try: the growth's second element, or, with one
// element held, the insert's own move into its slot; the next insert grows
// the table
namespace {
    struct Brittle {
        sgcl::string s;
        int v = 0;
        static inline long ops = 0;          // the test's thread alone
        static inline long throw_at = -1;

        explicit Brittle(int v)
        : s(sgcl::string(std::to_string(v)))
        , v(v) {
        }

        Brittle(const Brittle& o)
        : s(o.s)
        , v(o.v) {
            step();
        }

        Brittle(Brittle&& o)
        : s(o.s)
        , v(o.v) {
            step();
        }

        Brittle& operator=(const Brittle&) = default;
        Brittle& operator=(Brittle&&) = default;

        static void step() {
            if (ops++ == throw_at) {
                throw std::runtime_error("move " + std::to_string(throw_at));
            }
        }
    };

    static_assert(sgcl::detail::TypeInfo<Brittle>::MayContainTracked);   // the managed table
}

// The values of a T that may hold a tracked word lie in blocks of doubling
// size (DESIGN 1509): a growth makes a block and moves no element, so each
// insert moves its value once, into its slot, the ones that open a block
// (8, 16, 32, 64, 128 elements held: a Brittle's optional takes 17 to 32
// bytes, so its first block is 8 entries) included; a move that throws there
// leaves the queue as it was, the block made kept for the next insert
TEST(DelayQueue_Tests, AGrowthMovesNoElement) {
    static_assert(sizeof(sgcl::optional<Brittle>) > 16 && sizeof(sgcl::optional<Brittle>) <= 32);   // 256 bytes hold 8 to 15: a first block of 8
    async::manual_clock c;
    c.install();
    async::delay_queue<Brittle> q;
    std::vector<int> held;
    int threw = 0;
    bool last_failed = false;
    for (int i = 0; i < 200; ++i) {
        const size_t before = q.size();
        const bool opens = before >= 8 && (before & (before - 1)) == 0;   // the slot past a full block (blocks of 8 or 16 first, doubling)
        Brittle::ops = 0;
        Brittle::throw_at = opens && !last_failed ? 0 : -1;   // the move into the slot, on each block's first insert (its next one succeeds)
        bool failed = false;
        try {
            q.insert(Brittle(i), c.now() + 1h + std::chrono::seconds(i));   // a time point: the value built in the parameter, no move before the queue's
        } catch (const std::runtime_error&) {
            failed = true;
        }
        Brittle::throw_at = -1;
        last_failed = failed;
        ASSERT_EQ(Brittle::ops, 1) << "an insert of " << before << " held moved more than its value";
        if (failed) {
            ++threw;
            ASSERT_EQ(q.size(), before);   // nothing inserted, nothing lost
        } else {
            held.push_back(i);
            ASSERT_EQ(q.size(), before + 1);
        }
    }
    EXPECT_EQ(threw, 5) << "a throwing move at each block's opening (8, 16, 32, 64, 128 held)";
    c.advance(2h);
    std::vector<int> out;
    while (auto v = q.try_receive()) {
        EXPECT_EQ(std::string(v->s.as_string_view()), std::to_string(v->v));
        out.push_back(v->v);
    }
    EXPECT_EQ(out, held);   // each at its time, in order, with its value
}

// The close of a queue whose elements hold a tracked word: the room for the
// dropped elements made with the lock let go, then their moves under it; a
// move that throws there destroys its element in its slot and the close
// finishes, the first exception coming out after it (the queue's page)
TEST(DelayQueue_Tests, TheCloseOfAManagedTableWithAMoveThatThrows) {
    async::manual_clock c;
    c.install();
    async::delay_queue<Brittle> q;
    for (int i = 0; i < 10; ++i) {
        q.insert(Brittle(i), c.now() + 1h + std::chrono::seconds(i));
    }
    q.insert(Brittle(-1), c.now());   // due: kept for a receiver after the close
    Brittle::ops = 0;
    Brittle::throw_at = 4;
    std::string what;
    try {
        q.close();
    } catch (const std::runtime_error& e) {
        what = e.what();
    }
    Brittle::throw_at = -1;
    EXPECT_EQ(what, "move 4");
    EXPECT_EQ(Brittle::ops, 10);   // one move an element not due, the one that threw included
    EXPECT_TRUE(q.closed());
    auto due = q.try_receive();
    ASSERT_TRUE(due);
    EXPECT_EQ(due->v, -1);
    EXPECT_FALSE(q.try_receive());
    EXPECT_EQ(q.size(), 0u);
}

// The concurrent scenario of the change (RULES 7, "Concurrent algorithms";
// DESIGN 1509): more threads than the machine has cores insert elements
// holding a tracked word (the managed table, grown with the lock let go and
// published by the next hold, a hold losing its room to another one's
// growth starting again), reset and remove some, while receivers on threads
// of their own take them as they fall due (the timer made after a hold,
// published by the next, the serving in batches); every element not removed
// comes out exactly once, and the close at the end ends every receiver
TEST(DelayQueue_Tests, MoreThreadsThanCoresAtOnce) {
    const int cores = int(std::max(1u, std::thread::hardware_concurrency()));
    const int senders = cores;
    const int receivers = std::max(cores / 2 + 2, 20);   // senders and receivers: more than the cores; receivers more than one hold serves (16)
    constexpr int PerSender = 1500;
    const int total = senders * PerSender;
    async::delay_queue<sgcl::string> q;
    std::vector<std::atomic<int>> seen(static_cast<size_t>(total));
    std::atomic<int> received{0};
    std::atomic<int> removed{0};
    std::vector<std::thread> rs;
    for (int r = 0; r < receivers; ++r) {
        rs.emplace_back([&] {
            while (auto v = q.receive().wait()) {
                seen[size_t(std::stoi(std::string(v->as_string_view())))].fetch_add(1);
                received.fetch_add(1);
            }
        });
    }
    std::vector<std::thread> ss;
    for (int s = 0; s < senders; ++s) {
        ss.emplace_back([&, s] {
            for (int i = 0; i < PerSender; ++i) {
                const int id = s * PerSender + i;
                auto k = q.insert(sgcl::string(std::to_string(id)), std::chrono::microseconds((i * 7) % 300));
                if (i % 5 == 0) {
                    (void)q.reset(k, std::chrono::microseconds(50));
                } else if (i % 11 == 0) {
                    if (auto back = q.remove(k)) {
                        seen[size_t(std::stoi(std::string(back->as_string_view())))].fetch_add(1);
                        removed.fetch_add(1);
                    }
                }
            }
        });
    }
    for (auto& t : ss) {
        t.join();
    }
    ASSERT_TRUE(until([&] { return received.load() + removed.load() == total; }));
    q.close();
    for (auto& t : rs) {
        t.join();
    }
    for (auto& s : seen) {
        ASSERT_EQ(s.load(), 1);
    }
    EXPECT_EQ(q.size(), 0u);
}

namespace {
    std::atomic<int> rooms_in_flight{0};
    std::atomic<int> rooms_most{0};
    std::atomic<int> rooms_made{0};

    // The room's hook: one larger table being made; held open a while, so
    // that the other inserts find the table full meanwhile
    void count_the_room() {
        const int now = rooms_in_flight.fetch_add(1) + 1;
        int most = rooms_most.load();
        while (now > most && !rooms_most.compare_exchange_weak(most, now)) {
        }
        rooms_made.fetch_add(1);
        std::this_thread::sleep_for(1ms);
        rooms_in_flight.fetch_sub(1);
    }
}

// One larger table at a time (DESIGN 1509): twice as many threads as cores
// insert elements holding a tracked word (the managed table) while each
// growth is held open; the others wait for its end, as they waited for the
// lock when the growth was made under it, so the tables made are the
// doublings alone, never one a thread that found the table full (that form
// put as many tables as threads into the peak: 209 MB against 40 MB on
// delay_threads)
TEST(DelayQueue_Tests, OneLargerTableAtATime) {
    const int threads = 2 * int(std::max(1u, std::thread::hardware_concurrency()));
    constexpr int PerThread = 2000;
    const size_t total = size_t(threads) * PerThread + 1;
    async::delay_queue<sgcl::string> q;
    q.insert(sgcl::string("first"), 1h);   // the timer armed before the hook: every later insert is no earlier, arms nothing
    size_t growths = 0;                    // the doublings from the table of one to `total`: a bound (a size class may give more room)
    for (size_t cap = 1; cap < total; cap *= 2) {
        ++growths;
    }
    rooms_in_flight = 0;
    rooms_most = 0;
    rooms_made = 0;
    async::detail::delay_room_test_hook.store(&count_the_room);
    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t) {
        ts.emplace_back([&, t] {
            for (int i = 0; i < PerThread; ++i) {
                q.insert(sgcl::string(std::to_string(t * PerThread + i)), 1h);
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    async::detail::delay_room_test_hook.store(nullptr);
    EXPECT_EQ(q.size(), total);
    EXPECT_EQ(rooms_most.load(), 1) << "two larger tables made at once";
    EXPECT_GE(rooms_made.load(), 1);
    EXPECT_LE(size_t(rooms_made.load()), growths) << "more tables made than the doublings";
    q.close();
    EXPECT_EQ(q.size(), 0u);
}

namespace {
    std::atomic<int> small_rooms{0};

    void count_a_small_room() {
        small_rooms.fetch_add(1);
    }
}

// A queue a receiver keeps emptying keeps its first block (DESIGN 1509):
// the values' first block (16 entries of a string's optional) stays when the
// queue empties, so an element inserted and taken again and again makes one
// block, the first, not one an insert (each a second hold of the lock); 40
// elements make the blocks of slots 16 to 31 and 32 to 63, which the drain
// lets go of, and slot 16 makes its block again
TEST(DelayQueue_Tests, AnEmptiedQueueKeepsItsFirstBlock) {
    static_assert(16 * sizeof(sgcl::optional<sgcl::string>) <= 256);   // the first block: 16 entries of strings
    async::manual_clock c;
    c.install();
    async::delay_queue<sgcl::string> q;
    small_rooms = 0;
    async::detail::delay_room_test_hook.store(&count_a_small_room);
    for (int i = 0; i < 100; ++i) {
        q.insert(sgcl::string(std::to_string(i)), c.now());   // due at once
        auto v = q.try_receive();
        ASSERT_TRUE(v);
        EXPECT_EQ(std::string(v->as_string_view()), std::to_string(i));
        ASSERT_EQ(q.size(), 0u);
    }
    EXPECT_EQ(small_rooms.load(), 1) << "a block made after the queue emptied";
    for (int i = 0; i < 40; ++i) {
        q.insert(sgcl::string(std::to_string(i)), c.now());
    }
    EXPECT_EQ(small_rooms.load(), 3);   // the blocks of slots 16 to 31 and 32 to 63
    for (int i = 0; i < 40; ++i) {
        auto v = q.try_receive();
        ASSERT_TRUE(v);
        EXPECT_EQ(std::string(v->as_string_view()), std::to_string(i));
    }
    for (int i = 0; i < 16; ++i) {
        q.insert(sgcl::string(std::to_string(i)), c.now());   // the first block, kept
    }
    EXPECT_EQ(small_rooms.load(), 3);
    q.insert(sgcl::string("16"), c.now());   // slot 16: its block let go of at the drain, made again
    EXPECT_EQ(small_rooms.load(), 4);
    async::detail::delay_room_test_hook.store(nullptr);
    for (int i = 0; i <= 16; ++i) {
        auto v = q.try_receive();
        ASSERT_TRUE(v);
        EXPECT_EQ(std::string(v->as_string_view()), std::to_string(i));
    }
    EXPECT_EQ(q.size(), 0u);
}

namespace {
    // Elements holding a tracked word whose entries (optional<T>) take more
    // than 256 bytes: the first block is one entry. Edge: a T of 256 bytes,
    // 8-aligned, its optional 264 (the review's D7: the bound is of an
    // entry, not of a T)
    struct Wide {
        sgcl::string s;
        char pad[300] = {};
    };

    struct Edge {
        sgcl::string s;
        char pad[256 - sizeof(sgcl::string)] = {};
    };

    static_assert(sgcl::detail::TypeInfo<Wide>::MayContainTracked);
    static_assert(sgcl::detail::TypeInfo<Edge>::MayContainTracked);
    static_assert(sizeof(sgcl::optional<Wide>) > 256);
    static_assert(sizeof(Edge) == 256 && sizeof(sgcl::optional<Edge>) > 256);

    // A block of `capacity` entries of `entry` bytes as allocated (RULES 14,
    // 21): the 16-byte header (ArrayBase) and the smallest size class that
    // holds the entries (core/detail/maker.h, buffer_classes); 0 past the
    // classes (a range of pages: no first block is one)
    size_t allocated_block(size_t capacity, size_t entry) {
        const size_t bytes = capacity * entry;
        for (size_t c : sgcl::detail::buffer_classes) {
            if (c >= bytes) {
                return sizeof(sgcl::detail::ArrayBase) + c;
            }
        }
        return 0;
    }

    // An element inserted and taken again and again: one block made, the
    // first, kept by the emptied queue; its size as allocated, read from the
    // queue's own block, printed and held to `bound`
    template<class T, class Make>
    void expect_kept_block(Make make, size_t bound, const char* name) {
        async::manual_clock c;
        c.install();
        async::delay_queue<T> q;
        small_rooms = 0;
        async::detail::delay_room_test_hook.store(&count_a_small_room);
        for (int i = 0; i < 20; ++i) {
            q.insert(make(i), c.now());
            auto v = q.try_receive();
            ASSERT_TRUE(v);
        }
        async::detail::delay_room_test_hook.store(nullptr);
        EXPECT_EQ(small_rooms.load(), 1) << name << ": a block made after the queue emptied";
        EXPECT_EQ(q.size(), 0u);
        const size_t cap = async::detail::DelayAccess::kept_block_capacity(q);
        const size_t block = allocated_block(cap, sizeof(sgcl::optional<T>));
        std::printf("kept by an emptied queue of %s: %zu entries of %zu bytes, a block of %zu bytes as allocated (bound %zu)\n",
                    name, cap, sizeof(sgcl::optional<T>), block, bound);
        EXPECT_GE(cap, 1u) << name;
        EXPECT_GT(block, 0u) << name;
        EXPECT_LT(block, bound) << name;
    }
}

// What an emptied queue keeps (DESIGN 1509): its first block, 16 entries of
// at most 256 bytes asked for, fewer of a larger entry, at least one, as its
// size class gives it: under twice the bytes asked for with the block's
// 16-byte header (the size classes lie at most twice apart), so under 544
// bytes for an entry (optional<T>) of up to 256 bytes and under twice one
// entry and its header for a larger one (the page's figures). Read from the
// queue's own block
TEST(DelayQueue_Tests, TheBlockAnEmptiedQueueKeeps) {
    expect_kept_block<sgcl::string>([](int i) { return sgcl::string(std::to_string(i)); }, 2 * (16 + 256), "strings");
    expect_kept_block<Edge>([](int i) { return Edge{sgcl::string(std::to_string(i))}; }, 2 * (16 + sizeof(sgcl::optional<Edge>)), "a 256-byte T");
    expect_kept_block<Wide>([](int i) { return Wide{sgcl::string(std::to_string(i))}; }, 2 * (16 + sizeof(sgcl::optional<Wide>)), "a wide T");
}

// A block made with the lock let go of is published for its slot, never
// dropped (DESIGN 1509, the review's D6): an insert that found its block
// missing makes it, and a slot freed meanwhile (here by the room's hook, a
// remove) lets the insert take that slot; the block stays for the next new
// slot. On the base it was dropped and made again at the next insert: on
// delay_threads 46 to 65 blocks a run where about 15 are needed
namespace {
    async::delay_queue<sgcl::string>* freeing_queue = nullptr;   // the test's queue, for the hook's one remove
    async::delay_queue<sgcl::string>::key freeing_key;
    std::atomic<int> blocks_made{0};

    void free_a_slot_while_the_block_is_made() {
        blocks_made.fetch_add(1);
        if (auto* q = std::exchange(freeing_queue, nullptr)) {
            (void)q->remove(freeing_key);
        }
    }
}

TEST(DelayQueue_Tests, ABlockMadeIsNeverDropped) {
    async::manual_clock c;
    c.install();
    async::delay_queue<sgcl::string> q;
    std::vector<async::delay_queue<sgcl::string>::key> keys;
    for (int i = 0; i < 16; ++i) {
        keys.push_back(q.insert(sgcl::string(std::to_string(i)), 1h));   // the first block, full
    }
    blocks_made = 0;
    freeing_key = keys[0];
    freeing_queue = &q;
    async::detail::delay_room_test_hook.store(&free_a_slot_while_the_block_is_made);
    q.insert(sgcl::string("16"), 1h);   // slot 16's block made; slot 0 freed meanwhile: the insert takes slot 0
    q.insert(sgcl::string("17"), 1h);   // slot 16: its block is there
    async::detail::delay_room_test_hook.store(nullptr);
    freeing_queue = nullptr;
    EXPECT_EQ(blocks_made.load(), 1) << "the block made for slot 16 was dropped and made again";
    EXPECT_EQ(q.size(), 17u);
    c.advance(2h);
    std::vector<std::string> out;
    while (auto v = q.try_receive()) {
        out.emplace_back(v->as_string_view());
    }
    std::vector<std::string> expected;
    for (int i = 1; i <= 17; ++i) {
        expected.push_back(std::to_string(i));
    }
    EXPECT_EQ(out, expected);
}

// A parked receiver served an element whose move throws (RULES 7, an
// operation that moves elements and then wakes waiters; the review's D3):
// that receiver gets the exception, the element lost, never given twice;
// the other receiver of the same hold gets its element, and the queue goes
// on. The exception is stored into the receiver as the caught exception's
// own pointer, which makes no managed memory (a StoredException made one: the
// review's D1, then package 1518, which stores it under the hold, before the
// receiver is marked served): in a build with assertions the serving
// thread's managed allocations are counted at the two moves under the hold,
// the first one the move that throws. On the base of D1: 1 between them; now 0
namespace {
    struct Fragile {
        int v = 0;

        static inline std::atomic<bool> recording{false};
        static inline std::atomic<bool> fail{false};
        static inline ProbeSeen seen[16];
        static inline std::atomic<int> n{0};

        explicit Fragile(int v) noexcept
        : v(v) {
        }

        Fragile(Fragile&& o)
        : v(o.v) {
            if (recording.load()) {
                const int i = n.fetch_add(1);
                if (i < 16) {
                    seen[i] = ProbeSeen{std::this_thread::get_id(), sgcl::detail::debug_thread_allocations.count};
                }
            }
            if (fail.exchange(false)) {
                throw std::runtime_error("move " + std::to_string(v));
            }
        }

        Fragile& operator=(Fragile&&) noexcept = default;
    };
}

TEST(DelayQueue_Tests, AParkedReceiverServedAMoveThatThrows) {
    async::manual_clock c;
    c.install();
    async::delay_queue<Fragile> q;
    q.insert(Fragile(1), 10ms);
    q.insert(Fragile(2), 10ms);
    std::string first_what;
    int first_got = 0;
    int second_got = 0;
    std::thread r1([&] {
        try {
            auto v = q.receive().wait();
            first_got = v ? v->v : -1;
        } catch (const std::runtime_error& e) {
            first_what = e.what();
        }
    });
    ASSERT_TRUE(waiting_after(q, 0));   // the first receiver's waiter first on the list
    std::thread r2([&] {
        auto v = q.receive().wait();
        second_got = v ? v->v : -1;
    });
    ASSERT_TRUE(waiting_after(q, 1));
    Fragile::n = 0;
    Fragile::fail = true;   // the first move under the serving hold: element 1 into the first receiver
    Fragile::recording = true;
    c.advance(20ms);        // the timer's call serves both in one hold
    r1.join();
    r2.join();
    Fragile::recording = false;
    Fragile::fail = false;
    EXPECT_EQ(first_what, "move 1");
    EXPECT_EQ(first_got, 0);
    EXPECT_EQ(second_got, 2);
    EXPECT_EQ(q.size(), 0u);
    EXPECT_EQ(entries(q), 0u);
    q.insert(Fragile(3), c.now());   // the queue goes on
    auto v = q.try_receive();
    ASSERT_TRUE(v);
    EXPECT_EQ(v->v, 3);
#if !defined(NDEBUG)
    const int n = std::min(Fragile::n.load(), 16);
    ASSERT_GE(n, 2);
    const std::thread::id server = Fragile::seen[0].who;
    int second = -1;
    for (int i = 1; i < n; ++i) {
        if (Fragile::seen[i].who == server) {
            second = i;
            break;
        }
    }
    ASSERT_GT(second, 0) << "one hold served the two receivers: the case was not reached";
    EXPECT_EQ(Fragile::seen[second].count - Fragile::seen[0].count, 0u) << "a managed allocation under the queue's lock: the stored exception";
#endif
}

// The receivers one hold serves are at most 16 (ServeBatch, on the stack);
// more are served by the next holds, after the wakes of the first (RULES 7,
// past the structure's own caps; the review's D4): 16, 17 and 40 receivers
// parked in their order, as many elements due at one fire of the timer;
// each receiver woken once with the element of its place
TEST(DelayQueue_Tests, MoreReceiversThanOneHoldServes) {
    for (const int count : {16, 17, 40}) {
        async::manual_clock c;
        c.install();
        async::delay_queue<int> q;
        std::vector<std::atomic<int>> got(static_cast<size_t>(count));
        std::vector<std::atomic<int>> woken(static_cast<size_t>(count));
        for (auto& g : got) {
            g = -2;
        }
        std::vector<std::thread> rs;
        bool parked = true;
        for (int i = 0; i < count && parked; ++i) {
            rs.emplace_back([&, i] {
                auto v = q.receive().wait();
                got[size_t(i)] = v ? *v : -1;
                woken[size_t(i)].fetch_add(1);
            });
            parked = waiting_after(q, size_t(i));   // in their order on the list
        }
        if (parked) {
            for (int i = 0; i < count; ++i) {
                q.insert(i, 10ms);   // one time: in the order inserted
            }
            c.advance(20ms);         // one fire of the timer serves them all
            EXPECT_TRUE(until([&] {
                int n = 0;
                for (auto& w : woken) {
                    n += w.load();
                }
                return n == count;
            })) << count << " receivers";
        }
        q.close();
        for (auto& t : rs) {
            t.join();
        }
        ASSERT_TRUE(parked) << count << " receivers";
        for (int i = 0; i < count; ++i) {
            EXPECT_EQ(got[size_t(i)].load(), i) << count << " receivers, receiver " << i;
            EXPECT_EQ(woken[size_t(i)].load(), 1) << count << " receivers, receiver " << i;
        }
        EXPECT_EQ(q.size(), 0u);
        EXPECT_EQ(entries(q), 0u);
    }
}

// Past one hold's 16, a wake refused (DESIGN 1119, the review's D4): 20
// receiving tasks, 19 elements left due by a timer thread that could not
// start and the 20th inserted due; the insert serves all 20 in two holds,
// the wakes of the first refused by the workers' start: every receiver of
// both holds woken, the insert's one error the first
TEST(DelayQueue_Tests, AWakeRefusedInTheFirstOfTwoHoldsWakesEveryReceiver) {
    constexpr int Count = 20;
    ClearedStartHooks cleared;
    auto& timers = async::detail::timers_instance();
    async::delay_queue<int> q;
    async::scheduler::stop();
    std::vector<std::atomic<bool>> receiving(Count);
    sgcl::vector<async::task<int>> tasks;
    for (int i = 0; i < Count; ++i) {
        tasks.push_back(async::spawn(receive_one(q, receiving[size_t(i)])));
        ASSERT_TRUE(waiting_after(q, size_t(i)));   // in their order on the list
    }
    async::detail::scheduler_instance().stop();   // the workers alone: every receiver suspended in its receive
    async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    for (int i = 1; i < Count; ++i) {
        EXPECT_NO_THROW(q.insert(i, 20ms));   // their timer waits for the thread's next start
    }
    ASSERT_FALSE(timers.thread_running()) << "the test's premise: nothing serves the elements when they fall due";
    std::this_thread::sleep_for(40ms);    // 19 due, unserved
    async::detail::scheduler_start_test_hook.store(&refuse_workers);
    int threw = 0;
    try {
        q.insert(Count, 0ms);             // due: all 20 served, in two holds
    } catch (const std::system_error&) {
        ++threw;
    }
    async::detail::scheduler_start_test_hook.store(nullptr);
    async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_EQ(q.size(), 0u);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] {
        return std::all_of(tasks.begin(), tasks.end(), [](const async::task<int>& t) { return t.done(); });
    })) << "a served receiver was never woken";
    for (int i = 0; i < Count; ++i) {
        if (tasks[size_t(i)].done()) {
            EXPECT_EQ(tasks[size_t(i)].wait(), i + 1) << "receiver " << i;   // in the order they registered
        }
    }
    q.close();
    async::scheduler::stop();
}
