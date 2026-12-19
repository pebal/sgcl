//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Large arrays marked in chunks (collector.h: MarkChunk, _mark_array_childs):
// an array of more than 128 KB of elements is traced one chunk of whole
// elements at a time, every chunk after the first an item of the mark stack
// of its own. The elements of such an array are the only path to their
// objects here: an element a chunk misses is an object swept while
// reachable. The peak of the mark stacks is checked in a process of its own
// (engine_exit.cpp: EngineCases_Tests.LargeArrayMarkStackIsBoundedByItsChunks).
#include <tests/types.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>
#include <thread>
#include <vector>

namespace {
    // collector.h: MarkChunk, the bytes of elements of one chunk
    constexpr size_t Chunk = 128 * 1024;
    constexpr uint64_t Alive = 0xA11CE5A11CE5ull;

    // destroyed while still marked to be kept: an object swept while reachable
    std::atomic<long> kept_died{0};

    // The object an element names. Its own pointer word (null) keeps it off
    // the childless path (collector.h: _childless): it goes on the mark
    // stack when found, as the children of a chunk do on a real heap.
    struct Target {
        tracked_ptr<Target> next;
        uint64_t magic = Alive;
        uint64_t id = 0;
        std::atomic<bool> keep = {true};   // false: may die (dropped or replaced)

        ~Target() {
            if (keep.load(std::memory_order_relaxed)) {
                kept_died.fetch_add(1, std::memory_order_relaxed);
            }
            magic = 0;
        }
    };

    // 24 bytes: a chunk of 5461 elements, 131 064 bytes, not a divisor of 128 KB
    struct Elem {
        tracked_ptr<Target> a;
        uint64_t pad = 7;
        tracked_ptr<Target> b;
    };
    static_assert(sizeof(Elem) == 24);

    // 160 000 bytes: one element is more than a chunk, every chunk one element
    struct Wide {
        tracked_ptr<Target> p[20000];
    };
    static_assert(sizeof(Wide) > Chunk);

    // The capacity the buffer's header holds, which the collector traces up
    // to (array_base.h): the boundaries below are boundaries of that
    template<class T>
    size_t header_capacity(const T* first) {
        return ((const sgcl::detail::ArrayBase*)((const char*)first - sizeof(sgcl::detail::ArrayBase)))->capacity;
    }

    tracked_ptr<Target> target(uint64_t id) {
        tracked_ptr<Target> t = make_tracked<Target>();
        t->id = id;
        return t;
    }

    bool alive(const tracked_ptr<Target>& t, uint64_t id) {
        return t && t->magic == Alive && t->id == id;
    }

    // A few forced cycles alone, then a few with three helpers on every
    // pass (the chunks taken from the pile in parallel); `check` after each
    template<class F>
    void cycles_checking(F&& check) {
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
            ASSERT_TRUE(check()) << "cycle " << i;
        }
        collector::stepper s;
        s.finish_cycle();
        s.helpers(3);   // from the next cycle on
        for (int i = 0; i < 3; ++i) {
            s.finish_cycle();
            ASSERT_TRUE(check()) << "cycle " << i << " with helpers";
        }
        s.helpers(0);
    }

    // Waits, over a few forced cycles, for the live count to settle at
    // `expected` (garbage of an earlier test may float for a cycle or two);
    // inlined, as in marking.cpp
    SGCL_ALWAYS_INLINE size_t settled_live_count(size_t expected) {
        size_t count = 0;
        for (int i = 0; i < 8; ++i) {
            collector::force_collect(true);
            count = collector::get_live_object_count();
            if (count == expected) {
                break;
            }
        }
        return count;
    }

    // An array of n pointers, each the only path to its object, through
    // the cycles; then the objects counted (the array, its n objects)
    SGCL_NOINLINE void pointers_through_cycles(size_t n, size_t before) {
        dynamic_array<tracked_ptr<Target>> a(n);
        ASSERT_EQ(header_capacity(a.data()), n);
        off_frame([&] {
            for (size_t i = 0; i < n; ++i) {
                a[i] = target(i);
            }
        });
        auto check = [&] {
            for (size_t i = 0; i < n; ++i) {
                if (!alive(a[i], i)) {
                    return false;
                }
            }
            return true;
        };
        cycles_checking(check);
        EXPECT_EQ(settled_live_count(before + n + 1), before + n + 1) << n << " elements";
        EXPECT_TRUE(check());
        for (auto& t : a) {
            t->keep = false;
        }
    }
}

// Pointer elements: 16 384 to a chunk. One below a chunk and a chunk exactly
// are one trace; one above is a chunk and an item of one element; five
// chunks and a tail of 123 are the first chunk and five items.
TEST(MarkingChunks_Tests, PointerArraysKeepEveryElementAtChunkBoundaries) {
    constexpr size_t E = Chunk / sizeof(tracked_ptr<Target>);
    const long died = kept_died.load();
    for (size_t n : {E - 1, E, E + 1, 5 * E + 123}) {
        const size_t before = collector::get_live_object_count();
        pointers_through_cycles(n, before);
        EXPECT_EQ(settled_live_count(before), before) << n << " elements: the array and its objects are gone with their frame";
    }
    EXPECT_EQ(kept_died.load(), died) << "an object an element held was swept";
}

namespace {
    SGCL_NOINLINE void elems_through_cycles(size_t n, size_t before) {
        dynamic_array<Elem> a(n);
        ASSERT_EQ(header_capacity(a.data()), n);
        off_frame([&] {
            for (size_t i = 0; i < n; ++i) {
                a[i].a = target(2 * i);
                if (i % 3 != 1) {   // a null word beside a pointer in some elements
                    a[i].b = target(2 * i + 1);
                }
            }
        });
        const size_t objects = n + (n - (n + 1) / 3);   // a in every element, b in those with i % 3 != 1
        auto check = [&] {
            for (size_t i = 0; i < n; ++i) {
                if (!alive(a[i].a, 2 * i) || a[i].pad != 7 || (i % 3 != 1 ? !alive(a[i].b, 2 * i + 1) : bool(a[i].b))) {
                    return false;
                }
            }
            return true;
        };
        cycles_checking(check);
        EXPECT_EQ(settled_live_count(before + objects + 1), before + objects + 1) << n << " elements";
        EXPECT_TRUE(check());
        for (auto& e : a) {
            e.a->keep = false;
            if (e.b) {
                e.b->keep = false;
            }
        }
    }

    SGCL_NOINLINE void wide_through_cycles(size_t n, size_t before) {
        dynamic_array<Wide> a(n);
        ASSERT_EQ(header_capacity(a.data()), n);
        constexpr size_t At[] = {0, 1, 8191, 16383, 16384, 19999};   // words at the element's ends and past 128 KB inside it
        off_frame([&] {
            for (size_t i = 0; i < n; ++i) {
                for (auto k : At) {
                    a[i].p[k] = target(i * 20000 + k);
                }
            }
        });
        auto check = [&] {
            for (size_t i = 0; i < n; ++i) {
                for (auto k : At) {
                    if (!alive(a[i].p[k], i * 20000 + k)) {
                        return false;
                    }
                }
            }
            return true;
        };
        cycles_checking(check);
        const size_t objects = n * std::size(At);
        EXPECT_EQ(settled_live_count(before + objects + 1), before + objects + 1);
        EXPECT_TRUE(check());
        for (auto& w : a) {
            for (auto k : At) {
                w.p[k]->keep = false;
            }
        }
    }
}

// Elements of 24 bytes, two tracked words and data between: a chunk is
// 5461 elements (131 064 bytes). 5461 elements are one trace, 5462 a chunk
// and an item of one element, four chunks and 7 more the first and four
// items. Elements of 160 000 bytes, each more than a chunk: one element per
// chunk, its words past 128 KB included.
TEST(MarkingChunks_Tests, StructArraysKeepEveryElementAtChunkBoundaries) {
    constexpr size_t E = Chunk / sizeof(Elem);
    static_assert(E == 5461);
    const long died = kept_died.load();
    for (size_t n : {E - 1, E, E + 1, 4 * E + 7}) {
        const size_t before = collector::get_live_object_count();
        elems_through_cycles(n, before);
        EXPECT_EQ(settled_live_count(before), before) << n << " elements";
    }
    for (size_t n : {size_t(1), size_t(3)}) {
        const size_t before = collector::get_live_object_count();
        wide_through_cycles(n, before);
        EXPECT_EQ(settled_live_count(before), before) << n << " wide elements";
    }
    EXPECT_EQ(kept_died.load(), died) << "an object an element held was swept";
}

namespace {
    using Inner = dynamic_array<tracked_ptr<Target>>;

    // An outer array of 16-byte handles (8192 to a chunk) over three chunks
    // and a tail, inner arrays of more than a chunk at its chunk boundaries:
    // the items of several arrays on the stacks at once
    SGCL_NOINLINE void nested_through_cycles(size_t before) {
        constexpr size_t E = Chunk / sizeof(Inner);
        static_assert(E == 8192);
        constexpr size_t Outer = 3 * E + 5;
        constexpr size_t At[] = {0, E - 1, E, E + 1, 2 * E, 3 * E - 1, 3 * E, Outer - 1};
        constexpr size_t InnerE = Chunk / sizeof(tracked_ptr<Target>);
        dynamic_array<Inner> outer(Outer);
        ASSERT_EQ(header_capacity(outer.data()), Outer);
        size_t objects = 0;
        auto inner_size = [&](size_t j) { return j % 2 ? InnerE + 1 : 2 * InnerE + 3; };
        off_frame([&] {
            for (size_t j = 0; j < std::size(At); ++j) {
                Inner inner(inner_size(j));
                for (size_t i = 0; i < inner.size(); ++i) {
                    inner[i] = target(j * 100000 + i);
                }
                objects += inner.size() + 1;
                outer[At[j]] = std::move(inner);
            }
        });
        auto check = [&] {
            for (size_t j = 0; j < std::size(At); ++j) {
                auto& inner = outer[At[j]];
                if (inner.size() != inner_size(j)) {
                    return false;
                }
                for (size_t i = 0; i < inner.size(); ++i) {
                    if (!alive(inner[i], j * 100000 + i)) {
                        return false;
                    }
                }
            }
            return true;
        };
        cycles_checking(check);
        EXPECT_EQ(settled_live_count(before + objects + 1), before + objects + 1);
        EXPECT_TRUE(check());
        for (auto k : At) {
            for (auto& t : outer[k]) {
                t->keep = false;
            }
        }
    }
}

TEST(MarkingChunks_Tests, NestedLargeArraysKeepEveryElement) {
    const long died = kept_died.load();
    const size_t before = collector::get_live_object_count();
    nested_through_cycles(before);
    EXPECT_EQ(settled_live_count(before), before);
    EXPECT_EQ(kept_died.load(), died) << "an object an element held was swept";
}

// Writers move the elements of a 2 M-element array of pointers and a
// 600 K-element array of 24-byte elements while the cycles run, young and
// full, alone and with three helpers: swaps of two far slots (one may be in
// a chunk traced already, the other in one not yet), a move through a local
// held across a scan, replacements (the old object may die, the new one is
// unregistered in the cycle that sees it: the card of the array's start).
// Every object an element holds must stay alive. A writer owns the slots
// i with i % Writers == its number, so no two threads write one slot; it
// reads only its own slots. The cycles are counted (Cycles), the writers
// run until they are done; the deadline is a net, not the assertion.
namespace {
    constexpr long MutateN = 2'000'000;
    constexpr long MutateElems = 600'000;
    constexpr int Writers = 4;
    // The cycles: a multiple of four, the period of the young/full and
    // helpers pattern below. Fewer under a sanitizer (the deadline of
    // 120 s is a net, which the thread sanitizer's cycles ran out: 18 of
    // 48 in 245 s at load 50-90, 24 in 229 s at load 50, 40 of 48 in 174 s
    // alone, the probe of 2026-10-25; the address sanitizer's 48 passed
    // alone and not at load 40-90): 4 under the thread sanitizer, one
    // round of the pattern (64 s at the slowest rate seen, 16 s a cycle
    // beside two other sanitizer programs at load ~50), 12 under the
    // address sanitizer (27 s at load ~50; a cycle under it took 2.5 s
    // alone)
#if defined(SGCL_TSAN)
    constexpr int MutateCycles = 4;
#elif defined(SGCL_ASAN)
    constexpr int MutateCycles = 12;
#else
    constexpr int MutateCycles = 48;
#endif

    struct MutateResult {
        long bad = 0;        // a dead object read from an element during the run
        long dead = 0;       // after it
        long ops = 0;
        int cycles = 0;
    };

    SGCL_NOINLINE MutateResult mutate_during_marking() {
        MutateResult r;
        dynamic_array<tracked_ptr<Target>> arr(MutateN);
        dynamic_array<Elem> elems(MutateElems);
        off_frame([&] {
            for (long i = 0; i < MutateN; ++i) {
                arr[i] = target(i);
            }
            for (long i = 0; i < MutateElems; ++i) {
                elems[i].a = target(i);
                elems[i].b = target(i);
            }
        });
        std::atomic<bool> stop = {false};
        std::atomic<long> bad = {0}, ops = {0};
        auto ok = [](const tracked_ptr<Target>& p) {
            return !p || p->magic == Alive;
        };
        auto writer = [&](int t) {
            std::mt19937_64 rng(t * 7919 + 1);
            auto own = [&](long count) { return long(rng() % uint64_t(count / Writers)) * Writers + t; };
            long local_bad = 0, local_ops = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                for (int k = 0; k < 4096; ++k, ++local_ops) {
                    const long i = own(MutateN), j = own(MutateN);
                    switch (rng() % 4) {
                    case 0: {   // a swap through two locals
                        auto x = arr[i];
                        auto y = arr[j];
                        local_bad += !ok(x) + !ok(y);
                        arr[i] = y;
                        arr[j] = x;
                        break;
                    }
                    case 1: {   // j's object held by a local only, across a scan of other slots
                        auto x = arr[j];
                        arr[j] = arr[i];
                        arr[i] = nullptr;
                        for (int s = 0; s < 64; ++s) {
                            local_bad += !ok(arr[own(MutateN)]);
                        }
                        local_bad += !ok(x);
                        arr[i] = x;
                        break;
                    }
                    case 2: {   // a replacement: the old object may die
                        auto o = target(uint64_t(i));
                        if (arr[i]) {
                            arr[i]->keep = false;
                        }
                        arr[i] = std::move(o);
                        break;
                    }
                    default: {   // struct elements: a moved to a far element's b
                        const long a = own(MutateElems), b = own(MutateElems);
                        auto x = elems[a].a;
                        local_bad += !ok(x) + !ok(elems[b].b);
                        elems[a].a = elems[b].b;
                        elems[b].b = x;
                        break;
                    }
                    }
                }
            }
            bad.fetch_add(local_bad);
            ops.fetch_add(local_ops);
        };
        std::vector<std::thread> threads;
        for (int t = 0; t < Writers; ++t) {
            threads.emplace_back(writer, t);
        }
        // the cycles, driven by a thread of their own (a stepper's thread
        // must not wait for the collector otherwise)
        std::thread kick([&] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
            collector::stepper s;
            for (; r.cycles < MutateCycles && std::chrono::steady_clock::now() < deadline; ++r.cycles) {
                s.full(r.cycles % 2 == 0);
                s.helpers(r.cycles % 4 < 2 ? 0 : 3);
                s.finish_cycle();
            }
            s.helpers(0);
            s.full(true);
        });
        kick.join();
        stop.store(true);
        for (auto& t : threads) {
            t.join();
        }
        r.bad = bad.load();
        r.ops = ops.load();
        for (int c = 0; c < 3; ++c) {
            collector::force_collect(true);
        }
        for (long i = 0; i < MutateN; ++i) {
            r.dead += !ok(arr[i]);
        }
        for (long i = 0; i < MutateElems; ++i) {
            r.dead += !ok(elems[i].a) + !ok(elems[i].b);
        }
        for (auto& p : arr) {
            if (p) {
                p->keep = false;
            }
        }
        for (auto& e : elems) {
            if (e.a) {
                e.a->keep = false;
            }
            if (e.b) {
                e.b->keep = false;
            }
        }
        return r;
    }
}

TEST(MarkingChunks_Tests, ArraysMutatedDuringMarkingLoseNoReachableObject) {
    const long died = kept_died.load();
    const auto r = mutate_during_marking();
    EXPECT_EQ(r.cycles, MutateCycles) << "the net ran out first";
    EXPECT_EQ(r.bad, 0) << r.ops << " operations, " << r.cycles << " cycles";
    EXPECT_EQ(r.dead, 0);
    EXPECT_EQ(kept_died.load(), died) << "an object an element held was swept";
}
