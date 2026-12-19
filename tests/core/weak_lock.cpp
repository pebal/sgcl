//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <sgcl/concurrent/intern.h>
#include <sgcl/concurrent/weak_map.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/core/weak_set.h>
#include <sgcl/time/zone.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <utility>

// A weak_ptr::lock() that races with the weak phase (DESIGN 1382, 1393).
// Once the marking has converged the collector's walk blocks the cell of a
// target the marking left unmarked (bit 63, weak_cell.h: WeakBlocked); a
// lock() at a blocked word returns null and writes nothing. A lock() that
// read the plain address and confirmed it under its hazard before the block
// has its object: the hazards and states read after the walk find it, the
// object is marked with all it holds, and the marking runs again. When the
// loop of the marking has ended each blocked cell is decided once: the
// target still unmarked, the expiry bit, for good; marked, the plain
// address back.
//
// The collector is held at a step of the weak phase on a cell by the seam of
// the build with assertions (collector.h: Collector::debug_weak_cell_hook,
// step 0 before the block, 1 and 2 after it, 3 before the settling decides
// the cell and 4 after); a lock is held between its confirming read and its
// barrier (thread.h: debug_hazard_window_hook) or between its barrier and
// the clearing of its hazard (debug_lock_window_hook). In an optimized build
// the stepped cases skip; the boundaries run in every build
// (weak_lock_storm.cpp has the many-thread scenario).
//
// The modes of probe 1176 (WeakLockWins): a lock at step 0, before the
// block, returns the object, and the object keeps every cell it has: a
// weak_ptr does not expire while its object lives and is held, a weak
// container keeps its entry (found, no second entry made, the value under
// the iterator not destroyed by sweep()), one interned object or zone of
// one value. The window modes (WeakLockWindow), at step 1, are what a
// program sees between the block and the settling: lock() is null and
// expired() false; the object dies with the cycle unless a lock before the
// block took it.
namespace {
    using phase = collector::stepper::phase;

    constexpr uint64_t Magic = 0x53474c4f434b4d4bull;   // "SGLOCKMK"
    constexpr int Ids = 16;

    std::atomic<int> destroyed[Ids];
    std::atomic<int> values_destroyed{0};

    void reset_counts() noexcept {
        for (auto& d : destroyed) {
            d.store(0);
        }
        values_destroyed.store(0);
    }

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

    struct Value {
        uint64_t magic = Magic;
        long v = 0;
        Value() noexcept = default;
        explicit Value(long v) noexcept
        : v(v) {
        }
        Value(const Value&) noexcept = default;
        Value& operator=(const Value&) noexcept = default;
        ~Value() {
            *(volatile uint64_t*)&magic = 0;
            values_destroyed.fetch_add(1);
        }
    };

    // Bases and a member at odd addresses (a weak pointer to a part of an
    // object holds the part's address: no low bit of the word is free)
    struct OddA {
        char a = 1;
    };

    struct OddB {
        char b = 2;
    };

    struct OddNode
    : OddA
    , OddB {
        char tail[3] = {3, 4, 5};
        int id = -1;

        explicit OddNode(int id) noexcept
        : id(id) {
        }

        ~OddNode() {
            if (id >= 0 && id < Ids) {
                destroyed[id].fetch_add(1);
            }
        }
    };

    // The test's managed state, held by the test thread's stack
    struct Holder {
        weak_ptr<Node> w[4];
        weak_ptr<OddB> wb;
        weak_ptr<char> wm;
        tracked_ptr<Node> strong;
        vector<tracked_ptr<Node>> others;
        weak_map<Node, Value> map;
        weak_map<Node, long> lmap;
        weak_set<Node> set;
        weak_multimap<Node, Value> multi;
        concurrent::weak_map<Node, Value> cmap;
        concurrent::intern<long> longs;
        concurrent::intern<string> strings;
        expiry_queue<Node> queue;
    };

    // The word of a weak pointer's cell as it is, its bits included: the
    // weak_ptr is one word, the cell's address (weak_ptr.h, its layout)
    template<class T>
    uintptr_t raw_word(const weak_ptr<T>& w) noexcept {
        static_assert(sizeof(weak_ptr<T>) == sizeof(void*));
        auto cell = *reinterpret_cast<const detail::WeakCell* const*>(&w);
        return cell ? (uintptr_t)cell->target.load(std::memory_order_seq_cst) : 0;
    }

    // Forced inline: the clearing runs from the test's own frame (DESIGN
    // 1115, rules_lint W3)
    SGCL_ALWAYS_INLINE void settle(collector::stepper& s) {
        s.full(true);
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
    }
}

#if defined(NDEBUG)
#define SKIP_WITHOUT_SEAMS() GTEST_SKIP() << "the windows are placed by seams of the build with assertions (collector.h: debug_weak_cell_hook; thread.h: debug_hazard_window_hook, debug_lock_window_hook)"
#else
#define SKIP_WITHOUT_SEAMS() (void)0

namespace {
    // a generous safety net, never the assertion: every wait is on a value
    // another thread sets in the scenario's order
    template<class T, class V>
    bool wait_for(const std::atomic<T>& a, V at_least) noexcept {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (a.load(std::memory_order_acquire) < T(at_least)) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    // The scenario's state: in unmanaged memory (not on a scanned stack),
    // raw and hidden addresses only
    struct Script {
        Holder* holder = nullptr;                // raw: the test's tracked_ptr keeps it
        std::atomic<uintptr_t> x{0}, y{0};       // hidden: the objects of the case (x: the cell's target the seam waits on)
        int at = 0;                              // the step the collector is held at
        void (*on_step)(Script&, int) = nullptr; // the seam's work at a step of x's cell (default: at_step)
        std::atomic<bool> armed{false};
        std::atomic<bool> fired{false};
        std::atomic<unsigned> steps{0};          // the steps the seam was called at for x's cell
        std::atomic<unsigned> y_steps{0};        // ... for y's
        std::atomic<int> ready{0};
        std::atomic<int> step{0};                // the test thread (or the seam) asks for a step
        std::atomic<int> done{0};                // the worker has done it
        std::atomic<int> parked{0};              // locks held by a lock-side seam
        std::atomic<int> finished{0};            // locks past it
        std::atomic<bool> until_window{false};   // the collector's seam waits for a lock-side seam instead of done
        std::atomic<bool> in_window{false};      // a lock-side seam holds a lock
        std::atomic<bool> resume{false};
        std::atomic<uintptr_t> r[6] = {};        // hidden: what the worker got
        std::atomic<int64_t> v[8] = {};          // the worker's findings
    };

    std::atomic<Script*> script{nullptr};
    thread_local bool in_op = false;

    void at_step(Script& s, int step) noexcept {
        if (step == s.at && s.armed.exchange(false)) {
            s.fired.store(true);
            s.step.store(1, std::memory_order_release);
            if (s.until_window.load()) {
                wait_for(s.in_window, true);
            } else {
                wait_for(s.done, 1);
            }
        }
    }

    // On the collector's thread, for every cell whose target is unmarked
    void cell_hook(void* target, int step) noexcept {
        auto s = script.load();
        if (!s) {
            return;
        }
        if (hide(target) == s->y.load()) {
            s->y_steps.fetch_or(1u << step);
        }
        if (hide(target) != s->x.load()) {
            return;
        }
        s->steps.fetch_or(1u << step);
        s->on_step(*s, step);
    }

    // A lock held between its confirming read and its barrier
    void hazard_hook(void*& p) noexcept {
        (void)p;
        if (!in_op) {
            return;
        }
        in_op = false;
        auto s = script.load();
        s->parked.fetch_add(1);
        s->in_window.store(true, std::memory_order_release);
        wait_for(s->resume, true);
    }

    // A lock held between its barrier and its last read of the cell
    void lock_window_hook(const void* p) noexcept {
        (void)p;
        if (!in_op) {
            return;
        }
        in_op = false;
        auto s = script.load();
        s->parked.fetch_add(1);
        s->in_window.store(true, std::memory_order_release);
        wait_for(s->resume, true);
    }

    // A worker thread: registered first unless `registered` is false (its
    // first call of the library is then the body's)
    std::thread worker(Script& s, void (*body)(Script&), bool registered = true) {
        return std::thread([&s, body, registered] {
            if (registered) {
                detail::ensure_thread_registered();
            }
            s.ready.fetch_add(1);
            body(s);
        });
    }

    void await_step(Script& s, int n) noexcept {
        wait_for(s.step, n);
    }

    void finish_step(Script& s, int n) noexcept {
        s.done.store(n, std::memory_order_release);
    }

    void run_step(Script& s, int n) noexcept {
        s.step.store(n, std::memory_order_release);
        wait_for(s.done, n);
    }

    // One case: the objects made in a frame of their own (fill), a worker
    // started, one full cycle driven to its sweep with the collector held
    // at a step of the cell of the case's object (x) while the worker does
    // its step 1; then, after the sweep, the worker's step 2 (its findings,
    // what it holds still held), and the end (step 3: the worker drops
    // everything; two full cycles)
    struct Window {
        std::unique_ptr<Script> owned = std::make_unique<Script>();
        Script& s = *owned;
        collector::stepper st;
        tracked_ptr<Holder> holder;
        std::thread t;

        SGCL_ALWAYS_INLINE void prepare(void (*fill)(Script&, Holder&)) {
            reset_counts();
            st.helpers(0);
            settle(st);
            holder = make_tracked<Holder>();
            s.holder = holder.get();
            s.on_step = at_step;
            off_frame([&] { fill(s, *holder); });
            collector::clear_stack(SIZE_MAX);
        }

        void start(void (*body)(Script&), bool registered = true) {
            t = worker(s, body, registered);
            wait_for(s.ready, 1);
        }

        // The cycle under test, to its sweep, the seam armed
        void cycle(int at) {
            s.at = at;
            s.armed = true;
            script = &s;
            detail::Collector::debug_weak_cell_hook = cell_hook;
            EXPECT_EQ(st.advance_to(phase::swept), phase::swept);
            detail::Collector::debug_weak_cell_hook = nullptr;   // the collector stands at a gate
            script = nullptr;
        }

        SGCL_ALWAYS_INLINE void open(void (*fill)(Script&, Holder&), void (*body)(Script&), int at, bool registered = true) {
            prepare(fill);
            start(body, registered);
            cycle(at);
        }

        void after() {
            run_step(s, 2);
        }

        SGCL_ALWAYS_INLINE void close() {
            s.step.store(100, std::memory_order_release);   // past every step a worker waits for
            if (t.joinable()) {
                t.join();
            }
            collector::clear_stack(SIZE_MAX);
            st.finish_cycle();
            settle(st);
        }
    };

    // X, held by two weak pointers alone (w[0], w[1])
    void fill_two(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.w[0] = x;
        h.w[1] = x;
        s.x = hide(x.get());
    }

    // X, held by one weak pointer alone (w[0])
    void fill_one(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.w[0] = x;
        s.x = hide(x.get());
    }
}
#endif

// The twelve modes of probe 1176, one test each: a lock before the
// collector's block of the cell of its object (step 0) returns the
// object, and afterwards the object keeps its cells: what the structure
// built on them answers is what it answered before the cycle
#if !defined(NDEBUG)
namespace {
    // weakptr: two weak pointers of X; the worker locks the first
    void wins_weakptr(Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> x = s.holder->w[0].lock();
        s.r[0] = hide(x.get());
        finish_step(s, 1);
        await_step(s, 2);
        auto& h = *s.holder;
        s.v[0] = x && !h.w[0].expired() && !h.w[1].expired();
        s.v[1] = x && h.w[0].lock() == x && h.w[1].lock() == x;
        s.v[2] = x && x->magic == Magic;
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWins, AWeakPointerKeepsItsObject) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_two, wins_weakptr, 0);
    EXPECT_TRUE(c.s.fired.load()) << "the collector never came to X's cell";
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "the lock took X";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "a weak pointer of X, held, reads expired: its cell was expired behind the lock";
    EXPECT_EQ(c.s.v[1].load(), 1) << "a weak pointer of X, held, locks null";
    EXPECT_EQ(c.s.v[2].load(), 1);
    EXPECT_EQ(destroyed[0].load(), 0);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

// control: the lock only after the cycle (no race): X is gone, its cells
// expired, the lock null
TEST(WeakLockWins, ControlALockAfterTheCycleIsNull) {
    collector::stepper st;
    st.helpers(0);
    settle(st);
    tracked_ptr<Holder> holder = make_tracked<Holder>();
    reset_counts();
    off_frame([&] {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        holder->w[0] = x;
        holder->w[1] = x;
    });
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    EXPECT_EQ(destroyed[0].load(), 1);
    EXPECT_TRUE(holder->w[0].expired());
    EXPECT_TRUE(holder->w[1].expired());
    EXPECT_FALSE(holder->w[0].lock());
    EXPECT_EQ(raw_word(holder->w[0]) & detail::WeakExpired, detail::WeakExpired) << "the address with the expiry bit (DESIGN 1380)";
    EXPECT_EQ(raw_word(holder->w[0]) & detail::WeakBlocked, 0u);
    settle(st);
}

#if !defined(NDEBUG)
namespace {
    void fill_map(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.map.insert(x, Value(1));
        s.x = hide(x.get());
    }

    // the map's own weak pointer and one of the worker's (w[0], made after)
    void fill_map_other(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.map.insert(x, Value(1));
        h.w[0] = x;
        s.x = hide(x.get());
    }

    // What a weak_map answers for a key a lock took: found, one entry, no
    // second one made, nothing swept, the value intact
    void check_map(Script& s, const tracked_ptr<Node>& key) {
        auto& m = s.holder->map;
        s.v[0] = key && m.find(key) != m.end() && m.count(key) == 1 && m.contains(key);
        s.v[1] = key && !m.emplace(key, Value(2)).second;
        s.v[2] = key && m.sweep() == 0 && m.size() == 1;
        auto it = key ? m.find(key) : m.end();
        s.v[3] = it != m.end() && it->value.magic == Magic && it->value.v == 1;
    }

    // wmap: the worker iterates the map (the iterator locks its entry)
    void wins_wmap(Script& s) {
        await_step(s, 1);
        auto& m = s.holder->map;
        tracked_ptr<Node> key;
        for (auto it = m.begin(); it != m.end(); ++it) {
            key = it->key;
        }
        s.r[0] = hide(key.get());
        finish_step(s, 1);
        await_step(s, 2);
        check_map(s, key);
        finish_step(s, 2);
        await_step(s, 3);
    }

    // wmapother: the map holds X; the worker locks a weak pointer of its own
    void wins_wmapother(Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> key = s.holder->w[0].lock();
        s.r[0] = hide(key.get());
        finish_step(s, 1);
        await_step(s, 2);
        check_map(s, key);
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWins, AWeakMapIterationKeepsTheEntry) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_map, wins_wmap, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "find, count, contains miss the entry of a live, held key";
    EXPECT_EQ(c.s.v[1].load(), 1) << "an insertion made a second entry for one object";
    EXPECT_EQ(c.s.v[2].load(), 1) << "sweep() took the entry of a live key for dead";
    EXPECT_EQ(c.s.v[3].load(), 1) << "the value of the entry is gone";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

TEST(WeakLockWins, AWeakMapKeepsAnEntryAnotherWeakPointerLocked) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_map_other, wins_wmapother, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "find, count, contains miss the entry of a live, held key";
    EXPECT_EQ(c.s.v[1].load(), 1) << "an insertion made a second entry for one object";
    EXPECT_EQ(c.s.v[2].load(), 1) << "sweep() took the entry of a live key for dead";
    EXPECT_EQ(c.s.v[3].load(), 1);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    constexpr int SweepKeys = 64;
    constexpr int SweepAt = 23;   // X's place among the keys of the map

    // X among 64 live keys (held by holder.others), each with a value
    void fill_sweep(Script& s, Holder& h) {
        for (int k = 0; k < SweepKeys; ++k) {
            if (k == SweepAt) {
                tracked_ptr<Node> x = make_tracked<Node>(0);
                h.map.emplace(x, Value(SweepAt));
                s.x = hide(x.get());
            }
            h.others.push_back(make_tracked<Node>(100 + k));
            h.map.emplace(h.others.back(), Value(k));
        }
    }

    // wmapsweep: an iterator stands on X's entry, holding X; after the cycle
    // sweep(): the value it refers to is intact, and the walk continued from
    // it reaches every live entry after it
    void wins_wmapsweep(Script& s) {
        await_step(s, 1);
        auto& m = s.holder->map;
        weak_map<Node, Value>::iterator at = m.end();
        int64_t after_x = 0;
        for (auto it = m.begin(); it != m.end(); ++it) {
            if (hide(it->key.get()) == s.x.load()) {
                at = it;
            } else if (at != m.end()) {
                ++after_x;
            }
        }
        s.r[0] = at == m.end() ? hide(nullptr) : hide(at->key.get());
        finish_step(s, 1);
        await_step(s, 2);
        if (at != m.end()) {
            auto before = values_destroyed.load();
            auto swept = m.sweep();
            s.v[0] = swept == 0;
            s.v[1] = values_destroyed.load() == before;
            s.v[2] = ((volatile Value&)at->value).magic == Magic && at->value.v == SweepAt;
            int64_t walked = 0;
            for (auto it = at; ++it != m.end();) {
                ++walked;
            }
            s.v[3] = walked == after_x;
        }
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWins, AWeakMapSweepKeepsTheValueUnderTheIterator) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_sweep, wins_wmapsweep, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "the iterator stood on X's entry";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "sweep() erased the entry an iterator stands on";
    EXPECT_EQ(c.s.v[1].load(), 1) << "sweep() destroyed a value";
    EXPECT_EQ(c.s.v[2].load(), 1) << "the value the iterator refers to was destroyed";
    EXPECT_EQ(c.s.v[3].load(), 1) << "the walk continued from the iterator missed live entries";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    void fill_set(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.set.insert(x);
        s.x = hide(x.get());
    }

    // wset: the worker iterates the set
    void wins_wset(Script& s) {
        await_step(s, 1);
        auto& m = s.holder->set;
        tracked_ptr<Node> key;
        for (auto it = m.begin(); it != m.end(); ++it) {
            key = *it;
        }
        s.r[0] = hide(key.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = key && m.find(key) != m.end() && m.contains(key);
        s.v[1] = key && !m.insert(key).second;
        s.v[2] = key && m.sweep() == 0 && m.size() == 1;
        finish_step(s, 2);
        await_step(s, 3);
    }

    void fill_multi(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.multi.insert(x, Value(1));
        h.multi.insert(x, Value(2));
        s.x = hide(x.get());
    }

    // wmmap: two values of X; the walk stands on X's first entry
    void wins_wmmap(Script& s) {
        await_step(s, 1);
        auto& m = s.holder->multi;
        auto it = m.begin();
        tracked_ptr<Node> key = it == m.end() ? tracked_ptr<Node>() : it->key;
        s.r[0] = hide(key.get());
        finish_step(s, 1);
        await_step(s, 2);
        if (key) {
            auto [a, b] = m.equal_range(key);
            int64_t n = 0;
            for (; a != b; ++a) {
                n += a->value.magic == Magic;
            }
            s.v[0] = m.find(key) != m.end();
            s.v[1] = n == 2;
            s.v[2] = m.sweep() == 0 && m.size() == 2;
            s.v[3] = it->value.magic == Magic;
        }
        finish_step(s, 2);
        await_step(s, 3);
    }

    void fill_cmap(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.cmap.insert(x, Value(1));
        s.x = hide(x.get());
    }

    // cwmap: the worker iterates the concurrent map
    void wins_cwmap(Script& s) {
        await_step(s, 1);
        auto& m = s.holder->cmap;
        tracked_ptr<Node> key;
        for (auto it = m.begin(); it != m.end(); ++it) {
            key = it->key;
        }
        s.r[0] = hide(key.get());
        finish_step(s, 1);
        await_step(s, 2);
        if (key) {
            auto it = m.find(key);
            s.v[0] = it != m.end() && it->value.magic == Magic && it->value.v == 1;
            s.v[1] = !m.try_emplace(key, Value(2)).second;
            s.v[2] = m.sweep() == 0 && m.size() == 1;
        }
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWins, AWeakSetIterationKeepsTheElement) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_set, wins_wset, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "find, contains miss a live, held element";
    EXPECT_EQ(c.s.v[1].load(), 1) << "an insertion made a second element for one object";
    EXPECT_EQ(c.s.v[2].load(), 1) << "sweep() took a live element for dead";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

TEST(WeakLockWins, AWeakMultimapIterationKeepsBothEntries) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_multi, wins_wmmap, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "find misses the entries of a live, held key";
    EXPECT_EQ(c.s.v[1].load(), 1) << "equal_range lost an entry";
    EXPECT_EQ(c.s.v[2].load(), 1) << "sweep() took the entries of a live key for dead";
    EXPECT_EQ(c.s.v[3].load(), 1) << "the value under the iterator was destroyed";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

TEST(WeakLockWins, AConcurrentWeakMapIterationKeepsTheEntry) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_cmap, wins_cwmap, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "find misses the entry of a live, held key";
    EXPECT_EQ(c.s.v[1].load(), 1) << "an insertion made a second entry for one object";
    EXPECT_EQ(c.s.v[2].load(), 1) << "sweep() took the entry of a live key for dead";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    constexpr long Interned = 1277001;
    const char* const InternedText = "weak-lock-mark: one string of its value";
    const char* const Rule = "WLM4WLN,M3.2.0,M11.1.0";   // a TZ string no other test makes

    void fill_intern(Script& s, Holder& h) {
        auto n = h.longs.of(Interned);
        s.x = hide(n.get());
    }

    // intern: of(v) in the window returns X; afterwards of(v) and find(v)
    // return X while it is held
    void wins_intern(Script& s) {
        await_step(s, 1);
        auto& pool = s.holder->longs;
        auto h1 = pool.of(Interned);
        s.r[0] = hide(h1.get());
        finish_step(s, 1);
        await_step(s, 2);
        auto h2 = pool.of(Interned);
        auto f = pool.find(Interned);
        s.v[0] = h1 && h2 == h1 && *h2 == Interned;
        s.v[1] = h1 && f == h1;
        finish_step(s, 2);
        await_step(s, 3);
    }

    void fill_istring(Script& s, Holder& h) {
        string t = h.strings.of(string(InternedText));
        s.x = hide(detail::HandleWord::word(t).get());
    }

    void wins_istring(Script& s) {
        await_step(s, 1);
        auto& pool = s.holder->strings;
        string s1 = pool.of(string(InternedText));
        s.r[0] = hide(detail::HandleWord::word(s1).get());
        finish_step(s, 1);
        await_step(s, 2);
        string s2 = pool.of(string(InternedText));
        s.v[0] = s1.data() == s2.data() && s1 == s2;
        finish_step(s, 2);
        await_step(s, 3);
    }

    // The zone registry's cell of the zone's data: the zone is one word,
    // the data's address (the registry keeps a weak_ptr to it, zone.h)
    uintptr_t zone_word(const time::zone& z) noexcept {
        static_assert(sizeof(time::zone) == sizeof(void*));
        return hide(*reinterpret_cast<const void* const*>(&z));
    }

    void fill_zone(Script& s, Holder&) {
        auto z = time::zone::from_posix(string(Rule));
        s.x = z ? zone_word(*z) : hide(nullptr);
    }

    // zone: from_posix(r) in the window; afterwards from_posix(r) gives the
    // same zone
    void wins_zone(Script& s) {
        await_step(s, 1);
        auto z1 = time::zone::from_posix(string(Rule));
        s.r[0] = z1 ? zone_word(*z1) : hide(nullptr);
        finish_step(s, 1);
        await_step(s, 2);
        auto z2 = time::zone::from_posix(string(Rule));
        s.v[0] = z1 && z2 && *z1 == *z2;
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWins, InternGivesOneObjectOfAValue) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_intern, wins_intern, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "of(v) in the window found X";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "of(v) gave a second object of one value while X lives";
    EXPECT_EQ(c.s.v[1].load(), 1) << "find(v) misses the live X";
    c.close();
#endif
}

TEST(WeakLockWins, InternGivesOneStringOfAValue) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_istring, wins_istring, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "of(v) in the window found X";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "of(v) gave a second string object of one value while X lives";
    c.close();
#endif
}

TEST(WeakLockWins, AZoneOfOneTzStringIsOneZone) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_zone, wins_zone, 0);
    ASSERT_NE(c.s.x.load(), hide(nullptr)) << "from_posix refused the rule";
    EXPECT_TRUE(c.s.fired.load()) << "the collector never came to the zone's cell";
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "from_posix in the window found the zone";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "two zones of one TZ string compare unequal";
    c.close();
#endif
}

// The window between the block and the settling, the collector held right
// after it blocked the cell of X (step 1). What a lock() before the block
// does: step 0 (the modes of probe 1176 above, and the ones below that say
// so)
#if !defined(NDEBUG)
namespace {
    // lock1: a lock in the window is null and writes nothing; nothing took
    // X back, and the cycle expires the cell and sweeps X
    void window_lock1(Script& s) {
        await_step(s, 1);
        auto blocked = (uintptr_t)unhide(s.x.load()) | detail::WeakBlocked;
        s.v[4] = raw_word(s.holder->w[0]) == blocked;
        tracked_ptr<Node> x = s.holder->w[0].lock();
        s.r[0] = hide(x.get());
        s.v[5] = raw_word(s.holder->w[0]) == blocked && !s.holder->w[0].expired();
        finish_step(s, 1);
        await_step(s, 2);
        s.v[1] = s.holder->w[0].expired() && !s.holder->w[0].lock();
        finish_step(s, 2);
        await_step(s, 3);
    }

    // lock0: a lock before the block (step 0) has X; X keeps its cell,
    // which holds the plain address after the cycle
    void window_lock0(Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> x = s.holder->w[0].lock();
        s.r[0] = hide(x.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = x && x->magic == Magic;
        s.v[1] = x && !s.holder->w[0].expired() && s.holder->w[0].lock() == x && raw_word(s.holder->w[0]) == (uintptr_t)x.get();
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, ALockAtTheBlockIsNullAndTheObjectDies) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_one, window_lock1, 1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[4].load(), 1) << "the word read blocked in the window";
    EXPECT_EQ(c.s.r[0].load(), hide(nullptr)) << "the lock at the block returned X";
    EXPECT_EQ(c.s.v[5].load(), 1) << "the lock wrote the cell, or the cell read expired in the window";
    EXPECT_EQ(destroyed[0].load(), 1) << "X, which nothing took back, was not swept by the cycle that blocked its cell";
    c.after();
    EXPECT_EQ(c.s.v[1].load(), 1) << "the cell of a swept object is not expired";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    // raw: X locked and held before the block (step 0); in the window
    // expired() and a second lock
    void raw_step(Script& s, int step) noexcept {
        if (!s.armed.load()) {
            return;
        }
        if (step == 0) {
            s.step.store(1, std::memory_order_release);   // the worker locks and holds X
            wait_for(s.done, 1);
        } else if (step == 1) {
            s.armed = false;
            s.fired = true;
            s.step.store(2, std::memory_order_release);   // expired() and lock() in the window
            wait_for(s.done, 2);
        }
    }

    void window_raw(Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> x = s.holder->w[0].lock();
        s.r[0] = hide(x.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = !s.holder->w[0].expired();
        tracked_ptr<Node> again = s.holder->w[0].lock();
        s.v[1] = x && !again;
        finish_step(s, 2);
        await_step(s, 3);
        s.v[3] = !s.holder->w[0].expired() && s.holder->w[0].lock() == x;
        finish_step(s, 3);
        await_step(s, 4);
    }
}
#endif

// The null that is not final (DESIGN 1393): the object a lock before the
// block took is held, its cell blocked; expired() is false and a second
// lock is null until the cycle has settled, after which it locks again
TEST(WeakLockWindow, AHeldObjectsBlockedCellIsNotExpiredAndLocksAgainAfterTheCycle) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.prepare(fill_one);
    c.s.on_step = raw_step;
    c.start(window_raw);
    c.cycle(1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    EXPECT_EQ(c.s.v[0].load(), 1) << "expired() read true in the window for a held object";
    EXPECT_EQ(c.s.v[1].load(), 1) << "a lock at the block returned the object";
    EXPECT_EQ(destroyed[0].load(), 0) << "the object a lock before the block took was swept";
    run_step(c.s, 3);
    EXPECT_EQ(c.s.v[3].load(), 1) << "the cell of a held object was expired";
    c.s.step.store(4);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    // X among 8 live keys of a weak_map<Node, Value>
    void fill_sweep8(Script& s, Holder& h) {
        for (int k = 0; k < 8; ++k) {
            if (k == 4) {
                tracked_ptr<Node> x = make_tracked<Node>(0);
                h.map.emplace(x, Value(4));
                s.x = hide(x.get());
            }
            h.others.push_back(make_tracked<Node>(200 + k));
            h.map.emplace(h.others.back(), Value(k));
        }
    }

    weak_map<Node, Value>::iterator walk_to_x(Script& s) {
        auto& m = s.holder->map;
        auto it = m.begin();
        while (it != m.end() && hide(it->key.get()) != s.x.load()) {
            ++it;
        }
        return it;
    }

    // sweep: the iterator walked to X before the collector's first step;
    // sweep() in the window
    void sweep_step(Script& s, int step) noexcept {
        raw_step(s, step);
    }

    void window_sweep(Script& s) {
        await_step(s, 1);
        auto it = walk_to_x(s);
        s.r[0] = it == s.holder->map.end() ? hide(nullptr) : hide(it->key.get());
        finish_step(s, 1);
        await_step(s, 2);
        auto before = values_destroyed.load();
        s.v[0] = s.holder->map.sweep() == 0 && values_destroyed.load() == before;
        finish_step(s, 2);
        await_step(s, 3);
        s.v[1] = it != s.holder->map.end() && s.holder->map.sweep() == 0 && ((volatile Value&)it->value).magic == Magic;
        finish_step(s, 3);
        await_step(s, 4);
    }

    // lsweep: an iteration in the window, which passes X's blocked entry
    // over (its key locks to null); sweep() after the cycle erases the
    // entry of X, which nothing took back
    void window_lsweep(Script& s) {
        await_step(s, 1);
        auto it = walk_to_x(s);
        s.r[0] = it == s.holder->map.end() ? hide(nullptr) : hide(it->key.get());
        int64_t visited = 0;
        for (auto e = s.holder->map.begin(); e != s.holder->map.end(); ++e) {
            ++visited;
        }
        s.v[0] = visited;
        finish_step(s, 1);
        await_step(s, 2);
        auto before = values_destroyed.load();
        s.v[1] = s.holder->map.sweep() == 1 && values_destroyed.load() == before + 1 && s.holder->map.size() == 8;
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, ASweepInTheWindowKeepsTheValueUnderTheIterator) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.prepare(fill_sweep8);
    c.s.on_step = sweep_step;
    c.start(window_sweep);
    c.cycle(1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "the iterator stood on X's entry";
    EXPECT_EQ(c.s.v[0].load(), 1) << "sweep() in the window erased or destroyed something";
    run_step(c.s, 3);
    EXPECT_EQ(c.s.v[1].load(), 1) << "after the cycle sweep() destroyed the value under the iterator";
    c.s.step.store(4);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

TEST(WeakLockWindow, AnIterationInTheWindowPassesTheBlockedEntryOver) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_sweep8, window_lsweep, 1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), hide(nullptr)) << "an iteration in the window stood on X's blocked entry";
    EXPECT_EQ(c.s.v[0].load(), 8) << "an iteration in the window visits the 8 live entries and passes X's over";
    EXPECT_EQ(destroyed[0].load(), 1) << "X, which nothing took back, was not swept";
    c.after();
    EXPECT_EQ(c.s.v[1].load(), 1) << "sweep() after the cycle did not erase X's entry alone";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    void fill_lmap(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.lmap.emplace(x, 1);
        s.x = hide(x.get());
    }

    // emplace: X taken from the map's iteration before the collector's first
    // step; emplace(X) in the window
    void window_emplace(Script& s) {
        await_step(s, 1);
        auto& m = s.holder->lmap;
        tracked_ptr<Node> held;
        for (auto it = m.begin(); it != m.end(); ++it) {
            held = it->key;
        }
        s.r[0] = hide(held.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = held && !m.emplace(held, 2).second;
        finish_step(s, 2);
        await_step(s, 3);
        int64_t visits = 0;
        for (auto it = m.begin(); it != m.end(); ++it) {
            visits += it->key == held;
        }
        s.v[1] = visits == 1;
        finish_step(s, 3);
        await_step(s, 4);
    }
}
#endif

TEST(WeakLockWindow, AnInsertionInTheWindowMakesNoSecondEntry) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.prepare(fill_lmap);
    c.s.on_step = raw_step;
    c.start(window_emplace);
    c.cycle(1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    EXPECT_EQ(c.s.v[0].load(), 1) << "emplace in the window made a second entry for X";
    run_step(c.s, 3);
    EXPECT_EQ(c.s.v[1].load(), 1) << "the iteration visits X twice";
    c.s.step.store(4);
    c.close();
#endif
}

#if !defined(NDEBUG)
namespace {
    // intern: X found (and held) before the block; of(v) in the window,
    // where X's entry is blocked and locks to null: a second object of the
    // value is made and entered beside X's entry (the pool's page says a
    // second object of an equal value may be made while the first, taken
    // back, lives); after the cycle of(v) and find(v) give one of the two,
    // both held
    void window_intern(Script& s) {
        await_step(s, 1);
        auto& pool = s.holder->longs;
        auto h1 = pool.find(Interned);
        s.r[0] = hide(h1.get());
        finish_step(s, 1);
        await_step(s, 2);
        auto h2 = pool.of(Interned);
        s.v[0] = h1 && h2 && h2 != h1 && *h2 == Interned && *h1 == Interned;
        finish_step(s, 2);
        await_step(s, 3);
        auto h3 = pool.of(Interned);
        auto f = pool.find(Interned);
        s.v[1] = h1 && (h3 == h1 || h3 == h2) && (f == h1 || f == h2);
        finish_step(s, 3);
        await_step(s, 4);
    }
}
#endif

TEST(WeakLockWindow, InternInTheWindowMakesASecondObjectOfTheValue) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.prepare(fill_intern);
    c.s.on_step = raw_step;
    c.start(window_intern);
    c.cycle(1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    EXPECT_EQ(c.s.v[0].load(), 1) << "of(v) in the window, where X's entry is blocked, gave X or no object of the value";
    run_step(c.s, 3);
    EXPECT_EQ(c.s.v[1].load(), 1) << "of(v) or find(v) after the cycle gave a third object or none";
    c.s.step.store(4);
    c.close();
#endif
}

#if !defined(NDEBUG)
namespace {
    // lock2: the worker and a thread started for it, whose first call of the
    // library is that lock, lock the blocked cell at once
    void window_lock2(Script& s) {
        await_step(s, 1);
        std::atomic<bool> go{false};
        std::atomic<uintptr_t> other{hide(nullptr)};
        std::thread u([&] {
            while (!go.load()) {
                std::this_thread::yield();
            }
            tracked_ptr<Node> mine = s.holder->w[0].lock();
            other = mine && mine->magic == Magic ? hide(mine.get()) : hide(nullptr);
        });
        go = true;
        tracked_ptr<Node> x = s.holder->w[0].lock();
        u.join();
        s.r[0] = hide(x.get());
        s.r[1] = other.load();
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = !x && s.holder->w[0].expired() && !s.holder->w[0].lock();
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, TwoLocksOfTheBlockedCellAreBothNull) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_one, window_lock2, 1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), hide(nullptr)) << "the worker's lock";
    EXPECT_EQ(c.s.r[1].load(), hide(nullptr)) << "the lock of a thread whose first call it is";
    EXPECT_EQ(destroyed[0].load(), 1) << "X, which nothing took back, was not swept";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "the cell of a swept object is not expired";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    // other: two weak pointers of X; the collector held at the first cell's
    // step 1, the worker locks the other one, which the walk has not come
    // to: it takes X back (entry 1198's case A)
    void window_other(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        auto blocked = (uintptr_t)unhide(s.x.load()) | detail::WeakBlocked;
        // the cell the walk has blocked: the one that reads so
        int decided = raw_word(h.w[0]) == blocked ? 0 : 1;
        s.v[4] = raw_word(h.w[decided]) == blocked;
        s.v[0] = !h.w[decided].expired();
        tracked_ptr<Node> x = h.w[1 - decided].lock();
        s.r[0] = hide(x.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[1] = x && !h.w[0].expired() && h.w[0].lock() == x;
        s.v[2] = x && !h.w[1].expired() && h.w[1].lock() == x;
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, ALockThroughTheObjectsOtherCellKeepsBothCells) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_two, window_other, 1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[4].load(), 1) << "one cell read blocked in the window";
    EXPECT_EQ(c.s.v[0].load(), 1) << "the blocked cell read expired";
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[1].load(), 1) << "the cell blocked while the lock took X back was expired";
    EXPECT_EQ(c.s.v[2].load(), 1) << "the cell the lock went through was expired";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    // drop: the only weak pointer of X destroyed while its cell is blocked
    void window_drop(Script& s) {
        await_step(s, 1);
        s.holder->w[0] = nullptr;
        finish_step(s, 1);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, TheOnlyWeakPointerDroppedInTheWindow) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_one, window_drop, 1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(destroyed[0].load(), 1) << "X was not swept by the cycle that blocked its cell";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    // A copy of X's weak pointer assigned another object and one destroyed
    // on the worker while the cell is blocked, then the cell locked through
    // the weak pointer left: null; X dies with the cycle, the other
    // object's new cell locks
    void fill_assign(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        h.w[0] = x;
        h.w[1] = h.w[0];   // the same cell
        h.w[2] = h.w[0];
        h.strong = make_tracked<Node>(2);
        s.x = hide(x.get());
        s.y = hide(h.strong.get());
    }

    void window_assign(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        h.w[1] = h.strong;   // a cell of its own
        h.w[2] = nullptr;
        tracked_ptr<Node> x = h.w[0].lock();
        s.r[0] = hide(x.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = !x && !h.w[0].lock() && h.w[0].expired();
        s.v[1] = hide(h.w[1].lock().get()) == s.y.load();
        s.v[2] = h.w[2].expired() && !h.w[2].lock();
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, CopiesAssignedAndDestroyedWhileTheCellIsBlocked) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_assign, window_assign, 1);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), hide(nullptr)) << "a lock at the block returned X";
    EXPECT_EQ(destroyed[0].load(), 1);
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1);
    EXPECT_EQ(c.s.v[1].load(), 1);
    EXPECT_EQ(c.s.v[2].load(), 1);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

#if !defined(NDEBUG)
namespace {
    // A member and a base at odd addresses: the cell holds the part's
    // address, the block beside it in bit 63 and then the expiry bit in bit
    // 62. Only the base's cell is read in the window: the member's may or
    // may not be blocked yet, and a lock of it before its block would take
    // the object back
    void fill_odd(Script& s, Holder& h) {
        tracked_ptr<OddNode> d = make_tracked<OddNode>(3);
        tracked_ptr<OddB> b = d;
        tracked_ptr<char> m(&d->tail[1]);
        h.wb = b;
        h.wm = m;
        s.x = hide(b.get());
        s.y = hide(m.get());
        s.v[5] = ((uintptr_t)b.get() & 1) && ((uintptr_t)m.get() & 1);
    }

    void window_odd(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        s.v[4] = raw_word(h.wb) == ((uintptr_t)unhide(s.x.load()) | detail::WeakBlocked);
        tracked_ptr<OddB> b = h.wb.lock();
        s.r[0] = hide(b.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = h.wb.expired() && !h.wb.lock() && raw_word(h.wb) == ((uintptr_t)unhide(s.x.load()) | detail::WeakExpired);
        s.v[1] = h.wm.expired() && !h.wm.lock() && raw_word(h.wm) == ((uintptr_t)unhide(s.y.load()) | detail::WeakExpired);
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, AMemberAndABaseAtOddAddresses) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_odd, window_odd, 1);
    EXPECT_EQ(c.s.v[5].load(), 1) << "the base and the member lie at odd addresses";
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[4].load(), 1) << "the odd address with the block beside it";
    EXPECT_EQ(c.s.r[0].load(), hide(nullptr)) << "the base's lock at the block gave the base";
    EXPECT_EQ(destroyed[3].load(), 1) << "the object, which nothing took back, was not swept";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "the base's cell: the odd address with the expiry bit beside it";
    EXPECT_EQ(c.s.v[1].load(), 1) << "the member's cell: the odd address with the expiry bit beside it";
    c.close();
    EXPECT_EQ(destroyed[3].load(), 1);
#endif
}

// A lock under its hazard across the block (held between its confirming
// read and its barrier while the collector blocks its cell): the collector
// reads the hazard after the walk, X is marked, the settling gives the cell
// its address back, and the lock returns X; X lives a cycle more and is
// swept by a later one
#if !defined(NDEBUG)
namespace {
    void hazard_worker(Script& s) {
        await_step(s, 1);
        in_op = true;
        tracked_ptr<Node> x = s.holder->w[0].lock();
        in_op = false;
        s.r[0] = hide(x.get());
        s.finished.fetch_add(1);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockHazard, ALockUnderItsHazardAcrossTheBlockKeepsItsObject) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.prepare(fill_one);
    c.s.until_window = true;
    detail::debug_hazard_window_hook.store(hazard_hook);
    c.start(hazard_worker);
    c.cycle(0);   // the lock confirms the cell before the block
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_TRUE(c.s.in_window.load()) << "the lock never reached its window";
    EXPECT_EQ(destroyed[0].load(), 0) << "X was swept under the lock's hazard";
    EXPECT_FALSE(c.holder->w[0].expired()) << "the cell of an object a lock's hazard held was expired";
    off_frame([&] {   // X's address in a frame of its own: the test's frame, scanned conservatively, would keep X
        EXPECT_EQ(raw_word(c.holder->w[0]), (uintptr_t)unhide(c.s.x.load())) << "the settling did not give the cell its address back";
    });
    script = &c.s;   // the hazard seam reads it until the lock resumes
    c.s.resume.store(true, std::memory_order_release);
    ASSERT_TRUE(wait_for(c.s.finished, 1));
    detail::debug_hazard_window_hook.store(nullptr);
    script = nullptr;
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "the lock under its hazard did not return X";
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

// Two locks of one cell held between their barrier and the clearing of their
// hazard while the collector blocks the word: both return the object, the
// hazards and states read after the walk mark it, and the settling gives
// the cell its address back
#if !defined(NDEBUG)
namespace {
    void two_parked_step(Script& s, int step) noexcept {
        if (!s.armed.load()) {
            return;
        }
        if (step == 0) {
            s.step.store(1, std::memory_order_release);   // both locks to their barrier
            wait_for(s.parked, 2);
        } else if (step == 1) {
            s.armed = false;
            s.fired = true;
            s.v[6] = s.holder ? (int64_t)(raw_word(s.holder->w[0]) == ((uintptr_t)unhide(s.x.load()) | detail::WeakBlocked)) : 0;
            s.resume.store(true, std::memory_order_release);   // both past their barrier, the word blocked
            wait_for(s.finished, 2);
        }
    }

    void parked_locker(Script& s) {
        await_step(s, 1);
        in_op = true;
        tracked_ptr<Node> x = s.holder->w[0].lock();
        in_op = false;
        auto i = s.finished.fetch_add(1);
        s.r[i] = hide(x.get());
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockWindow, TwoLocksPastTheirBarrierKeepTheBlockedCell) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.prepare(fill_one);
    c.s.on_step = two_parked_step;
    script = &c.s;
    detail::debug_lock_window_hook.store(lock_window_hook);
    std::thread second = worker(c.s, parked_locker);
    c.start(parked_locker);
    wait_for(c.s.ready, 2);
    c.cycle(1);
    c.s.resume.store(true, std::memory_order_release);   // set at step 1 already; again here, so that no lock stays parked had the seam not fired
    wait_for(c.s.finished, 2);
    detail::debug_lock_window_hook.store(nullptr);
    EXPECT_EQ(destroyed[0].load(), 0);
    c.s.step.store(100);
    second.join();
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[6].load(), 1) << "the word read blocked while both locks stood past their barrier";
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    EXPECT_EQ(c.s.r[1].load(), c.s.x.load());
    EXPECT_FALSE(c.holder->w[0].expired());
    off_frame([&] {   // X's address in a frame of its own: the test's frame, scanned conservatively, would keep X
        EXPECT_EQ(raw_word(c.holder->w[0]), (uintptr_t)unhide(c.s.x.load())) << "the cell holds the plain address";
    });
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

// No block outlives its cycle's marking: after a forced collection, and at
// every gate of a stepped cycle, no cell reads blocked, and every dying
// object's cell is expired; inside the weak phase every blocked cell stays
// blocked until the settling decides it (the check can see a block)
namespace {
    constexpr int BlockCells = 512;

    struct Cells {
        weak_ptr<Node> w[BlockCells];
        tracked_ptr<Node> keep[BlockCells / 2];
    };

    // half of the targets live (kept), half dying
    SGCL_NOINLINE void fill_cells(Cells& c) {
        for (int i = 0; i < BlockCells; ++i) {
            tracked_ptr<Node> n = make_tracked<Node>();
            c.w[i] = n;
            if (i % 2 == 0) {
                c.keep[i / 2] = n;
            }
        }
    }

    // the cells that read blocked; the dying ones that do not read expired
    std::pair<int, int> count_cells(const Cells& c) {
        int blocked = 0;
        int not_expired = 0;
        for (int i = 0; i < BlockCells; ++i) {
            auto w = raw_word(c.w[i]);
            blocked += (w & detail::WeakBlocked) != 0;
            not_expired += i % 2 == 1 && !(w & detail::WeakExpired);   // decided: the address with the expiry bit
        }
        return {blocked, not_expired};
    }
}

TEST(WeakLockMark, NoBlockAfterAForcedCollection) {
    tracked_ptr<Cells> cells = make_tracked<Cells>();
    off_frame([&] { fill_cells(*cells); });
    collector::clear_stack(SIZE_MAX);
    collector::force_collect(true);
    collector::force_collect(true);
    auto [blocked, not_expired] = count_cells(*cells);
    EXPECT_EQ(blocked, 0);
    EXPECT_EQ(not_expired, 0) << "a dying object's cell was not expired";
    for (int i = 0; i < BlockCells; i += 2) {
        EXPECT_EQ(cells->w[i].lock(), cells->keep[i / 2]);
    }
}

TEST(WeakLockMark, NoBlockAtAnyGateOfASteppedCycle) {
    collector::stepper st;
    st.helpers(0);
    settle(st);
    tracked_ptr<Cells> cells = make_tracked<Cells>();
    off_frame([&] { fill_cells(*cells); });
    collector::clear_stack(SIZE_MAX);
    int blocked = 0;
    for (auto p : {phase::flipped, phase::registered, phase::roots, phase::marked, phase::swept, phase::released}) {
        EXPECT_EQ(st.advance_to(p), p);
        blocked += count_cells(*cells).first;
    }
    EXPECT_EQ(blocked, 0);
    EXPECT_EQ(count_cells(*cells).second, 0) << "a dying object's cell was not expired";
    settle(st);
}

#if !defined(NDEBUG)
namespace {
    std::atomic<long> blocks_seen{0};             // at each block, the cells that read blocked: 1 + 2 + ... + n
    std::atomic<int> blocked_at_settling{-1};     // the cells that read blocked when the settling begins
    std::atomic<const Cells*> blocks_cells{nullptr};

    void count_blocks_hook(void*, int step) noexcept {
        if (step == 1) {
            blocks_seen.fetch_add(count_cells(*blocks_cells.load()).first);
        } else if (step == 3) {
            int none = -1;
            blocked_at_settling.compare_exchange_strong(none, count_cells(*blocks_cells.load()).first);
        }
    }
}
#endif

TEST(WeakLockMark, ABlockLastsToTheSettling) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    collector::stepper st;
    st.helpers(0);
    settle(st);
    tracked_ptr<Cells> cells = make_tracked<Cells>();
    off_frame([&] { fill_cells(*cells); });
    collector::clear_stack(SIZE_MAX);
    blocks_seen = 0;
    blocked_at_settling = -1;
    blocks_cells = cells.get();
    detail::Collector::debug_weak_cell_hook = count_blocks_hook;
    EXPECT_EQ(st.advance_to(phase::marked), phase::marked);
    detail::Collector::debug_weak_cell_hook = nullptr;
    blocks_cells = nullptr;
    constexpr long Dying = BlockCells / 2;
    EXPECT_EQ(blocks_seen.load(), Dying * (Dying + 1) / 2) << "a blocked cell was decided before the settling, or no cell was blocked once";
    EXPECT_EQ(blocked_at_settling.load(), Dying) << "the settling did not begin with every dying object's cell blocked";
    EXPECT_EQ(count_cells(*cells).first, 0);
    EXPECT_EQ(count_cells(*cells).second, 0);
    st.finish_cycle();
    settle(st);
#endif
}

// Entry 1198's cases A and B, which the one-step weak phase left open
// (DESIGN 1277): there a cell decided before a lock took its object back
// stayed expired while the object lived. With the block (DESIGN 1393) no
// cell is decided before the marking has settled: two weak pointers of one
// object, and X holding Y, both weakly held, a lock of X after Y's cell was
// blocked; every cell of a taken-back object gets its address back
// (weak_two_phase.cpp places the same cases in other orders)
#if !defined(NDEBUG)
namespace {
    // the lock through the other cell after the first cell's block
    void two_cells_worker(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        auto blocked = (uintptr_t)unhide(s.x.load()) | detail::WeakBlocked;
        int first = raw_word(h.w[0]) == blocked ? 0 : 1;
        s.v[4] = raw_word(h.w[first]) == blocked && raw_word(h.w[1 - first]) == (uintptr_t)unhide(s.x.load());
        tracked_ptr<Node> x = h.w[1 - first].lock();
        s.r[0] = hide(x.get());
        s.v[3] = x && !h.w[first].lock() && !h.w[first].expired();   // the null that is not final
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = x && x->magic == Magic && !h.w[first].expired() && h.w[first].lock() == x;
        s.v[1] = x && h.w[1 - first].lock() == x;
        finish_step(s, 2);
        await_step(s, 3);
    }

    // Y's cell made first, then X's: X -> Y
    void fill_xy(Script& s, Holder& h) {
        tracked_ptr<Node> y = make_tracked<Node>(1);
        tracked_ptr<Node> x = make_tracked<Node>(0);
        x->next = y;
        h.w[1] = y;
        h.w[0] = x;
        s.x = hide(y.get());   // the seam waits at Y's cell
        s.y = hide(x.get());
    }

    void xy_worker(Script& s) {
        await_step(s, 1);
        auto& h = *s.holder;
        s.v[4] = raw_word(h.w[1]) == ((uintptr_t)unhide(s.x.load()) | detail::WeakBlocked) && !h.w[1].expired();
        s.v[5] = s.y_steps.load();   // X's cell not blocked yet while the collector is held at Y's
        tracked_ptr<Node> x = h.w[0].lock();
        s.r[0] = hide(x.get());
        s.v[3] = x && !h.w[1].lock();                       // Y, held through X, answers null in the window
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = x && x->next && x->next->magic == Magic;   // Y lives, held through X
        s.v[1] = x && !h.w[1].expired() && h.w[1].lock() == x->next;   // its cell has its address back
        s.v[2] = x && h.w[0].lock() == x;                   // X keeps the cell the lock went through
        finish_step(s, 2);
        await_step(s, 3);
    }
}
#endif

TEST(WeakLockPages, AnotherWeakPointerOfAnObjectTakenBackIsNotExpired) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_two, two_cells_worker, 2);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[4].load(), 1) << "after the first cell's block that cell is blocked, the other plain";
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load()) << "a lock through the other cell took X";
    EXPECT_EQ(c.s.v[3].load(), 1) << "the blocked cell of a held object locked, or read expired, in the window";
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "X lives, and the first cell is expired or does not lock to it (entry 1198, case A)";
    EXPECT_EQ(c.s.v[1].load(), 1) << "the cell the lock went through holds X";
    EXPECT_EQ(destroyed[0].load(), 0);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

TEST(WeakLockPages, AWeakPointerOfAnObjectATakenBackObjectHoldsIsNotExpired) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_xy, xy_worker, 2);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.v[5].load(), 0) << "X's cell was blocked before Y's: the case needs Y's first";
    EXPECT_EQ(c.s.v[4].load(), 1) << "Y's cell is blocked and not expired at its step";
    EXPECT_EQ(c.s.r[0].load(), c.s.y.load()) << "the lock of X after Y's cell was blocked took X";
    EXPECT_EQ(c.s.v[3].load(), 1);
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1) << "Y lives, held through X";
    EXPECT_EQ(c.s.v[1].load(), 1) << "Y's cell is expired or does not lock to Y (entry 1198, case B)";
    EXPECT_EQ(c.s.v[2].load(), 1);
    EXPECT_EQ(destroyed[0].load() + destroyed[1].load(), 0);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
    EXPECT_EQ(destroyed[1].load(), 1);
#endif
}

// A thread whose first call of the library is a lock before the block
// registers there and takes its object; a thread that takes it there and
// ends while the collector still stands in the weak phase leaves it kept by
// the cycle (the pass over the states finds its barrier), its cell given its
// address back, the object dying with the next full cycle. At the block
// such a lock is null (ALockAtTheBlockIsNullAndTheObjectDies)
#if !defined(NDEBUG)
namespace {
    void first_call_worker(Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> x = s.holder->w[0].lock();
        s.r[0] = hide(x.get());
        finish_step(s, 1);
        await_step(s, 2);
        s.v[0] = x && s.holder->w[0].lock() == x;
        finish_step(s, 2);
        await_step(s, 3);
    }

    void ending_worker(Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> x = s.holder->w[0].lock();
        s.r[0] = hide(x.get());
        x = nullptr;
        finish_step(s, 1);   // and the thread ends, the collector in the weak phase still
    }
}
#endif

TEST(WeakLockWindow, AThreadWhoseFirstCallIsALockBeforeTheBlock) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_one, first_call_worker, 0, false);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[0].load(), 1);
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

TEST(WeakLockWindow, AThreadEndingInTheWeakPhase) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_one, ending_worker, 0);
    c.t.join();
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    EXPECT_EQ(destroyed[0].load(), 0) << "the object a lock took was swept by that cycle";
    EXPECT_FALSE(c.holder->w[0].expired());
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
    EXPECT_TRUE(c.holder->w[0].expired());
#endif
}

// Two full cycles back to back, a lock before the block in each: each
// object is kept by its cycle, its cell given its address back
TEST(WeakLockWindow, TwoCyclesBackToBackWithALockBeforeTheBlockInEach) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_one, window_lock0, 0);
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    c.after();
    EXPECT_EQ(c.s.v[1].load(), 1);
    // the second object, X still held by the first worker
    auto second = std::make_unique<Script>();
    second->holder = c.holder.get();
    second->on_step = at_step;
    off_frame([&] {
        tracked_ptr<Node> a = make_tracked<Node>(5);
        c.holder->w[3] = a;
        second->x = hide(a.get());
    });
    collector::clear_stack(SIZE_MAX);
    std::thread t2 = worker(*second, [](Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> a = s.holder->w[3].lock();
        s.r[0] = hide(a.get());
        finish_step(s, 1);
        await_step(s, 3);
    });
    wait_for(second->ready, 1);
    c.st.finish_cycle();
    second->at = 0;
    second->armed = true;
    script = second.get();
    detail::Collector::debug_weak_cell_hook = cell_hook;
    EXPECT_EQ(c.st.advance_to(phase::swept), phase::swept);
    detail::Collector::debug_weak_cell_hook = nullptr;
    script = nullptr;
    EXPECT_TRUE(second->fired.load());
    EXPECT_EQ(second->r[0].load(), second->x.load());
    EXPECT_EQ(hide(c.holder->w[3].lock().get()), second->x.load());
    EXPECT_EQ(hide(c.holder->w[0].lock().get()), c.s.x.load());
    EXPECT_EQ(destroyed[0].load() + destroyed[5].load(), 0);
    second->step.store(3);
    t2.join();
    c.close();
    EXPECT_EQ(destroyed[0].load(), 1);
    EXPECT_EQ(destroyed[5].load(), 1);
#endif
}

// A lock from a destructor the sweep runs: a live target is taken, one that
// dies in the same cycle is null (its cell cleared before the sweep)
namespace {
    Holder* sweep_holder = nullptr;   // raw: the test's tracked_ptr keeps it
    std::atomic<uintptr_t> sweep_lock_live{0}, sweep_lock_dead{1};

    struct SweepLocker {
        ~SweepLocker() {
            auto h = sweep_holder;
            if (h) {
                auto a = h->w[2].lock();
                auto b = h->w[3].lock();
                sweep_lock_live.store(hide(a.get()));
                sweep_lock_dead.store(hide(b.get()));
            }
        }
    };
}

TEST(WeakLockSweep, ALockFromADestructorTheSweepRuns) {
    collector::stepper st;
    settle(st);
    tracked_ptr<Holder> holder = make_tracked<Holder>();
    uintptr_t live = 0;
    off_frame([&] {
        holder->strong = make_tracked<Node>(3);
        holder->w[2] = holder->strong;
        live = hide(holder->strong.get());
        tracked_ptr<Node> dead = make_tracked<Node>(4);
        holder->w[3] = dead;
        (void)tracked_ptr<SweepLocker>(make_tracked<SweepLocker>());
    });
    sweep_holder = holder.get();
    sweep_lock_live.store(0);
    sweep_lock_dead.store(1);
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    sweep_holder = nullptr;
    EXPECT_EQ(sweep_lock_live.load(), live);
    EXPECT_EQ(sweep_lock_dead.load(), hide(nullptr));
    holder->strong = nullptr;
    collector::clear_stack(SIZE_MAX);
    settle(st);
}

// The expiry queue: a watched object's node is no weak cell, and the walk
// that publishes it runs after the settling (DESIGN 1407, 1410). A lock
// before the block of the object's cell takes the object: it lives and the
// queue publishes nothing; a lock at the block is null, the object dies in
// that cycle and the queue hands it out once
#if !defined(NDEBUG)
namespace {
    void fill_watched(Script& s, Holder& h) {
        tracked_ptr<Node> x = make_tracked<Node>(0);
        s.x = hide(x.get());
        h.queue.watch(x);
        h.w[0] = x;
    }

    void watched_worker(Script& s) {
        await_step(s, 1);
        tracked_ptr<Node> x = s.holder->w[0].lock();
        s.r[0] = hide(x.get());
        finish_step(s, 1);
        await_step(s, 3);
    }

    SGCL_NOINLINE size_t handed_out(Holder& h) {
        return h.queue.drain([&h](const weak_ptr<Node>& w) {
            EXPECT_TRUE(w.expired());
            EXPECT_TRUE(w == h.w[0]);
        });
    }
}
#endif

TEST(WeakLockExpiry, AWatchedObjectLockedBeforeTheBlockLivesAndIsNotPublished) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_watched, watched_worker, 0);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), c.s.x.load());
    EXPECT_EQ(destroyed[0].load(), 0);
    size_t n = 1;
    off_frame([&] { n = handed_out(*c.holder); });
    EXPECT_EQ(n, 0u) << "the queue published an object a lock took back";
    c.close();
    off_frame([&] { n = handed_out(*c.holder); });
    EXPECT_EQ(n, 1u) << "dead once the worker let go of it: handed out once";
    EXPECT_EQ(destroyed[0].load(), 1);
#endif
}

TEST(WeakLockExpiry, AWatchedObjectLockedAtTheBlockDiesAndIsPublishedOnce) {
    SKIP_WITHOUT_SEAMS();
#if !defined(NDEBUG)
    Window c;
    c.open(fill_watched, watched_worker, 2);
    EXPECT_TRUE(c.s.fired.load());
    EXPECT_EQ(c.s.r[0].load(), hide(nullptr));
    EXPECT_EQ(destroyed[0].load(), 1) << "swept by the cycle that expired its cell";
    size_t n = 0;
    off_frame([&] { n = handed_out(*c.holder); });
    EXPECT_EQ(n, 1u);
    c.close();
    off_frame([&] { n = handed_out(*c.holder); });
    EXPECT_EQ(n, 0u);
#endif
}

// The boundaries of lock() and expired(), in every build
namespace {
    struct Base {
        uint64_t magic = Magic;
        virtual ~Base() = default;
    };

    struct Derived
    : Base {
        int member = 7;
    };
}

TEST(WeakLockBoundaries, EmptyAndMovedFrom) {
    weak_ptr<Node> empty;
    EXPECT_FALSE(empty.lock());
    EXPECT_TRUE(empty.expired());
    tracked_ptr<Node> n = make_tracked<Node>();
    weak_ptr<Node> a = n;
    weak_ptr<Node> b = std::move(a);
    EXPECT_EQ(b.lock().get(), n.get());
    EXPECT_EQ(a.lock().get(), n.get());   // a move of a weak_ptr copies its cell (weak_ptr.h)
    EXPECT_FALSE(a.expired());
    EXPECT_FALSE(b.expired());
    weak_ptr<Node> null = tracked_ptr<Node>();
    EXPECT_FALSE(null.lock());
    EXPECT_TRUE(null.expired());
    EXPECT_EQ(raw_word(b), (uintptr_t)n.get());
}

TEST(WeakLockBoundaries, TheStateOfTheCurrentCycleFreshAndAfterAFlip) {
    collector::stepper st;
    settle(st);
    tracked_ptr<Node> n = make_tracked<Node>();
    weak_ptr<Node> w = n;
    EXPECT_EQ(w.lock().get(), n.get());   // the first lock
    EXPECT_EQ(w.lock().get(), n.get());   // the state current already
    st.finish_cycle();                    // a flip: the state of the other parity
    EXPECT_EQ(w.lock().get(), n.get());   // the first lock of a cycle: the barrier's slow path
    EXPECT_FALSE(w.expired());
    EXPECT_EQ(st.advance_to(phase::flipped), phase::flipped);
    tracked_ptr<Node> fresh = make_tracked<Node>();   // made after the flip: Fresh
    weak_ptr<Node> wf = fresh;
    EXPECT_EQ(wf.lock().get(), fresh.get());
    EXPECT_FALSE(wf.expired());
    EXPECT_EQ(w.lock().get(), n.get());
    st.finish_cycle();
    EXPECT_EQ(wf.lock().get(), fresh.get());
    EXPECT_EQ(raw_word(wf), (uintptr_t)fresh.get());
}

TEST(WeakLockBoundaries, AMemberAndABaseAtOddAddresses) {
    tracked_ptr<Derived> d = make_tracked<Derived>();
    tracked_ptr<Base> base = d;
    weak_ptr<Base> wb = base;
    tracked_ptr<int> member(&d->member);
    weak_ptr<int> wm = member;
    tracked_ptr<OddNode> o = make_tracked<OddNode>(-1);
    tracked_ptr<OddB> ob = o;
    tracked_ptr<char> om(&o->tail[1]);
    weak_ptr<OddB> wob = ob;
    weak_ptr<char> wom = om;
    EXPECT_EQ((uintptr_t)ob.get() & 1, 1u);
    EXPECT_EQ((uintptr_t)om.get() & 1, 1u);
    collector::force_collect(true);
    EXPECT_EQ(wb.lock().get(), static_cast<Base*>(d.get()));
    EXPECT_EQ(wm.lock().get(), &d->member);
    EXPECT_EQ(*wm.lock(), 7);
    EXPECT_EQ(wob.lock().get(), ob.get());
    EXPECT_EQ(wom.lock().get(), om.get());
    EXPECT_EQ(*wom.lock(), 4);
    EXPECT_FALSE(wob.expired());
    EXPECT_FALSE(wom.expired());
}

TEST(WeakLockBoundaries, AnObjectCollectedCyclesAgo) {
    weak_ptr<Node> w;
    std::atomic<uintptr_t> address{0};
    off_frame([&] {
        tracked_ptr<Node> n = make_tracked<Node>();
        w = n;
        address = hide(n.get());
    });
    collector::clear_stack(SIZE_MAX);
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    EXPECT_TRUE(w.expired());
    EXPECT_FALSE(w.lock());
    EXPECT_FALSE(w.lock());
    // the address kept, with the expiry bit, and never written again by the
    // cycles after the one that expired it (DESIGN 1380)
    EXPECT_EQ(raw_word(w), (uintptr_t)unhide(address.load()) | detail::WeakExpired);
}

// The block's bit and the expiry bit are clear in every address of the
// heap's range (heap.cpp asserts it where the range is reserved): a blocked
// or an expired word is no heap address
TEST(WeakLockBoundaries, TheBlockIsNoHeapAddress) {
    tracked_ptr<Node> n = make_tracked<Node>();
    auto base = detail::Heap::globals.base.load();
    auto size = detail::Heap::globals.size.load();
    EXPECT_EQ((base + size - 1) & detail::WeakBlocked, 0u);
    EXPECT_TRUE(detail::Heap::contains(n.get()));
    EXPECT_FALSE(detail::Heap::contains(detail::weak_blocked_word(n.get())));
    EXPECT_EQ(detail::weak_address(detail::weak_blocked_word(n.get())), (void*)n.get());
    EXPECT_EQ(detail::weak_address(nullptr), nullptr);
    EXPECT_EQ((base + size - 1) & detail::WeakExpired, 0u);
    EXPECT_FALSE(detail::Heap::contains(detail::weak_expired_word(n.get())));
    EXPECT_EQ(detail::weak_address(detail::weak_expired_word(n.get())), detail::weak_expired_word(n.get()));
    EXPECT_TRUE(detail::weak_expired(detail::weak_expired_word(n.get())));
    EXPECT_FALSE(detail::weak_expired(n.get()));
    EXPECT_FALSE(detail::weak_expired(detail::weak_blocked_word(n.get())));
}
