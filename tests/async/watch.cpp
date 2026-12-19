//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    struct Item {
        explicit Item(int v = 0)
        : value(v) {
            ++alive;
        }

        Item(const Item& o)
        : value(o.value) {
            ++alive;
        }

        ~Item() {
            value = -1;
            --alive;
        }

        int value;
        inline static std::atomic<int> alive = {0};
    };

    // A value whose copy throws while `fail` is set
    struct Fragile {
        explicit Fragile(int v)
        : value(v) {
        }

        Fragile(const Fragile& o)
        : value(o.value) {
            if (fail) {
                throw std::runtime_error("copy");
            }
        }

        int value;
        inline static bool fail = false;
    };

    struct Settings {
        int workers = 0;
        sgcl::string mode;
    };

    // Every change seen until the close: the versions, which must rise, and the last value
    async::task<std::vector<int>> follow(async::watch<int>::receiver r) {
        std::vector<int> seen;
        while (co_await r.changed()) {
            seen.push_back(*r.load());
        }
        co_return seen;
    }
}

TEST(Watch_Test, TheFirstValueIsVersionZero) {
    async::watch<int> a;
    EXPECT_EQ(*a.load(), 0);
    EXPECT_EQ(a.version(), 0u);
    EXPECT_FALSE(a.closed());
    async::watch<int> b(7);
    EXPECT_EQ(*b.load(), 7);
    async::watch<Settings> c(std::in_place, 3, sgcl::string("fast"));
    EXPECT_EQ(c.load()->workers, 3);
    EXPECT_EQ(c.load()->mode, "fast");
    Settings s{4, "slow"};
    async::watch<Settings> d(s);
    EXPECT_EQ(d.load()->mode, "slow");
}

TEST(Watch_Test, ASendReplacesTheValueAndASnapshotStaysAsItWas) {
    async::watch<int> w(1);
    auto before = w.load();
    EXPECT_TRUE(w.send(2));
    EXPECT_EQ(*w.load(), 2);
    EXPECT_EQ(*before, 1);
    EXPECT_EQ(w.version(), 1u);
    int three = 3;
    EXPECT_TRUE(w.send(three));
    EXPECT_EQ(w.version(), 2u);
    EXPECT_EQ(*w.load(), 3);
}

TEST(Watch_Test, CopiesShareTheCell) {
    async::watch<int> a(1);
    async::watch<int> b = a;
    async::watch<int> c(1);
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == c);
    b.send(5);
    EXPECT_EQ(*a.load(), 5);
    async::watch<int> moved = std::move(b);
    EXPECT_TRUE(moved == a);
    EXPECT_TRUE(b == a);   // a move copies the word
    c = a;
    EXPECT_TRUE(c == a);
}

TEST(Watch_Test, AReceiverStartsAtTheCurrentVersion) {
    async::watch<int> w(1);
    w.send(2);
    auto r = w.subscribe();
    EXPECT_EQ(r.version(), 1u);
    EXPECT_FALSE(r.has_changed());
    w.send(3);
    EXPECT_TRUE(r.has_changed());
    EXPECT_EQ(r.version(), 1u);
    EXPECT_EQ(*r.load(), 3);
    EXPECT_FALSE(r.has_changed());
    EXPECT_EQ(r.version(), 2u);
}

TEST(Watch_Test, ChangedSkipsTheVersionsBetweenAndMarksTheNewest) {
    async::watch<int> w(0);
    auto r = w.subscribe();
    w.send(1);
    w.send(2);
    w.send(3);
    EXPECT_TRUE(r.changed().wait());   // at once: something is there
    EXPECT_EQ(r.version(), 3u);
    EXPECT_EQ(*r.load(), 3);
    EXPECT_FALSE(r.has_changed());
}

// The version a receiver has seen is the version of the value it read last,
// whichever read it was (a load, a changed()): a load marks what it read
// seen, so the next changed() waits past it; a changed() that finds only the
// close marks nothing and answers false, and the last value stays readable
TEST(Watch_Test, AReadMarksWhatItReadSeen) {
    async::watch<int> w(0);
    auto r = w.subscribe();
    w.send(1);
    EXPECT_EQ(*r.load(), 1);
    EXPECT_EQ(r.version(), 1u);
    EXPECT_FALSE(r.has_changed());
    EXPECT_EQ(*r.load(), 1);   // unchanged: the value kept, no read of the cell
    w.send(2);
    w.close();
    EXPECT_TRUE(r.changed().wait());   // version 2, then the close
    EXPECT_EQ(r.version(), 2u);
    EXPECT_FALSE(r.changed().wait());
    EXPECT_EQ(r.version(), 2u);
    EXPECT_EQ(*r.load(), 2);
    EXPECT_EQ(r.version(), 2u);
}

TEST(Watch_Test, ACopyOfAReceiverIsACursorOfItsOwn) {
    async::watch<int> w(0);
    auto a = w.subscribe();
    w.send(1);
    auto b = a;
    EXPECT_TRUE(a.changed().wait());
    EXPECT_FALSE(a.has_changed());
    EXPECT_TRUE(b.has_changed());
    EXPECT_EQ(b.version(), 0u);
    b = w.subscribe();
    EXPECT_FALSE(b.has_changed());
}

TEST(Watch_Test, AThreadWaitsForTheNextSend) {
    async::watch<int> w(0);
    auto r = w.subscribe();
    std::atomic<bool> woke = false;
    std::thread t([&] {
        auto mine = r;
        bool c = mine.changed().wait();
        woke = c && *mine.load() == 9;
    });
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(woke.load());
    w.send(9);
    t.join();
    EXPECT_TRUE(woke.load());
}

TEST(Watch_Test, CloseEndsTheWaitsAndKeepsTheLastValue) {
    async::watch<int> w(1);
    auto seen = w.subscribe();
    auto behind = w.subscribe();
    w.send(2);
    EXPECT_TRUE(seen.changed().wait());
    std::atomic<int> result = -1;
    std::thread t([&] {
        auto mine = seen;
        result = mine.changed().wait() ? 1 : 0;
    });
    std::this_thread::sleep_for(20ms);
    w.close();
    t.join();
    EXPECT_EQ(result.load(), 0);
    EXPECT_TRUE(w.closed());
    EXPECT_TRUE(seen.closed());
    EXPECT_EQ(*w.load(), 2);
    EXPECT_EQ(w.version(), 1u);
    EXPECT_FALSE(w.send(3));
    EXPECT_FALSE(w.update([](int& v) { ++v; }));
    EXPECT_EQ(*w.load(), 2);
    // a receiver that has not seen the last value gets it first, then false
    EXPECT_TRUE(behind.changed().wait());
    EXPECT_EQ(*behind.load(), 2);
    EXPECT_FALSE(behind.changed().wait());
    EXPECT_FALSE(seen.changed().wait());
    w.close();   // a second close does nothing
    EXPECT_TRUE(w.closed());
    auto late = w.subscribe();
    EXPECT_FALSE(late.has_changed());
    EXPECT_FALSE(late.changed().wait());
    EXPECT_EQ(*late.load(), 2);
}

TEST(Watch_Test, UpdateChangesACopy) {
    async::watch<Settings> w(Settings{1, "a"});
    auto first = w.load();
    EXPECT_TRUE(w.update([](Settings& s) { s.workers = 2; }));
    EXPECT_EQ(w.load()->workers, 2);
    EXPECT_EQ(w.load()->mode, "a");
    EXPECT_EQ(first->workers, 1);
    EXPECT_EQ(w.version(), 1u);
    // an f that says nothing changed publishes nothing
    EXPECT_FALSE(w.update([](Settings& s) { s.workers = 99; return false; }));
    EXPECT_EQ(w.load()->workers, 2);
    EXPECT_EQ(w.version(), 1u);
    EXPECT_TRUE(w.update([](Settings& s) { s.workers = 3; return true; }));
    EXPECT_EQ(w.version(), 2u);
}

TEST(Watch_Test, UpdatesFromEightThreadsLoseNothing) {
    async::watch<long> w(0);
    constexpr int threads = 8, each = 2000;
    std::vector<std::thread> ts;
    for (int i = 0; i < threads; ++i) {
        ts.emplace_back([&] {
            async::watch<long> mine = w;   // a handle on the thread's stack, never in its closure
            for (int k = 0; k < each; ++k) {
                mine.update([](long& v) { ++v; });
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(*w.load(), (long)threads * each);
    EXPECT_EQ(w.version(), (uint64_t)threads * each);
}

TEST(Watch_Test, AThrowingCopyLeavesTheCellAsItWas) {
    async::watch<Fragile> w(std::in_place, 1);
    Fragile two(2);
    Fragile::fail = true;
    EXPECT_THROW(w.send(two), std::runtime_error);
    EXPECT_THROW(w.update([](Fragile& f) { f.value = 5; }), std::runtime_error);
    Fragile::fail = false;
    EXPECT_EQ(w.load()->value, 1);
    EXPECT_EQ(w.version(), 0u);
    EXPECT_THROW(w.update([](Fragile&) { throw std::logic_error("f"); }), std::logic_error);
    EXPECT_EQ(w.version(), 0u);
    EXPECT_TRUE(w.send(Fragile(3)));
    EXPECT_EQ(w.load()->value, 3);
}

TEST(Watch_Test, ATaskFollowsEveryChangeUntilTheClose) {
    async::watch<int> w(0);
    auto t = async::spawn(follow(w.subscribe()));
    for (int i : range(1, 200)) {
        w.send(i);
        if (i % 16 == 0) {
            std::this_thread::sleep_for(1ms);
        }
    }
    w.close();
    std::vector<int> seen = t.wait();
    ASSERT_FALSE(seen.empty());
    for (size_t i = 1; i < seen.size(); ++i) {
        EXPECT_LT(seen[i - 1], seen[i]);
    }
    EXPECT_EQ(seen.back(), 199);   // never the last one skipped
    async::scheduler::stop();
}

TEST(Watch_Test, AHundredTasksWokenByOneSend) {
    async::watch<int> w(0);
    std::vector<async::task<int>> ts;
    for (int i = 0; i < 100; ++i) {
        ts.push_back(async::spawn([](async::watch<int>::receiver r) -> async::task<int> {
            if (!co_await r.changed()) {
                co_return -1;
            }
            co_return *r.load();
        }(w.subscribe())));
    }
    std::this_thread::sleep_for(20ms);
    w.send(42);
    for (auto& t : ts) {
        EXPECT_EQ(t.wait(), 42);
    }
    async::scheduler::stop();
}

TEST(Watch_Test, ASelectCase) {
    async::watch<int> w(0);
    auto r = w.subscribe();
    int got = 0;
    // nothing there: the otherwise
    EXPECT_EQ(async::select(r.on_changed([&] { got = *r.load(); }), async::otherwise([] {})).wait(), 1u);
    w.send(5);
    EXPECT_EQ(async::select(r.on_changed([&] { got = *r.load(); }), async::otherwise([] {})).wait(), 0u);
    EXPECT_EQ(got, 5);
    EXPECT_FALSE(r.has_changed());
    // a task waits in a select until the change comes
    auto t = async::spawn([](async::watch<int>::receiver r) -> async::task<int> {
        int got = 0;
        size_t i = co_await async::select(r.on_changed([&] { got = *r.load(); }), async::timeout(10s, [] {}));
        co_return i == 0 ? got : -1;
    }(r));
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(t.done());
    w.send(6);
    EXPECT_EQ(t.wait(), 6);
    // a change made and another case taken: nothing marked
    w.send(7);
    async::channel<int> ch(1);
    ch.try_send(1);
    async::select(r.on_changed([] {}), ch.on_receive([](int) {})).wait();
    // the closed watch serves an f(bool) with false once the change is seen
    (void)r.load();
    w.close();
    int closed = -1;
    EXPECT_EQ(async::select(r.on_changed([&](bool c) { closed = c ? 1 : 0; })).wait(), 0u);
    EXPECT_EQ(closed, 0);
    async::scheduler::stop();
}

TEST(Watch_Test, OldValuesAreLetGoOf) {
    off_frame([] {
        async::watch<Item> w(std::in_place, 0);
        for (int i : range(1, 100)) {
            w.send(Item(i));
        }
        EXPECT_EQ(w.load()->value, 99);
    });
    collector::clear_stack();
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Item::alive.load(), 0);
}

TEST(Watch_Test, ASnapshotKeepsItsValue) {
    struct Holder {
        async::watch<Item>::snapshot s;
    };
    tracked_ptr<Holder> h = make_tracked<Holder>();
    off_frame([&] {
        async::watch<Item> w(std::in_place, 1);
        h->s = w.load();
        for (int i : range(2, 50)) {
            w.send(Item(i));
        }
    });
    collector::clear_stack();
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    off_frame([&] {
        EXPECT_EQ(h->s->value, 1);   // read in a frame of its own: a sanitizer's build keeps the value's address in the frame that reads it, which the stack scan finds
    });
    EXPECT_EQ(Item::alive.load(), 1);
    off_frame([&] {
        h->s = nullptr;
    });
    collector::clear_stack();
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Item::alive.load(), 0);
}

TEST(Watch_Test, InsideAManagedObject) {
    struct Service {
        async::watch<int> health{1};
        async::watch<int>::receiver seen = health.subscribe();
    };
    tracked_ptr<Service> s = make_tracked<Service>();
    s->health.send(0);
    EXPECT_TRUE(s->seen.changed().wait());
    EXPECT_EQ(*s->seen.load(), 0);
}

// A sender at full speed and readers in tasks and on threads: every reader
// sees the versions rise and ends on the last one
TEST(Watch_Test, ASenderAndReadersAtOnce) {
    async::watch<int> w(0);
    constexpr int sends = 20000;
    std::vector<async::task<std::vector<int>>> tasks;
    for (int i = 0; i < 8; ++i) {
        tasks.push_back(async::spawn(follow(w.subscribe())));
    }
    std::atomic<int> bad = 0;
    std::vector<std::thread> threads;
    for (int i = 0; i < 2; ++i) {
        threads.emplace_back([&] {
            auto r = w.subscribe();
            int last = *r.load();   // the version of the subscription: a thread may start after the close
            while (r.changed().wait()) {
                int v = *r.load();
                if (v <= last) {
                    ++bad;
                }
                last = v;
            }
            if (last != sends) {
                ++bad;
            }
        });
    }
    std::thread loader([&] {
        int last = 0;
        while (!w.closed()) {
            int v = *w.load();
            if (v < last) {
                ++bad;
            }
            last = v;
        }
    });
    for (int i : range(1, sends + 1)) {
        w.send(i);
    }
    w.close();
    for (auto& t : threads) {
        t.join();
    }
    loader.join();
    EXPECT_EQ(bad.load(), 0);
    for (auto& t : tasks) {
        std::vector<int> seen = t.wait();
        ASSERT_FALSE(seen.empty());
        EXPECT_EQ(seen.back(), sends);
        for (size_t i = 1; i < seen.size(); ++i) {
            EXPECT_LT(seen[i - 1], seen[i]);
        }
    }
    async::scheduler::stop();
}

// Senders racing with the close: once the close is seen nothing lands
TEST(Watch_Test, NothingLandsAfterTheClose) {
    for (int round = 0; round < 50; ++round) {
        async::watch<int> w(0);
        std::atomic<bool> go = false;
        std::atomic<int> accepted = 0;
        std::vector<std::thread> ts;
        for (int i = 0; i < 4; ++i) {
            ts.emplace_back([&] {
                async::watch<int> mine = w;
                while (!go) {
                }
                for (int k = 0; k < 200; ++k) {
                    if (mine.send(k)) {
                        ++accepted;
                    }
                }
            });
        }
        go = true;
        w.close();
        uint64_t at_close = w.version();
        for (auto& t : ts) {
            t.join();
        }
        EXPECT_EQ(w.version(), at_close);
        EXPECT_EQ(w.version(), (uint64_t)accepted.load());
    }
}

// The select case of a receiver is made only by on_changed (DESIGN 908): its
// constructor from internal state (the round's channel, a detail type) is
// private (RULES §4 "Types"); the case on_changed gives is moved into a select
// as before. On the old code (a public constructor) the first assertion does
// not compile
TEST(Watch_Test, TheChangedCaseIsMadeOnlyByOnChanged) {
    using Receiver = async::watch<int>::receiver;
    using Fn = void (*)();
    static_assert(!std::is_constructible_v<Receiver::changed_case<Fn>, async::detail::ChannelState<void>&, std::nullptr_t, Fn>);
    using Made = decltype(std::declval<Receiver&>().on_changed([] {}));
    static_assert(std::is_move_constructible_v<Made>);
    async::watch<int> w(1);
    Receiver r = w.subscribe();
    EXPECT_TRUE(w.send(2));
    bool changed = false;
    EXPECT_EQ(async::select(r.on_changed([&] { changed = true; })).wait(), 0u);
    EXPECT_TRUE(changed);
}

namespace {
    // The workers' start refused (async::detail::scheduler_start_test_hook),
    // as std::thread refuses one in a process at its limit of threads, and
    // the hook cleared on every way out of the test
    bool refuse_start(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    struct ClearedStartHook {
        ClearedStartHook() = default;
        ClearedStartHook(const ClearedStartHook&) = delete;

        ~ClearedStartHook() {
            async::detail::scheduler_start_test_hook.store(nullptr);
        }
    };
}

// DESIGN 1119: a send closes the round its receivers wait on: the tasks
// handed over in a batch, then the select cases' channel closed. Where the
// workers cannot start, the batch's hand-over throws to the sender (rule 5
// of the module); it used to leave the close there, and the selects were
// never woken. Now they are, and the first error is rethrown: a task in
// changed(), a task in a select, one send, one throw, both run at the
// workers' next start
TEST(Watch_Test, ASendWhereTheWorkersCannotStartWakesTheSelectsToo) {
    ClearedStartHook cleared;
    async::watch<int> w(0);
    std::atomic<bool> waiting = {false}, selecting = {false};
    auto waiter = async::spawn([](async::watch<int>::receiver r, std::atomic<bool>& waiting) -> async::task<int> {
        waiting = true;
        if (!co_await r.changed()) {
            co_return -1;
        }
        co_return *r.load();
    }(w.subscribe(), waiting));
    auto selector = async::spawn([](async::watch<int>::receiver r, std::atomic<bool>& selecting) -> async::task<int> {
        int got = 0;
        selecting = true;
        size_t i = co_await async::select(r.on_changed([&] { got = *r.load(); }));
        co_return i == 0 ? got : -1;
    }(w.subscribe(), selecting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() && selecting.load(); }));
    async::detail::scheduler_instance().stop();   // the workers alone: both tasks suspended
    async::detail::scheduler_start_test_hook.store(&refuse_start);
    int threw = 0;
    try {
        w.send(9);
    } catch (const std::system_error&) {
        ++threw;
    }
    async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return waiter.done() && selector.done(); })) << "the select was never woken";
    if (waiter.done()) {
        EXPECT_EQ(waiter.wait(), 9);
    }
    if (selector.done()) {
        EXPECT_EQ(selector.wait(), 9);
    }
    async::scheduler::stop();
}
