//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The per-type buffers of emptied pages (object_pool_allocator_base.cpp:
// _next_page, _free): a refill reads the type's buffer before the lock of
// every buffer and takes the lock only when the buffer holds a page, the pop
// under the lock as before (DESIGN 1645). What may not happen: a page taken
// by two threads (two allocators handing out its slots) or a buffered page
// lost to the allocators while the releaser rebuilds the buffer. The
// many-thread scenario RULES 7 asks of a changed concurrent algorithm: more
// threads than the machine has cores, eight types at once, the collector
// freeing their objects and giving their pages to the buffers meanwhile.
#include <tests/types.h>

#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/page.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

namespace {
    using sgcl::detail::Page;

    // A record of K words of data after its stamp: eight types of eight
    // sizes, each a pool of its own; no pointer word, so the collector's
    // marking reads none of them
    template<int K>
    struct Rec {
        uint64_t stamp;
        uint64_t check;
        uint64_t pad[K];
    };

    // The objects one thread keeps of one type: a ring whose slots are
    // replaced in an order that leaves the dropped objects spread over the
    // pages, so that the sweep empties pages by parts and the releaser gives
    // them to the type's buffer; what each slot must read in a plain array
    template<int K>
    struct Ring {
        static constexpr size_t Size = 512;
        sgcl::vector<tracked_ptr<Rec<K>>> live;
        std::vector<uint64_t> expected;

        Ring()
        : live(Size)
        , expected(Size, 0) {
        }

        void replace(size_t slot, uint64_t stamp) {
            auto r = make_tracked<Rec<K>>();
            r->stamp = stamp;
            r->check = ~stamp;
            live[slot] = std::move(r);
            expected[slot] = stamp;
        }

        // the slots whose object reads another stamp than the one this
        // thread wrote: another allocator handed out the same slot
        size_t damaged() const {
            size_t n = 0;
            for (size_t i = 0; i < Size; ++i) {
                if (live[i] && (live[i]->stamp != expected[i] || live[i]->check != ~expected[i])) {
                    ++n;
                }
            }
            return n;
        }
    };

#if defined(SGCL_TSAN) || defined(SGCL_ASAN)
    constexpr size_t Steps = 200'000;   // per thread, under a sanitizer
#else
    constexpr size_t Steps = 2'000'000;
#endif
}

// Every thread replaces objects of eight types in turn, a slot a step chosen
// by a stride that walks the ring out of order, and reads every slot of its
// rings back every 64 K steps and at its end: a page taken twice, by two
// threads at once, shows as a slot overwritten by the other thread. The
// collector frees the dropped objects meanwhile and the releaser gives their
// pages to the buffers, from which the threads refill: how often a sampler
// saw a type's buffer hold a page is printed, as information (when the
// releaser runs is the collector's affair, not a promise).
TEST(PageBuffer_Tests, ManyThreadsRefillFromTheBuffersWhileCyclesFillThem) {
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    const unsigned count = cores + 8;   // more threads than cores, and than the helpers' ceiling (cores - 1)
    std::atomic<size_t> damaged = 0;
    std::atomic<size_t> made = 0;
    std::atomic<sgcl::detail::Metadata*> watched = nullptr;
    const auto s0 = collector::get_statistics();
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < count; ++t) {
        threads.emplace_back([&, t] {
            Ring<1> r1;
            Ring<2> r2;
            Ring<3> r3;
            Ring<4> r4;
            Ring<6> r6;
            Ring<8> r8;
            Ring<12> r12;
            Ring<15> r15;
            size_t slot = t;
            uint64_t seq = 0;
            auto stamp = [&](uint64_t type) {
                return uint64_t(t) << 48 | type << 40 | ++seq;
            };
            auto check = [&] {
                damaged += r1.damaged() + r2.damaged() + r3.damaged() + r4.damaged() + r6.damaged() + r8.damaged() + r12.damaged() + r15.damaged();
            };
            for (size_t i = 0; i < Steps; i += 8) {
                slot = (slot + 197) % Ring<1>::Size;   // 197 is prime to 512: every slot in turn, far apart
                r1.replace(slot, stamp(1));
                r2.replace(slot, stamp(2));
                r3.replace(slot, stamp(3));
                r4.replace(slot, stamp(4));
                r6.replace(slot, stamp(6));
                r8.replace(slot, stamp(8));
                r12.replace(slot, stamp(12));
                r15.replace(slot, stamp(15));
                if (t == 0 && i == 0) {
                    watched = &Page::metadata_of(r1.live[slot].get());
                }
                if (i % 65536 == 0) {
                    check();
                }
            }
            check();
            made += Steps;
        });
    }
    size_t samples = 0, held = 0;
    while (made.load() < size_t(count) * Steps) {
        if (auto m = watched.load()) {
            ++samples;
            held += m->pages_buffer.load(std::memory_order_relaxed) != nullptr;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    for (auto& th : threads) {
        th.join();
    }
    const auto s1 = collector::get_statistics();
    std::printf("[   info   ] %u threads on %u cores, %zu M objects of 8 types, %zu cycles; the 24-byte type's buffer held a page in %zu of %zu samples\n",
                count, cores, made.load() / 1000000, size_t(s1.cycles - s0.cycles), held, samples);
    EXPECT_EQ(damaged.load(), 0u) << "a slot read back another stamp: two allocators handed it out";
    EXPECT_GT(s1.cycles, s0.cycles) << "no cycle ran: no page was given to a buffer";
    collector::force_collect(true);
}

namespace {
    // The pages of a type's buffer, read while no cycle runs (right after a
    // collection the caller waited for: the releaser has given its batch)
    std::vector<uintptr_t> buffered(sgcl::detail::Metadata& m) {
        std::vector<uintptr_t> pages;
        for (auto p = m.pages_buffer.load(std::memory_order_acquire); p; p = p->next_empty) {
            pages.push_back(p->data);
        }
        return pages;
    }
}

// The refill takes a buffered page when the buffer holds one: a thread that
// kept every fourth of many objects of a type of its own and let go of the
// rest finds, after a collection, pages three quarters empty in the type's
// buffer, and once its current page is used up the next object lies on one
// of them, not on a fresh page from the heap.
TEST(PageBuffer_Tests, ARefillTakesABufferedPageWhenTheBufferHoldsOne) {
    struct Own {
        uint64_t w[3];
    };
    std::thread([] {
        constexpr size_t PerPage = config::page_size / sizeof(Own);
        constexpr size_t Count = 40 * PerPage;
        sgcl::vector<tracked_ptr<Own>> kept;
        sgcl::detail::Metadata* m = nullptr;
        {
            sgcl::vector<tracked_ptr<Own>> all(Count);
            for (auto& p : all) {
                p = make_tracked<Own>();
            }
            m = &Page::metadata_of(all[0].get());
            for (size_t i = 0; i < Count; i += 4) {
                kept.push_back(all[i]);
            }
        }
        collector::force_collect(true);
        collector::force_collect(true);
        const auto pages = buffered(*m);
        ASSERT_FALSE(pages.empty()) << "pages three quarters empty were not given to the type's buffer";
        // the current page's slots first, then the next page: at most a
        // page and one object more
        bool on_buffered = false;
        uintptr_t first = 0;
        auto current = (uintptr_t)Page::page_of(make_tracked<Own>().get())->data;
        for (size_t i = 0; i <= PerPage && !on_buffered; ++i) {
            tracked_ptr<Own> p = make_tracked<Own>();
            kept.push_back(p);
            auto data = (uintptr_t)Page::page_of(p.get())->data;
            if (data != current) {
                first = data;
                on_buffered = std::find(pages.begin(), pages.end(), data) != pages.end();
                break;
            }
        }
        EXPECT_NE(first, 0u) << "the current page never ran out";
        EXPECT_TRUE(on_buffered) << "the next page was not one of the " << pages.size() << " the buffer held";
    }).join();
    collector::force_collect(true);
}
