//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// The window of the hazard protocol (owner's question, 2026-10-14): a load
// from an atomic word (atomic_word.h: _load), an exchange on it (exchange)
// and weak_ptr::lock publish the address in the thread's hazard pointer,
// read the word again, and only then build the tracked_ptr, whose barrier
// sets the target's state. Between the confirming read and the barrier the
// object is held by the hazard alone; if the word is overwritten meanwhile
// (or the exchange took the object out of it), nothing else may hold it.
//
// The collector's side (src/core/detail/collector.cpp, _main_loop, the
// marking loop, DESIGN 586):
//   round:  _mark_reachable                 the trace reads the words
//           seq_cst fence; _register_threads; _update_hazard_pointers (the snapshot)
//           _unreachable_pages empty (the first round): _mark_updated<true>
//               (the states pass, then _mark_hazard_pointers)
//           else: _mark_updated<false>; _mark_hazard_pointers
//           converged and weak cells blocked (_block_weak_cells: release
//               stores, seq_cst fence): the snapshot again,
//               _mark_updated<false>, _mark_hazard_pointers
//   until a round lists nothing; then the blocked cells settled
//   (_settle_weak_cells).
//
// The argument, case by case:
// - The word read by the trace before it was overwritten: the trace saw the
//   object and marked it.
// - The word found overwritten by the trace of some round: the mutator's
//   seq_cst hazard store and seq_cst confirming read came before the
//   overwrite, so before that trace and before the final round's trace; the
//   fence between that trace and the snapshot makes the snapshot see the
//   hazard (Dekker), and _mark_hazard_pointers marks the object.
// - The hazard cleared before the snapshot: the tracked_ptr was built before
//   the clear (release), its barrier's state store before it, and the
//   snapshot's acquire load of the cleared word orders the states pass after
//   it: the state is seen.
// - weak_ptr::lock: the cell is cleared only in the weak phase, by a seq_cst
//   CAS followed by a seq_cst fence and a hazard snapshot. A lock that read
//   the target back before the clearing has its hazard seen by that snapshot,
//   one that read after it got null.
// Before DESIGN 586 only the first round (and a round after a weak clearing)
// read the hazards, with no seq_cst fence before the snapshot: a hazard
// published after the first snapshot, the word's holder traced only in a
// later round (reachable through a barrier's state found by the first states
// pass: a pointer copied after the stack scan) and the word overwritten (or
// exchanged) before that trace lost the object to the sweep. The tests below
// place exactly that: the mutator's operation at the end of the first round
// (Collector::debug_mark_round_hook), held inside the window
// (detail::debug_hazard_window_hook) while another thread overwrites the
// word, then the cycle driven to the sweep. On the old code Load and
// Exchange failed ("rounds: 1(hazards read) 2", the object swept).
//
// The seams are Debug-only (#if !defined(NDEBUG)); in Release the
// deterministic cases skip, the stress case runs everywhere.
namespace {
    using phase = collector::stepper::phase;

    constexpr uint64_t Magic = 0x5347434c48415a44ull;   // "SGCLHAZD"

    struct Canary {
        static inline std::atomic<const void*> watched = nullptr;   // the object the case holds in the window
        static inline std::atomic<bool> watched_destroyed = false;
        uint64_t magic = Magic;
        ~Canary() {
            magic = 0;
            if (this == watched.load(std::memory_order_relaxed)) {
                watched_destroyed.store(true, std::memory_order_relaxed);
            }
        }
    };

    struct Box {
        atomic<tracked_ptr<Canary>> word;
    };

    struct Holder {
        tracked_ptr<Box> box;
        weak_ptr<Canary> weak;
    };

    enum class Op { load, exchange, lock };

#if !defined(NDEBUG)
    // a generous safety net, never the assertion: every wait is on a flag
    // another thread raises in the scenario's order
    bool wait_for(const std::atomic<bool>& flag) noexcept {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!flag.load(std::memory_order_acquire)) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    // The scenario's state: in unmanaged memory (not on a scanned stack), raw addresses only
    struct Script {
        Op op = Op::load;
        std::atomic<int> ready = 0;            // the mutator threads registered
        std::atomic<bool> go_copy = false;     // after the stack scan: copy holder->box (holder->weak) to the stack
        std::atomic<int> copied = 0;
        std::atomic<bool> armed = false;       // the round hook may start the operation
        std::atomic<bool> go_op = false;       // the mutator's operation, from the end of the first round
        std::atomic<bool> in_window = false;   // the mutator stands between its confirming read and the tracked_ptr
        std::atomic<bool> go_store = false;    // the writer overwrites the word
        std::atomic<bool> stored = false;
        std::atomic<bool> resume = false;      // the mutator builds its tracked_ptr
        std::atomic<bool> abandon = false;     // ... or, the object swept, returns null (the seam nulls the address)
        std::atomic<bool> done = false;
        std::atomic<bool> exit = false;
        std::atomic<uintptr_t> held = 0;       // hidden: the address in the window
        std::atomic<uintptr_t> result = 0;     // hidden: what the operation returned
        std::atomic<uint64_t> result_magic = 0;
        unsigned op_round = 0;                  // written by the collector's thread, read at a gate
        std::vector<std::pair<unsigned, bool>> rounds;   // (round, hazards read): the collector's thread, read at a gate
    };

    Script* script = nullptr;
    thread_local bool in_op = false;

    void round_hook(unsigned round, bool hazards) noexcept {
        auto s = script;
        if (!s) {
            return;
        }
        s->rounds.emplace_back(round, hazards);
        if (round != 1 || !s->armed.exchange(false)) {
            return;
        }
        s->op_round = round;
        s->go_op.store(true, std::memory_order_release);
        if (!wait_for(s->in_window)) {
            return;
        }
        if (s->op == Op::load) {
            s->go_store.store(true, std::memory_order_release);
            wait_for(s->stored);
        }
    }

    void hazard_hook(void*& p) noexcept {
        if (!in_op) {
            return;
        }
        in_op = false;
        auto s = script;
        s->held.store(hide(p));
        s->in_window.store(true, std::memory_order_release);
        wait_for(s->resume);
        if (s->abandon.load()) {
            p = nullptr;
        }
    }

    std::string describe(const Script& s) {
        std::string text = "op after round " + std::to_string(s.op_round) + "; rounds:";
        for (auto [round, hazards] : s.rounds) {
            text += " " + std::to_string(round) + (hazards ? "(hazards read)" : "");
        }
        return text;
    }

    // Forced inline: the clearing runs from the test's own frame, so the
    // words of its earlier calls below it are zeroed; a frame of its own
    // would keep those it never writes (DESIGN 1115, rules_lint W3)
    SGCL_ALWAYS_INLINE void settle(collector::stepper& s) {
        s.full(true);
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
    }

    // The mutator: copies the holder's pointer after the stack scan (the
    // barrier sets the state the first states pass finds), then, at the end
    // of the first round, its operation, held in the window by the seam
    SGCL_NOINLINE void mutator(Script& s, tracked_ptr<Holder>& holder) {
        detail::ensure_thread_registered();
        s.ready.fetch_add(1);
        wait_for(s.go_copy);
        tracked_ptr<Box> box = holder->box;
        weak_ptr<Canary> weak = holder->weak;
        s.copied.fetch_add(1);
        wait_for(s.go_op);
        tracked_ptr<Canary> got;
        in_op = true;
        switch (s.op) {
            case Op::load: got = box->word.load(); break;
            case Op::exchange: got = box->word.exchange(nullptr); break;
            case Op::lock: got = weak.lock(); break;
        }
        in_op = false;
        s.result.store(hide(got.get()));
        s.result_magic.store(got ? got->magic : 0);
        s.done.store(true, std::memory_order_release);
        wait_for(s.exit);
    }

    // The writer: a pointer to the box of its own, copied after the scan
    // like the mutator's; overwrites the word while the mutator is in the window
    SGCL_NOINLINE void writer(Script& s, tracked_ptr<Holder>& holder) {
        detail::ensure_thread_registered();
        s.ready.fetch_add(1);
        wait_for(s.go_copy);
        tracked_ptr<Box> box = holder->box;
        s.copied.fetch_add(1);
        wait_for(s.go_store);
        box->word.store(make_tracked<Canary>());   // the object in the window dropped from the word
        s.stored.store(true, std::memory_order_release);
        wait_for(s.exit);
    }
#endif

    class HazardWindow
    : public testing::TestWithParam<unsigned> {
    protected:
        void run(Op op) {
#if defined(NDEBUG)
            (void)op;
            GTEST_SKIP() << "the window is held open by Debug-only seams (thread.h: debug_hazard_window_hook, collector.h: debug_mark_round_hook)";
#else
            auto owned = std::make_unique<Script>();     // in unmanaged memory: never read as roots
            Script& s = *owned;
            s.op = op;
            collector::stepper st;
            st.helpers(GetParam());
            settle(st);
            Canary::watched = nullptr;
            Canary::watched_destroyed = false;
            tracked_ptr<Holder> holder = make_tracked<Holder>();
            off_frame([&] {
                tracked_ptr<Canary> x = make_tracked<Canary>();
                holder->box = make_tracked<Box>();
                if (op == Op::lock) {
                    holder->weak = x;                     // the target held by the weak cell alone
                } else {
                    holder->box->word = x;                // the target held by the word alone
                }
                Canary::watched = x.get();
            });
            collector::clear_stack(SIZE_MAX);
            std::thread m([&] { mutator(s, holder); });
            std::thread w;
            int threads = 1;
            if (op == Op::load) {
                w = std::thread([&] { writer(s, holder); });
                threads = 2;
            }
            while (s.ready.load() != threads) {
                std::this_thread::yield();
            }
            EXPECT_EQ(st.advance_to(phase::roots), phase::roots);   // every stack scanned: none holds the box
            s.go_copy = true;
            while (s.copied.load() != threads) {
                std::this_thread::yield();
            }
            off_frame([&] { holder->box = nullptr; });           // the box reachable by the copies' states alone
            collector::clear_stack(SIZE_MAX);
            script = &s;
            s.armed = true;
            detail::Collector::debug_mark_round_hook = round_hook;
            detail::debug_hazard_window_hook.store(hazard_hook);
            EXPECT_EQ(st.advance_to(phase::marked), phase::marked);
            const bool held_in_window = s.in_window.load();
            EXPECT_EQ(st.advance_to(phase::swept), phase::swept);
            const bool swept = Canary::watched_destroyed.load();
            const auto log = describe(s);
            detail::Collector::debug_mark_round_hook = nullptr;  // the collector stands at a gate
            s.abandon = swept;
            s.resume = true;
            EXPECT_TRUE(wait_for(s.done));
            detail::debug_hazard_window_hook.store(nullptr);
            script = nullptr;
            EXPECT_TRUE(held_in_window) << "the operation never reached the window; " << log;
            EXPECT_EQ(s.held.load(), hide(Canary::watched.load())) << log;
            EXPECT_FALSE(swept) << "the object held in the window was swept: " << log;
            if (!swept) {
                EXPECT_EQ(s.result.load(), hide(Canary::watched.load())) << log;
                EXPECT_EQ(s.result_magic.load(), Magic) << log;
            }
            s.exit = true;
            m.join();
            if (w.joinable()) {
                w.join();
            }
            st.finish_cycle();
            holder = nullptr;
            Canary::watched = nullptr;
            collector::clear_stack(SIZE_MAX);
            settle(st);
#endif
        }
    };
}

// The load: the word overwritten by another thread while the loader holds
// the old value under its hazard, the box traced only in the second round
TEST_P(HazardWindow, LoadOverwrittenAfterTheFirstRound) {
    run(Op::load);
}

// The exchange: the object taken out of the word by the exchange itself,
// held under the hazard until the returned pointer is built
TEST_P(HazardWindow, ExchangeAfterTheFirstRound) {
    run(Op::exchange);
}

// The lock: the target held by the weak cell alone, the lock's hazard
// published after the first round, the cell cleared by the weak phase
TEST_P(HazardWindow, LockAfterTheFirstRound) {
    run(Op::lock);
}

INSTANTIATE_TEST_SUITE_P(Helpers, HazardWindow, testing::Values(0u, 2u), [](const testing::TestParamInfo<unsigned>& info) {
    return "helpers" + std::to_string(info.param);
});

// The same operations at full speed: readers load and lock, writers store,
// exchange and replace the boxes, a thread asks for cycles; every object an
// operation returns must be alive (its magic intact; in Debug the
// tracked_ptr's constructor also asserts the slot holds an object).
// SGCL_HAZARD_STRESS_MS (default 1500) sets the length.
namespace {
    struct StressBox {
        atomic<tracked_ptr<Canary>> word;
        weak_ptr<Canary> weak;   // set before the box is published, read only after
    };

    struct StressRoot {
        static constexpr unsigned Slots = 64;
        atomic<tracked_ptr<StressBox>> slot[Slots];
    };

    unsigned env_or(const char* name, unsigned fallback) {
        auto e = std::getenv(name);
        return e ? (unsigned)std::atoi(e) : fallback;
    }

    SGCL_NOINLINE tracked_ptr<StressBox> make_box(const tracked_ptr<Canary>& weak_target) {
        tracked_ptr<StressBox> box = make_tracked<StressBox>();
        box->word = make_tracked<Canary>();
        box->weak = weak_target;
        return box;
    }
}

TEST(HazardWindowStress, ReadersWritersAndCyclesKeepEveryReturnedObject) {
    const auto ms = env_or("SGCL_HAZARD_STRESS_MS", 1500);
    tracked_ptr<StressRoot> root = make_tracked<StressRoot>();
    for (unsigned i = 0; i < StressRoot::Slots; ++i) {
        root->slot[i] = make_box(nullptr);
    }
    std::atomic<bool> stop = false;
    std::atomic<size_t> bad = 0, loads = 0, locks = 0, writes = 0, requests = 0;
    auto reader = [&](unsigned seed) {
        std::minstd_rand rng(seed);
        size_t n = 0, l = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            auto box = root->slot[rng() % StressRoot::Slots].load();
            auto c = box->word.load();
            if (c && c->magic != Magic) {
                bad.fetch_add(1);
            }
            auto w = box->weak.lock();
            if (w) {
                ++l;
                if (w->magic != Magic) {
                    bad.fetch_add(1);
                }
            }
            ++n;
        }
        loads.fetch_add(n);
        locks.fetch_add(l);
    };
    auto writer = [&](unsigned seed) {
        std::minstd_rand rng(seed);
        size_t n = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            auto i = rng() % StressRoot::Slots;
            auto old = root->slot[i].load();
            switch (rng() % 3) {
                case 0:   // the word overwritten, the old object dropped (weak-only through boxes made from it)
                    old->word.store(make_tracked<Canary>());
                    break;
                case 1: {   // the word exchanged, the old object checked and made the weak target of a new box
                    auto prev = old->word.exchange(make_tracked<Canary>());
                    if (prev && prev->magic != Magic) {
                        bad.fetch_add(1);
                    }
                    root->slot[i] = make_box(prev);
                    break;
                }
                default: {   // the box replaced
                    auto prev = old->word.load();
                    root->slot[i] = make_box(prev);
                    break;
                }
            }
            ++n;
        }
        writes.fetch_add(n);
    };
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < 4; ++i) {
        threads.emplace_back(reader, 17 + i);
    }
    for (unsigned i = 0; i < 2; ++i) {
        threads.emplace_back(writer, 101 + i);
    }
    threads.emplace_back([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            collector::force_collect(false);
            requests.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    stop = true;
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(bad.load(), 0u) << "an operation returned a destroyed object";
    EXPECT_GT(loads.load(), 0u);
    EXPECT_GT(writes.load(), 0u);
    std::printf("[hazard stress] %zu loads, %zu locks returned an object, %zu writes, %zu cycle requests in %u ms\n",
                loads.load(), locks.load(), writes.load(), requests.load(), ms);
}
