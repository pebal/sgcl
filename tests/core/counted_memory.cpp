//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Counted plain memory (DESIGN 1399, 1397; src/core/detail/counted_memory.h):
// the wake rule's arithmetic with plain bytes on both sides, a thread's word
// and its step to the shared count, the floor under many threads, every form
// of the internal interface at its boundaries, and the probe's three loops
// decided by counting cycles and bytes, never by time: holders let go of
// bring their cycles and the count's peak does not grow with their number, a
// block that stays brings one cycle and then none, a block its holder takes
// and frees brings none.
//
// Nothing of the library takes counted memory yet (the members that will are
// the packages after 1400), so the shared count moves here only by these
// tests' own blocks; each test reads it against a figure taken at its start,
// after collections that leave the collector's own word at zero
// (Collector::_main_loop brings it at every cycle's end).
#include <tests/types.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/config.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/core/detail/memory_counters.h>
#include <tests/common/eventually.h>
#include <tests/common/plain_bytes.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
    using detail::CountedAllocator;
    using detail::CountedArray;
    using detail::CountedPtr;
    using detail::CountedString;
    using detail::CountedVector;
    using detail::MemoryCounters;
    using detail::counted_alloc;
    using detail::counted_flush;
    using detail::counted_free;
    using detail::counted_note;
    using detail::counted_realloc;
    using detail::make_counted;

    constexpr ptrdiff_t Step = MemoryCounters::PlainStep;
    constexpr size_t Page = config::page_size;
    constexpr size_t MB = size_t(1) << 20;

    // Collections until the collector's own word is brought and no sweep is
    // left to give back a block of an earlier test; the calling thread's
    // word brought too. Returns what the shared count holds then
    ptrdiff_t settle() {
        collector::force_collect(true);
        collector::force_collect(true);
        counted_flush();
        return MemoryCounters::plain_held();
    }

    // What the shared count holds once the calling thread's word is brought
    ptrdiff_t held() {
        counted_flush();
        return MemoryCounters::plain_held();
    }

    // The plain growth that makes the rule due with no page taken: a quarter
    // of the pages the last cycle left, 64 more, and its plain base
    size_t threshold() {
        auto floor = MemoryCounters::plain_floor();
        auto after = MemoryCounters::plain_after_cycle();
        auto least = std::min(floor, after);
        size_t base = least > 0 ? size_t(least) : 0;
        return ((MemoryCounters::live_after_cycle() + 64) * Page + base) / 4;
    }

    // A managed record of the test's own with one counted block: what a
    // member of a library record that takes the counted form will be
    struct CountedHolder {
        CountedVector<uint8_t> block;
    };
    static_assert(std::is_same_v<decltype(CountedHolder::block)::allocator_type, CountedAllocator<uint8_t>>);

    struct Small {
        uint64_t words[15];
    };

    // n elements in a counted vector, each block's bytes counted as its
    // capacity: what the shared count must hold above `base`
    template<class T>
    ptrdiff_t bytes_of(const CountedVector<T>& v) {
        return ptrdiff_t(v.capacity() * sizeof(T));
    }
}

// ---------------------------------------------------------------- the rule

// Without counted bytes the rule is the pages' rule of the tip, since * 4 >
// live + 64, at both sides of its edge (page_allocator.h before DESIGN 1399)
TEST(CountedMemory_Tests, WithoutPlainBytesTheRuleIsThePagesRule) {
    for (size_t live : {size_t(0), size_t(1), size_t(63), size_t(64), size_t(1000), size_t(123457)}) {
        size_t edge = (live + 64) / 4;
        for (size_t since : {size_t(0), edge, edge + 1, edge + 2, 4 * edge + 7}) {
            EXPECT_EQ(MemoryCounters::wake_rule(since, live, 0, 0, 0), since * 4 > live + 64) << since << " " << live;
        }
    }
    static_assert(!MemoryCounters::wake_rule(16, 0, 0, 0, 0));
    static_assert(MemoryCounters::wake_rule(17, 0, 0, 0, 0));
}

// The growth is held - floor, in bytes beside the pages; the base the least
// of what the last cycle left held and the floor (derived by hand from the
// rule's text, (since * 64 KB + growth) * 4 > (live + 64) * 64 KB + base)
TEST(CountedMemory_Tests, TheRuleCountsTheGrowthAboveTheFloorAgainstTheBase) {
    constexpr ptrdiff_t P = ptrdiff_t(Page);
    // no page, nothing left: 64 pages (4 MB) on the right, so 1 MB of growth is the edge
    static_assert(!MemoryCounters::wake_rule(0, 0, 16 * P, 0, 0));
    static_assert(MemoryCounters::wake_rule(0, 0, 16 * P + 1, 0, 0));
    // the growth above a floor, not the bytes held: held 9 MB over a floor of 8 MB
    static_assert(!MemoryCounters::wake_rule(0, 0, 9 * ptrdiff_t(MB), 8 * ptrdiff_t(MB), 0));
    // pages and bytes add up: 8 pages and 512 KB + 1 B of growth pass 1 MB
    static_assert(!MemoryCounters::wake_rule(8, 0, 8 * P, 0, 0));
    static_assert(MemoryCounters::wake_rule(8, 0, 8 * P + 1, 0, 0));
    // the base: 8 MB left held and a floor of 8 MB widen the right by 8 MB, so the
    // edge is 3 MB of growth: 4 x 3 MB = 4 MB + 8 MB
    constexpr ptrdiff_t M8 = 8 * ptrdiff_t(MB);
    static_assert(!MemoryCounters::wake_rule(0, 0, M8 + 3 * ptrdiff_t(MB), M8, M8));
    static_assert(MemoryCounters::wake_rule(0, 0, M8 + 3 * ptrdiff_t(MB) + 1, M8, M8));
    // the base is the least of the two: a cycle that left 16 MB under a floor of 8 MB
    // (the holders gave back since) gives 8; one that left 4 under 8 gives 4
    static_assert(!MemoryCounters::wake_rule(0, 0, M8 + 3 * ptrdiff_t(MB), M8, 2 * M8));
    static_assert(MemoryCounters::wake_rule(0, 0, M8 + 3 * ptrdiff_t(MB) + 1, M8, 2 * M8));
    static_assert(!MemoryCounters::wake_rule(0, 0, M8 + 2 * ptrdiff_t(MB), M8, M8 / 2));
    static_assert(MemoryCounters::wake_rule(0, 0, M8 + 2 * ptrdiff_t(MB) + 1, M8, M8 / 2));
    static_assert(!MemoryCounters::wake_rule(0, 0, M8 + 2 * ptrdiff_t(MB) + 1, M8, M8));
    // the live pages and the plain base together
    static_assert(!MemoryCounters::wake_rule(0, 192, M8 + 5 * ptrdiff_t(MB), M8, M8));
    static_assert(MemoryCounters::wake_rule(0, 192, M8 + 6 * ptrdiff_t(MB) + 1, M8, M8));
    // below zero (the threads' words owe the shared count): no growth, no base
    static_assert(!MemoryCounters::wake_rule(16, 0, -5 * P, 0, 0));
    static_assert(!MemoryCounters::wake_rule(0, 0, P, 0, -M8));
    static_assert(MemoryCounters::wake_rule(0, 0, 15 * P + 1, -P, -M8));   // growth 16 P + 1 above a floor below zero
    static_assert(!MemoryCounters::wake_rule(0, 0, 15 * P, -P, -M8));
    EXPECT_TRUE(MemoryCounters::wake_rule(0, 0, 16 * P + 1, 0, 0));
}

// ---------------------------------------------------------------- the thread's word and its step

// A thread's word goes to the shared count when it passes 64 KB either way,
// whatever it held; a thread that ends brings what it has not brought yet,
// and a block taken on one thread may be given back on another
TEST(CountedMemory_Tests, AThreadBringsItsCountAtAStepAndAtItsEnd) {
    const ptrdiff_t base = settle();
    void* kept = nullptr;
    void* kept_too = nullptr;
    std::thread([&] {
        void* a = counted_alloc(size_t(Step - 1));
        EXPECT_EQ(MemoryCounters::plain_held(), base);   // under a step: the thread's word alone
        void* b = counted_alloc(1);
        EXPECT_EQ(MemoryCounters::plain_held(), base + Step);   // at the step: all of it
        counted_free(b, 1);
        EXPECT_EQ(MemoryCounters::plain_held(), base + Step);
        counted_free(a, size_t(Step - 1));   // -64 KB in the word: brought
        EXPECT_EQ(MemoryCounters::plain_held(), base);
        kept = counted_alloc(1000);
        EXPECT_EQ(MemoryCounters::plain_held(), base);
        void* large = counted_alloc(size_t(3 * Step));   // past a step at once, the 1000 with it
        EXPECT_EQ(MemoryCounters::plain_held(), base + 3 * Step + 1000);
        counted_free(large, size_t(3 * Step));
        EXPECT_EQ(MemoryCounters::plain_held(), base + 1000);
        kept_too = counted_alloc(500);   // the word: +500, not brought
        EXPECT_EQ(MemoryCounters::plain_held(), base + 1000);
    }).join();
    // the thread's end brought the 500 bytes its word held
    EXPECT_EQ(MemoryCounters::plain_held(), base + 1500);
    std::thread([&] {
        counted_free(kept, 1000);   // given back on another thread: -1500 in its word
        counted_free(kept_too, 500);
        EXPECT_EQ(MemoryCounters::plain_held(), base + 1500);
    }).join();
    EXPECT_EQ(MemoryCounters::plain_held(), base);
}

// The calling thread's word brought by counted_flush, and nothing done when
// it holds nothing; counted_note counts as a block would
TEST(CountedMemory_Tests, AFlushAndANote) {
    const ptrdiff_t base = settle();
    std::thread([&] {
        counted_flush();   // unarmed: nothing
        EXPECT_EQ(MemoryCounters::plain_held(), base);
        counted_note(5000);
        EXPECT_EQ(MemoryCounters::plain_held(), base);
        counted_flush();
        EXPECT_EQ(MemoryCounters::plain_held(), base + 5000);
        counted_flush();   // zero: nothing
        EXPECT_EQ(MemoryCounters::plain_held(), base + 5000);
        counted_note(-5000);
        counted_note(ptrdiff_t(2 * MB));   // past a step
        EXPECT_EQ(MemoryCounters::plain_held(), base + ptrdiff_t(2 * MB));
        counted_note(-ptrdiff_t(2 * MB));
        EXPECT_EQ(MemoryCounters::plain_held(), base);
    }).join();
    EXPECT_EQ(MemoryCounters::plain_held(), base);
}

// The floor under more threads than the machine has cores, and forced
// cycles beside them (each begins by raising the floor to what is held,
// against the subtractions of the threads: memory_counters.h, the Dekker
// pair of begin_cycle and sub_plain). The threads take blocks of 48 B to
// 300 KB and swap them into slots they all share, giving back the block each
// finds there, which another thread took: their words cross the step both
// ways many times, a thread bringing back bytes that another thread's word
// brought in, as a sweep gives back what the mutators took. At the end
// every block is given back, the count is back where it began, the floor
// is not above what is held, and equal to it once a cycle has begun
TEST(CountedMemory_Tests, TheFloorUnderManyThreadsAndEveryBlockGivenBack) {
    const ptrdiff_t base = settle();
    const unsigned threads = std::max(4u, std::thread::hardware_concurrency()) + 4;
    std::vector<std::atomic<void*>> shared(size_t(threads) * 16);
    std::atomic<unsigned> running{threads};
    // a block carries its size in its first word, for whoever gives it back
    auto give_back = [](void* p) {
        size_t bytes;
        std::memcpy(&bytes, p, sizeof bytes);
        counted_free(p, bytes);
    };
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < threads; ++t) {
        workers.emplace_back([&, t] {
            static constexpr size_t Sizes[] = {48, 4000, 40000, 300000, 100, 70000};
            uint64_t x = 0x9E3779B97F4A7C15ull * (t + 1);
            for (int i = 0; i < 10000; ++i) {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                size_t bytes = Sizes[(x >> 8) % std::size(Sizes)];
                void* p = counted_alloc(bytes);
                std::memcpy(p, &bytes, sizeof bytes);
                if (void* old = shared[x % shared.size()].exchange(p, std::memory_order_acq_rel)) {
                    give_back(old);
                }
            }
            running.fetch_sub(1, std::memory_order_release);
        });
    }
    size_t cycles = 0;
    while (running.load(std::memory_order_acquire)) {
        collector::force_collect(true);
        ++cycles;
    }
    for (auto& w : workers) {
        w.join();
    }
    for (auto& slot : shared) {
        if (void* p = slot.exchange(nullptr)) {
            give_back(p);
        }
    }
    EXPECT_EQ(held(), base);   // every thread's end brought its word, and this one's now
    EXPECT_LE(MemoryCounters::plain_floor(), MemoryCounters::plain_held());
    collector::force_collect(true);
    EXPECT_EQ(MemoryCounters::plain_floor(), base);   // the last begin raised it to what is held
    EXPECT_EQ(MemoryCounters::plain_held(), base);
    std::printf("%u threads, %zu forced cycles beside them\n", threads, cycles);
}

// ---------------------------------------------------------------- the functions at their boundaries

TEST(CountedMemory_Tests, ZeroBytesAndNull) {
    const ptrdiff_t base = settle();
    void* a = counted_alloc(0);
    void* b = counted_alloc(0);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_NE(a, b);   // a block of its own each
    EXPECT_EQ(held(), base);
    counted_free(a, 0);
    counted_free(b, 0);
    counted_free(nullptr, 0);   // nothing
    void* c = counted_realloc(nullptr, 0, 0);   // counted_alloc(0)
    ASSERT_NE(c, nullptr);
    void* d = counted_realloc(c, 0, 100);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(held(), base + 100);
    void* e = counted_realloc(d, 100, 0);   // a block of its own, counted as zero
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(held(), base);
    counted_free(e, 0);
    EXPECT_EQ(held(), base);
}

// A block grown and shrunk: its first bytes kept, the difference counted,
// across a step both ways
TEST(CountedMemory_Tests, AReallocKeepsTheBytesAndCountsTheDifference) {
    const ptrdiff_t base = settle();
    auto p = static_cast<unsigned char*>(counted_alloc(100));
    for (int i = 0; i < 100; ++i) {
        p[i] = (unsigned char)(i * 7);
    }
    p = static_cast<unsigned char*>(counted_realloc(p, 100, 3 * MB));
    EXPECT_EQ(held(), base + ptrdiff_t(3 * MB));
    for (int i = 0; i < 100; ++i) {
        ASSERT_EQ(p[i], (unsigned char)(i * 7)) << i;
    }
    p[3 * MB - 1] = 1;
    p = static_cast<unsigned char*>(counted_realloc(p, 3 * MB, 50));
    EXPECT_EQ(held(), base + 50);
    for (int i = 0; i < 50; ++i) {
        ASSERT_EQ(p[i], (unsigned char)(i * 7)) << i;
    }
    counted_free(p, 50);
    EXPECT_EQ(held(), base);
}

// The allocator of a std container: a vector's growth, shrink and copy, a
// string past its inline text, a node container through a rebound
// allocator; the bytes counted are the capacities asked for
TEST(CountedMemory_Tests, TheContainersCountTheirBlocks) {
    const ptrdiff_t base = settle();
    static_assert(CountedAllocator<int>() == CountedAllocator<long>());
    static_assert(std::allocator_traits<CountedAllocator<int>>::is_always_equal::value);
    {
        CountedVector<uint32_t> v;
        EXPECT_EQ(held(), base);   // empty: no block
        for (uint32_t i = 0; i < 100000; ++i) {
            v.push_back(i);
        }
        EXPECT_EQ(held(), base + bytes_of(v));
        v.resize(10);
        v.shrink_to_fit();
        EXPECT_EQ(held(), base + bytes_of(v));
        EXPECT_EQ(v[9], 9u);
        CountedVector<uint32_t> copy = v;
        EXPECT_EQ(held(), base + bytes_of(v) + bytes_of(copy));
        CountedVector<uint32_t> moved = std::move(copy);   // the block handed over, nothing counted
        EXPECT_EQ(held(), base + bytes_of(v) + bytes_of(moved));
        CountedVector<uint32_t>().swap(v);   // a shrink by swap: the block given back
        EXPECT_EQ(held(), base + bytes_of(moved));
    }
    EXPECT_EQ(held(), base);
    {
        CountedString s("short");   // inline (libc++: up to 22 characters): nothing counted
        EXPECT_EQ(held(), base);
        CountedString t(1000, 'x');
        EXPECT_EQ(held(), base + ptrdiff_t(t.capacity() + 1));
        t += t;
        EXPECT_EQ(held(), base + ptrdiff_t(t.capacity() + 1));
        EXPECT_EQ(t.size(), 2000u);
        EXPECT_EQ(s, "short");
    }
    EXPECT_EQ(held(), base);
    {
        std::list<uint64_t, CountedAllocator<uint64_t>> nodes;
        for (uint64_t i = 0; i < 1000; ++i) {
            nodes.push_back(i);
        }
        EXPECT_GE(held(), base + ptrdiff_t(1000 * sizeof(uint64_t)));
        EXPECT_EQ(nodes.back(), 999u);
    }
    EXPECT_EQ(held(), base);
}

namespace {
    struct alignas(64) OverAligned {
        char bytes[64];
    };
    template<class T>
    concept Allocates = requires(CountedAllocator<T> a) { a.allocate(1); };
    template<class T>
    concept CountedArrayOf = requires { typename CountedArray<T>; sizeof(CountedArray<T>); };
    template<class T>
    concept MakesCounted = requires { make_counted<T>(); };
}

// What does not compile: a type aligned past malloc's, an array kind that
// is not bytes to copy, make_counted of an array
TEST(CountedMemory_Tests, TheFormsRefuseWhatTheyCannotHold) {
    static_assert(Allocates<int>);
    static_assert(Allocates<std::max_align_t>);
    static_assert(!Allocates<OverAligned>);
    static_assert(CountedArrayOf<int>);
    static_assert(CountedArrayOf<Small>);
    static_assert(!CountedArrayOf<std::vector<int>>);
    static_assert(!CountedArrayOf<OverAligned>);
    static_assert(MakesCounted<int>);
    static_assert(!MakesCounted<int[4]>);
    static_assert(!MakesCounted<OverAligned>);
    static_assert(!std::is_copy_constructible_v<CountedPtr<int>>);
    static_assert(!std::is_copy_constructible_v<CountedArray<int>>);
    static_assert(std::is_nothrow_move_constructible_v<CountedPtr<int>>);
    static_assert(std::is_nothrow_move_constructible_v<CountedArray<int>>);
}

namespace {
    int built = 0;
    int destroyed = 0;

    struct Counted {
        explicit Counted(int v, bool fail = false) : value(v) {
            if (fail) {
                throw std::runtime_error("refused");
            }
            ++built;
        }
        ~Counted() {
            ++destroyed;
        }
        int value;
        char room[200] = {};
    };
}

// One object in a counted block: made, moved, reset, a moved-from pointer
// null, a self-move a no-op, a throwing constructor's block given back
TEST(CountedMemory_Tests, ACountedPtr) {
    const ptrdiff_t base = settle();
    built = destroyed = 0;
    {
        CountedPtr<Counted> empty;
        EXPECT_FALSE(empty);
        EXPECT_EQ(empty.get(), nullptr);
        empty.reset();   // nothing
        CountedPtr<Counted> p = make_counted<Counted>(7);
        ASSERT_TRUE(p);
        EXPECT_EQ(p->value, 7);
        EXPECT_EQ((*p).value, 7);
        EXPECT_EQ(held(), base + ptrdiff_t(sizeof(Counted)));
        CountedPtr<Counted> q = std::move(p);
        EXPECT_FALSE(p);   // moved from: null
        EXPECT_EQ(q->value, 7);
        auto& alias = q;
        q = std::move(alias);   // itself: nothing
        EXPECT_EQ(q->value, 7);
        q = make_counted<Counted>(8);   // the first destroyed and given back
        EXPECT_EQ(destroyed, 1);
        EXPECT_EQ(held(), base + ptrdiff_t(sizeof(Counted)));
        q = nullptr;
        EXPECT_EQ(destroyed, 2);
        EXPECT_EQ(held(), base);
        EXPECT_THROW(make_counted<Counted>(9, true), std::runtime_error);
        EXPECT_EQ(held(), base);   // its block given back
        auto n = make_counted<int>(5);
        static_assert(noexcept(make_counted<int>(5)));
        static_assert(!noexcept(make_counted<Counted>(5)));
        EXPECT_EQ(*n, 5);
        EXPECT_EQ(held(), base + ptrdiff_t(sizeof(int)));
    }
    EXPECT_EQ(built, 2);
    EXPECT_EQ(destroyed, 2);
    EXPECT_EQ(held(), base);
}

namespace {
    struct WithInitializer {
        int value = 42;
    };
}

// An array of a size the holder sets: made, grown and shrunk with its first
// elements kept, emptied by a resize to zero and by reset, moved
TEST(CountedMemory_Tests, ACountedArray) {
    const ptrdiff_t base = settle();
    {
        CountedArray<uint32_t> empty;
        EXPECT_TRUE(empty.empty());
        EXPECT_EQ(empty.data(), nullptr);
        EXPECT_EQ(empty.begin(), empty.end());
        CountedArray<uint32_t> a(1000);
        EXPECT_EQ(a.size(), 1000u);
        EXPECT_EQ(held(), base + ptrdiff_t(1000 * sizeof(uint32_t)));
        for (uint32_t i = 0; i < 1000; ++i) {
            a[i] = i;
        }
        a.resize(100000);
        EXPECT_EQ(held(), base + ptrdiff_t(100000 * sizeof(uint32_t)));
        for (uint32_t i = 0; i < 1000; ++i) {
            ASSERT_EQ(a[i], i);
        }
        a.resize(10);
        EXPECT_EQ(held(), base + ptrdiff_t(10 * sizeof(uint32_t)));
        EXPECT_EQ(a[9], 9u);
        size_t sum = 0;
        for (uint32_t x : a) {
            sum += x;
        }
        EXPECT_EQ(sum, 45u);
        CountedArray<uint32_t> b = std::move(a);
        EXPECT_TRUE(a.empty());   // moved from: empty
        EXPECT_EQ(a.data(), nullptr);
        EXPECT_EQ(b.size(), 10u);
        auto& alias = b;
        b = std::move(alias);   // itself: nothing
        EXPECT_EQ(b.size(), 10u);
        b.resize(0);
        EXPECT_TRUE(b.empty());
        EXPECT_EQ(held(), base);
        CountedArray<WithInitializer> w(3);   // default-initialized: the initializers run
        EXPECT_EQ(w[2].value, 42);
        w.resize(5);
        EXPECT_EQ(w[4].value, 42);
        const CountedArray<WithInitializer>& cw = w;
        EXPECT_EQ(cw.data()[0].value, 42);
        w.reset();
        EXPECT_TRUE(w.empty());
        EXPECT_EQ(held(), base);
        CountedArray<uint8_t> kept(5000);
    }
    EXPECT_EQ(held(), base);
}

// A block given back with another size than it was taken with: the build
// of the library with assertions stops; an optimized one keeps no size
TEST(CountedMemory_Tests, ABlockGivenBackWithAnotherSizeAssertsInABuildWithAssertions) {
#if defined(NDEBUG)
    GTEST_SKIP() << "the size of a block is kept only in a build with assertions";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        void* p = counted_alloc(100);
        counted_free(p, 101);
    }, "another size than it was taken with");
    EXPECT_DEATH({
        void* p = counted_alloc(100);
        void* q = counted_realloc(p, 99, 200);
        counted_free(q, 200);
    }, "another size than it was taken with");
#endif
}

// An array whose size no size_t holds is refused as memory is: the program ends
TEST(CountedMemory_Tests, AnArrayPastSizeTIsRefused) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({ CountedArray<uint64_t> a(size_t(-1) / 4); }, "a counted array");
    EXPECT_DEATH({ [[maybe_unused]] uint64_t* p = CountedAllocator<uint64_t>().allocate(size_t(-1) / 4); }, "a counted array");
}

// A block the system's allocator refuses ends the program through
// os::memory_refused, never a null or bad_alloc: counted_alloc and
// counted_realloc each, a size no malloc grants (in a library with
// assertions the head's 16 bytes are added only where they fit). The
// block is stored where the compiler must keep it: an unused malloc of the
// inline counted_alloc may be left out, refusal and all
// Under the address sanitizer its malloc does not refuse such a size with
// a null: it ends the program with its own report (allocation-size-too-big,
// past its 0x10000000000), so the library's refusal is never reached. The
// children of the threadsafe death tests start the program again with this
// environment, so allocator_may_return_null=1 is added to ASAN_OPTIONS for
// them: malloc then answers null and the library's own path is checked
// there too (DESIGN 1667)
namespace {
    void* volatile refused_block;

#if defined(SGCL_ASAN) && !defined(_WIN32)
    struct AsanReturnsNull {
        std::string before;
        bool had = false;

        AsanReturnsNull() {
            const char* e = std::getenv("ASAN_OPTIONS");
            had = e != nullptr;
            before = e ? e : "";
            const std::string set = before.empty() ? "allocator_may_return_null=1" : before + ":allocator_may_return_null=1";
            ::setenv("ASAN_OPTIONS", set.c_str(), 1);
        }

        ~AsanReturnsNull() {
            if (had) {
                ::setenv("ASAN_OPTIONS", before.c_str(), 1);
            } else {
                ::unsetenv("ASAN_OPTIONS");
            }
        }
    };
#else
    struct AsanReturnsNull {};
#endif
}

TEST(CountedMemory_Tests, ABlockTheSystemRefusesEndsTheProgram) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    [[maybe_unused]] const AsanReturnsNull null_from_malloc;
    EXPECT_DEATH({ refused_block = counted_alloc(size_t(-1) - 8); }, "a counted block");
    EXPECT_DEATH({ refused_block = counted_alloc(size_t(1) << 62); }, "a counted block");
    EXPECT_DEATH({
        void* p = counted_alloc(64);
        refused_block = counted_realloc(p, 64, size_t(1) << 62);
    }, "a counted block");
}

// A counted operation after the thread's own end (in a thread_local
// destructor of the thread that runs after the one that brought its word):
// it goes straight into the shared count, a free and a block taken alike,
// and nothing is left in a word nobody would bring
namespace {
    struct GivesBackAtItsEnd {
        void* block = nullptr;
        std::atomic<ptrdiff_t>* after_free = nullptr;
        std::atomic<ptrdiff_t>* after_alloc = nullptr;
        ~GivesBackAtItsEnd() {
            counted_free(block, 3000);
            after_free->store(MemoryCounters::plain_held());
            void* q = counted_alloc(1000);
            after_alloc->store(MemoryCounters::plain_held());
            counted_free(q, 1000);
        }
    };
}

TEST(CountedMemory_Tests, ACountedOperationAfterTheThreadsEndCountsStraightIntoTheShare) {
    const ptrdiff_t base = settle();
    std::atomic<ptrdiff_t> after_free{-1}, after_alloc{-1};
    std::thread([&] {
        // made before the thread's first counted operation, so destroyed
        // after the thread_local that brings the thread's word
        static thread_local GivesBackAtItsEnd late;
        late.after_free = &after_free;
        late.after_alloc = &after_alloc;
        late.block = counted_alloc(3000);   // the first counted operation: 3000 in the word
        EXPECT_EQ(MemoryCounters::plain_held(), base);
    }).join();
    EXPECT_EQ(after_free.load(), base);           // the word's 3000 brought at the end, the free straight after it
    EXPECT_EQ(after_alloc.load(), base + 1000);   // not into the ended word
    EXPECT_EQ(held(), base);
}

// ---------------------------------------------------------------- the statistics

// collector::statistics::plain_bytes: the counted bytes held now
TEST(CountedMemory_Tests, TheStatisticsFieldIsTheCountHeldNow) {
    const ptrdiff_t base = settle();
    ASSERT_GE(base, 0);
    EXPECT_EQ(collector::get_statistics().plain_bytes, size_t(base));
    EXPECT_EQ(counted_plain_bytes(), size_t(base));
    {
        tracked_ptr h = make_tracked<CountedHolder>();
        h->block.reserve(MB);
        EXPECT_EQ(collector::get_statistics().plain_bytes, size_t(base) + MB);   // past a step: brought at once
        counted_plain_peak peak;
        h->block.reserve(2 * MB);
        peak.sample();
        EXPECT_EQ(peak.growth(), MB);
        CountedVector<uint8_t>().swap(h->block);
        EXPECT_EQ(counted_plain_bytes(), size_t(base));
    }
    static_assert(offsetof(collector::statistics, plain_bytes) == 216);
}

// ---------------------------------------------------------------- the loops

namespace {
    SGCL_NOINLINE void let_go_of_one(size_t bytes) {
        tracked_ptr h = make_tracked<CountedHolder>();
        h->block.resize(bytes);   // every byte written: resident
        h->block[bytes / 2] = 1;
    }

    // The same holder, its block taken on a thread that then ends: the bytes
    // reach the shared count by that thread's end alone when they are under
    // a step (what a connection's thread or a job's thread that retires
    // leaves). The block is a local of this thread's frame while the other
    // fills it, then moved into the holder: no count moves with it
    SGCL_NOINLINE void let_go_of_one_filled_by_an_ended_thread(size_t bytes) {
        CountedVector<uint8_t> block;
        std::thread([&block, bytes] {
            block.resize(bytes);
            block[bytes / 2] = 1;
        }).join();
        tracked_ptr h = make_tracked<CountedHolder>();
        h->block = std::move(block);
    }

    struct LoopFigures {
        size_t peak = 0;        // the most the count rose above its start
        size_t threshold = 0;   // the most the rule's threshold was meanwhile
        size_t cycles = 0;      // the cycles the loop saw complete
        size_t first_due = 0;   // the holder after which the loop first waited for a cycle
        long long first_wait_ms = -1;   // how long that wait took (-1: the loop never waited)
    };

    // n holders let go of, each with a block of `bytes`: the blocks wait for
    // the sweep, counted by nothing else. When a cycle is due or began
    // after one, the test waits for that cycle to end (a scheduler that gives
    // the collector's thread its turn; the library never waits, RULES 5), so
    // that the count's peak reads what the rule lets through, not the
    // machine's load. A cycle that began is seen by its floor: begin_cycle
    // raises the floor to the count held then, and only it raises it, so a
    // floor above the count read before the block is a cycle begun since
    // (one that began before the block and swept already leaves at most that
    // block unswept). Without that wait, a cycle the step woke may raise the
    // floor before the test asks the rule, which then answers "not due" while
    // the blocks let go of from then on wait for the next cycle: up to a
    // threshold more each time. A wait that ends by its net (a rule due and
    // no cycle woken) fails the test once; the loop then goes on without
    // waiting, so that the peak shows what was let through. The first wait
    // takes `first_net` (a test that knows the collector's sleep at that
    // moment gives a net under it), every later one the hang net
    SGCL_NOINLINE LoopFigures let_go_of(size_t n, size_t bytes, void (*one)(size_t) = let_go_of_one,
                                        std::chrono::steady_clock::duration first_net = test_wait::hang_net()) {
        LoopFigures f;
        bool woken = true;
        bool first = true;
        counted_plain_peak peak;
        size_t cycles0 = collector::get_statistics().cycles;
        for (size_t i = 0; i < n; ++i) {
            const size_t c = collector::get_statistics().cycles;
            const ptrdiff_t h = held();
            one(bytes);
            peak.sample();
            f.threshold = std::max(f.threshold, threshold());
            if (woken && (MemoryCounters::wake_due() || MemoryCounters::plain_floor() > h)) {
                const auto t0 = std::chrono::steady_clock::now();
                woken = test_wait::eventually([&] { return collector::get_statistics().cycles > c; },
                                              first ? first_net : test_wait::hang_net());
                if (first) {
                    f.first_due = i;
                    f.first_wait_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0).count();
                }
                EXPECT_TRUE(woken) << "the rule due after holder " << i << " and no cycle woken"
                                   << (first ? " (the loop's first due)" : "");
                first = false;
            }
        }
        f.peak = peak.growth();
        f.cycles = collector::get_statistics().cycles - cycles0;
        return f;
    }
}

// Holders let go of with their blocks bring cycles, and the count's peak
// does not grow with their number: at n and at 4n it stays under the rule's
// largest threshold T, two blocks and a slack of T, while the blocks of the
// loop add up to far more (memory a plain member left to the sweep,
// uncounted, rose by all of it: probe 1186, 321 / 547 / 876 MB for a regex at
// n / 4n / 16n). The bound: the rule is due one block past T, and a cycle
// that began before that block and swept already leaves the block for the
// next one; the slack of T is for holders a cycle keeps for the next (a stale
// word of the test's stack, read conservatively). Printed in Release, eight
// runs: the peak at n within T and a block (T 1.0 to 1.2 MB), at 4n less,
// since its start holds what the last cycle of the n loop left. n is at least
// sixteen thresholds' worth of blocks
TEST(CountedMemory_Tests, HoldersLetGoOfBringTheirCyclesAndThePeakDoesNotGrowWithTheirNumber) {
    const ptrdiff_t base = settle();
    constexpr size_t Block = 64 << 10;
    const size_t n = std::max<size_t>(1024, 16 * threshold() / Block);
    auto at_n = let_go_of(n, Block);
    auto at_4n = let_go_of(4 * n, Block);
    const size_t bound = 2 * std::max(at_n.threshold, at_4n.threshold) + 2 * Block;
    std::printf("n %zu blocks of %zu B: peak %zu B, %zu cycles; 4n: peak %zu B, %zu cycles; the threshold %zu B, the "
                "bound %zu B, the blocks of 4n %zu B\n",
                n, Block, at_n.peak, at_n.cycles, at_4n.peak, at_4n.cycles, std::max(at_n.threshold, at_4n.threshold),
                bound, 4 * n * Block);
    EXPECT_LE(at_n.peak, bound);
    EXPECT_LE(at_4n.peak, bound);
    EXPECT_LT(bound, n * Block / 2);
    EXPECT_GE(at_n.cycles, 2u);
    EXPECT_GE(at_4n.cycles, 4 * at_n.cycles / 2);   // the cycles follow the blocks
    // every block given back by the sweeps: what is left is what the helper
    // threads' words have not brought yet, under a step each
    const ptrdiff_t left = settle() - base;
    EXPECT_LE(std::llabs(left), Step * (ptrdiff_t(collector::get_statistics().helpers_max) + 1));
}

// The same loop with each block taken on a thread that ends before its
// holder is let go of, 48 KB a block, under a step: the thread's end brings
// the bytes to the shared count and asks the rule, as a step does, so the
// cycles come and the peak stays under the same bound at n and at 4n. When a
// thread's end brought its bytes without asking (round 0 of package 1400),
// nothing woke the collector but the holders' own pages: the review's probe
// held 49 MB at 1000 holders and reached 134 MB at 4000.
//
// What tells the two apart is the first due of each loop, and its wait has
// a net under the collector's long sleep, so that a cycle that comes within
// it is a woken one. Each loop starts on settle(): its forced collections
// end with a cycle that removed nothing, which asks no short sleep (that
// follows a sweep that gave back many pages or much counted memory:
// collector.cpp, _detach and plain_freed_much), so the collector sleeps
// config::long_sleep_time, 30 s, and only a wake ends that sooner: the
// holders' records are 24 bytes (a vector's three words), some two pages'
// worth for the 4n loop, far from the pages' rule (16 pages and more), and
// nothing else here allocates managed memory. The
// first due comes a few dozen holders after settle(), each a thread started
// and joined, in milliseconds; a woken cycle of a heap this small ends in
// milliseconds too (printed in Release at a load of 11: the first due after
// holder 21 at n and at 4n, its cycle 1 ms later). A net of 10 s lies
// between: far above what the wait takes under load, 20 s under the sleep's
// own end whatever the first due's delay. It is not scaled for a sanitizer,
// since the sleep it must stay under is not. With the hang net of 30 s a
// wait on the old code passed by the sleep's own end, a race of two timers
// (the review of fix round 1, T1); with this one the old code fails at the
// first due of each loop, after holders 20 and 21, by the net
TEST(CountedMemory_Tests, HoldersWhoseBlocksEndedThreadsTookBringTheirCyclesToo) {
    constexpr auto FirstDueNet = std::chrono::seconds(10);
    static_assert(FirstDueNet * 3 <= config::long_sleep_time);
    const ptrdiff_t base = settle();
    constexpr size_t Block = 48 << 10;
    const size_t n = std::max<size_t>(1024, 16 * threshold() / Block);
    auto at_n = let_go_of(n, Block, let_go_of_one_filled_by_an_ended_thread, FirstDueNet);
    settle();
    auto at_4n = let_go_of(4 * n, Block, let_go_of_one_filled_by_an_ended_thread, FirstDueNet);
    const size_t bound = 2 * std::max(at_n.threshold, at_4n.threshold) + 2 * Block;
    std::printf("n %zu blocks of %zu B, each taken on a thread that ended: peak %zu B, %zu cycles, the first due after "
                "holder %zu, its cycle after %lld ms; 4n: peak %zu B, %zu cycles, the first due after holder %zu, its "
                "cycle after %lld ms; the threshold %zu B, the bound %zu B\n",
                n, Block, at_n.peak, at_n.cycles, at_n.first_due, at_n.first_wait_ms, at_4n.peak, at_4n.cycles,
                at_4n.first_due, at_4n.first_wait_ms, std::max(at_n.threshold, at_4n.threshold), bound);
    EXPECT_LE(at_n.peak, bound);
    EXPECT_LE(at_4n.peak, bound);
    EXPECT_GE(at_n.cycles, 2u);
    EXPECT_GE(at_4n.cycles, 4 * at_n.cycles / 2);
    const ptrdiff_t left = settle() - base;
    EXPECT_LE(std::llabs(left), Step * (ptrdiff_t(collector::get_statistics().helpers_max) + 1));
}

// A block that stays brings one cycle and then none: the cycle its taking
// woke raises the floor to it, so its growth is spent, and from then on it is
// part of the base, which widens the threshold by its quarter as a living
// managed block does. Shown by the rule: after that cycle, managed garbage of
// twice the pages' threshold, which the rule without the block's base calls
// due, never makes it due. The block is reserved, not written: no resident
// memory; at least twice the pages the last cycle left
TEST(CountedMemory_Tests, ABlockThatStaysBringsOneCycleThenNone) {
    settle();
    const size_t live = MemoryCounters::live_after_cycle();
    const size_t block = std::max(size_t(256) * MB, 4 * (live + 64) * Page);
    const size_t garbage_pages = (live + 64) / 2 + 1;
    ASSERT_TRUE(MemoryCounters::wake_rule(garbage_pages, live, 0, 0, 0));   // due without the block's base
    const size_t cycles0 = collector::get_statistics().cycles;
    tracked_ptr h = make_tracked<CountedHolder>();
    h->block.reserve(block);
    // the collector woken: a cycle begins, its floor takes the block, and ends
    ASSERT_TRUE(test_wait::eventually([&] {
        return collector::get_statistics().cycles > cycles0 && MemoryCounters::plain_floor() >= ptrdiff_t(block)
            && MemoryCounters::plain_after_cycle() >= ptrdiff_t(block);
    }));
    EXPECT_FALSE(MemoryCounters::wake_due());
    // garbage of small managed objects, the rule asked after every page's worth
    size_t due = 0;
    const size_t per_page = Page / sizeof(Small);
    for (size_t p = 0; p < garbage_pages + 2; ++p) {
        for (size_t i = 0; i < per_page; ++i) {
            tracked_ptr s = make_tracked<Small>();
            s->words[0] = i;
        }
        due += MemoryCounters::wake_due() ? 1 : 0;
    }
    std::printf("a block of %zu MB kept: %zu cycles while it was taken and settled, the rule due after %zu of %zu pages "
                "of garbage\n",
                block / MB, collector::get_statistics().cycles - cycles0, due, garbage_pages + 2);
    EXPECT_EQ(due, 0u);
    EXPECT_GE(collector::get_statistics().cycles - cycles0, 1u);
    CountedVector<uint8_t>().swap(h->block);
}

// A block its holder takes and frees brings no cycle: 200 000 times 32 KB,
// under a step, never reaches the shared count; 20 000 times 256 KB, each
// past a step, comes back to where it was each time. The rule is asked after
// every operation and is never due by them; the count ends where it began
TEST(CountedMemory_Tests, ABlockItsHolderTakesAndFreesBringsNoCycle) {
    const ptrdiff_t base = settle();
    tracked_ptr h = make_tracked<CountedHolder>();
    size_t due = 0;
    for (size_t bytes : {size_t(32) << 10, size_t(256) << 10}) {
        const size_t rounds = bytes == (size_t(32) << 10) ? 200000 : 20000;
        for (size_t i = 0; i < rounds; ++i) {
            h->block.reserve(bytes);
            h->block.push_back(uint8_t(i));
            due += MemoryCounters::wake_due() ? 1 : 0;
            CountedVector<uint8_t>().swap(h->block);   // given back at once
        }
    }
    EXPECT_EQ(due, 0u);
    EXPECT_EQ(held(), base);
}

// The choice of a full cycle counts the plain bytes with the managed ones
// (Collector::_choose_full_cycle): live holders whose counted blocks more
// than double what the last full cycle left bring a full cycle, as a
// doubling of managed memory does; by managed memory alone it was young
TEST(CountedMemory_Tests, TheChoiceOfAFullCycleCountsThePlainBytes) {
    if constexpr (!config::generational) {
        GTEST_SKIP() << "full cycles only";
    }
    settle();
    const auto s0 = collector::get_statistics();
    const size_t block = std::max(size_t(64) * MB, 3 * (s0.live_bytes + s0.plain_bytes));
    tracked_ptr h = make_tracked<CountedHolder>();
    h->block.reserve(block);
    EXPECT_TRUE(test_wait::eventually([&] { return collector::get_statistics().full_cycles > s0.full_cycles; }));
    CountedVector<uint8_t>().swap(h->block);
}
