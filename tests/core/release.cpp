//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The release of the pages a cycle emptied (collector.h: _check_release,
// _release_unused_pages, PageReleaser): the sweep takes the pages it
// emptied by more than half, a thread of its own gives them to the
// allocators' buffers and the heap while the next cycle runs (from
// config::release_thread_pages pages a cycle; fewer, the collector gives
// back at once), and a cycle reported to a waiting caller or to the
// stepper has them back first. The
// registration of the new pages (one task per thread's list) and the
// late registration on the pool are in the same cycle.
#include <tests/types.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace {
    // The serials of the Blocks, from one counter of the process: no two
    // objects of any test or any run (--gtest_repeat) share one. An oracle
    // that reads an object's serial back against the one it was made with
    // sees an object swept too early whose slot another Block of the same
    // type took, which the type's id, the same for every object of the
    // type, cannot (DESIGN 950, 960). A thread takes them in batches of
    // SerialBatch, one shared fetch_add a batch: one per object, on a line
    // eight threads share, cut LateRegistrationOnThePoolKeepsTheObjects'
    // allocation rate about ninefold, below the pages a late registration
    // needs to run on the pool
    std::atomic<std::uint64_t> next_serial = {1};
    constexpr std::uint64_t SerialBatch = 4096;
    constinit thread_local std::uint64_t serial_next = 0;   // this thread's batch: [serial_next, serial_end)
    constinit thread_local std::uint64_t serial_end = 0;

    std::uint64_t take_serial() noexcept {
        if (serial_next == serial_end) {
            serial_next = next_serial.fetch_add(SerialBatch, std::memory_order_relaxed);
            serial_end = serial_next + SerialBatch;
        }
        return serial_next++;
    }

    // A type of its own per test, so that its pages and its buffer are
    // the test's alone (1008 bytes, 1004 with the char[1000] before the
    // serial: 65 slots to a page of 64 KB either way)
    template<int N>
    struct Block {
        char bytes[992];
        int id = N;
        std::uint64_t serial = take_serial();
    };

    // `count` objects of T made and dropped in a frame of their own; the
    // address of every 64th kept in `inverted`, inverted (~address): the
    // stacks are scanned conservatively, and an address itself in a frame
    // would be a root
    template<class T>
    SGCL_NOINLINE void make_garbage(size_t count, std::vector<uintptr_t>& inverted) {
        tracked_ptr<T> keep;
        for (size_t i = 0; i < count; ++i) {
            keep = make_tracked<T>();
            if (i % 64 == 0) {
                inverted.push_back(~(uintptr_t)keep.get());
            }
        }
    }

    // Of the inverted addresses, the ones whose page is not given back:
    // T's and detached (taken for the heap, still in its table), or T's,
    // on no buffer's list and owned by no allocator (the collector's as it
    // was). A page given back is in the heap (no header in its table) or
    // another type's; one on a buffer's list waits there for T's
    // allocators (with its slots free, or a few objects a cycle registered
    // late); one owned is an allocator's
    template<class T>
    size_t held_of(const std::vector<uintptr_t>& inverted) {
        size_t held = 0;
        for (auto i : inverted) {
            auto page = detail::Heap::page_of_checked((const void*)~i);
            held += page != nullptr && page->metadata->type_info == typeid(T)
                && (!page->is_used || (!page->on_empty_list.load() && !page->owned.load()));
        }
        return held;
    }

    template<class T>
    size_t pages_of() {
        for (auto& t : collector::get_type_statistics()) {
            if (*t.type == typeid(T) && !t.buffers) {
                return t.pages;
            }
        }
        return 0;
    }
}

// The pages of a type emptied by a cycle are given back by the time a
// forced collection reports: in the heap, on the type's buffer or an
// allocator's; none left with the collector as it was (a stray word on a
// stack may keep an object or two: the scan is conservative)
TEST(Release_Tests, EmptiedPagesGivenBackWhenTheCollectionReports) {
    using T = Block<1>;
    std::vector<uintptr_t> inverted;
    make_garbage<T>(64 * 64, inverted);   // 64 pages of about 64 objects
    collector::clear_stack(SIZE_MAX);
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_LE(held_of<T>(inverted), 1u) << "of " << inverted.size();
    EXPECT_LE(pages_of<T>(), 8u);
}

// The same with a batch of the releaser's size (config::release_thread_pages
// pages and more: given back on its thread while the next cycle runs), and
// the reported cycle waits for it
TEST(Release_Tests, AReleasersBatchGivenBackWhenTheCollectionReports) {
    using T = Block<7>;
    std::vector<uintptr_t> inverted;
    make_garbage<T>((config::release_thread_pages + 64) * 64, inverted);
    collector::clear_stack(SIZE_MAX);
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_LE(held_of<T>(inverted), 1u) << "of " << inverted.size();
    EXPECT_LE(pages_of<T>(), 8u);
}

// Pages emptied by more than half go to the type's buffer, and the next
// allocations of the type take their slots before any new page: most of
// the objects made after the collection lie on the pages of the first
TEST(Release_Tests, PartlyEmptiedPagesComeBackToTheAllocators) {
    using T = Block<2>;
    constexpr size_t Count = 64 * 64;
    {
        sgcl::vector<tracked_ptr<T>> kept;   // one object in eight: every page emptied by more than half
        std::vector<std::uint64_t> kept_serials;
        std::vector<uintptr_t> first_pages;  // their pages, inverted (no roots on the stack)
        for (size_t i = 0; i < Count; ++i) {
            tracked_ptr<T> object = make_tracked<T>();
            if (i % 8 == 0) {
                kept.push_back(object);
                kept_serials.push_back(object->serial);
                first_pages.push_back(~((uintptr_t)object.get() & ~(uintptr_t)(config::page_size - 1)));
            }
        }
        std::sort(first_pages.begin(), first_pages.end());
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        collector::force_collect(true);
        // the slots the sweep freed, refilled: on the same pages
        sgcl::vector<tracked_ptr<T>> again;
        std::vector<std::uint64_t> again_serials;
        size_t reused = 0;
        for (size_t i = 0; i < Count / 2; ++i) {
            again.push_back(make_tracked<T>());
            again_serials.push_back(again.back()->serial);
            auto page = ~((uintptr_t)again.back().get() & ~(uintptr_t)(config::page_size - 1));
            reused += std::binary_search(first_pages.begin(), first_pages.end(), page);
        }
        EXPECT_GE(reused, Count / 2 * 3 / 4) << "of " << Count / 2 << " objects, on the freed slots of the first pages";
        for (size_t i = 0; i < kept.size(); ++i) {
            EXPECT_EQ(kept[i]->id, 2);
            EXPECT_EQ(kept[i]->serial, kept_serials[i]) << "kept object " << i << ": its slot was taken by another";
        }
        for (size_t i = 0; i < again.size(); ++i) {
            EXPECT_EQ(again[i]->id, 2);
            EXPECT_EQ(again[i]->serial, again_serials[i]) << "object " << i << " made again: its slot was taken by another";
        }
    }
    collector::force_collect(true);
}

// The stepper's `released`: the pages the cycle emptied are given back
// there, with the collector's thread alone and with helpers forced
TEST(Release_Tests, AtReleasedTheEmptiedPagesAreGivenBack) {
    using T = Block<3>;
    for (unsigned helpers : {0u, 2u}) {
        collector::stepper s;
        s.helpers(helpers);
        s.finish_cycle();
        std::vector<uintptr_t> inverted;
        make_garbage<T>(16 * 64, inverted);
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();   // the objects registered by this one
        s.finish_cycle();   // and swept by this one
        EXPECT_LE(held_of<T>(inverted), 1u) << "helpers " << helpers << ", of " << inverted.size();
        s.helpers(0);
    }
    collector::force_collect(true);
    EXPECT_LE(pages_of<T>(), 8u);
}

namespace {
    // A buffer larger than a page (a range of the heap, the allocator of
    // large objects), dropped; its address inverted, as make_garbage's
    SGCL_NOINLINE uintptr_t make_large_garbage() {
        sgcl::vector<char> large(200000);
        large[0] = 1;
        return ~(uintptr_t)large.data();
    }
}

// The buffers larger than a page (pages of their own, given back by
// range) too
TEST(Release_Tests, LargeBufferPagesBackInTheHeap) {
    std::vector<uintptr_t> addresses;
    for (int i = 0; i < 16; ++i) {
        addresses.push_back(make_large_garbage());
    }
    collector::clear_stack(SIZE_MAX);
    collector::force_collect(true);
    collector::force_collect(true);
    for (auto inverted : addresses) {
        auto address = ~inverted;
        auto page = detail::Heap::page_of_checked((const void*)address);
        EXPECT_TRUE(page == nullptr || page->metadata->pool_allocated || page->data != (address & ~(uintptr_t)(config::page_size - 1))) << "a dropped buffer's range is still its own";
    }
}

// Threads that start, allocate and end, many at once, while the
// collector cycles: their pages are registered by the tasks of the pool,
// one per thread's list, the threads that ended leave the list after; the
// objects they handed over stay alive and whole
TEST(Release_Tests, ShortLivedThreadsHandOverTheirObjects) {
    using T = Block<4>;
    constexpr int Threads = 48;
    sgcl::vector<tracked_ptr<T>> received;
    std::vector<std::uint64_t> received_serials;   // each one's serial as its thread handed it over
    std::mutex received_mutex;
    std::atomic<bool> stop = false;
    std::thread cycling([&] {
        while (!stop.load()) {
            collector::force_collect(false);
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    });
    for (int round = 0; round < 4; ++round) {
        std::vector<std::thread> threads;
        for (int t = 0; t < Threads; ++t) {
            threads.emplace_back([&received, &received_serials, &received_mutex] {
                tracked_ptr<T> keep;
                for (int i = 0; i < 300; ++i) {
                    keep = make_tracked<T>();   // garbage, pages of their own
                }
                std::lock_guard<std::mutex> lock(received_mutex);
                received.push_back(keep);
                received_serials.push_back(keep->serial);
            });
        }
        for (auto& t : threads) {
            t.join();
        }
    }
    stop = true;
    cycling.join();
    collector::force_collect(true);
    ASSERT_EQ(received.size(), size_t(4 * Threads));
    ASSERT_EQ(received_serials.size(), received.size());
    for (size_t i = 0; i < received.size(); ++i) {
        EXPECT_EQ(received[i]->id, 4);
        EXPECT_EQ(received[i]->serial, received_serials[i]) << "object " << i << ": its slot was taken by another";
    }
}

// Objects released after the registration of their cycle (the late
// registration, on the pool when the pages are many: a forced cycle's
// worth of pages from several threads) are traced, never swept
TEST(Release_Tests, LateRegistrationOnThePoolKeepsTheObjects) {
    using T = Block<5>;
    constexpr int Threads = 8;
    std::atomic<bool> stop = false;
    std::atomic<long> wrong = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < Threads; ++t) {
        threads.emplace_back([&] {
            sgcl::vector<tracked_ptr<T>> mine;
            std::vector<std::uint64_t> serials;   // each one's serial as it was made
            while (!stop.load(std::memory_order_relaxed)) {
                mine.push_back(make_tracked<T>());
                serials.push_back(mine.back()->serial);
                if (mine.size() == 2000) {
                    for (size_t i = 0; i < mine.size(); ++i) {
                        if (mine[i]->id != 5 || mine[i]->serial != serials[i]) {
                            wrong.fetch_add(1);
                        }
                    }
                    mine.clear();
                    serials.clear();
                }
            }
        });
    }
    for (int i = 0; i < 20; ++i) {
        collector::force_collect(true);
    }
    stop = true;
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(wrong.load(), 0);
}

// A page carried while on its type's buffer (the sweep freed more of its
// slots there), found entirely free in the buffer by the release of its
// type's next pages and detached at once (a batch under
// config::release_thread_pages, given back inline: the second round of
// _hand_over; a reported cycle's _release_now likewise): its header went
// back to the slab at the next release before the carried list looked at
// it again, which read and wrote the header after it was given back (the
// address sanitizer reports it: the slab poisons the headers it gets back)
TEST(Release_Tests, ACarriedPageDetachedFromItsBufferIsDroppedBeforeItsHeader) {
    using T = Block<6>;
    constexpr size_t Count = 64 * 64;
    {
        sgcl::vector<tracked_ptr<T>> kept_a;   // one in eight: their pages to the buffer
        sgcl::vector<tracked_ptr<T>> kept_b;   // all: their pages emptied whole later, in the same cycle
        for (size_t i = 0; i < Count; ++i) {
            tracked_ptr<T> object = make_tracked<T>();
            if (i % 8 == 0) {
                kept_a.push_back(object);
            }
        }
        for (size_t i = 0; i < Count; ++i) {
            kept_b.push_back(make_tracked<T>());
        }
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);   // the pages of a, seven in eight free, to the buffer
        collector::force_collect(true);
        kept_a.clear();
        kept_b.clear();
        kept_a.shrink_to_fit();
        kept_b.shrink_to_fit();
    }
    collector::clear_stack(SIZE_MAX);
    // the buffer's pages swept while on the list (carried), found entirely
    // free by the release of b's pages and detached by this reported
    // cycle; the cycles after look at the carried list again
    collector::force_collect(true);
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_LE(pages_of<T>(), 8u);
}

// DESIGN 602: the page a thread allocates from when it ends is let go with
// the slots it never handed out still free in its bitmap. The release
// asks for more than half of a page's slots unused, and counted only the
// slots the sweeps freed: a thread that made one object of a small type
// and ended let go of a page with all its other slots never issued, its
// one object died, and the page stayed the collector's for good (in use,
// never on a buffer, never in the heap): 64 KB per such thread (an HTTP
// server's fuzz harness, a writer thread per input: 4 GB at ~31 000
// inputs). The free slots of the bitmap are counted at the let-go now
// (page.h: unissued).
namespace {
    // Small objects, thousands to a page: the page a thread ends on is
    // nearly all unissued slots. A type per test, as Block's
    template<int N>
    struct Small {
        int64_t value = N;
    };

    // A thread that makes `garbage` objects of T and ends; each dies with
    // it. The thread ends before this returns (joined)
    template<class T>
    SGCL_NOINLINE void thread_making(int garbage) {
        std::thread([garbage] {
            for (int i = 0; i < garbage; ++i) {
                tracked_ptr<T> p = make_tracked<T>();
                p->value = i;
            }
        }).join();
    }

    size_t managed_in_use() {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        collector::force_collect(true);
        return collector::get_statistics().live_bytes;
    }
}

// Threads that each make one object and end: after the collections the
// pages in use are back where they were. Before the fix every thread left
// its page in use: 64 threads, 64 pages (4 194 304 bytes more in use
// with config::page_size 64 KB, printed by the old code); now the pages
// in use come back to the base exactly
TEST(Release_Tests, AnEndedThreadsPageIsGivenBack) {
    using T = Small<1>;
    constexpr int Threads = 64;
    for (int i = 0; i < 4; ++i) {   // the type's first pages and the threads' first costs
        thread_making<T>(1);
    }
    const auto base = managed_in_use();
    for (int i = 0; i < Threads; ++i) {
        thread_making<T>(1);
    }
    const auto after = managed_in_use();
    // a few pages of slack: other pools' pages a collection leaves in a
    // buffer (the collector's own allocations, a stray word on a stack)
    EXPECT_LE(after, base + 4 * config::page_size) << "base " << base << ", after " << Threads << " threads " << after << " (one page a thread: "
                                                 << Threads * config::page_size << ")";
}

// The same pages serve the next threads: a thread that ends, a reported
// collection (its object swept, its page and the pages its page cache
// still held back in the heap before the call returns), the next thread.
// Each thread starts from the heap the one before it left, so neither
// the pages in use nor the committed memory grow with the threads; the
// committed memory moves by whole chunks (config::chunk_size), and one
// chunk is the slack for another pool's page the heap commits meanwhile.
// The end state is waited for by the collection itself, not by time: a
// round of threads with no collection between them had each thread take
// its cache's pages from the heap before any cycle gave a dead thread's
// back, so how much a round committed depended on when the collector
// happened to run (a failure under shuffle and load, 2026-10-17). Before
// the fix every thread left its page in use (printed by the old code:
// in use 524 288 -> 13 107 200 bytes, 192 pages more; committed
// 2 097 152 -> 14 680 064, six chunks more)
TEST(Release_Tests, NewThreadsTakeThePagesEndedThreadsLetGo) {
    using T = Small<2>;
    constexpr int Threads = 192;
    for (int i = 0; i < 8; ++i) {   // the type's first pages and the threads' first costs
        thread_making<T>(1);
        collector::force_collect(true);
    }
    const auto in_use = managed_in_use();
    const auto committed = collector::get_statistics().committed_bytes;
    for (int i = 0; i < Threads; ++i) {
        thread_making<T>(1);
        collector::force_collect(true);
    }
    const auto in_use_after = managed_in_use();
    const auto committed_after = collector::get_statistics().committed_bytes;
    EXPECT_LE(in_use_after, in_use + 4 * config::page_size) << in_use << " -> " << in_use_after << " after " << Threads << " threads";
    EXPECT_LE(committed_after, committed + config::chunk_size) << committed << " -> " << committed_after << " after " << Threads << " threads";
}

// A thread that ends while objects it made live on: its page reaches the
// type's buffer (one of its objects died, so a sweep looks at the page)
// and the next threads allocate on it, not on pages of their own; the
// objects that live on keep their slots and values (no slot of theirs is
// handed out again)
TEST(Release_Tests, AnEndedThreadsLiveObjectsKeepTheirSlots) {
    using T = Small<3>;
    constexpr int Threads = 32;
    constexpr int Kept = 200;   // per thread: a page's 8192 slots hold every thread's
    sgcl::vector<tracked_ptr<T>> kept;
    std::mutex kept_mutex;
    for (int t = 0; t < Threads; ++t) {
        std::thread([&kept, &kept_mutex, t] {
            sgcl::vector<tracked_ptr<T>> mine;
            for (int i = 0; i < Kept; ++i) {
                mine.push_back(make_tracked<T>());
                mine.back()->value = int64_t(t) * Kept + i;
            }
            tracked_ptr<T> garbage = make_tracked<T>();   // dies: the sweep looks at the page
            garbage->value = -1;
            std::lock_guard<std::mutex> lock(kept_mutex);
            for (auto& m : mine) {
                kept.push_back(m);
            }
        }).join();
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        collector::force_collect(true);
    }
    // not one page a thread (32 on the old code): a page goes back to the
    // buffer while more than half of its slots are unused, so the threads
    // share a page until half of it is used (a thread's 201 slots each),
    // then the next: 32 x 201 slots over half pages of 4096 (8192 slots a
    // page of T on arm64) is 2 pages, and 2 is what this code prints
    const size_t per_page = detail::Heap::page_of_checked(kept[0].get())->object_count;
    const size_t half_pages = (size_t(Threads) * (Kept + 1) + per_page / 2 - 1) / (per_page / 2);
    EXPECT_LE(pages_of<T>(), half_pages) << "of " << Threads << " threads, " << per_page << " objects a page";
    // more objects of T on other threads: the free slots of those pages
    // first; none of them is a slot of a kept object
    std::vector<uintptr_t> kept_addresses;
    for (auto& k : kept) {
        kept_addresses.push_back((uintptr_t)k.get());
    }
    std::sort(kept_addresses.begin(), kept_addresses.end());
    std::atomic<int> reissued = 0;
    std::vector<std::thread> fillers;
    for (int t = 0; t < 4; ++t) {
        fillers.emplace_back([&kept_addresses, &reissued] {
            sgcl::vector<tracked_ptr<T>> mine;
            for (int i = 0; i < 4000; ++i) {
                mine.push_back(make_tracked<T>());
                mine.back()->value = -2;
                reissued += std::binary_search(kept_addresses.begin(), kept_addresses.end(), (uintptr_t)mine.back().get());
            }
        });
    }
    for (auto& f : fillers) {
        f.join();
    }
    EXPECT_EQ(reissued.load(), 0);
    ASSERT_EQ(kept.size(), size_t(Threads * Kept));
    for (size_t i = 0; i < kept.size(); ++i) {
        EXPECT_EQ(kept[i]->value, int64_t(i)) << "kept object " << i;
    }
}

// Threads that end while the collector cycles on (a sweep, the release of
// the pages, the registration of the threads' lists running beside the
// let-go of their pages, ThreadSanitizer's case): the objects they hand
// over stay whole, and the pages they let go come back. Measured on the
// pages of T alone, by their objects' addresses (held_of): a page let go
// while its kept object lived goes to T's buffer and stays there, free,
// for T's allocators, where one whose objects had all died goes to the
// heap; which of the two depends on when the cycling thread's cycles fell,
// so the process's pages in use did too (up to 44 pages of T on its
// buffer, alone; 17.7 MB against a bound of 14.1 MB in a repeat run,
// 2026-10-17). Given back is in the heap, on T's buffer or an allocator's;
// held is a page of T left loose, which only the defect makes
TEST(Release_Tests, ThreadsEndWhileTheCollectorCycles) {
    using T = Small<4>;
    constexpr int Threads = 16;
    constexpr int Rounds = 8;
    sgcl::vector<tracked_ptr<T>> received;
    std::vector<uintptr_t> inverted;   // every object's address, inverted (no roots on the stack)
    std::mutex received_mutex;
    std::atomic<bool> stop = false;
    std::thread cycling([&] {
        while (!stop.load()) {
            collector::force_collect(false);
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    });
    for (int round = 0; round < Rounds; ++round) {
        std::vector<std::thread> threads;
        for (int t = 0; t < Threads; ++t) {
            threads.emplace_back([&received, &inverted, &received_mutex, round, t] {
                tracked_ptr<T> keep = make_tracked<T>();
                keep->value = int64_t(round) * Threads + t;
                uintptr_t made[4] = {~(uintptr_t)keep.get()};
                for (int i = 0; i < 3; ++i) {
                    tracked_ptr<T> garbage = make_tracked<T>();
                    garbage->value = -1;
                    made[i + 1] = ~(uintptr_t)garbage.get();
                }
                std::lock_guard<std::mutex> lock(received_mutex);
                received.push_back(keep);
                inverted.insert(inverted.end(), made, made + 4);
            });
        }
        for (auto& t : threads) {
            t.join();
        }
    }
    stop = true;
    cycling.join();
    ASSERT_EQ(received.size(), size_t(Rounds * Threads));
    std::vector<int64_t> values;
    for (auto& r : received) {
        values.push_back(r->value);
    }
    std::sort(values.begin(), values.end());
    for (size_t i = 0; i < values.size(); ++i) {
        EXPECT_EQ(values[i], int64_t(i));
    }
    received.clear();
    received.shrink_to_fit();
    // every object of T dead, the reported collections over (their
    // releases done before they return): no page of T held, but one a
    // stray word on a stack may keep with its object (the scan is
    // conservative); before the fix every page of T was held: 512 of the
    // 512 objects on a held page (printed by the old code)
    collector::clear_stack(SIZE_MAX);
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_LE(held_of<T>(inverted), 1u) << "of " << inverted.size() << " objects of " << Rounds * Threads << " threads";
}
