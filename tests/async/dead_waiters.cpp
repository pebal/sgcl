//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The waiters a select leaves dead on its losing cases' channels (audit
// async 1). A channel that no take ever reaches (a stop token's: nothing
// sends on it, only the stop closes it) kept one entry per select of a
// loop with the token (every, a write with a token, a retry's sleep): a
// node, a waiter and the select's state each, for the life of the token.
// Now counted and swept (channel.h: Waiters::died): the list stays within
// its live waiters, the live ones the last sweep left and the dead counted
// since; the live ones stay, in their order, and the stop still wakes every
// one of them. And the sweep among sends,
// receives and a close on channels that do serve: every element delivered
// once.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/core/detail/heap.h>        // Heap::page_of_checked_acquire: the page of a frame, white-box
#include <sgcl/core/detail/page.h>        // Page::object_count
#include <sgcl/core/detail/page_info.h>   // PageInfo<Small>::SlotSize: the slot of a Small, with its redzone under the address sanitizer

#include <algorithm>
#include <atomic>
#include <chrono>
#include <coroutine>
#include <cstdint>
#include <thread>
#include <typeinfo>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    // The state of a token's channel: what the token keeps alive
    const sgcl::async::detail::ChannelState<void>& stop_channel(const async::stop_token& t) {
        return sgcl::async::detail::StopAccess::state(t)->signal;
    }

    template<class T>
    const sgcl::async::detail::ChannelState<T>& state_of(const async::channel<T>& ch) {
        return *sgcl::async::detail::ChannelAccess::state(ch);
    }

    // The bound of a list with `live` waiters: the dead since the last sweep
    // (below max(16, the live ones it left)) and the live ones
    size_t bound(size_t live) {
        return 2 * live + 24;
    }

    async::task<int> select_loop(async::stop_token token, int n) {
        int fired = 0;
        for (int i : range(n)) {
            (void)i;
            co_await async::select(async::timeout(1us, [&] { ++fired; }), token.on_stop([] {}));
        }
        co_return fired;
    }

    async::task<int> wait_for_stop(async::stop_token token) {
        co_await token.stopped();
        co_return 1;
    }
}

// A thread's select on a token in a loop, the token never stopped: the
// stop channel's list bounded, in entries and in nodes
TEST(DeadWaiters_Test, AThreadsSelectLoopOnATokenKeepsItsChannelBounded) {
    async::stop_source src;
    async::stop_token token = src.token();
    int fired = 0;
    for (int i : range(2000)) {
        (void)i;
        size_t won = async::select(async::timeout(1us, [&] { ++fired; }), token.on_stop([] {})).wait();
        ASSERT_EQ(won, 0u);
    }
    EXPECT_EQ(fired, 2000);
    EXPECT_LE(stop_channel(token).waiter_entries(), bound(0));
    EXPECT_LE(stop_channel(token).waiter_nodes(), bound(0) + 1);
    async::scheduler::stop();
}

// The same in a task, as every() and the library's loops do it
TEST(DeadWaiters_Test, ATasksSelectLoopOnATokenKeepsItsChannelBounded) {
    async::stop_source src;
    async::stop_token token = src.token();
    EXPECT_EQ(async::spawn(select_loop(token, 2000)).wait(), 2000);
    EXPECT_LE(stop_channel(token).waiter_entries(), bound(0));
    EXPECT_LE(stop_channel(token).waiter_nodes(), bound(0) + 1);
    async::scheduler::stop();
}

// Live waiters before and among the dead (a task that waits for the stop
// for the life of a server, at the head of the list): the sweep takes the
// dead ones from behind them, keeps them, and the stop wakes them all
TEST(DeadWaiters_Test, LiveWaitersStayAndTheStopWakesThem) {
    async::stop_source src;
    async::stop_token token = src.token();
    vector<async::task<sgcl::expected<int, async::timed_out>>> waiting;
    for (int i : range(3)) {
        (void)i;
        waiting.push_back(async::spawn(async::with_timeout(wait_for_stop(token), 30s)));
    }
    // the three on the list, at its head: waited for (a sleep of 20 ms
    // before, which tasks not yet run did not meet)
    ASSERT_TRUE(test_wait::eventually([&] { return stop_channel(token).waiter_entries() == 3; }));
    EXPECT_EQ(async::spawn(select_loop(token, 1000)).wait(), 1000);
    for (int i : range(3)) {
        (void)i;
        waiting.push_back(async::spawn(async::with_timeout(wait_for_stop(token), 30s)));
    }
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(async::spawn(select_loop(token, 1000)).wait(), 1000);
    EXPECT_LE(stop_channel(token).waiter_entries(), bound(6));
    EXPECT_LE(stop_channel(token).waiter_nodes(), bound(6) + 1);
    src.request_stop();
    for (auto& t : waiting) {
        auto r = t.wait();
        ASSERT_TRUE(r.has_value()) << "a live waiter lost by a sweep";
        EXPECT_EQ(*r, 1);
    }
    async::scheduler::stop();
}

// Threads selecting on two channels that are sent on and a third closed
// at the end: each case that loses dies on a list that its senders take
// from at the same time as the selects sweep it. Every element received
// once, the lists bounded after
TEST(DeadWaiters_Test, SweepsAmongSendsReceivesAndAClose) {
    for (size_t capacity : {size_t(0), size_t(4)}) {
        async::channel<int> a(capacity);
        async::channel<int> b(capacity);
        async::channel<void> quit;
        const int n = 20000;
        std::atomic<long> sum = 0;
        std::atomic<int> count = 0;
        std::vector<std::thread> receivers;
        for (int r : range(4)) {
            (void)r;
            receivers.emplace_back([&] {
                bool done = false;
                while (!done) {
                    (void)async::select(a.on_receive([&](int v) { sum += v; ++count; }),
                                        b.on_receive([&](int v) { sum += v; ++count; }),
                                        quit.on_receive([&] { done = true; })).wait();
                }
            });
        }
        std::thread to_a([&] {
            for (int i : range(n)) {
                (void)a.send(i).wait();
            }
        });
        std::thread to_b([&] {
            for (int i : range(n)) {
                (void)b.send(i).wait();
            }
        });
        to_a.join();
        to_b.join();
        (void)test_wait::eventually([&] { return count.load() >= 2 * n; });   // the last elements on their way out of the buffers
        // nothing ever took from quit's list: every case of it that lost is
        // dead there, and only the sweeps kept it short
        EXPECT_LE(state_of(quit).waiter_entries(), bound(4)) << "capacity " << capacity;
        quit.close();
        for (auto& t : receivers) {
            t.join();
        }
        EXPECT_EQ(count.load(), 2 * n) << "capacity " << capacity;
        EXPECT_EQ(sum.load(), 2 * (long(n) * (n - 1) / 2)) << "capacity " << capacity;
        EXPECT_LE(state_of(a).waiter_entries(), bound(4)) << "capacity " << capacity;
        EXPECT_LE(state_of(b).waiter_entries(), bound(4)) << "capacity " << capacity;
    }
}

// A served select leaves its losing cases on their channels, each holding
// the select's state, until a take or a sweep drops them. The state keeps
// no address of the coroutine that waited: the frame of a task that ended
// was freed with the handle still pointing into it, and an object made
// later at that address was held by the handle, a word the collector reads
// as a pointer, for as long as the entry stayed (fix-async-load-flakes:
// under load a value of
// another test outlived its watch, Watch_Test.OldValuesAreLetGoOf, held by
// a select's state on a timeout's channel through the coroutine handle at
// byte 8; collector::explain named the chain). Tasks on an executor polled
// by the test's thread, each with a losing channel of its own that no take
// reaches; their frames freed by one cycle, small objects made on the pages
// they gave back before the next, some beginning where a handle pointed:
// no select's state among what points at them.
//
// The frames' pages must go back to the heap for a small object to land
// there, so the test makes them pages of its own (DESIGN 1115): a thread's
// allocator of frames takes first the pages of its size class that the
// sweeps left partly in use (object_pool_allocator_base.cpp: _next_page,
// the pages' buffer), and in a long program frames other tests keep alive
// hold such pages; the frames freed on them leave those pages with their
// class, never to the heap. In tests_async under the thread sanitizer in
// random order (seed 34948) the 400 frames lay on four pages, three of
// which kept one frame alive after the cycle while the fourth stayed the
// thread's page of frames: 40 batches of small objects, 2000 pages, none on
// a frame's page. Here such pages are made first (a frame kept alive on
// each, the rest of each page freed), and the frames are made until two
// pages hold nothing but this test's frames; the batches are drawn until a
// small object lands where a handle pointed, bounded by the free pages the
// heap can hand out before the frames' (what is committed and not in use)
namespace {
    // The coroutine's own address, without suspending
    struct OwnAddress {
        void* p = nullptr;
        bool await_ready() const noexcept {
            return false;
        }
        bool await_suspend(std::coroutine_handle<> h) noexcept {
            p = h.address();
            return false;
        }
        void* await_resume() const noexcept {
            return p;
        }
    };

    async::task<> selects_once(async::channel<int> served, async::channel<int> losing, std::atomic<uintptr_t>* where) {
        *where = ~(uintptr_t)co_await OwnAddress{};   // hidden: no plain address of the frame on a stack
        (void)co_await async::select(served.on_receive([](optional<int>) {}), losing.on_receive([](optional<int>) {}));
    }

    // Tasks that end after their select, each served by its first case,
    // one for each of losing[first, end): the (hidden) addresses of their
    // coroutines
    SGCL_NOINLINE std::vector<uintptr_t> end_after_select(const sgcl::vector<async::channel<int>>& losing, size_t first) {
        const size_t n = losing.size() - first;
        async::executor ex;
        async::channel<int> served(n);
        std::vector<std::atomic<uintptr_t>> w(n);
        for (size_t i = 0; i < n; ++i) {
            ex.go(selects_once(served, losing[first + i], &w[i]));
        }
        EXPECT_EQ(ex.poll(), n);              // each to its select, suspended on both cases
        for (size_t i = 0; i < n; ++i) {
            EXPECT_TRUE(served.try_send(1));  // a first case served: its task made ready on the executor
        }
        EXPECT_EQ(ex.poll(), n);              // and run to its end: a detached task destroys its coroutine
        std::vector<uintptr_t> where;
        for (auto& x : w) {
            where.push_back(x.load());
        }
        return where;
    }

    // The header of the page of a (hidden) address of the heap, null for
    // a page no pool holds (white-box reads of the engine, nothing written)
    const sgcl::detail::Page* page_at(uintptr_t hidden) {
        return sgcl::detail::Heap::page_of_checked_acquire((const void*)~hidden);
    }

    uintptr_t page_number(uintptr_t hidden) {
        return (~hidden) >> 16;   // config::page_size: 64 KB
    }

    // The pages whose every slot holds one of the frames named by the
    // (hidden) handles, one handle of each such page: the handles are
    // distinct frames (no cycle ran while they were made), so a page with
    // as many as it has slots holds nothing else
    std::vector<uintptr_t> whole_pages(std::vector<uintptr_t> handles) {
        std::sort(handles.begin(), handles.end(), [](uintptr_t a, uintptr_t b) { return page_number(a) < page_number(b); });
        std::vector<uintptr_t> whole;
        for (size_t i = 0; i < handles.size();) {
            size_t j = i;
            while (j < handles.size() && page_number(handles[j]) == page_number(handles[i])) {
                ++j;
            }
            auto page = page_at(handles[i]);
            if (page && j - i == page->object_count) {
                whole.push_back(handles[i]);
            }
            i = j;
        }
        return whole;
    }

    // Frames that stay alive, as other tests' do in a long program: tasks
    // suspended on their select, one kept on each page they took, the rest
    // served to their end, so that a cycle leaves each page with one frame
    // and its other slots free. Returns the cases still waiting
    SGCL_NOINLINE std::vector<size_t> pin_pages(async::executor& ex, const sgcl::vector<async::channel<int>>& served, const sgcl::vector<async::channel<int>>& losing) {
        const size_t n = served.size();
        std::vector<std::atomic<uintptr_t>> w(n);
        for (size_t i = 0; i < n; ++i) {
            ex.go(selects_once(served[i], losing[i], &w[i]));
        }
        EXPECT_EQ(ex.poll(), n);
        std::vector<size_t> kept;
        std::vector<uintptr_t> pages;
        for (size_t i = 0; i < n; ++i) {
            const uintptr_t page = page_number(w[i].load());
            if (std::find(pages.begin(), pages.end(), page) == pages.end()) {
                pages.push_back(page);
                kept.push_back(i);
            } else {
                EXPECT_TRUE(served[i].try_send(1));
            }
        }
        EXPECT_EQ(ex.poll(), n - kept.size());
        return kept;
    }

    // Sixteen bytes: a size whose slots begin at every point a handle named
    // (a handle lies four words into its frame's buffer)
    struct Small {
        int64_t a = 0;
        int64_t b = 0;
    };

    // Whether the slot of the Small at the (hidden) address `a` holds a
    // point a handle named: in the plain build the slot is the object
    // itself, so the object begins at the handle (both lie on 16 bytes);
    // under the address sanitizer the slot is the object and a redzone of
    // 16 (page_info.h: SlotSize), and the handles fall 16 bytes into a
    // slot (measured 2026-10-25: the frames' buffers in slots of 352 bytes,
    // the handle 48 bytes past a slot's start, the Smalls at every 32), so
    // no object begins at one; the words that point into the slot are the
    // object's referrers all the same (page.h: index_of). `handles` sorted
    bool named_by_a_handle(const std::vector<uintptr_t>& handles, uintptr_t a) {
        constexpr uintptr_t Slot = sgcl::detail::PageInfo<Small>::SlotSize;
        const uintptr_t last = ~(~a + Slot - 1);   // the hidden form of the slot's last byte: hidden values fall as addresses rise
        auto it = std::lower_bound(handles.begin(), handles.end(), last);
        return it != handles.end() && *it <= a;
    }

    // Made and dropped at once: the (hidden) addresses
    SGCL_NOINLINE std::vector<uintptr_t> make_smalls(size_t n) {
        std::vector<uintptr_t> at;
        at.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            at.push_back(~(uintptr_t)make_tracked<Small>().get());
        }
        return at;
    }

    // The select states among the words that point into the object at the
    // (hidden) address
    SGCL_NOINLINE size_t select_states_at(uintptr_t hidden) {
        auto [guard, rs] = collector::get_referrers((const void*)~hidden);
        size_t n = 0;
        for (auto& r : rs) {
            n += r.from == collector::referrer::kind::object && r.type && *r.type == typeid(async::detail::SelectState);
        }
        return n;
    }

    // Forced inline: the clearing and the cycles run from the test's own
    // frame; a frame of its own would keep the words of the test's earlier
    // calls it never writes (DESIGN 1115, 1121, rules_lint W3)
    SGCL_ALWAYS_INLINE void collect(int n) {
        collector::clear_stack(SIZE_MAX);
        for (int i = 0; i < n; ++i) {
            collector::force_collect(true);
        }
    }
}

TEST(DeadWaiters_Test, AServedSelectKeepsNoAddressOfItsCoroutine) {
    constexpr size_t Tasks = 400;      // a round: two pages of frames and more
    constexpr size_t Pinned = 600;     // three pages of frames and more: a frame kept on each
    constexpr size_t Smalls = 200000;  // a batch: fifty pages of Small and more
    collect(3);
    const size_t frames_before = live_objects_named("FrameWord");   // every class: a bound of the pages other frames hold
    async::executor pin_ex;
    sgcl::vector<async::channel<int>> pin_served;
    sgcl::vector<async::channel<int>> pin_losing;
    for (size_t i = 0; i < Pinned; ++i) {
        pin_served.emplace_back(1);
        pin_losing.emplace_back();
    }
    const std::vector<size_t> kept = pin_pages(pin_ex, pin_served, pin_losing);
    collect(1);                        // the pinned pages: one frame each, the rest free, in the buffer of their class
    sgcl::vector<async::channel<int>> losing;
    std::vector<uintptr_t> handles;
    std::vector<uintptr_t> whole;      // the pages of this test's frames alone
    std::vector<uintptr_t> named;      // the objects made where a handle pointed
    size_t rounds = 0;
    size_t batches = 0;
    size_t bound_rounds = 0;
    size_t bound_batches = 0;
    size_t back = 0;                   // whole pages given back to the heap by the cycle
    size_t still = 0;                  // frames of the test the cycle left alive
    {
        // No cycle while the frames are made (each handle a frame of its
        // own); then one cycle frees them and gives their whole pages
        // back; the objects are made before the next one reads the states
        collector::clear_stack(SIZE_MAX);
        collector::stepper cycles(true);
        cycles.advance_to(collector::stepper::phase::start);
        // Rounds until two pages hold this test's frames alone: the free
        // slots of other frames' pages come first, at most (slots - 1) on
        // the page of each live frame, the pinned and the others
        for (; whole.size() < 2 && (rounds == 0 || rounds < bound_rounds); ++rounds) {
            const size_t first = losing.size();
            for (size_t i = 0; i < Tasks; ++i) {
                losing.emplace_back();
            }
            auto h = end_after_select(losing, first);
            handles.insert(handles.end(), h.begin(), h.end());
            whole = whole_pages(handles);
            if (rounds == 0) {
                const size_t slots = page_at(handles.front())->object_count;
                bound_rounds = ((frames_before + kept.size()) * (slots - 1) + 3 * slots) / Tasks + 1;
            }
        }
        collector::clear_stack(SIZE_MAX);   // what the rounds' frames left below this one
        cycles.finish_cycle();
        cycles.advance_to(collector::stepper::phase::start);
        // their whole pages back in the heap, but the one the thread's
        // allocator may still own (it lets go of a full page at its next
        // allocation): the releaser may still be giving them back after
        // the cycle
        auto gone = [&] {
            size_t n = 0;
            for (auto h : whole) {
                n += page_at(h) == nullptr;
            }
            return n;
        };
        auto settled = [&] {
            for (auto h : whole) {
                auto page = page_at(h);
                if (page && !page->owned.load()) {
                    return false;
                }
            }
            return true;
        };
        (void)test_wait::eventually(settled);
        back = gone();
        // every frame of the test freed by the cycle: a select that kept
        // its coroutine's frame would keep it here
        // The state read through the header the checked lookup returned:
        // a second lookup (Page::state_of) goes through the unchecked table,
        // whose entry a release between the two clears; the header itself
        // stays until the next sweep's release of retired headers, which
        // the parked stepper holds off
        for (auto h : handles) {
            if (auto page = const_cast<sgcl::detail::Page*>(page_at(h))) {
                const auto state = page->states()[page->index_of((const void*)~h)].load(std::memory_order_acquire);
                still += !(state & sgcl::detail::State::FreeMask);
            }
        }
        // batches until a Small lands where a handle pointed: the heap
        // hands out its free pages before it commits more, so the whole
        // pages come at the latest after every page committed and not in
        // use (an upper bound: the pages of objects freed by the cycle
        // count as in use until they are given back)
        const auto stats = collector::get_statistics();
        const size_t free_pages = (stats.committed_bytes - std::min(stats.committed_bytes, stats.live_bytes)) / config::page_size;
        const size_t per_batch = Smalls * sizeof(Small) / config::page_size;
        bound_batches = free_pages / per_batch + 2;
        std::sort(handles.begin(), handles.end());
        for (; batches < bound_batches && named.empty(); ++batches) {
            for (auto a : make_smalls(Smalls)) {
                if (named_by_a_handle(handles, a)) {
                    named.push_back(a);
                }
            }
        }
    }
    EXPECT_EQ(still, 0u) << "frames of ended tasks alive after a full cycle";
    ASSERT_GE(whole.size(), 1u) << "no page of this test's frames alone in " << rounds << " rounds of " << Tasks << " (bound " << bound_rounds << "): nothing tested";
    ASSERT_GE(back, 1u) << "of " << whole.size() << " pages of this test's frames alone none given back to the heap after the cycle: nothing tested";
    size_t entries = 0;
    for (auto& ch : losing) {
        entries += sgcl::async::detail::ChannelAccess::state(ch)->waiter_entries();
    }
    EXPECT_EQ(entries, losing.size());  // the dead cases, each on its channel's list
    ASSERT_GE(named.size(), 1u) << "no object made where a handle pointed in " << batches << " batches (bound " << bound_batches << "), " << whole.size() << " whole pages: nothing tested";
    size_t held = 0;
    for (size_t i = 0; i < named.size() && i < 8; ++i) {   // a walk of the heap each
        held += select_states_at(named[i]);
    }
    EXPECT_EQ(held, 0u) << "a dead case's select state points where its coroutine's frame lay";
    for (size_t i : kept) {            // the pinned tasks to their end
        EXPECT_TRUE(pin_served[i].try_send(1));
    }
    EXPECT_EQ(pin_ex.poll(), kept.size());
    async::scheduler::stop();
}
