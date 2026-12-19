//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// concurrent::cache: the weight function, get_or_load and its refresh
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/async.h>   // async::task, spawn, event (the loads from tasks below)

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    using Cache = concurrent::cache<int, sgcl::string>;

    Cache::options weighed(std::chrono::nanoseconds refresh = {}) {
        Cache::options o;
        o.weight = [](const int&, const sgcl::string& v) { return v.size(); };
        o.refresh_after = refresh;
        return o;
    }

    struct LoadError {
        sgcl::string message() const {
            return "no such key";
        }
    };
}

TEST(CacheWeight_Test, TheCapacityIsAWeight) {
    Cache c(10, weighed());
    c.put(1, "aaaa");
    c.put(2, "bbbb");
    EXPECT_EQ(c.weight(), 8u);
    EXPECT_EQ(c.size(), 2u);
    c.put(3, "cccc");   // 12 > 10: one evicted, the oldest (the sample of 8 sees all three)
    EXPECT_EQ(c.weight(), 8u);
    EXPECT_EQ(c.size(), 2u);
    c.put(4, "dddddddddddddddd");   // heavier than the whole capacity: never in, nothing else touched
    EXPECT_EQ(c.weight(), 8u);
    EXPECT_EQ(c.size(), 2u);
    EXPECT_FALSE(c.get(4).has_value());
    EXPECT_FALSE(c.get(1).has_value());
    EXPECT_EQ(c.get(2), "bbbb");   // the survivors survive the heavy put
    EXPECT_EQ(c.get(3), "cccc");
}

// DESIGN 1008, C1: an entry heavier than the whole capacity was inserted
// first and evicted last, after every other entry (it had the newest stamp):
// one put emptied the cache (100 entries of weight 10 in a capacity of 1000,
// one put of weight 2000: size 0). It is not inserted at all, by put,
// get_or_compute and get_or_load alike; the entry under its key goes; the
// rest stays as it was.
namespace {
    void fill_small(Cache& c) {
        for (int i = 0; i < 100; ++i) {
            c.put(i, sgcl::string(size_t(10), 'a'));   // 100 x 10: the capacity exactly
        }
    }

    void expect_small_untouched(Cache& c) {
        EXPECT_EQ(c.size(), 100u);
        EXPECT_EQ(c.weight(), 1000u);
        int alive = 0;
        for (int i = 0; i < 100; ++i) {
            alive += c.get(i).has_value();
        }
        EXPECT_EQ(alive, 100);
        EXPECT_FALSE(c.get(1000).has_value());
    }
}

TEST(CacheWeight_Test, AnEntryHeavierThanTheCapacityIsNotPut) {
    Cache c(1000, weighed());
    fill_small(c);
    c.put(1000, sgcl::string(size_t(2000), 'h'));
    expect_small_untouched(c);
    const sgcl::string heavy(size_t(1001), 'h');   // one past the capacity, by lvalue
    c.put(1000, heavy);
    expect_small_untouched(c);
}

TEST(CacheWeight_Test, AnEntryHeavierThanTheCapacityIsNotComputedIn) {
    Cache c(1000, weighed());
    fill_small(c);
    int calls = 0;
    EXPECT_EQ(c.get_or_compute(1000, [&] { ++calls; return sgcl::string(size_t(2000), 'h'); }).size(), 2000u);   // the caller has it
    expect_small_untouched(c);
    EXPECT_EQ(c.get_or_compute(1000, [&] { ++calls; return sgcl::string(size_t(2000), 'h'); }).size(), 2000u);
    EXPECT_EQ(calls, 2);   // nothing kept: computed again
    expect_small_untouched(c);
}

TEST(CacheWeight_Test, AnEntryHeavierThanTheCapacityIsNotLoadedIn) {
    Cache c(1000, weighed());
    fill_small(c);
    EXPECT_EQ(c.get_or_load(1000, [] { return sgcl::string(size_t(2000), 'h'); }).wait().size(), 2000u);
    expect_small_untouched(c);
}

TEST(CacheWeight_Test, AHeavyPutOverAKeyErasesItsEntry) {
    Cache c(1000, weighed());
    fill_small(c);
    c.put(7, sgcl::string(size_t(2000), 'h'));   // the entry of 7 goes, its weight with it
    EXPECT_EQ(c.size(), 99u);
    EXPECT_EQ(c.weight(), 990u);
    EXPECT_FALSE(c.get(7).has_value());
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(c.get(i).has_value(), i != 7) << i;
    }
    c.put(8, sgcl::string(size_t(5), 'b'));   // a replacement still adds the difference
    EXPECT_EQ(c.weight(), 985u);
    EXPECT_EQ(c.get_or_compute(8, [] { return sgcl::string(size_t(1500), 'c'); }), sgcl::string(size_t(5), 'b'));   // present: not computed
    EXPECT_TRUE(c.erase(8));
    EXPECT_EQ(c.get_or_compute(8, [] { return sgcl::string(size_t(1500), 'c'); }).size(), 1500u);   // absent and heavy: not put
    EXPECT_EQ(c.size(), 98u);
    EXPECT_EQ(c.weight(), 980u);
}

// At the limit: an entry of exactly the capacity is put, and the others are
// evicted to make room for it
TEST(CacheWeight_Test, AnEntryOfTheWholeCapacityIsPut) {
    Cache c(1000, weighed());
    fill_small(c);
    c.put(1000, sgcl::string(size_t(1000), 'h'));
    EXPECT_EQ(c.get(1000).value_or(sgcl::string()).size(), 1000u);
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), 1000u);
    Cache empty(0, weighed());   // a capacity of 0: only the weightless
    empty.put(1, "a");
    EXPECT_EQ(empty.size(), 0u);
    empty.put(2, "");
    EXPECT_EQ(empty.size(), 1u);
    EXPECT_EQ(empty.get(2), "");
}

// DESIGN 1008, review R1: the top of the capacity's and the weights' range.
// The total was a signed long, the capacity compared as long(capacity): a
// capacity of 2^63 or more was negative there, every put evicted
// everything (capacity SIZE_MAX, ten puts of weight 10: size 0); weights
// summing past INT64_MAX wrapped (three entries of INT64_MAX, INT64_MAX and
// 5 kept in a capacity of INT64_MAX), the subtraction of a replacement
// signed overflow. The capacity in effect is at most INT64_MAX now, the
// total unsigned and never past its range (cache.h, Counters::weight)
namespace {
    using Weighed = concurrent::cache<int, uint64_t>;

    Weighed::options by_value() {
        Weighed::options o;
        o.weight = [](const int&, const uint64_t& v) { return size_t(v); };   // the value is the weight
        return o;
    }

    constexpr size_t Int64Max = size_t(std::numeric_limits<int64_t>::max());
}

TEST(CacheWeight_Test, TheLargestCapacitiesHoldWhatIsPut) {
    for (size_t capacity : {SIZE_MAX, size_t(1) << 63, Int64Max}) {
        Cache c(capacity, weighed());
        EXPECT_EQ(c.capacity(), Int64Max) << capacity;   // the capacity in effect
        for (int i = 0; i < 10; ++i) {
            c.put(i, sgcl::string(size_t(10), 'a'));
        }
        EXPECT_EQ(c.size(), 10u) << capacity;
        EXPECT_EQ(c.weight(), 100u) << capacity;
        Cache computed(capacity, weighed());
        for (int i = 0; i < 10; ++i) {
            EXPECT_EQ(computed.get_or_compute(i, [] { return sgcl::string(size_t(10), 'b'); }).size(), 10u);
        }
        EXPECT_EQ(computed.size(), 10u) << capacity;
        EXPECT_EQ(computed.weight(), 100u) << capacity;
        Cache loaded(capacity, weighed());
        for (int i = 0; i < 10; ++i) {
            EXPECT_EQ(loaded.get_or_load(i, [] { return sgcl::string(size_t(10), 'c'); }).wait().size(), 10u);
        }
        EXPECT_EQ(loaded.size(), 10u) << capacity;
        EXPECT_EQ(loaded.weight(), 100u) << capacity;
    }
    EXPECT_EQ(Cache(Int64Max - 1, weighed()).capacity(), Int64Max - 1);   // below the bound: as asked
}

// Weights of the bound itself: each put of INT64_MAX evicts what came
// before (the total, at most 2 (2^63 - 1), stays in its range), a light one
// after it evicts it too; the weight never above the capacity once a call
// has returned. No get between the puts: a get stamps its entry as recent
// as the next put, and the eviction of two equal stamps may take either
TEST(CacheWeight_Test, WeightsAtTheTopOfTheRange) {
    const uint64_t top = Int64Max;
    Weighed c(Int64Max, by_value());
    c.put(1, top);
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), top);
    c.put(2, top);   // 2^64 - 2 > the capacity: the oldest, 1, evicted
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), top);
    c.put(3, 5);   // INT64_MAX + 5: 2 evicted
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), 5u);
    c.put(4, top + 1);   // heavier than the capacity: not put, nothing touched
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), 5u);
    EXPECT_EQ(c.get_or_compute(5, [&] { return top; }), top);   // 5 + INT64_MAX: 3, the oldest, evicted
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), top);
    EXPECT_EQ(c.get_or_compute(6, [&] { return top; }), top);   // 5 evicted
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), top);
    EXPECT_LE(c.weight(), c.capacity());
    for (int k : {1, 2, 3, 4, 5}) {
        EXPECT_FALSE(c.get(k).has_value()) << k;
    }
    EXPECT_EQ(c.get(6), top);
}

// A replacement whose new weight is the type's maximum is heavier than any
// capacity: the entry erased, its weight given back; one of the bound
// replaces, the difference added without an overflow
TEST(CacheWeight_Test, AReplacementOfTheLargestWeights) {
    Weighed c(Int64Max, by_value());
    c.put(1, 5);
    c.put(2, 7);
    c.put(1, uint64_t(SIZE_MAX));
    EXPECT_FALSE(c.get(1).has_value());
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), 7u);
    c.put(1, 5);
    c.put(1, uint64_t(Int64Max));   // 7 + INT64_MAX past the capacity: 2, the oldest, evicted
    EXPECT_EQ(c.get(1), uint64_t(Int64Max));
    EXPECT_FALSE(c.get(2).has_value());
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.weight(), uint64_t(Int64Max));
    c.put(1, 3);   // back down: the difference taken off
    EXPECT_EQ(c.weight(), 3u);
    EXPECT_EQ(c.get(1), 3u);
}

// Several threads putting weights of the bound at once, each counted before
// any of them evicts: the total never passes its range (no thread's count
// is let past 2^64 - 1; a thread without room evicts or waits), and once all
// have returned the weight is what the cache holds, within the capacity
TEST(CacheWeight_Test, ThreadsPuttingTheLargestWeights) {
    Weighed c(Int64Max, by_value());
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&c, t] {
            for (int i = 0; i < 200; ++i) {
                c.put(t * 1000 + i, uint64_t(Int64Max));
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_LE(c.weight(), c.capacity());
    EXPECT_EQ(c.weight(), c.size() * uint64_t(Int64Max));   // at most one entry, counted once
    EXPECT_LE(c.size(), 1u);
}

// DESIGN 1008, review round: get_or_compute of a weighted cache that found
// the key's entry stale, then under the entry's lock fresh after all (a put
// of another caller between the two looks), copied the fresh value while it
// held the lock: an element's copy that threw left the lock held, and the
// next put or erase of the key spun forever. The race made deterministic by
// the element itself: the compute function puts the key and moves the clock
// past the time to live (the entry stale at the first look); the move of the
// computed value into its box, which runs before the lock, puts the key
// again (fresh at the second look) and arms the copy to throw
namespace {
    std::atomic<bool> locked_copy = false;   // the next copy throws
    void (*locked_hook)() = nullptr;           // run by the next move, once

    struct CopyFails {
        int v = 0;
        explicit CopyFails(int x) noexcept : v(x) {}
        CopyFails(const CopyFails& o) : v(o.v) {
            if (locked_copy.exchange(false)) {
                throw std::runtime_error("a copy that fails");
            }
        }
        CopyFails(CopyFails&& o) : v(o.v) {
            if (void (*hook)() = std::exchange(locked_hook, nullptr)) {
                hook();
            }
        }
        CopyFails& operator=(const CopyFails&) = default;
    };

    using LockedCache = concurrent::cache<int, CopyFails>;
    LockedCache* locked_cache = nullptr;
}

TEST(CacheWeight_Test, AThrowingCopyOfAFreshValueLeavesNoLockHeld) {
    using namespace std::chrono_literals;
    async::manual_clock clock;
    clock.install();
    LockedCache::options o;
    o.ttl = 10s;
    o.weight = [](const int&, const CopyFails&) { return size_t(1); };
    LockedCache c(100, o);
    locked_cache = &c;
    bool threw = false;
    try {
        (void)c.get_or_compute(1, [&] {
            c.put(1, CopyFails(1));   // another caller's put: the key's entry
            clock.advance(11s);     // stale at get_or_compute's first look
            locked_hook = [] {     // the move into get_or_compute's box: before its lock
                locked_cache->put(1, CopyFails(3));   // fresh again at the second look, under the lock
                locked_copy = true;                 // and the copy of it throws
            };
            return CopyFails(2);
        });
    } catch (const std::runtime_error&) {
        threw = true;
    }
    EXPECT_TRUE(threw);   // the copy of the fresh value threw out of get_or_compute
    EXPECT_EQ(locked_hook, nullptr);
    locked_copy = false;
    // the key's next replacement and erasure take the entry's lock: they return
    std::atomic<bool> done = false;
    std::thread other([&] {
        c.put(1, CopyFails(4));
        EXPECT_TRUE(c.erase(1));
        done = true;
    });
    if (!test_wait::eventually([&] { return done.load(); })) {
        ADD_FAILURE() << "the key's put or erase did not return: the entry's lock left held";
        std::fflush(stdout);
        std::_Exit(1);   // the thread spins on the lock for ever: the test cannot end otherwise
    }
    other.join();
    EXPECT_FALSE(c.get(1).has_value());
    EXPECT_EQ(c.size(), 0u);
    EXPECT_EQ(c.weight(), 0u);   // the weights of the replacements and the failed call all given back
    locked_cache = nullptr;
    clock.uninstall();
}

TEST(CacheWeight_Test, AReplacementAddsTheDifference) {
    Cache c(100, weighed());
    c.put(1, "aa");
    c.put(1, "aaaaaa");
    EXPECT_EQ(c.weight(), 6u);
    c.put(1, "a");
    EXPECT_EQ(c.weight(), 1u);
    EXPECT_TRUE(c.erase(1));
    EXPECT_EQ(c.weight(), 0u);
    EXPECT_EQ(c.get_or_compute(2, [] { return sgcl::string("xyz"); }), "xyz");
    EXPECT_EQ(c.weight(), 3u);
    c.clear();
    EXPECT_EQ(c.weight(), 0u);
}

TEST(CacheWeight_Test, WithoutAWeightFunctionTheWeightIsTheCount) {
    Cache c(3);
    c.put(1, "a");
    c.put(2, "bbbbbbbb");
    EXPECT_EQ(c.weight(), 2u);
    Cache::options o;
    o.sample = 4;
    Cache d(2, o);
    d.put(1, "x");
    d.put(2, "y");
    d.put(3, "z");
    EXPECT_EQ(d.size(), 2u);
    EXPECT_EQ(d.weight(), 2u);
    EXPECT_EQ(d.sample_size(), 4u);
    EXPECT_EQ(d.refresh_after(), Cache::duration::zero());
}

TEST(CacheWeight_Test, ManyThreadsKeepTheWeightExact) {
    Cache c(1000, weighed());
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; ++i) {
        ts.emplace_back([&, i] {
            for (int k = 0; k < 5000; ++k) {
                int key = (k * 7 + i) % 300;
                switch (k % 4) {
                    case 0: c.put(key, sgcl::string(size_t(1 + k % 9), 'x')); break;
                    case 1: (void)c.erase(key); break;
                    case 2: (void)c.get(key); break;
                    default: (void)c.get_or_compute(key, [k] { return sgcl::string(size_t(1 + k % 5), 'y'); }); break;
                }
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    size_t sum = 0;
    for (int key = 0; key < 300; ++key) {
        if (auto v = c.get(key)) {
            sum += v->size();
        }
    }
    EXPECT_EQ(c.weight(), sum);
    EXPECT_LE(c.weight(), 1000u);
}

TEST(CacheLoad_Test, OneLoadPerKeyForEveryCaller) {
    Cache c(100);
    std::atomic<int> loads = 0;
    async::event gate;
    std::vector<async::task<sgcl::string>> ts;
    for (int i = 0; i < 20; ++i) {
        ts.push_back(async::spawn([](Cache& c, std::atomic<int>& loads, async::event gate) -> async::task<sgcl::string> {
            co_return co_await c.get_or_load(7, [&loads, gate]() -> async::task<sgcl::string> {
                ++loads;
                co_await gate;
                co_return sgcl::string("seven");
            });
        }(c, loads, gate)));
    }
    std::this_thread::sleep_for(20ms);
    gate.set();
    for (auto& t : ts) {
        EXPECT_EQ(t.wait(), "seven");
    }
    EXPECT_EQ(loads.load(), 1);
    EXPECT_EQ(*c.get(7), "seven");
    // a hit: no load
    auto again = c.get_or_load(7, [&] { ++loads; return sgcl::string("other"); }).wait();
    EXPECT_EQ(again, "seven");
    EXPECT_EQ(loads.load(), 1);
    async::scheduler::stop();
}

TEST(CacheLoad_Test, AFailedLoadPutsNothing) {
    Cache c(100);
    auto r = c.get_or_load(1, []() -> sgcl::expected<sgcl::string, LoadError> { return sgcl::unexpected(LoadError()); }).wait();
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().message(), "no such key");
    EXPECT_FALSE(c.get(1).has_value());
    auto ok = c.get_or_load(1, []() -> sgcl::expected<sgcl::string, LoadError> { return sgcl::string("one"); }).wait();
    ASSERT_TRUE(ok.has_value());
    EXPECT_EQ(*ok, "one");
    EXPECT_EQ(*c.get(1), "one");
    // an exception comes out, nothing put
    EXPECT_THROW(c.get_or_load(2, []() -> sgcl::string { throw std::runtime_error("x"); }).wait(), std::runtime_error);
    EXPECT_FALSE(c.get(2).has_value());
    async::scheduler::stop();
}

TEST(CacheLoad_Test, AnOldEntryIsHandedOutAndLoadedAgain) {
    async::manual_clock clock;
    clock.install();
    Cache c(100, weighed(10s));
    std::atomic<int> loads = 0;
    auto load = [&] { return sgcl::string(size_t(++loads), 'v'); };
    EXPECT_EQ(c.get_or_load(1, load).wait(), "v");
    clock.advance(5s);
    EXPECT_EQ(c.get_or_load(1, load).wait(), "v");   // fresh: no load
    EXPECT_EQ(loads.load(), 1);
    clock.advance(6s);
    EXPECT_EQ(c.get_or_load(1, load).wait(), "v");   // stale-while-revalidate: the old value, a load behind
    (void)test_wait::eventually([&] { return *c.get(1) == "vv"; });
    EXPECT_EQ(*c.get(1), "vv");
    EXPECT_EQ(loads.load(), 2);
    EXPECT_EQ(c.weight(), 2u);
    clock.uninstall();
    async::scheduler::stop();
}

TEST(CacheLoad_Test, TheExistingApiStays) {
    concurrent::cache<sgcl::string, int> c(4, std::chrono::seconds(0), 8);
    c.put("a", 1);
    EXPECT_EQ(*c.get("a"), 1);
    EXPECT_EQ(c.get_or_compute("b", [] { return 2; }), 2);
    EXPECT_EQ(c.size(), 2u);
    EXPECT_EQ(c.capacity(), 4u);
}

namespace {
    // A value whose copy throws while `armed` is set; its move does not
    struct Fragile {
        explicit Fragile(sgcl::string s)
        : s(std::move(s)) {
        }

        Fragile(const Fragile& o)
        : s(o.s) {
            if (armed.load()) {
                throw std::runtime_error("the copy of a value");
            }
        }

        Fragile(Fragile&&) noexcept = default;
        Fragile& operator=(const Fragile&) = default;
        Fragile& operator=(Fragile&&) noexcept = default;

        sgcl::string s;
        inline static std::atomic<bool> armed = false;
    };
}

// The load succeeds and the put of its value throws (the copy into the
// cache): the leader's exception, and the key free for the next call. The
// flight stayed in the table with its promise never set, and every later
// call of the key awaited it for good (audit async 8)
TEST(CacheLoad_Test, AThrowAfterTheLoadFreesTheKey) {
    concurrent::cache<int, Fragile> c(100);
    EXPECT_THROW(c.get_or_load(1, [] {
        Fragile::armed = true;   // the load's own value moves; the put copies
        return Fragile("one");
    }).wait(), std::runtime_error);
    Fragile::armed = false;
    EXPECT_FALSE(c.get(1).has_value());
    auto again = async::with_timeout(c.get_or_load(1, [] { return Fragile("two"); }), 5s).wait();
    ASSERT_TRUE(again.has_value()) << "the next call of the key waited for the flight that threw";
    EXPECT_EQ(again->s, "two");
    EXPECT_EQ(c.get(1)->s, "two");
    async::scheduler::stop();
}

// The same with callers waiting for the load: each gets the leader's
// exception rather than waiting for good
TEST(CacheLoad_Test, AThrowAfterTheLoadReachesItsWaiters) {
    concurrent::cache<int, Fragile> c(100);
    async::event gate;
    vector<async::task<sgcl::expected<int, async::timed_out>>> ts;
    for (int i : range(4)) {
        (void)i;
        ts.push_back(async::spawn(async::with_timeout([](concurrent::cache<int, Fragile>& c, async::event gate) -> async::task<int> {
            try {
                (void)co_await c.get_or_load(2, [gate]() -> async::task<Fragile> {
                    co_await gate;
                    Fragile::armed = true;
                    co_return Fragile("x");
                });
                co_return 0;
            } catch (const std::runtime_error&) {
                co_return -1;
            }
        }(c, gate), sgcl::duration(test_wait::hang_net()))));   // a net for a caller left waiting (5 s before)
    }
    std::this_thread::sleep_for(20ms);   // every caller joined the one load (or comes after it and leads its own, which fails the same way)
    gate.set();
    for (auto& t : ts) {
        auto r = t.wait();
        ASSERT_TRUE(r.has_value()) << "a caller left waiting for the flight that threw";
        EXPECT_EQ(*r, -1);
    }
    Fragile::armed = false;   // the loads not counted: a caller that came after the flight ended leads a load of its own, which fails the same way
    async::scheduler::stop();
}

namespace {
    std::atomic<int> hung_loads{0};
    std::atomic<int> hung_gone{0};

    struct HungMark {
        ~HungMark() {
            ++hung_gone;
        }
    };

    // A load that waits on a channel only its own frame holds: the frame
    // that awaits it, the leader's or the refresh's, is abandoned with it
    // (DESIGN 597), and the sweep destroys both
    async::task<sgcl::string> hanging_load() {
        HungMark mark;
        async::channel<int> ch;
        ++hung_loads;
        (void)co_await ch.receive();
        co_return sgcl::string("never");
    }

    struct CacheHolder {
        explicit CacheHolder(Cache::options o)
        : c(100, std::move(o)) {
        }

        Cache c;
    };

    async::task<> abandoned_leader(tracked_ptr<CacheHolder> h) {
        (void)co_await h->c.get_or_load(1, [] { return hanging_load(); });
    }

    // A caller of key 1: the value, or "threw" for the exception of a flight
    // that ended without one
    async::task<sgcl::string> load_one(tracked_ptr<CacheHolder> h, std::atomic<int>* loads) {
        try {
            co_return co_await h->c.get_or_load(1, [loads] {
                ++*loads;
                return sgcl::string("two");
            });
        } catch (const std::runtime_error&) {
            co_return sgcl::string("threw");
        }
    }

    SGCL_NOINLINE void reach_hung(int n) {
        for (int i = 0; i < 30000 && hung_loads.load() < n; ++i) {   // a net of 30 s: the wait is on the counter
            std::this_thread::sleep_for(1ms);
        }
        ASSERT_EQ(hung_loads.load(), n) << "the load never started";
    }

    SGCL_NOINLINE void start_abandoned_leader(const tracked_ptr<CacheHolder>& h) {
        async::go(abandoned_leader(h));
        reach_hung(1);
    }

    bool sweep_the_hung_loads(int n) {
        for (int i = 0; i < 30 && hung_gone.load() < n; ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return hung_gone.load() == n;
    }
}

// A leader whose frame the sweep destroys (its load waits on what was dropped
// with it) takes its flight out of the table: the next call of the key loads.
// The flight stayed, and every later call of the key got the abandoned
// promise's exception and never loaded again (audit async-io M2: 2 of 2)
TEST(CacheLoad_Test, AnAbandonedLoadFreesTheKey) {
    hung_loads = 0;
    hung_gone = 0;
    tracked_ptr<CacheHolder> h = make_tracked<CacheHolder>(Cache::options());
    start_abandoned_leader(h);
    ASSERT_TRUE(sweep_the_hung_loads(1)) << "the abandoned load's frame never collected";
    std::atomic<int> loads = 0;
    for (int k = 0; k < 2; ++k) {
        auto r = async::with_timeout(load_one(h, &loads), sgcl::duration(test_wait::hang_net())).wait();   // a net for a call left waiting
        ASSERT_TRUE(r.has_value()) << "call " << k << " waited for the abandoned flight";
        EXPECT_EQ(*r, "two") << "call " << k << " joined the abandoned flight";
    }
    EXPECT_EQ(loads.load(), 1) << "the first call after the abandoned one loads, the second finds its entry";
    async::scheduler::stop();
}

// The same for a refresh in the background: its flight and its count end
// with its frame, so that a later call on the stale entry refreshes again.
// The flight stayed, and no refresh of the key ever ran again
TEST(CacheLoad_Test, AnAbandonedRefreshLetsTheNextOneRun) {
    async::manual_clock clock;
    clock.install();
    hung_loads = 0;
    hung_gone = 0;
    tracked_ptr<CacheHolder> h = make_tracked<CacheHolder>(weighed(10s));
    EXPECT_EQ(h->c.get_or_load(1, [] { return sgcl::string("v"); }).wait(), "v");
    clock.advance(11s);   // stale: the next call hands it out and refreshes behind
    EXPECT_EQ(h->c.get_or_load(1, [] { return hanging_load(); }).wait(), "v");
    reach_hung(1);
    ASSERT_TRUE(sweep_the_hung_loads(1)) << "the abandoned refresh's frame never collected";
    std::atomic<int> loads = 0;
    EXPECT_EQ(h->c.get_or_load(1, [&loads] {
        ++loads;
        return sgcl::string("ww");
    }).wait(), "v");   // still stale: handed out, refreshed behind
    EXPECT_TRUE(test_wait::eventually([&] { return *h->c.get(1) == "ww"; })) << "no refresh ran after the abandoned one";
    EXPECT_EQ(loads.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
}

namespace {
    std::atomic<int> gated_holders_gone{0};

    // A holder of a cache and of the channel its refresh's load waits on: the
    // holder, the cache, the channel and the refresh's frame are unreachable
    // together once the holder's last pointer goes, and die in one sweep
    struct GatedCacheHolder {
        GatedCacheHolder()
        : c(100, weighed(10s)) {
        }

        ~GatedCacheHolder() {
            ++gated_holders_gone;
        }

        Cache c;
        async::channel<int> gate;
    };

    async::task<sgcl::string> gated_load(async::channel<int> gate) {
        HungMark mark;
        ++hung_loads;
        (void)co_await gate.receive();   // never: nobody sends, the holder drops the channel
        co_return sgcl::string("never");
    }

    // The refresh left waiting on the holder's channel, everything made old by
    // full collections (a young cycle then sweeps none of it apart), the
    // holder's last pointer dropped with this frame
    // rules-lint: ok its frame is the holder's last pointer by design; the test then collects from its own frame until the counts come
    SGCL_NOINLINE void abandon_a_refresh_with_its_cache(async::manual_clock& clock) {
        tracked_ptr<GatedCacheHolder> h = make_tracked<GatedCacheHolder>();
        (void)h->c.get_or_load(1, [] { return sgcl::string("v"); }).wait();
        clock.advance(11s);   // stale: the next call hands it out and refreshes behind
        (void)h->c.get_or_load(1, [gate = h->gate] { return gated_load(gate); }).wait();
        reach_hung(1);
        for (int i = 0; i < 2; ++i) {
            collector::force_collect(true);
        }
    }
}

// A cache that dies in the sweep with a refresh still open: the refresh's frame,
// abandoned, dies in the same sweep and its end leaves the dying cache alone, so
// the count of refreshes is not zero when the cache's destructor runs. A build
// with assertions checked it there and ended the program; the destructor of a
// cache the sweep destroys no longer asserts it (DESIGN 676). In a process of
// its own: the old assertion is an abort
TEST(CacheLoad_Test, ACacheDyingInOneSweepWithItsAbandonedRefresh) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        async::manual_clock clock;
        clock.install();
        hung_loads = 0;
        hung_gone = 0;
        gated_holders_gone = 0;
        abandon_a_refresh_with_its_cache(clock);
        for (int i = 0; i < 30 && (gated_holders_gone.load() == 0 || hung_gone.load() == 0); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        std::_Exit(gated_holders_gone.load() == 1 && hung_gone.load() == 1 ? 0 : 3);
    }, ::testing::ExitedWithCode(0), "");
}
