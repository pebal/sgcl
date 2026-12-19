//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The weak phase in two steps (DESIGN 1382, 1393). The collector's walk
// blocks the cell of a target the converged marking left unreachable
// (weak_cell.h: WeakBlocked), a lock() at a blocked word returns null and
// writes nothing, and only the settled cycle expires a blocked cell or gives
// it its address back (collector.h: _block_weak_cells, _settle_weak_cells).
//
// The cases of entry 1198 are placed tests here (the collector held on a cell
// by the seam of the build with assertions, collector.h: debug_weak_cell_hook):
// on the one-step weak phase before this design a weak pointer expired while
// its object lived; here none does. The many-thread scenario runs in every
// build.
#include <tests/common/sanitizer_slowdown.h>
#include <tests/types.h>
#include <sgcl/concurrent/weak_map.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/map.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/core/weak_set.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <compare>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using phase = collector::stepper::phase;

    [[maybe_unused]] constexpr uintptr_t Bit63 = uintptr_t(1) << 63;   // the block
    [[maybe_unused]] constexpr uintptr_t Bit62 = uintptr_t(1) << 62;   // the expiry bit
    constexpr uint64_t Magic = 0x5457305048415345ull;   // "TW0PHASE"
    constexpr int Ids = 8;

    std::atomic<int> destroyed[Ids];
    std::atomic<int> calls{0};            // the queue's functions called
    std::atomic<int> calls_alive{0};      // ... while the object of the published weak pointer was not destroyed

    struct Node {
        uint64_t magic = Magic;
        int id = -1;
        tracked_ptr<Node> next;

        explicit Node(int id = -1) noexcept
        : id(id) {
        }

        ~Node() {
            *(volatile uint64_t*)&magic = 0;
            if (id >= 0 && id < Ids) {
                destroyed[id].fetch_add(1);
            }
        }
    };

    template<class T>
    uintptr_t raw_word(const weak_ptr<T>& w) noexcept {
        static_assert(sizeof(weak_ptr<T>) == sizeof(void*));
        auto cell = *reinterpret_cast<const detail::WeakCell* const*>(&w);
        return cell ? (uintptr_t)cell->target.load(std::memory_order_seq_cst) : 0;
    }

    // the collector has blocked or decided the cell
    template<class T>
    bool touched(const weak_ptr<T>& w) noexcept {
        return (raw_word(w) & (Bit62 | Bit63)) != 0;
    }

    template<class T>
    size_t hash_of(const weak_ptr<T>& w) noexcept {
        return std::hash<weak_ptr<T>>()(w);
    }
}

#if defined(NDEBUG)
#define SKIP_WITHOUT_SEAMS() GTEST_SKIP() << "the windows are placed by the seam of the build with assertions (collector.h: debug_weak_cell_hook)"
#else
#define SKIP_WITHOUT_SEAMS() (void)0

namespace {
    // A weak_multimap whose kept keys a test counts (the word of the last
    // key erased alive and the set behind it, detail/weak_table.h)
    struct KeptMultimap : weak_multimap<Node, long> {
        size_t kept() const noexcept {
            return size_t(this->_last_erased != nullptr) + this->_erased.size();
        }

        // the key of the entry holding `value`: a copy sharing that entry's
        // cell (the table named through its own class: weak_multimap's
        // using-declaration of it is private)
        using Table = detail::WeakTable<Node, multimap<weak_ptr<Node>, long, detail::WeakHash<Node>, detail::WeakEqual<Node>>, false>;

        weak_ptr<Node> key_with(long value) const noexcept {
            for (auto& e : this->Table::_table) {
                if (e.second == value) {
                    return e.first;
                }
            }
            return {};
        }
    };

    // The test's managed state, held by the test thread's stack
    struct Holder {
        weak_ptr<Node> w[4];
        weak_ptr<Node> k[3];   // the keys of three entries of one object, each sharing its entry's cell
        KeptMultimap kept_multi;
        tracked_ptr<Node> strong;
        weak_map<Node, long> map;
        weak_set<Node> set;
        weak_multimap<Node, long> multi;
        concurrent::weak_map<Node, long> cmap;
        expiry_queue<Node> queue;
        expiry_queue<Node> queue2;
        sgcl::map<weak_ptr<Node>, long> plain;   // a plain map keyed by a weak pointer of its own
    };

    template<class T, class V>
    bool wait_for(const std::atomic<T>& a, V at_least) noexcept {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);   // a net, never the assertion
        while (a.load(std::memory_order_acquire) < T(at_least)) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    // The scenario's state: in unmanaged memory, raw and hidden addresses only
    struct Script {
        Holder* holder = nullptr;                     // raw: the test's tracked_ptr keeps it
        std::atomic<uintptr_t> x{0}, y{0};            // hidden: the objects of the case
        bool (*at)(Script&, void*, int) = nullptr;    // on the collector's thread: is this the step to hold at
        std::atomic<bool> armed{false};
        std::atomic<bool> fired{false};
        std::atomic<unsigned> steps{0};               // the steps the seam was called at for x's cells
        std::atomic<int> x_step2{0};                  // how often with step 2 for x
        std::atomic<int> ready{0};
        std::atomic<int> step{0};
        std::atomic<int> done{0};
        std::atomic<uintptr_t> r[4] = {};             // hidden: what the worker got
        std::atomic<int64_t> v[16] = {};              // the worker's findings
    };

    std::atomic<Script*> script{nullptr};

    void cell_hook(void* target, int step) noexcept {
        auto s = script.load();
        if (!s) {
            return;
        }
        if (hide(target) == s->x.load()) {
            s->steps.fetch_or(1u << step);
            if (step == 2) {
                s->x_step2.fetch_add(1);
            }
        }
        if (s->at(*s, target, step) && s->armed.exchange(false)) {
            s->fired.store(true);
            s->step.store(1, std::memory_order_release);
            wait_for(s->done, 1);
        }
    }

    void await_step(Script& s, int n) noexcept {
        wait_for(s.step, n);
    }

    void finish_step(Script& s, int n) noexcept {
        s.done.store(n, std::memory_order_release);
    }

    SGCL_ALWAYS_INLINE void settle(collector::stepper& s) {
        s.full(true);
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
    }

    // One case: the objects made in a frame of their own, a worker started,
    // one full cycle driven to its sweep with the collector held where `at`
    // says while the worker does its step 1; after the sweep the worker's
    // step 2 (its findings, what it holds still held); then the end (the
    // worker drops everything; two full cycles)
    struct Window {
        std::unique_ptr<Script> owned = std::make_unique<Script>();
        Script& s = *owned;
        collector::stepper st;
        tracked_ptr<Holder> holder;
        std::thread t;

        SGCL_ALWAYS_INLINE void open(void (*fill)(Script&, Holder&), bool (*at)(Script&, void*, int), void (*body)(Script&)) {
            for (auto& d : destroyed) {
                d.store(0);
            }
            calls = 0;
            calls_alive = 0;
            st.helpers(0);
            settle(st);
            holder = make_tracked<Holder>();
            s.holder = holder.get();
            s.at = at;
            off_frame([&] { fill(s, *holder); });
            collector::clear_stack(SIZE_MAX);
            t = std::thread([this, body] {
                detail::ensure_thread_registered();
                s.ready.fetch_add(1);
                body(s);
            });
            wait_for(s.ready, 1);
            s.armed = true;
            script = &s;
            detail::Collector::debug_weak_cell_hook = cell_hook;
            EXPECT_EQ(st.advance_to(phase::swept), phase::swept);
            detail::Collector::debug_weak_cell_hook = nullptr;   // the collector stands at a gate
            script = nullptr;
        }

        void after() {
            s.step.store(2, std::memory_order_release);
            wait_for(s.done, 2);
        }

        SGCL_ALWAYS_INLINE void close() {
            s.step.store(100, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
            collector::clear_stack(SIZE_MAX);
            st.finish_cycle();
            settle(st);
        }
    };

    bool is_x(Script& s, void* target) noexcept {
        return hide(target) == s.x.load();
    }

    // the walk has done its work on the first cell of X it came to
    bool at_first_cell_of_x(Script& s, void* target, int step) noexcept {
        return step == 2 && is_x(s, target);
    }

    // X, held by two weak pointers alone (w[0], w[1])
    void fill_two(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.w[0] = x;
        h.w[1] = x;
        s.x = hide(x.get());
    }

    // ---- case A of entry 1198: two cells of one object, a lock() through the
    // second while the walk stands behind the first
    void case_a(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        int first = touched(h.w[0]) ? 0 : 1;
        int other = 1 - first;
        s.v[0] = touched(h.w[first]) && !touched(h.w[other]);
        s.v[1] = !h.w[first].lock();                    // the cell the walk has passed answers null
        s.v[2] = h.w[first].expired();
        tracked_ptr<Node> x = h.w[other].lock();         // the object, through its other cell
        s.r[0] = hide(x.get());
        s.v[3] = x && !h.w[first].lock();               // null while this thread holds the object
        s.v[8] = x && h.w[first] == x && h.w[first] == h.w[other] && hash_of(h.w[first]) == hash_of(h.w[other]);
        finish_step(s, 1);
        await_step(s, 2);
        s.v[4] = x && x->magic == Magic;
        s.v[5] = !h.w[0].expired() && !h.w[1].expired();
        s.v[6] = x && h.w[0].lock() == x && h.w[1].lock() == x;
        s.v[7] = raw_word(h.w[0]) == (uintptr_t)x.get() && raw_word(h.w[1]) == (uintptr_t)x.get();
        finish_step(s, 2);
        await_step(s, 3);
    }

    // ---- case B: a parent P taken back by a lock() while it holds C, whose
    // cell the walk has passed already. C's cells are made before and after
    // P's, so that the walk, whichever way it goes, has passed one of them
    // when it comes to P's
    void fill_parent(Script& s, Holder& h) {
        tracked_ptr<Node> p = make_tracked<Node>(0);
        tracked_ptr<Node> c = make_tracked<Node>(1);
        p->next = c;
        h.w[0] = c;
        h.w[1] = p;
        h.w[2] = c;
        s.x = hide(p.get());
        s.y = hide(c.get());
    }

    // the child watched twice by the queue
    void fill_parent_watched(Script& s, Holder& h) {
        fill_parent(s, h);
        tracked_ptr<Node> c = h.w[0].lock();
        h.queue.watch(c);
        h.queue.watch(c);
    }

    // the function given to drain(): a call while the child was not destroyed counted apart
    void count_call(const weak_ptr<Node>&) {
        calls.fetch_add(1);
        if (destroyed[1].load() == 0) {
            calls_alive.fetch_add(1);
        }
    }

    // before the collector's first step on P's cell, a cell of C passed
    bool at_parent_after_child(Script& s, void* target, int step) noexcept {
        auto& h = *s.holder;
        return step == 0 && is_x(s, target) && (touched(h.w[0]) || touched(h.w[2]));
    }

    void case_b(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        int d = touched(h.w[0]) ? 0 : 2;
        s.v[0] = touched(h.w[d]) && !touched(h.w[1]);
        tracked_ptr<Node> p = h.w[1].lock();             // the parent, taken back
        s.r[0] = hide(p.get());
        tracked_ptr<Node> c;
        if (p) {
            c = p->next;                                 // its child: reachable again, held
        }
        s.r[1] = hide(c.get());
        s.v[1] = c && !h.w[d].lock();                   // the child's weak pointer answers null
        s.v[2] = h.w[d].expired();
        finish_step(s, 1);
        await_step(s, 2);
        s.v[3] = !h.w[0].expired() && !h.w[1].expired() && !h.w[2].expired();
        s.v[4] = c && h.w[0].lock() == c && h.w[2].lock() == c && h.w[1].lock() == p;
        s.v[5] = p && c && p->magic == Magic && c->magic == Magic;
        finish_step(s, 2);
        await_step(s, 3);
    }

    // ---- two cells of one object blocked one after the other, nothing taken back
    void window_readers(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        auto x = (uintptr_t)unhide(s.x.load());
        int first = touched(h.w[0]) ? 0 : 1;
        int other = 1 - first;
        s.v[0] = raw_word(h.w[first]) == (x | Bit63) && raw_word(h.w[other]) == x;
        s.v[1] = !h.w[first].expired() && !h.w[other].expired();
        s.v[2] = h.w[first] == h.w[other] && hash_of(h.w[first]) == hash_of(h.w[other]) && (h.w[first] <=> h.w[other]) == std::strong_ordering::equal;
        s.v[3] = !(h.w[first] == nullptr);
        s.v[4] = !h.w[first].lock();                    // null, the cell not expired
        s.v[5] = !h.w[first].lock() && raw_word(h.w[first]) == (x | Bit63);   // a lock writes nothing
        finish_step(s, 1);
        await_step(s, 2);
        s.v[6] = h.w[0].expired() && h.w[1].expired() && !h.w[0].lock() && !h.w[1].lock();
        s.v[7] = raw_word(h.w[0]) == (x | Bit62) && raw_word(h.w[1]) == (x | Bit62);
        s.v[8] = h.w[0] == h.w[1] && hash_of(h.w[0]) == hash_of(h.w[1]);
        finish_step(s, 2);
        await_step(s, 3);
    }

    // ---- a weak container in the window: X with a weak pointer made before
    // the map's entry and one after, so that the walk has passed the map's
    // key and one of the two when it has done its second cell of X
    void fill_map(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        tracked_ptr<Node> z = make_tracked<Node>(2);
        h.strong = z;
        h.w[0] = x;
        h.map.insert(x, 7);
        h.set.insert(x);
        h.multi.insert(x, 7);
        h.multi.insert(x, 8);
        h.cmap.insert(x, 7);
        h.w[1] = x;
        h.map.insert(z, 9);
        h.set.insert(z);
        h.multi.insert(z, 9);
        h.cmap.insert(z, 9);
        s.x = hide(x.get());
        s.y = hide(z.get());
    }

    // the walk has passed all of X's cells but its last one (seven of them:
    // w[0], w[1], the map's, the set's, the multimap's two, the concurrent map's)
    bool at_last_but_one_of_x(Script& s, void* target, int step) noexcept {
        auto& h = *s.holder;
        return step == 2 && is_x(s, target) && s.x_step2.load() == 6 && touched(h.w[0]) != touched(h.w[1]);
    }

    void map_in_window(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        int other = touched(h.w[0]) ? 1 : 0;
        tracked_ptr<Node> x = h.w[other].lock();
        s.r[0] = hide(x.get());
        if (x) {
            auto it = h.map.find(x);
            s.v[0] = it != h.map.end() && it->key == x && it->value == 7 && h.map.contains(x) && h.map.count(x) == 1;
            auto [it2, inserted] = h.map.emplace(x, 70);
            s.v[1] = !inserted && it2 != h.map.end() && it2->key == x && it2->value == 7 && h.map.size() == 2;
            s.v[2] = h.map[x] == 7;
            auto si = h.set.find(x);
            s.v[3] = si != h.set.end() && *si == x && !h.set.insert(x).second && h.set.size() == 2;
            auto [first, last] = h.multi.equal_range(x);
            long sum = 0;
            int n = 0;
            for (auto i = first; i != last; ++i) {
                sum += i->key == x ? i->value : 1000;
                ++n;
            }
            s.v[4] = n == 2 && sum == 15 && h.multi.find(x) != h.multi.end() && h.multi.find(x)->key == x;
            auto ci = h.cmap.find(x);
            s.v[5] = ci != h.cmap.end() && ci->key == x && ci->value == 7 && !h.cmap.try_emplace(x, 70).second;
            int seen = 0;
            for (auto e : h.map) {
                seen += e.key == x;
            }
            s.v[6] = seen;
        }
        finish_step(s, 1);
        await_step(s, 2);
        if (x) {
            auto it = h.map.find(x);
            int seen = 0;
            for (auto e : h.map) {
                seen += e.key == x;
            }
            s.v[7] = it != h.map.end() && it->key == x && it->value == 7 && seen == 1 && h.map.sweep() == 0 && h.map.size() == 2;
            s.v[8] = h.set.contains(x) && h.multi.count(x) == 2 && h.cmap.contains(x) && !h.w[0].expired() && !h.w[1].expired();
        }
        finish_step(s, 2);
        await_step(s, 3);
    }

    // ---- finding F1 of package 1381's review in the new form: X with two
    // weak pointers of its own, an entry of a weak_map and one of a plain
    // map keyed by a weak pointer made again, each watched by a queue
    void fill_keys(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.w[0] = x;
        h.map.insert(x, 7);
        h.plain.try_emplace(weak_ptr<Node>(x), 5);
        h.w[1] = x;
        h.queue.watch(x);
        h.queue2.watch(x);
        s.x = hide(x.get());
    }

    // inside the settling: one weak pointer of X expired, the other not yet
    bool in_the_settling_of_x(Script& s, void* target, int step) noexcept {
        auto& h = *s.holder;
        return step == 4 && is_x(s, target) && h.w[0].expired() != h.w[1].expired();
    }

    SGCL_NOINLINE int64_t erase_published(Holder& h, expiry_queue<Node>& q, int64_t& handed) {
        int64_t erased = 0;
        q.drain([&](const weak_ptr<Node>& k) {
            ++handed;
            erased += (int64_t)h.map.erase(k) + 10 * (int64_t)h.plain.erase(k);
        });
        return erased;
    }

    void keys_in_settling(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        s.v[0] = h.w[0].expired() != h.w[1].expired();
        s.v[1] = h.queue.empty() && h.queue2.empty();
        s.v[2] = h.queue.pop() == nullptr && h.queue2.pop() == nullptr;   // nothing is published inside a settling
        s.v[3] = h.w[0] == h.w[1];                                       // the page's sentence: may be false here
        finish_step(s, 1);
        await_step(s, 2);
        int64_t handed = 0;
        s.v[4] = erase_published(h, h.queue, handed);
        s.v[5] = erase_published(h, h.queue2, handed);
        s.v[6] = handed;
        s.v[7] = h.w[0].expired() && h.w[1].expired() && h.w[0] == h.w[1];
        s.v[8] = (int64_t)h.map.size() + 10 * (int64_t)h.plain.size();
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

// Case A (entry 1198): on the one-step weak phase the cell the walk had passed
// was expired for good while the object lived, held through its other cell
TEST(WeakTwoPhase, CaseA_ALockThroughTheSecondCellDuringTheWalkKeepsBothCells) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_two, at_first_cell_of_x, case_a);
    ASSERT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[0].load(), 1) << "the walk stands between X's two cells";
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "the lock through the second cell has X";
    EXPECT_EQ(c.s.v[1].load(), 1) << "in the window the passed cell answers null";
    c.after();
    EXPECT_EQ(c.s.v[4].load(), 1);
    EXPECT_EQ(c.s.v[5].load(), 1) << "a weak pointer of a living, held object is expired (entry 1198, case A)";
    EXPECT_EQ(c.s.v[6].load(), 1) << "a weak pointer of a living, held object does not lock to it";
    EXPECT_EQ(c.s.v[2].load(), 0) << "a blocked cell is not expired";
    EXPECT_EQ(c.s.v[3].load(), 1) << "the null of the window: the holder's own weak pointer answers null until the cycle has settled";
    EXPECT_EQ(c.s.v[8].load(), 1) << "identity, equality and hash see through the block";
    EXPECT_EQ(c.s.v[7].load(), 1) << "both words are the plain address after the cycle";
    EXPECT_EQ(c.s.steps.load(), 0b11111u) << "the walk's steps 0, 1, 2 and the settling's 3, 4 on X's cells";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

// Case B: on the one-step weak phase the child's cell the walk had passed was
// expired for good while the child lived in the parent a lock() took back,
// and the queue published it
TEST(WeakTwoPhase, CaseB_AParentTakenBackKeepsItsChildsCells) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_parent_watched, at_parent_after_child, case_b);
    ASSERT_TRUE(c.s.fired.load()) << "not placed: the walk came to the parent's cell before any cell of the child";
    EXPECT_EQ(c.s.v[0].load(), 1);
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "the lock has the parent";
    EXPECT_EQ(c.s.r[1].load(), c.s.y.load());
    EXPECT_EQ(c.s.v[1].load(), 1) << "in the window the child's passed cell answers null";
    c.after();
    off_frame([&] { c.holder->queue.drain(count_call); });
    EXPECT_EQ(calls_alive.load(), 0) << "the queue published the weak pointer of a living object (entry 1198, case B)";
    EXPECT_EQ(calls.load(), 0);
    EXPECT_EQ(c.s.v[3].load(), 1) << "a weak pointer of a living object is expired (entry 1198, case B)";
    EXPECT_EQ(c.s.v[4].load(), 1) << "a weak pointer of a living object does not lock to it";
    EXPECT_EQ(c.s.v[5].load(), 1);
    EXPECT_EQ(c.s.v[2].load(), 0) << "a blocked cell is not expired";
    c.close();
    off_frame([&] { c.holder->queue.drain(count_call); });
    EXPECT_EQ(destroyed[0].load(), 1);
    EXPECT_EQ(destroyed[1].load(), 1);
    EXPECT_EQ(calls.load(), 2) << "the child, watched twice, is handed out twice once it is dead";
    EXPECT_EQ(calls_alive.load(), 0);
#endif
}

// Case C: X holds Y, both watched, both dropped: both handed out by one
// drain, the function sees neither object
TEST(WeakTwoPhase, CaseC_AnObjectAndTheOneItHoldsArePublishedDead) {
    for (auto& d : destroyed) {
        d.store(0);
    }
    calls = 0;
    calls_alive = 0;
    expiry_queue<Node> queue;
    weak_ptr<Node> wx, wy;
    off_frame([&] {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        tracked_ptr<Node> y = make_tracked<Node>(1);
        x->next = y;
        wx = x;
        wy = y;
        queue.watch(x);
        queue.watch(y);
    });
    settle_heap();
    EXPECT_EQ(queue.drain([&](const weak_ptr<Node>& w) {
        calls.fetch_add(1);
        calls_alive.fetch_add(destroyed[0].load() == 0 || destroyed[1].load() == 0 || !w.expired() || w.lock() || !(w == wx || w == wy));
    }), 2u);
    EXPECT_EQ(calls.load(), 2);
    EXPECT_EQ(calls_alive.load(), 0);
    EXPECT_TRUE(wx.expired());
    EXPECT_TRUE(wy.expired());
}

// The window read from outside: the passed cell is blocked, the other still
// plain; no reader but lock() sees a difference; nothing takes X back, and
// the settling expires both
TEST(WeakTwoPhase, TwoCellsOfOneObjectAreBlockedOneAfterTheOtherAndExpireTogether) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_two, at_first_cell_of_x, window_readers);
    ASSERT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[0].load(), 1) << "the passed cell's word is the address with the block, the other the address";
    EXPECT_EQ(c.s.v[1].load(), 1) << "expired() is false at a blocked word";
    EXPECT_EQ(c.s.v[2].load(), 1) << "equality, hash and order see through the block";
    EXPECT_EQ(c.s.v[3].load(), 1);
    EXPECT_EQ(c.s.v[4].load(), 1) << "lock() is null at a blocked word";
    EXPECT_EQ(c.s.v[5].load(), 1) << "lock() writes nothing to the cell";
    c.after();
    EXPECT_EQ(c.s.v[6].load(), 1) << "nothing took X back: both cells expired";
    EXPECT_EQ(c.s.v[7].load(), 1) << "the expired word keeps the address";
    EXPECT_EQ(c.s.v[8].load(), 1);
    EXPECT_EQ(destroyed[0].load(), 1) << "X was swept by the cycle that expired its cells";
    c.close();
#endif
}

// The weak containers in the window: an object taken back while the cell of
// its entry is passed is found by its holder, no second entry is made
TEST(WeakTwoPhase, AHeldObjectsEntryIsFoundWhileItsKeyIsBlocked) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_map, at_last_but_one_of_x, map_in_window);
    ASSERT_TRUE(c.s.fired.load()) << "not placed: X's cells are not walked in the order they were made";
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    EXPECT_EQ(c.s.v[0].load(), 1) << "weak_map: find, contains, count of a held object";
    EXPECT_EQ(c.s.v[1].load(), 1) << "weak_map: an insertion made a second entry, or returned another object's";
    EXPECT_EQ(c.s.v[2].load(), 1);
    EXPECT_EQ(c.s.v[3].load(), 1) << "weak_set";
    EXPECT_EQ(c.s.v[4].load(), 1) << "weak_multimap: the run of a held object";
    EXPECT_EQ(c.s.v[5].load(), 1) << "concurrent::weak_map";
    c.after();
    EXPECT_EQ(c.s.v[7].load(), 1) << "after the cycle the entry is there, iterated, not swept";
    EXPECT_EQ(c.s.v[8].load(), 1);
    EXPECT_EQ(c.s.v[6].load(), 0) << "an iteration in the window passes the blocked entry over (the page says so)";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

// Finding F1 of package 1381's review in the new form: the collector held
// inside the settling, between the stores of X's two weak cells. The queues
// publish only after the settling (collector.cpp: _publish_expired), so
// nothing is handed out in the window, and the key each hands out afterwards
// erases the entries made with X's other cells, of a weak_map and of a plain
// map of weak pointers, at the first try. A weak pointer the program finds
// expired by itself inside the settling may not yet equal X's other weak
// pointers (the pages say so); that is recorded, not asserted.
TEST(WeakTwoPhase, APublishedKeyErasesTheEntriesOfTheObjectsOtherCells) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_keys, in_the_settling_of_x, keys_in_settling);
    ASSERT_TRUE(c.s.fired.load()) << "not placed: the settling did not stand between X's two cells";
    EXPECT_EQ(c.s.v[0].load(), 1);
    EXPECT_EQ(c.s.v[1].load(), 1) << "a queue published inside the settling";
    EXPECT_EQ(c.s.v[2].load(), 1) << "a queue handed out a key inside the settling";
    std::fprintf(stderr, "[ settling ] the expired and the blocked weak pointer of X equal: %lld\n", (long long)c.s.v[3].load());
    c.after();
    EXPECT_EQ(c.s.v[6].load(), 2) << "each queue hands X out once";
    EXPECT_EQ(c.s.v[4].load(), 11) << "the first queue's key erased the weak_map's entry (1) and the plain map's (10)";
    EXPECT_EQ(c.s.v[5].load(), 0) << "the second queue's key: both entries erased already";
    EXPECT_EQ(c.s.v[7].load(), 1);
    EXPECT_EQ(c.s.v[8].load(), 0);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    // X with `multi_entries` entries in a weak_multimap between its two weak
    // pointers: X's cells w[0], the entries', w[1], made in that order
    std::atomic<int> cells_decided{0};
    int multi_entries = 2;

    void fill_multi(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.w[0] = x;
        for (int i = 0; i < multi_entries; ++i) {
            h.kept_multi.insert(x, 7 + i);
        }
        h.w[1] = x;
        s.x = hide(x.get());
    }

    // inside the settling, after two of X's cells are decided: w[0] and the
    // first entry's, one weak pointer of X expired and the other not yet
    bool after_two_cells_of_x(Script& s, void* target, int step) noexcept {
        return step == 4 && is_x(s, target) && cells_decided.fetch_add(1) + 1 == 2;
    }

    void erase_in_settling(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        int live = h.w[0].expired() ? 1 : 0;
        s.v[0] = h.w[0].expired() != h.w[1].expired();
        s.v[1] = (int64_t)h.kept_multi.size();
        s.v[2] = (int64_t)h.kept_multi.erase(h.w[live]);
        s.v[3] = (int64_t)h.kept_multi.kept();
        finish_step(s, 1);
        await_step(s, 2);
        s.v[4] = (int64_t)h.kept_multi.sweep();
        s.v[5] = (int64_t)h.kept_multi.size();
        s.v[6] = (int64_t)h.kept_multi.kept();
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

// Finding D1 of package 1411's review (DESIGN 1411, round 3): each entry of
// a weak_multimap has a cell of its own, so inside the settling a weak
// pointer of X not yet expired equals the entries not yet expired alone. The
// program's erase by it takes that part of X's run and keeps the key; X's
// published key erases the rest after the cycle, and drops the kept key
// although it erased entries (weak_table.h: _erase_published). On the rule
// before (a published key dropped a kept key only when it erased nothing)
// the key of the dead object stayed.
TEST(WeakTwoPhase, AnEraseInsideTheSettlingKeepsAKeyThePublishedKeyDrops) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    for (int entries : {2, 3}) {
        multi_entries = entries;
        cells_decided = 0;
        Window c;
        c.open(fill_multi, after_two_cells_of_x, erase_in_settling);
        ASSERT_TRUE(c.s.fired.load()) << "not placed: the settling did not stand after two of X's cells";
        c.after();
        std::fprintf(stderr, "[ settling ] %d entries: erased in the settling %lld, kept %lld; after the cycle swept %lld, kept %lld\n",
                     entries, (long long)c.s.v[2].load(), (long long)c.s.v[3].load(), (long long)c.s.v[4].load(),
                     (long long)c.s.v[6].load());
        EXPECT_EQ(c.s.v[0].load(), 1);
        EXPECT_EQ(c.s.v[1].load(), entries);
        EXPECT_GE(c.s.v[2].load(), 1) << "the part of the run whose cells are not yet expired";
        EXPECT_LT(c.s.v[2].load(), entries) << "the entry whose cell expired is left";
        EXPECT_EQ(c.s.v[3].load(), 1) << "the key kept, X being held for all the call knows";
        EXPECT_GE(c.s.v[4].load(), 1) << "the published key erased the rest of the run";
        EXPECT_EQ(c.s.v[5].load(), 0);
        EXPECT_EQ(c.s.v[6].load(), 0) << "the kept key of the dead object stays";
        c.close();
        EXPECT_EQ(destroyed[0].load(), 1);
    }
#endif
}

#if !defined(NDEBUG)
namespace {
    // X with three entries in a weak_multimap, the middle entry's cell made
    // by another thread (cells lie in pages of the thread that made them),
    // or the outer two's when `middle_apart` is false: the settling takes
    // one thread's page before the other's, so for one of the two forms
    // there is a moment the run reads live, expired, live
    bool middle_apart = true;

    void insert_kept(Holder& h, int i) {
        h.kept_multi.insert(h.strong, 7 + i);
        h.k[i] = h.kept_multi.key_with(7 + i);
    }

    void insert_kept_apart(Holder& h, int i) {
        std::thread t([&h, i] {
            detail::ensure_thread_registered();
            insert_kept(h, i);
        });
        t.join();
    }

    void fill_three(Script& s, Holder& h) {
        h.strong = make_tracked<Node>(0);
        s.x = hide(h.strong.get());
        for (int i = 0; i < 3; ++i) {
            if ((i == 1) == middle_apart) {
                insert_kept_apart(h, i);
            } else {
                insert_kept(h, i);
            }
        }
        h.strong = nullptr;
    }

    bool live_expired_live(Script& s, void* target, int step) noexcept {
        auto& h = *s.holder;
        return step == 4 && is_x(s, target) && !h.k[0].expired() && h.k[1].expired() && !h.k[2].expired();
    }

    void erase_twice_in_settling(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        s.v[0] = (int64_t)h.kept_multi.erase(h.k[0]);
        s.v[1] = (int64_t)h.kept_multi.erase(h.k[0]);
        s.v[2] = (int64_t)h.kept_multi.kept();
        finish_step(s, 1);
        await_step(s, 2);
        s.v[3] = (int64_t)h.kept_multi.sweep();
        s.v[4] = (int64_t)h.kept_multi.size();
        s.v[5] = (int64_t)h.kept_multi.kept();
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

// Finding R3-3 of package 1411's review (DESIGN 1411, round 4): inside the
// settling X's run of three entries reads live, expired, live; two erases by
// a weak pointer of X not yet expired each take a live part of the run, and
// each would keep the key. X's one published key drops one kept key, so the
// second must not have been kept.
TEST(WeakTwoPhase, TwoErasesInsideTheSettlingKeepOneKey) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    bool placed = false;
    for (bool apart : {true, false}) {
        middle_apart = apart;
        Window c;
        c.open(fill_three, live_expired_live, erase_twice_in_settling);
        if (!c.s.fired.load()) {
            std::fprintf(stderr, "[ settling ] the middle entry's cell %s: the run never read live, expired, live\n",
                         apart ? "apart" : "with X's");
            c.after();
            c.close();
            continue;
        }
        placed = true;
        c.after();
        std::fprintf(stderr, "[ settling ] the middle entry's cell %s: erased %lld and %lld, kept %lld; after the cycle swept %lld, kept %lld\n",
                     apart ? "apart" : "with X's", (long long)c.s.v[0].load(), (long long)c.s.v[1].load(),
                     (long long)c.s.v[2].load(), (long long)c.s.v[3].load(), (long long)c.s.v[5].load());
        EXPECT_EQ(c.s.v[0].load(), 1) << "the first entry: the expired one ends its run";
        EXPECT_EQ(c.s.v[1].load(), 1) << "the third entry";
        EXPECT_EQ(c.s.v[2].load(), 1) << "one key kept for one object";
        EXPECT_EQ(c.s.v[3].load(), 1) << "the published key erased the middle entry";
        EXPECT_EQ(c.s.v[4].load(), 0);
        EXPECT_EQ(c.s.v[5].load(), 0) << "a kept key of the dead object stays";
        c.close();
        EXPECT_EQ(destroyed[0].load(), 1);
        break;
    }
    EXPECT_TRUE(placed) << "not placed in either form";
#endif
}

// ---- the many-thread scenario (RULES 7, "Concurrent algorithms") ----
// More threads than cores, each making parents that hold a child, two weak
// pointers to each, the child a key of a weak_map, both watched in an
// expiry_queue and keys of a plain map keyed by a weak pointer of their own,
// by which the published key is looked up and erased; the
// strong pointers dropped; every weak pointer locked, compared and hashed
// again and again, a parent a lock() took back held for a while or kept for
// rounds; beside a thread that runs one full collection after another.
// What it asserts (each a count that must be zero):
//   - no weak pointer of an object a thread holds is expired: the parent's
//     own two (case A of entry 1198) and its child's (case B);
//   - a published weak pointer's object is never seen alive afterwards;
//   - a held child is found in the weak_map by its pointer, with its value;
//   - an expired weak pointer never locks, a lock returns a live object, a
//     hash never changes.
// What it counts beside (no assertion): the nulls of the window: a lock()
// null on a weak pointer that is not expired and whose object is then
// returned by another weak pointer of it in the same pass (null, then the
// object), the nulls of a held object's own weak pointers and of its child's,
// and how long such a null lasts.
namespace {
    struct Item {
        uint64_t magic = Magic;
        int serial = 0;
        tracked_ptr<Item> child;
        explicit Item(int serial) noexcept
        : serial(serial) {
        }
        ~Item() {
            *(volatile uint64_t*)&magic = 0;
        }
    };

    struct ScenarioCounts {
        std::atomic<long> made{0}, dropped{0}, locks{0}, revived{0}, kept{0}, published{0}, cycles{0};
        // the properties
        std::atomic<long> a_expired_held{0};        // case A: a weak pointer of a held parent expired
        std::atomic<long> b_expired_held{0};        // case B: a weak pointer of a held parent's child expired
        std::atomic<long> published_alive{0};       // an object held after one of its weak pointers was published
        std::atomic<long> published_not_expired{0};
        std::atomic<long> published_twice{0};
        std::atomic<long> published_unknown{0};     // a published key that found no entry of the plain map (F1)
        std::atomic<long> lookup_held{0};           // a held child not found in the weak_map
        std::atomic<long> expired_locked{0};
        std::atomic<long> dead_object{0};
        std::atomic<long> hash_changed{0};
        std::atomic<long> unequal_held{0};          // a weak pointer of a held object unequal to it
        std::atomic<long> final_unpublished{0};
        // the nulls of the window
        std::atomic<long> null_then_object{0};
        std::atomic<long> null_own_held{0};
        std::atomic<long> null_child_held{0};
        std::atomic<long> stretches{0};
        std::atomic<uint64_t> stretch_ns_sum{0};
        std::atomic<uint64_t> stretch_ns_max{0};
        std::atomic<long> stretch_hist[40] = {};   // bucket: bit width of the microseconds
        std::atomic<long> stretch_unended{0};
    };

    struct Pair {
        tracked_ptr<Item> p;        // the parent, while this thread keeps it
        weak_ptr<Item> a, b;        // the parent's two cells
        weak_ptr<Item> ca, cb;      // its child's two cells
        size_t hash = 0;
        size_t chash = 0;
        int serial = 0;
        int keep = 0;               // rounds the parent stays kept
    };

    uint64_t now_ns() noexcept {
        return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    SGCL_NOINLINE void scenario_worker(ScenarioCounts& c, int rounds, unsigned seed) {
        sgcl::vector<Pair> live;
        sgcl::vector<Pair> gone;
        weak_map<Item, long> wmap;
        expiry_queue<Item> queue;
        sgcl::map<weak_ptr<Item>, long> watched;   // per watched object: serial * 2 + (0 the parent, 1 the child)
        std::vector<uint8_t> pub;   // per serial: bit 0 the parent's weak pointer published, bit 1 the child's
        long dropped = 0, published = 0;
        uint64_t x = 0x9E3779B97F4A7C15ull * (seed + 1);
        auto next = [&x] {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            return x;
        };
        auto publish = [&](const weak_ptr<Item>& w) {
            ++published;
            if (!w.expired() || w.lock()) {
                c.published_not_expired.fetch_add(1);
            }
            auto it = watched.find(w);
            if (it == watched.end()) {
                c.published_unknown.fetch_add(1);
                return;
            }
            int serial = int(it->second / 2);
            int bit = int(it->second % 2);
            watched.erase(it);
            if (pub[(size_t)serial] & (1 << bit)) {
                c.published_twice.fetch_add(1);
            }
            pub[(size_t)serial] |= uint8_t(1 << bit);
        };
        // a null of the window on `w`, whose object this thread holds: how
        // long until it locks again (the cycle settles); counted, not asserted
        auto stretch = [&](const weak_ptr<Item>& w, const tracked_ptr<Item>& held) {
            auto t0 = now_ns();
            uint64_t t = t0;
            bool ended = false;
            for (int i = 0; i < 20'000'000; ++i) {
                if (w.lock() == held) {
                    ended = true;
                    break;
                }
                if (w.expired()) {
                    break;   // expired while held, for good: counted as A or B by the caller
                }
                if ((i & 63) == 63) {
                    std::this_thread::yield();
                    t = now_ns();
                    if (t - t0 > 20'000'000'000ull) {
                        break;
                    }
                }
            }
            t = now_ns();
            if (!ended) {
                c.stretch_unended.fetch_add(1);
                return;
            }
            auto ns = t - t0;
            c.stretches.fetch_add(1);
            c.stretch_ns_sum.fetch_add(ns);
            auto m = c.stretch_ns_max.load();
            while (ns > m && !c.stretch_ns_max.compare_exchange_weak(m, ns)) {
            }
            c.stretch_hist[std::min<unsigned>(39, (unsigned)std::bit_width(ns / 1000))].fetch_add(1);
        };
        // the parent `l` of pair `g` is held by this thread: everything that must hold of a held object
        auto check_held = [&](Pair& g, const tracked_ptr<Item>& l) {
            if (l->magic != Magic || l->serial != g.serial) {
                c.dead_object.fetch_add(1);
                return;
            }
            tracked_ptr<Item> ch = l->child;
            if (!ch || ch->magic != Magic) {
                c.dead_object.fetch_add(1);
                return;
            }
            if (g.a.expired() || g.b.expired()) {
                c.a_expired_held.fetch_add(1);
            }
            if (g.ca.expired() || g.cb.expired()) {
                c.b_expired_held.fetch_add(1);
            }
            if (pub[(size_t)g.serial]) {
                c.published_alive.fetch_add(1);
            }
            if (hash_of(g.a) != g.hash || hash_of(g.b) != g.hash || hash_of(g.ca) != g.chash || hash_of(g.cb) != g.chash) {
                c.hash_changed.fetch_add(1);
            }
            if (!g.a.expired() && !g.b.expired() && !(g.a == l && g.b == l && g.a == g.b)) {
                c.unequal_held.fetch_add(1);
            }
            if (!g.ca.expired() && !g.cb.expired() && !(g.ca == ch && g.cb == ch && g.ca == g.cb)) {
                c.unequal_held.fetch_add(1);
            }
            auto it = wmap.find(ch);
            if (it == wmap.end() || it->key != ch || it->value != g.serial) {
                c.lookup_held.fetch_add(1);
            }
            for (auto* w : {&g.a, &g.b}) {
                if (!w->expired() && !w->lock()) {
                    c.null_own_held.fetch_add(1);
                    stretch(*w, l);
                }
            }
            for (auto* w : {&g.ca, &g.cb}) {
                if (!w->expired() && !w->lock()) {
                    c.null_child_held.fetch_add(1);
                    stretch(*w, ch);
                }
            }
            c.locks.fetch_add(4, std::memory_order_relaxed);
        };
        auto make = [&] {
            for (int i = 0; i < 48; ++i) {
                Pair n;
                n.serial = (int)pub.size();
                pub.push_back(0);
                n.p = make_tracked<Item>(n.serial);
                tracked_ptr<Item> ch = make_tracked<Item>(-n.serial - 1);
                n.p->child = ch;
                n.ca = ch;
                n.a = n.p;
                n.b = n.p;
                n.cb = ch;
                n.hash = hash_of(n.a);
                n.chash = hash_of(n.ca);
                wmap.insert(ch, n.serial);
                queue.watch(n.p);
                queue.watch(ch);
                watched.try_emplace(weak_ptr<Item>(n.p), 2L * n.serial);
                watched.try_emplace(weak_ptr<Item>(ch), 2L * n.serial + 1);
                live.push_back(n);
            }
            c.made.fetch_add(48, std::memory_order_relaxed);
        };
        auto check_live = [&] {
            for (auto& l : live) {
                check_held(l, l.p);
            }
        };
        auto drop = [&] {
            for (size_t i = 0; i < live.size();) {
                if (live[i].keep > 0) {
                    --live[i].keep;
                    ++i;
                } else if ((next() & 1) || live.size() > 1024) {
                    Pair g = live[i];
                    g.p = nullptr;
                    gone.push_back(g);
                    live[i] = live.back();
                    live.pop_back();
                    ++dropped;
                } else {
                    ++i;
                }
            }
        };
        auto check_gone = [&] {
            for (size_t i = 0; i < gone.size();) {
                Pair& g = gone[i];
                bool ea = g.a.expired();
                bool null_a = false;
                if (ea) {
                    if (g.a.lock()) {
                        c.expired_locked.fetch_add(1);
                    }
                } else if (!(next() & 3)) {
                    tracked_ptr<Item> la = g.a.lock();   // the first cell: it may bring the parent back
                    if (la) {
                        c.revived.fetch_add(1, std::memory_order_relaxed);
                        check_held(g, la);
                    } else {
                        null_a = !g.a.expired();   // the null of the window
                    }
                }
                tracked_ptr<Item> l;
                if (!g.b.expired()) {
                    l = g.b.lock();                     // the second cell
                    c.locks.fetch_add(1, std::memory_order_relaxed);
                } else if (g.b.lock()) {
                    c.expired_locked.fetch_add(1);
                }
                if (l) {
                    c.revived.fetch_add(1, std::memory_order_relaxed);
                    if (null_a) {
                        c.null_then_object.fetch_add(1);
                    }
                    check_held(g, l);
                    if (!(next() & 7)) {   // kept: the object reachable again for some rounds
                        Pair k = g;
                        k.p = l;
                        k.keep = 1 + int(next() & 3);
                        live.push_back(k);
                        gone[i] = gone.back();
                        gone.pop_back();
                        --dropped;
                        c.kept.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                } else if (!g.ca.expired() && !(next() & 3)) {
                    tracked_ptr<Item> ch = g.ca.lock();   // the child alone, through its own cell
                    if (ch) {
                        if (ch->magic != Magic) {
                            c.dead_object.fetch_add(1);
                        }
                        if (g.ca.expired() || g.cb.expired()) {
                            c.b_expired_held.fetch_add(1);
                        }
                        if (pub[(size_t)g.serial] & 2) {
                            c.published_alive.fetch_add(1);
                        }
                    }
                }
                if (gone.size() > 4096 && g.a.expired() && g.b.expired() && g.ca.expired() && g.cb.expired() && pub[(size_t)g.serial] == 3) {
                    gone[i] = gone.back();
                    gone.pop_back();
                    continue;
                }
                ++i;
            }
        };
        for (int r = 0; r < rounds; ++r) {
            off_frame(make);
            off_frame(check_live);
            off_frame(drop);
            collector::clear_stack();
            off_frame(check_gone);
            collector::clear_stack();
            off_frame([&] { queue.drain(publish); });
        }
        // the end: everything dropped, collections until every dropped
        // pair's two watched weak pointers are published, 64 at most
        off_frame([&] {
            for (auto& l : live) {
                Pair g = l;
                g.p = nullptr;
                gone.push_back(g);
                ++dropped;
            }
            live.clear();
        });
        collector::clear_stack();
        for (int i = 0; i < 64 && published < 2 * dropped; ++i) {
            collector::force_collect(true);
            off_frame([&] { queue.drain(publish); });
        }
        long unpublished = 0;
        off_frame([&] {
            for (auto& g : gone) {
                unpublished += pub[(size_t)g.serial] != 3;
            }
        });
        c.final_unpublished.fetch_add(unpublished);
        c.dropped.fetch_add(dropped);
        c.published.fetch_add(published);
    }

    int env_int(const char* name, int fallback) {
        auto e = std::getenv(name);
        return e && *e ? std::atoi(e) : fallback;
    }
}

TEST(WeakTwoPhaseScenario, ManyThreadsParentsAndChildrenBesideCycles) {
    const unsigned cores = std::max(2u, std::thread::hardware_concurrency());
    const unsigned threads = (unsigned)env_int("SGCL_TWOPHASE_THREADS", (int)cores + 2);   // more threads than cores
    const int rounds = env_int("SGCL_TWOPHASE_ROUNDS", std::max(8, int(160 / sanitizer::work_factor)));
    ScenarioCounts c;
    std::atomic<bool> stop_cycles{false};
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < threads; ++t) {
        workers.emplace_back([&c, rounds, t] { scenario_worker(c, rounds, t); });
    }
    std::thread driver([&] {
        while (!stop_cycles.load(std::memory_order_relaxed)) {
            collector::force_collect(true);
            c.cycles.fetch_add(1, std::memory_order_relaxed);
        }
    });
    for (auto& w : workers) {
        w.join();
    }
    stop_cycles = true;
    driver.join();
    std::fprintf(stderr, "TWOPHASE scenario threads=%u made=%ld dropped=%ld published=%ld locks=%ld revived=%ld kept=%ld collections=%ld"
                         " A_expired_held=%ld B_expired_held=%ld published_alive=%ld published_unknown=%ld lookup_held=%ld unequal_held=%ld"
                         " null_then_object=%ld null_own_held=%ld null_child_held=%ld stretches=%ld stretch_unended=%ld stretch_ns_mean=%llu stretch_ns_max=%llu final_unpublished=%ld\n",
                 threads, c.made.load(), c.dropped.load(), c.published.load(), c.locks.load(), c.revived.load(), c.kept.load(), c.cycles.load(),
                 c.a_expired_held.load(), c.b_expired_held.load(), c.published_alive.load(), c.published_unknown.load(), c.lookup_held.load(), c.unequal_held.load(),
                 c.null_then_object.load(), c.null_own_held.load(), c.null_child_held.load(), c.stretches.load(), c.stretch_unended.load(),
                 (unsigned long long)(c.stretches.load() ? c.stretch_ns_sum.load() / (uint64_t)c.stretches.load() : 0), (unsigned long long)c.stretch_ns_max.load(),
                 c.final_unpublished.load());
    std::fprintf(stderr, "TWOPHASE scenario stretch_hist_us");
    for (unsigned i = 0; i < 40; ++i) {
        if (auto n = c.stretch_hist[i].load()) {
            std::fprintf(stderr, " <%llu:%ld", 1ull << i, n);
        }
    }
    std::fprintf(stderr, "\n");
    EXPECT_GT(c.dropped.load(), 0);
    EXPECT_GT(c.cycles.load(), 0);
    EXPECT_EQ(c.a_expired_held.load(), 0) << "a weak pointer of a held object is expired (entry 1198, case A)";
    EXPECT_EQ(c.b_expired_held.load(), 0) << "a weak pointer of an object a held parent holds is expired (entry 1198, case B)";
    EXPECT_EQ(c.published_alive.load(), 0) << "an object was held after one of its weak pointers was published";
    EXPECT_EQ(c.published_not_expired.load(), 0) << "the queue published a weak pointer that was not expired";
    EXPECT_EQ(c.published_twice.load(), 0);
    EXPECT_EQ(c.published_unknown.load(), 0) << "a published key did not find the entry made with its object's other cell (F1)";
    EXPECT_EQ(c.lookup_held.load(), 0) << "a held object was not found in the weak_map";
    EXPECT_EQ(c.unequal_held.load(), 0) << "a weak pointer of a held object was unequal to it";
    EXPECT_EQ(c.expired_locked.load(), 0) << "an expired weak pointer locked";
    EXPECT_EQ(c.dead_object.load(), 0) << "a lock returned a destroyed object";
    EXPECT_EQ(c.hash_changed.load(), 0) << "a hash changed";
    EXPECT_EQ(c.stretch_unended.load(), 0) << "a held object's weak pointer stayed null";
    EXPECT_EQ(c.final_unpublished.load(), 0) << "a dropped object's weak pointer was never published";
}
