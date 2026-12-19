//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The collector's diagnostics: live objects by type, the phases of a cycle.
#include <tests/types.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header
#include <tests/common/type_name.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <thread>
#include <vector>

namespace {
    struct Apple { long weight = 1; };
    struct Pear { long a = 1, b = 2, c = 3; };

    template<class T>
    const collector::type_statistics* find(const std::vector<collector::type_statistics>& stats, bool buffers = false) {
        for (auto& s : stats) {
            if (*s.type == typeid(T) && s.buffers == buffers) {
                return &s;
            }
        }
        return nullptr;
    }
}

TEST(Statistics_Tests, LiveObjectsByType) {
    sgcl::vector<tracked_ptr<Apple>> apples;
    sgcl::vector<tracked_ptr<Pear>> pears;
    for (int i = 0; i < 100; ++i) {
        apples.push_back(make_tracked<Apple>());
    }
    for (int i = 0; i < 7; ++i) {
        pears.push_back(make_tracked<Pear>());
    }
    auto stats = collector::get_type_statistics();
    auto apple = find<Apple>(stats);
    auto pear = find<Pear>(stats);
    ASSERT_TRUE(apple);
    ASSERT_TRUE(pear);
    EXPECT_EQ(apple->live_objects, 100u);
    EXPECT_EQ(pear->live_objects, 7u);
    EXPECT_GE(apple->object_size, sizeof(Apple));
    EXPECT_EQ(apple->live_bytes, 100 * apple->object_size);
    EXPECT_GE(apple->pages, 1u);
    EXPECT_FALSE(apple->buffers);
    // sorted by bytes
    for (size_t i = 1; i < stats.size(); ++i) {
        EXPECT_GE(stats[i - 1].live_bytes, stats[i].live_bytes);
    }
    apples.clear();
    stats = collector::get_type_statistics();
    apple = find<Apple>(stats);
    EXPECT_TRUE(!apple || apple->live_objects == 0u);
    EXPECT_EQ(find<Pear>(stats)->live_objects, 7u);
}

TEST(Statistics_Tests, BuffersByElementType) {
    sgcl::vector<tracked_ptr<Apple>> pointers(10);
    sgcl::vector<Pear> pears(1000);       // a buffer past a page: a range of pages
    auto stats = collector::get_type_statistics();
    auto buffer = find<tracked_ptr<Apple>[]>(stats, true);   // a buffer's type is the array type
    ASSERT_TRUE(buffer);
    EXPECT_EQ(buffer->live_objects, 1u);
    EXPECT_EQ(buffer->object_size, sizeof(tracked_ptr<Apple>));
    EXPECT_GE(buffer->live_bytes, 10 * sizeof(tracked_ptr<Apple>));
    EXPECT_EQ(buffer->pages, 0u);
    auto big = find<Pear[]>(stats, true);
    ASSERT_TRUE(big);
    EXPECT_EQ(big->live_objects, 1u);
    EXPECT_GE(big->live_bytes, 1000 * sizeof(Pear));
}

// One row per type, whichever image made its objects (DESIGN 589): a long
// string's buffer (StringByte[]) made by the library's code
// (StringMaker::make_unfilled past the largest slot: _unfilled_large) and
// one made by the program's inline code (string_data.h: make_buffer). In
// the shared build each carries its image's typeinfo of the hidden type;
// the statistics grouped them by its address and gave two rows (one per
// image), now one with both counted. One image in the static build.
TEST(Statistics_Tests, ATypeBothImagesMakeIsOneRow) {
    char* chars = nullptr;
    unique_ptr<void> library_made = detail::StringMaker::make_unfilled<char>(200000, chars);
    sgcl::string program_made(std::string(200000, 'z'));
    auto stats = collector::get_type_statistics();
    size_t rows = 0;
    size_t live = 0;
    for (auto& s : stats) {
        if (s.buffers && is_type(s.type, typeid(detail::StringByte[]))) {
            ++rows;
            live += s.live_objects;
        }
    }
    RecordProperty("type_rows", int(stats.size()));
    EXPECT_GE(live, 2u) << "the two buffers are not both counted: the case is not reached";
    EXPECT_EQ(rows, 1u) << "a row per image";
    EXPECT_EQ(program_made.size(), 200000u);
    EXPECT_NE(library_made, nullptr);
}

TEST(Statistics_Tests, ThePhasesOfTheLastCycle) {
    collector::force_collect(true);
    auto s = collector::get_statistics();
    double total = 0;
    for (int i = 0; i < 8; ++i) {
        EXPECT_GE(s.phases_ms[i], 0.0);
        total += s.phases_ms[i];
    }
    EXPECT_LE(total, s.last_cycle_ms + 1.0);   // the phases add up to the cycle, give or take the clock
    EXPECT_STREQ(collector::phase_names[3], "marking");
}

namespace {
    // The budget is a rung of the ladder, min(helpers_max, start << k), or
    // 0 while the helpers are off (collector.h: HelperBudget)
    bool is_rung(unsigned budget, unsigned max) {
        auto start = std::max(1u, std::min(max, config::helpers_budget_start));
        for (unsigned k = 0; k < 16; ++k) {
            if (budget == std::min(max, start << k)) {
                return true;
            }
        }
        return false;
    }

    // Two reads alike: none of them straddled the store of a cycle's
    // statistics, whose fields are relaxed loads one after another
    collector::statistics settled_statistics() {
        auto s = collector::get_statistics();
        for (int i = 0; i < 1000; ++i) {
            auto again = collector::get_statistics();
            if (again.cycles == s.cycles && again.last_cycle_ms == s.last_cycle_ms && again.cpu_seconds == s.cpu_seconds
                && again.last_cycle_cpu_ms == s.last_cycle_cpu_ms && again.helpers_budget == s.helpers_budget
                && again.helpers_enabled == s.helpers_enabled) {
                break;
            }
            s = again;
        }
        return s;
    }

    SGCL_NOINLINE void make_garbage(int objects) {
        tracked_ptr<Pear> keep;
        for (int i = 0; i < objects; ++i) {
            keep = make_tracked<Pear>();
        }
    }
}

// cpu_seconds adds every cycle's CPU up: it never goes back, and a forced
// collection with garbage to sweep adds to it; the last cycle's CPU is
// more than nothing, less than the total, and no more than its wall time
// on every thread the collector has (its own and the helpers), give or
// take the clocks
TEST(Statistics_Tests, TheCpuTimeOfTheCollectorsThreads) {
    auto first = settled_statistics();
    EXPECT_GE(first.cpu_seconds, 0.0);
    double last = first.cpu_seconds;
    for (int round = 0; round < 5; ++round) {
        make_garbage(20000);
        collector::force_collect(true);
        auto s = settled_statistics();
        EXPECT_GE(s.cpu_seconds, last) << "round " << round;
#if defined(_WIN32)
        EXPECT_GE(s.last_cycle_cpu_ms, 0.0) << "round " << round;   // the thread's time counted at the scheduler's ticks
#else
        EXPECT_GT(s.last_cycle_cpu_ms, 0.0) << "round " << round;
#endif
        EXPECT_LE(s.last_cycle_cpu_ms, s.cpu_seconds * 1000 + 1e-6) << "round " << round;
        EXPECT_LE(s.last_cycle_cpu_ms, (s.last_cycle_ms + 1.0) * (s.helpers_max + 1)) << "round " << round;
        last = s.cpu_seconds;
    }
    EXPECT_GT(last, first.cpu_seconds);
}

// helpers_max is the ceiling of the helpers (config::sweep_threads_max, or
// the hardware threads less one); helpers_budget a rung of the budget's
// ladder while they are on, 0 while they are off
TEST(Statistics_Tests, TheHelpersBudgetAndCeiling) {
    collector::force_collect(true);
    auto s = settled_statistics();
    EXPECT_EQ(s.helpers_max, detail::HelperBudget::default_ceiling());
    EXPECT_GE(s.helpers_max, 1u);
    EXPECT_LE(s.helpers_max, detail::HelperBudget::MaxCeiling);
    EXPECT_EQ(s.helpers_budget != 0, s.helpers_enabled);
    EXPECT_LE(s.helpers_budget, s.helpers_max);
    if (s.helpers_enabled) {
        EXPECT_TRUE(is_rung(s.helpers_budget, s.helpers_max)) << s.helpers_budget;
    }
}

// collector::statistics, registered_threads and stack_bytes (DESIGN 1161):
// of the last cycle's stack scan. Threads that made a tracked_ptr and wait
// are counted by the cycle after, and the bytes their stacks hold (one of
// them a frame of 256 KB, written in full, so that its pages are touched)
// are read; once they have ended, the next cycle counts neither. A thread
// that never made a tracked_ptr is not registered and not counted. Counts
// relative to the start: other threads of the program may come and go
namespace {
    constexpr size_t DeepFrame = 256 * 1024;

    SGCL_NOINLINE void hold_deep_frame(std::atomic<int>& ready, std::atomic<bool>& go) {
        volatile char frame[DeepFrame];
        for (size_t i = 0; i < DeepFrame; i += 64) {
            frame[i] = char(i);
        }
        ready.fetch_add(1);
        while (!go.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        (void)frame[DeepFrame - 1];
    }
}

TEST(Statistics_Tests, TheThreadsAndTheStackBytesOfTheLastScan) {
    collector::force_collect(true);
    auto before = settled_statistics();
    constexpr int Threads = 8;
    std::atomic<int> ready = 0;
    std::atomic<bool> go = false;
    std::vector<std::thread> threads;
    for (int i = 0; i < Threads; ++i) {
        threads.emplace_back([&, i] {
            tracked_ptr<Pear> p = make_tracked<Pear>();   // registers the thread
            if (i == 0) {
                hold_deep_frame(ready, go);
            } else {
                ready.fetch_add(1);
                while (!go.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        });
    }
    std::thread unregistered([&] {   // never makes a tracked_ptr
        ready.fetch_add(1);
        while (!go.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    while (ready.load() < Threads + 1) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    collector::force_collect(true);
    auto during = settled_statistics();
    go = true;
    for (auto& t : threads) {
        t.join();
    }
    unregistered.join();
    collector::force_collect(true);
    auto after = settled_statistics();
    EXPECT_GE(during.registered_threads, before.registered_threads + Threads);
    EXPECT_LE(after.registered_threads + Threads, during.registered_threads);
    EXPECT_GE(during.registered_threads, 1u);
    EXPECT_GE(during.stack_bytes, before.stack_bytes + DeepFrame);
    EXPECT_GE(during.stack_bytes, after.stack_bytes + DeepFrame);
}

// collector::statistics, kept_bytes and returned_bytes (DESIGN 1161): a
// managed buffer of 160 MB (reserved, its pages never touched) takes 80
// chunks or more; dropped, its chunks are free: kept committed for
// heap_trim_idle_cycles cycles, then given back, all but
// heap_free_chunk_reserve of them. What the first collection leaves is
// kept or returned already (one idle cycle elsewhere than on Apple's
// systems); after the idle cycles at least the buffer's whole chunks less
// the reserve went back, and what is kept is whole chunks within the
// reserve
TEST(Statistics_Tests, TheChunksKeptAndGivenBack) {
    constexpr size_t Buffer = size_t(160) << 20;
    constexpr size_t Chunk = config::chunk_size;
    collector::force_collect(true);
    auto before = settled_statistics();
    off_frame([&] {
        sgcl::vector<char> room;
        room.reserve(Buffer);
        ASSERT_GE(room.capacity(), Buffer);
    });
    collector::clear_stack();
    collector::force_collect(true);
    auto freed = settled_statistics();
    const size_t whole = Buffer / Chunk - 1;   // the chunks the buffer covers whole, at least
    EXPECT_GE(freed.kept_bytes + (freed.returned_bytes - before.returned_bytes), whole * Chunk);
    for (unsigned i = 0; i <= config::heap_trim_idle_cycles + 1; ++i) {
        collector::force_collect(true);
    }
    auto after = settled_statistics();
    EXPECT_GE(after.returned_bytes - before.returned_bytes, (whole - config::heap_free_chunk_reserve) * Chunk);
    EXPECT_LE(after.kept_bytes, config::heap_free_chunk_reserve * Chunk);
    EXPECT_EQ(after.kept_bytes % Chunk, 0u);
    EXPECT_EQ(after.returned_bytes % Chunk, 0u);
    EXPECT_LE(after.kept_bytes, after.committed_bytes);
}

// collector::type_statistics, unique_objects (DESIGN 1161): of a type's
// live objects, the ones a unique_ptr owns, counted on the request: 30
// owned, 70 shared, then 10 of the owned released to tracked_ptrs and 5
// deleted
namespace {
    struct Quince { long a = 1; };
}

TEST(Statistics_Tests, TheObjectsAUniquePtrOwnsByType) {
    std::vector<sgcl::unique_ptr<Quince>> owned;   // a unique_ptr lives anywhere
    sgcl::vector<tracked_ptr<Quince>> shared;
    off_frame([&] {   // no word of the objects left in this frame
        for (int i = 0; i < 30; ++i) {
            owned.push_back(make_tracked<Quince>());
        }
        for (int i = 0; i < 70; ++i) {
            shared.push_back(make_tracked<Quince>());
        }
    });
    auto stats = collector::get_type_statistics();
    auto row = find<Quince>(stats);
    ASSERT_TRUE(row);
    EXPECT_EQ(row->live_objects, 100u);
    EXPECT_EQ(row->unique_objects, 30u);
    off_frame([&] {
        for (int i = 0; i < 10; ++i) {
            shared.push_back(std::move(owned.back()));
            owned.pop_back();
        }
        owned.resize(15);   // five deleted
    });
    collector::clear_stack();
    stats = collector::get_type_statistics();
    row = find<Quince>(stats);
    ASSERT_TRUE(row);
    EXPECT_EQ(row->live_objects, 95u);
    EXPECT_EQ(row->unique_objects, 15u);
    for (auto& s : stats) {
        EXPECT_LE(s.unique_objects, s.live_objects);
    }
}

// collector::get_statistics (DESIGN 1161): the library writes no more of
// the struct than the size the caller's header gave it, so that a program
// built against an older header, whose struct ends earlier, gets its
// fields and nothing past them. The entry given the size of the struct
// before the counts of DESIGN 1161 (it ended at helpers_max) fills that
// prefix and leaves the bytes after it as they were
namespace sgcl::inline v1::detail {
    struct StatisticsAccess {
        static void call(void* out, size_t bytes) {
            collector::_statistics(out, bytes);
        }
    };
}

TEST(Statistics_Tests, TheEntryWritesNoMoreThanTheCallersSize) {
    collector::force_collect(true);
    constexpr size_t Old = offsetof(collector::statistics, root_cells);
    static_assert(Old == 152, "the struct before DESIGN 1161 ended at 152 bytes");
    alignas(collector::statistics) unsigned char buffer[sizeof(collector::statistics) + 64];
    std::memset(buffer, 0xA5, sizeof buffer);
    detail::StatisticsAccess::call(buffer, Old);
    for (size_t i = Old; i < sizeof buffer; ++i) {
        ASSERT_EQ(buffer[i], 0xA5) << "byte " << i;
    }
    collector::statistics s;
    std::memcpy(&s, buffer, Old);
    EXPECT_GE(s.cycles, 1u);
    EXPECT_GE(s.helpers_max, 1u);
    std::memset(buffer, 0xA5, sizeof buffer);
    detail::StatisticsAccess::call(buffer, sizeof(collector::statistics));
    for (size_t i = sizeof(collector::statistics); i < sizeof buffer; ++i) {
        ASSERT_EQ(buffer[i], 0xA5) << "byte " << i;
    }
}

// collector::statistics, root_cells (DESIGN 1161): the cells of root_ptrs,
// and of box_ptrs outside managed memory, in use after the last cycle's
// sweep. 1000 root_ptrs (two of them null: a cell all the same) and 10
// box_ptrs in std::vectors are 1010 cells more; a copy of a root_ptr is a
// cell of its own; given back (the holders destroyed), on this thread or
// another, the count is back where it started. The blocks fill at
// CellBlock::Slots cells (16 on Apple's 128-byte line, 8 elsewhere): the
// counts pass a block's edge many times
TEST(Statistics_Tests, TheRootCellsInUse) {
    collector::force_collect(true);
    auto before = settled_statistics();
    std::vector<root_ptr<Pear>> roots;
    std::vector<box_ptr<Pear>> boxes;
    off_frame([&] {
        auto pear = make_tracked<Pear>();
        tracked_ptr<Pear> shared = std::move(pear);
        for (int i = 0; i < 998; ++i) {
            roots.emplace_back(shared);
        }
        roots.emplace_back();
        roots.emplace_back(nullptr);
        for (int i = 0; i < 10; ++i) {
            boxes.emplace_back(shared);
        }
    });
    collector::force_collect(true);
    auto during = settled_statistics();
    EXPECT_EQ(during.root_cells, before.root_cells + 1010);
    std::vector<root_ptr<Pear>> copies(roots.begin(), roots.begin() + 5);   // a cell each
    collector::force_collect(true);
    EXPECT_EQ(settled_statistics().root_cells, before.root_cells + 1015);
    copies.clear();
    std::thread([&] { roots.clear(); }).join();   // given back on another thread
    boxes.clear();
    collector::force_collect(true);
    EXPECT_EQ(settled_statistics().root_cells, before.root_cells);
}

// collector::statistics, weak_cells (DESIGN 1161): the cells of weak_ptrs in
// use after the last cycle's sweep. 1000 weak_ptrs made from a strong
// pointer are 1000 cells more; copies share their cell; a cell whose
// object died (cleared) counts while a weak_ptr holds it; dropped, the
// cells are swept and the count is back where it started
TEST(Statistics_Tests, TheWeakCellsInUse) {
    collector::force_collect(true);
    auto before = settled_statistics();
    sgcl::vector<tracked_ptr<Pear>> targets;
    sgcl::vector<weak_ptr<Pear>> weaks;
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            targets.push_back(make_tracked<Pear>());
            weaks.push_back(weak_ptr<Pear>(targets.back()));
        }
        for (int i = 0; i < 10; ++i) {
            weaks.push_back(weaks[size_t(i)]);   // a copy shares the cell
        }
    });
    collector::force_collect(true);
    EXPECT_EQ(settled_statistics().weak_cells, before.weak_cells + 1000);
    off_frame([&] { targets.clear(); });   // the cells cleared, still held
    collector::clear_stack();
    collector::force_collect(true);
    EXPECT_EQ(settled_statistics().weak_cells, before.weak_cells + 1000);
    off_frame([&] { EXPECT_TRUE(weaks[0].expired()); });
    off_frame([&] { weaks.clear(); });
    collector::clear_stack();
    collector::force_collect(true);
    EXPECT_EQ(settled_statistics().weak_cells, before.weak_cells);
}

// The limit of the count (a cell on a page of cells first used during a
// cycle is counted from the next): EngineCases_Tests.
// AWeakCellOnAPageFirstUsedDuringACycleIsCountedFromTheNext, in a process of
// its own (tests/core/engine/engine_cases.cpp, weak_page_after_registration)
