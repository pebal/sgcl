//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/heap.h>   // the epoch, read around a lock to count the ones across a flip
#include <sgcl/core/thread.h>
#include <sgcl/core/weak_ptr.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>
#include <vector>

// The many-thread scenario of a lock() racing with the weak phase (DESIGN
// 1122, 1382, 1393): at least as many threads as the machine has cores, and a
// case with twice as many, locking objects that only weak pointers hold
// while full collections run. No seam: the race runs free, in every build.
// What the two-step weak phase guarantees: a weak pointer is expired only
// when its object is dead, for good; lock() may return null while the
// object lives (the cycle found it unreachable and has not settled), and a
// later lock() may then return it.
//
// WeakLockRace (probe 1237's race program): every object has two weak
// pointers, two cells, made apart in the collector's walk; the lockers lock
// random objects through the second, keep what they get until the round's
// collection has ended, then look at it. Guaranteed, counted:
//   lost        an object held, the cell the lock went through expired (the
//               defect of probe 1176: 62 201 in 802 million locks on the code
//               before its form, in the probe's runs)
//   other_lost  an object held, its other cell expired (entry 1198's case A,
//               which the one-step weak phase left open)
//   bad         a lock gave an object whose destructor had run
//   exp_then    the cell read expired() right after a lock of it gave the object
//   exp_locked  a cell read expired, and the next lock of it gave an object
//   untouched alive  an object no lock went to in its round, alive after the
//               round's collection: the collector kept what nothing held,
//               or a stale word of a frame did (at most 4 a thread a round;
//               the lockers and the main thread clear their dead stack
//               after a round, DESIGN 1667)
// Allowed, printed: null_then, a lock gave null and the next lock of the
// same cell the object; null_held, a cell of a held object locked to null
// when looked at.
//
// WeakLockStorm (package 1194's storm, the decision taken out): pairs X -> Y,
// each held by its weak pointers alone, replaced by half of the threads
// while the other half lock them and a thread runs full collections back to
// back. Guaranteed: no lock takes an object after its cell read expired
// (after_gone); Y's weak pointer is not expired while X, which holds Y, is
// taken (expired_y, entry 1198's case B); an object a lock took is alive
// two collections later, and its cell and its Y's give them again
// (relock_lost, relock_lost_y). Allowed, printed: Y's weak pointer null,
// not expired, while X was taken (null_y).
//
// WeakLockScale: the same over about 20 000 and 80 000 objects, every lock
// that straddles a flip of the epoch counted and its object looked at two
// collections later.
namespace {
    unsigned env_or(const char* name, unsigned fallback) {
        auto e = std::getenv(name);
        return e ? (unsigned)std::atoi(e) : fallback;
    }

    unsigned cores() {
        return std::max(2u, std::thread::hardware_concurrency());
    }

    constexpr uint64_t Magic = 0x53474c4f434b5243ull;   // "SGLOCKRC"

    struct RaceObj {
        uint64_t magic = Magic;

        ~RaceObj() {
            *(volatile uint64_t*)&magic = 0;
        }
    };

    struct RaceBoard {
        vector<weak_ptr<RaceObj>> a;
        vector<weak_ptr<RaceObj>> b;
    };

    struct RaceCounts {
        long locks = 0, won = 0, null_then = 0, exp_then = 0, lost = 0, other_lost = 0, bad = 0, exp_locked = 0, null_held = 0;

        void add(const RaceCounts& r) {
            locks += r.locks;
            won += r.won;
            null_then += r.null_then;
            exp_then += r.exp_then;
            lost += r.lost;
            other_lost += r.other_lost;
            bad += r.bad;
            exp_locked += r.exp_locked;
            null_held += r.null_held;
        }
    };

    // The dead objects made again: the cells a[i] of all of them first, then
    // the cells b[i], so that the two cells of an object lie apart in the
    // walk and a lock through b[i] may come after the walk has passed a[i]
    SGCL_NOINLINE long refill(RaceBoard& board, long objects) {
        if (long(board.b.size()) != objects) {
            board.a.resize(objects);
            board.b.resize(objects);
        }
        vector<tracked_ptr<RaceObj>> fresh;
        vector<long> index;
        for (long i = 0; i < objects; ++i) {
            if (board.b[i].expired()) {
                fresh.push_back(make_tracked<RaceObj>());
                index.push_back(i);
            }
        }
        for (size_t k = 0; k < index.size(); ++k) {
            board.a[index[k]] = fresh[k];
        }
        for (size_t k = 0; k < index.size(); ++k) {
            board.b[index[k]] = fresh[k];
        }
        return long(index.size());
    }

    struct RaceShared {
        std::atomic<bool> run{false};
        std::atomic<bool> stop{false};
        std::atomic<int> active{0};
        std::atomic<bool> counting{false};
        std::atomic<int> work{0};           // the empty steps between a thread's locks, set per round
        std::atomic<long> round_locks{0};   // the locks of the round just ended
        std::atomic<long> totals[9] = {};
        std::vector<std::atomic<unsigned char>> touched;   // an object a lock went to in this round
    };

    void race(unsigned threads) {
        const long objects = env_or("SGCL_WEAK_RACE_OBJECTS", 20000);
        const int rounds = (int)env_or("SGCL_WEAK_RACE_ROUNDS", 12);
        // The empty steps between a thread's locks: from the environment,
        // then raised or halved after every round so that a round makes
        // about one to four locks an object. With many more, every object
        // is locked (and held) before the marking converges, none is found
        // unreachable and no lock races with the weak phase; with far
        // fewer, few do
        RaceShared sh;
        sh.work = (int)env_or("SGCL_WEAK_RACE_WORK", 2000);
        sh.touched = std::vector<std::atomic<unsigned char>>(size_t(objects));
        tracked_ptr<RaceBoard> board = make_tracked<RaceBoard>();
        refill(*board, objects);
        collector::clear_stack();
        std::vector<sgcl::thread> lockers;   // each closure holds the board in its managed node
        for (unsigned t = 0; t < threads; ++t) {
            lockers.emplace_back([&sh, board, objects, t] {
                uint64_t x = 0x9e3779b97f4a7c15ull * uint64_t(t + 1);
                RaceCounts c;
                vector<tracked_ptr<RaceObj>> held;
                vector<long> index;
                while (!sh.stop.load(std::memory_order_relaxed)) {
                    sh.active.fetch_add(1, std::memory_order_seq_cst);
                    if (!sh.run.load(std::memory_order_seq_cst)) {
                        sh.active.fetch_sub(1, std::memory_order_release);
                        std::this_thread::yield();
                        continue;
                    }
                    RaceCounts r;
                    const int work = sh.work.load(std::memory_order_relaxed);
                    while (sh.run.load(std::memory_order_relaxed)) {
                        x ^= x << 13;
                        x ^= x >> 7;
                        x ^= x << 17;
                        long i = long(x % uint64_t(objects));
                        auto& w = board->b[i];
                        ++r.locks;
                        if (!sh.touched[i].load(std::memory_order_relaxed)) {
                            sh.touched[i].store(1, std::memory_order_relaxed);
                        }
                        if (auto p = w.lock()) {
                            r.exp_then += w.expired();
                            r.bad += p->magic != Magic;
                            ++r.won;
                            if (held.size() < 200000) {
                                held.push_back(p);
                                index.push_back(i);
                            }
                        } else {
                            bool gone = w.expired();
                            if (auto again = w.lock()) {
                                ++r.null_then;            // allowed: the null that is not final
                                r.exp_locked += gone;     // never: an expired cell is final
                                r.bad += again->magic != Magic;
                            }
                        }
                        for (int k = 0; k < work; ++k) {
                            asm volatile("" : : : "memory");
                        }
                    }
                    // the round's collection has ended: what this thread holds
                    for (size_t k = 0; k < held.size(); ++k) {
                        long i = index[k];
                        r.bad += held[k]->magic != Magic;
                        // a held object's cell may still be blocked by a cycle
                        // in progress that found it unreachable before the lock
                        // took it back: null then, never expired
                        r.lost += board->b[i].expired();
                        r.other_lost += board->a[i].expired();
                        r.null_held += (!board->b[i].expired() && board->b[i].lock() != held[k]) + (!board->a[i].expired() && board->a[i].lock() != held[k]);
                    }
                    held.clear();
                    index.clear();
                    // The dead stack below this frame cleared before the next
                    // round's collection reads it: a growth of `held` leaves
                    // its old buffer with every word it held (vector.h:
                    // _relocate), and a stale word to it in the frames the
                    // growth ran in kept that buffer and the objects it names
                    // through every later collection (DESIGN 1667: 0 to 66
                    // deaths at 24 threads under the address sanitizer of
                    // Apple clang)
                    collector::clear_stack();
                    sh.round_locks.fetch_add(r.locks, std::memory_order_relaxed);
                    if (sh.counting.load(std::memory_order_relaxed)) {
                        c.add(r);
                    }
                    sh.active.fetch_sub(1, std::memory_order_release);
                }
                long v[9] = {c.locks, c.won, c.null_then, c.exp_then, c.lost, c.other_lost, c.bad, c.exp_locked, c.null_held};
                for (int k = 0; k < 9; ++k) {
                    sh.totals[k].fetch_add(v[k]);
                }
            });
        }
        long died = 0;
        long untouched_alive = 0;   // objects no lock went to in their round and still alive after its collection
        std::string per_round;
        auto cycles0 = collector::get_statistics().cycles;
        for (int round = 0; round <= rounds; ++round) {
            sh.counting.store(round > 0);
            sh.run.store(true, std::memory_order_seq_cst);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            collector::force_collect(true);
            sh.run.store(false, std::memory_order_seq_cst);
            // every locker out of its stretch and done with what it held
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (sh.active.load(std::memory_order_seq_cst) != 0 && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::yield();
            }
            // An object no lock went to in this round was held by nothing
            // but its weak pointers through the round's full collection: it
            // is dead, or a stale word of a frame keeps it (a locker's last
            // lock of the round before: at most a few a thread)
            long kept = 0;
            for (long i = 0; i < objects; ++i) {
                kept += !sh.touched[i].load(std::memory_order_relaxed) && !board->b[i].expired();
                sh.touched[i].store(0, std::memory_order_relaxed);
            }
            long made = refill(*board, objects);
            collector::clear_stack();   // refill's frame: `fresh`, whose buffers name every object it made
            if (round > 0) {
                died += made;
                untouched_alive += kept;
            }
            auto locked = sh.round_locks.exchange(0);
            auto w = sh.work.load();
            {
                char buf[96];
                std::snprintf(buf, sizeof buf, " [%d: work %d, %ld locks, %ld died, %ld untouched alive]", round, w, locked, made, kept);
                per_round += buf;
            }
            if (locked > 4 * objects) {   // up by the excess, at most eight times a round
                sh.work = (int)std::min<long>(long(w) * std::min<long>(8, locked / (2 * objects)), 1 << 24);
            } else if (locked < objects && w > 1) {
                sh.work = w / 2;
            }
        }
        sh.stop = true;
        for (auto& t : lockers) {
            t.join();
        }
        auto cycles = collector::get_statistics().cycles - cycles0;
        long locks = sh.totals[0], won = sh.totals[1], null_then = sh.totals[2], exp_then = sh.totals[3], lost = sh.totals[4], other_lost = sh.totals[5], bad = sh.totals[6];
        long exp_locked = sh.totals[7], null_held = sh.totals[8];
        EXPECT_EQ(lost, 0) << "a cell a lock went through was expired while the lock's object was held";
        EXPECT_EQ(other_lost, 0) << "the object's other cell was expired while the object was held (entry 1198, case A)";
        EXPECT_EQ(bad, 0) << "a lock gave a destroyed object";
        EXPECT_EQ(exp_locked, 0) << "a cell read expired and the next lock of it gave an object";
        EXPECT_EQ(exp_then, 0) << "a cell read expired right after a lock of it gave the object";
        EXPECT_GT(won, 0);
        EXPECT_GT(died, 0) << "no round's collection found an object unreachable; rounds:" << per_round;
        EXPECT_LE(untouched_alive, long(4 * threads) * rounds) << "objects no lock went to outlived their round's collection; rounds:" << per_round;
        std::printf("[weak lock race] %u threads, %ld objects, %d rounds: %zu cycles, %ld locks, %ld took their object, %ld objects died; "
                    "lost %ld other_lost %ld bad %ld exp_then %ld exp_locked %ld; null then the object (allowed) %ld, a held object's cell null (allowed) %ld; last work %d\n",
                    threads, objects, rounds, (size_t)cycles, locks, won, died, lost, other_lost, bad, exp_then, exp_locked, null_then, null_held, sh.work.load());
        std::printf("[weak lock race] %u threads, rounds:%s\n", threads, per_round.c_str());
    }
}

TEST(WeakLockRace, AsManyThreadsAsCores) {
    race(cores());
}

TEST(WeakLockRace, TwiceAsManyThreadsAsCores) {
    race(2 * cores());
}

namespace {
    std::atomic<uint64_t> serials{0};

    struct StormNode {
        tracked_ptr<StormNode> next;
        int value = 7;
        uint64_t serial = serials.fetch_add(1, std::memory_order_relaxed);

        ~StormNode() {
            value = 0;
        }
    };

    struct Pair {
        weak_ptr<StormNode> x;
        weak_ptr<StormNode> y;
        std::atomic<bool> gone{false};   // x read expired after a lock of it returned null
    };

    // Parts of 256 slots each (an object is at most a page)
    template<unsigned Parts>
    struct BoardOf {
        static constexpr unsigned PartSlots = 256;
        static constexpr unsigned Slots = Parts * PartSlots;
        struct Part {
            sgcl::atomic<tracked_ptr<Pair>> slot[PartSlots];
        };
        tracked_ptr<Part> part[Parts];

        BoardOf() {
            for (auto& p : part) {
                p = make_tracked<Part>();
            }
        }

        sgcl::atomic<tracked_ptr<Pair>>& slot(unsigned i) noexcept {
            return part[i / PartSlots]->slot[i % PartSlots];
        }
    };

    using Board = BoardOf<1>;

    SGCL_NOINLINE tracked_ptr<Pair> make_pair() {
        tracked_ptr<StormNode> x = make_tracked<StormNode>();
        x->next = make_tracked<StormNode>();
        tracked_ptr<Pair> p = make_tracked<Pair>();
        p->x = x;
        p->y = x->next;
        return p;
    }

    struct Counts {
        std::atomic<size_t> locks{0};
        std::atomic<size_t> taken{0};
        std::atomic<size_t> null_y{0};          // X taken, Y's weak pointer null, not expired (allowed: printed)
        std::atomic<size_t> expired_y{0};       // X taken, Y's weak pointer expired (entry 1198, case B)
        std::atomic<size_t> after_gone{0};      // an object taken after its cell read expired
        std::atomic<size_t> replaced{0};
        std::atomic<size_t> cycles{0};
        std::atomic<size_t> relocked{0};        // an object a lock took, locked again two collections later
        std::atomic<size_t> relock_lost{0};     // ... not alive, or its cell not giving it
        std::atomic<size_t> relock_lost_y{0};   // ... its Y's cell not giving Y
        std::atomic<size_t> straddled{0};       // locks across a flip of the epoch
        std::atomic<size_t> straddled_taken{0}; // ... of which took their object
    };

    uint32_t epoch_now() noexcept {
        return detail::Heap::globals.epoch.load(std::memory_order_seq_cst);
    }

    // One lock of a pair's X and the checks
    SGCL_NOINLINE tracked_ptr<StormNode> lock_and_check(Pair& p, Counts& c) {
        c.locks.fetch_add(1, std::memory_order_relaxed);
        auto x = p.x.lock();
        if (!x) {
            if (p.x.expired()) {   // a null alone is not final (DESIGN 1393)
                p.gone.store(true, std::memory_order_seq_cst);
            }
            return x;
        }
        c.taken.fetch_add(1, std::memory_order_relaxed);
        if (p.gone.load(std::memory_order_seq_cst)) {
            c.after_gone.fetch_add(1);
        }
        if (p.y.expired()) {
            c.expired_y.fetch_add(1);
        }
        auto y = p.y.lock();
        if (y && (y.get() != x->next.get() || y->value != 7)) {
            c.expired_y.fetch_add(1);   // another object: never
        } else if (!y && !p.y.expired()) {
            c.null_y.fetch_add(1);
        }
        return x;
    }

    // The lockers keep, now and then, an object a lock took across a flip
    // (or any, when not until_seen) and look at it two collections later
    template<class Board>
    void run_storm(unsigned threads, unsigned ms, Counts& c, bool until_seen) {
        tracked_ptr<Board> board = make_tracked<Board>();
        for (unsigned i = 0; i < Board::Slots; ++i) {
            board->slot(i) = make_pair();
        }
        std::atomic<bool> stop{false};
        std::vector<sgcl::thread> pool;   // each closure holds the board in its managed node
        for (unsigned i = 0; i < threads; ++i) {
            if (i % 2 == 0) {
                pool.emplace_back([&stop, &c, board, seed = 17 + i] {
                    std::minstd_rand rng(seed);
                    tracked_ptr<Pair> kept_pair;
                    tracked_ptr<StormNode> kept;
                    size_t kept_at = 0;
                    uint64_t kept_serial = 0;
                    while (!stop.load(std::memory_order_relaxed)) {
                        if (kept && c.cycles.load(std::memory_order_relaxed) >= kept_at + 2) {
                            bool alive = kept->value == 7 && kept->serial == kept_serial;
                            auto x = kept_pair->x.lock();
                            auto y = kept_pair->y.lock();
                            c.relocked.fetch_add(1, std::memory_order_relaxed);
                            if (!alive || x.get() != kept.get()) {
                                c.relock_lost.fetch_add(1);
                            }
                            if (!y || y.get() != kept->next.get()) {
                                c.relock_lost_y.fetch_add(1);
                            }
                            kept = nullptr;
                            kept_pair = nullptr;
                        }
                        auto p = board->slot(rng() % Board::Slots).load();
                        auto before = epoch_now();
                        auto x = lock_and_check(*p, c);
                        bool straddled = epoch_now() != before;
                        if (straddled) {
                            c.straddled.fetch_add(1, std::memory_order_relaxed);
                            c.straddled_taken.fetch_add(x != nullptr, std::memory_order_relaxed);
                        }
                        if (x && !kept && (straddled || (rng() & 255) == 0)) {
                            kept = x;
                            kept_pair = p;
                            kept_at = c.cycles.load(std::memory_order_relaxed);
                            kept_serial = x->serial;
                        }
                    }
                });
            } else {
                pool.emplace_back([&stop, &c, board, seed = 101 + i] {
                    std::minstd_rand rng(seed);
                    while (!stop.load(std::memory_order_relaxed)) {
                        // At most four boards replaced a collection: under the
                        // thread sanitizer the sweep of what unbounded
                        // replacers made took the whole run (689 396 pairs, two
                        // collections in 60 s), and no object was looked at
                        // again two collections later
                        if (c.replaced.load(std::memory_order_relaxed) < (c.cycles.load(std::memory_order_relaxed) + 1) * 4 * Board::Slots) {
                            auto i = rng() % Board::Slots;
                            board->slot(i).store(make_pair());
                            c.replaced.fetch_add(1, std::memory_order_relaxed);
                        }
                        auto p = board->slot(rng() % Board::Slots).load();
                        lock_and_check(*p, c);
                    }
                });
            }
        }
        pool.emplace_back([&stop, &c] {
            while (!stop.load(std::memory_order_relaxed)) {
                collector::force_collect(true);
                c.cycles.fetch_add(1, std::memory_order_relaxed);
            }
        });
        auto start = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        // Past the phase the test waits on its condition: an object looked at
        // again two collections after a lock took it, and for the scale a
        // lock that took its object across a flip. The condition needs about
        // three collections; an optimized build ends one in ~36 ms at 24
        // threads (42 in 1.5 s), so 60 s is a net over a thousand times
        // that, and five times as much under a sanitizer (its slowdown of the
        // collector's work, 5-15x, and its stalls of 65-100 ms)
#if defined(SGCL_TSAN) || defined(SGCL_ASAN)
        constexpr auto net = std::chrono::seconds(300);
#else
        constexpr auto net = std::chrono::seconds(60);
#endif
        while ((!c.relocked.load() || (until_seen && !c.straddled_taken.load())) && std::chrono::steady_clock::now() - start < net) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        stop = true;
        for (auto& t : pool) {
            t.join();
        }
    }

    void expect_storm(const Counts& c) {
        EXPECT_EQ(c.after_gone.load(), 0u) << "a lock took an object after its cell had read expired";
        EXPECT_EQ(c.expired_y.load(), 0u) << "Y's weak pointer was expired, or gave another object, while X, which holds Y, was taken (entry 1198, case B)";
        EXPECT_EQ(c.relock_lost.load(), 0u) << "an object a lock took was not alive, or its cell did not give it, two collections later";
        EXPECT_EQ(c.relock_lost_y.load(), 0u) << "the Y of an object a lock took did not lock two collections later";
        EXPECT_GT(c.cycles.load(), 0u);
        EXPECT_GT(c.relocked.load(), 0u) << "no object a lock took was looked at again";
    }

    void storm(unsigned threads) {
        const auto ms = env_or("SGCL_WEAK_STORM_MS", 1500);
        Counts c;
        run_storm<Board>(threads, ms, c, false);
        expect_storm(c);
        std::printf("[weak lock storm] %u threads, %u ms: %zu full collections, %zu locks (%zu took X), %zu pairs replaced, "
                    "%zu objects locked again two collections later; X taken with Y's weak pointer null (allowed) %zu\n",
                    threads, ms, c.cycles.load(), c.locks.load(), c.taken.load(), c.replaced.load(), c.relocked.load(),
                    c.null_y.load());
    }

    // The scale: Parts * 256 pairs, two objects each, held by weak pointers alone
    template<unsigned Parts>
    void scale() {
        constexpr unsigned Slots = BoardOf<Parts>::Slots;
        const auto ms = env_or("SGCL_WEAK_STORM_MS", 1500);
        auto threads = cores();
        Counts c;
        run_storm<BoardOf<Parts>>(threads, ms, c, true);
        expect_storm(c);
        EXPECT_GT(c.straddled_taken.load(), 0u) << "no lock that took its object straddled a flip";
        std::printf("[weak lock scale] %u objects, %u threads, %u ms: %zu full collections, %zu locks, %zu across a flip "
                    "(%zu took their object), %zu objects looked at again two collections later, %zu pairs replaced; "
                    "X taken with Y's weak pointer null (allowed) %zu\n",
                    2 * Slots, threads, ms, c.cycles.load(), c.locks.load(), c.straddled.load(), c.straddled_taken.load(),
                    c.relocked.load(), c.replaced.load(), c.null_y.load());
    }
}

TEST(WeakLockStorm, AsManyThreadsAsCores) {
    storm(cores());
}

TEST(WeakLockStorm, TwiceAsManyThreadsAsCores) {
    storm(2 * cores());
}

TEST(WeakLockScale, TwentyThousandWeaklyHeldObjects) {
    scale<40>();   // 10 240 pairs: 20 480 objects
}

TEST(WeakLockScale, EightyThousandWeaklyHeldObjects) {
    scale<160>();   // 40 960 pairs: 81 920 objects
}
