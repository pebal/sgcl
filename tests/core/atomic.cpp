//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

TEST(Atomic_Test, LoadStore) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    sgcl::tracked_ptr sp = sgcl::make_tracked<int>(42);
    atomicPtr.store(sp);
    auto loaded = atomicPtr.load();
    ASSERT_TRUE(loaded);
    EXPECT_EQ(*loaded, 42);
}

TEST(Atomic_Test, AssignmentOperator) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    sgcl::tracked_ptr sp = sgcl::make_tracked<int>(42);
    atomicPtr = sp;
    sgcl::tracked_ptr loaded = atomicPtr.load();
    ASSERT_TRUE(loaded);
    EXPECT_EQ(*loaded, 42);
}

TEST(Atomic_Test, CompareExchangeStrong) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    sgcl::tracked_ptr sp1 = sgcl::make_tracked<int>(100);
    atomicPtr.store(sp1);

    sgcl::tracked_ptr expected = sp1;
    sgcl::tracked_ptr sp2 = sgcl::make_tracked<int>(200);
    bool exchanged = atomicPtr.compare_exchange_strong(expected, sp2);
    EXPECT_TRUE(exchanged);
    auto loaded = atomicPtr.load();
    EXPECT_EQ(*loaded, 200);

    expected = sp1;
    exchanged = atomicPtr.compare_exchange_strong(expected, sp1);
    EXPECT_FALSE(exchanged);
    EXPECT_EQ(expected, sp2);
}

TEST(Atomic_Test, Exchange) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    sgcl::tracked_ptr sp1 = sgcl::make_tracked<int>(1);
    sgcl::tracked_ptr sp2 = sgcl::make_tracked<int>(2);
    EXPECT_EQ(atomicPtr.exchange(sp1), nullptr);   // the old value: null
    sgcl::tracked_ptr old = atomicPtr.exchange(sp2);
    EXPECT_EQ(old, sp1);
    EXPECT_EQ(*old, 1);
    EXPECT_EQ(*atomicPtr.load(), 2);
    old = atomicPtr.exchange(nullptr);
    EXPECT_EQ(old, sp2);
    EXPECT_EQ(atomicPtr.load(), nullptr);
    // the value exchanged out is held: its object lives while old does
    old = atomicPtr.exchange(sgcl::make_tracked<int>(3));
    sgcl::tracked_ptr taken = atomicPtr.exchange(nullptr);
    sgcl::collector::force_collect(true);
    EXPECT_EQ(*taken, 3);
}

TEST(Atomic_Test, CompareExchangeWeak) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    sgcl::tracked_ptr sp1 = sgcl::make_tracked<int>(300);
    atomicPtr.store(sp1);

    sgcl::tracked_ptr expected = sp1;
    sgcl::tracked_ptr sp2 = sgcl::make_tracked<int>(400);
    while(!atomicPtr.compare_exchange_weak(expected, sp2));
    sgcl::tracked_ptr loaded = atomicPtr.load();
    EXPECT_EQ(*loaded, 400);
}

TEST(Atomic_Test, IsLockFree) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    bool lockFree = atomicPtr.is_lock_free();
    EXPECT_TRUE(lockFree == true);
}

TEST(Atomic_Test, WaitNotifyOne) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    sgcl::tracked_ptr sp1 = sgcl::make_tracked<int>(1);
    sgcl::tracked_ptr sp2 = sgcl::make_tracked<int>(2);
    atomicPtr.store(sp1);

    sgcl::atomic<bool> threadWoke{false};

    std::thread t([&]{
        atomicPtr.wait(sp1);
        threadWoke.store(true);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_FALSE(threadWoke.load());

    atomicPtr.store(sp2);
    atomicPtr.notify_one();

    t.join();
    EXPECT_TRUE(threadWoke.load());
}

TEST(Atomic_Test, WaitNotifyAll) {
    sgcl::atomic<sgcl::tracked_ptr<int>> atomicPtr;
    sgcl::tracked_ptr sp1 = sgcl::make_tracked<int>(1);
    sgcl::tracked_ptr sp2 = sgcl::make_tracked<int>(2);
    atomicPtr.store(sp1);

    sgcl::atomic<int> wakeCount{0};

    auto waitFunc = [&]{
        atomicPtr.wait(sp1);
        wakeCount.fetch_add(1);
    };

    std::thread t1(waitFunc);
    std::thread t2(waitFunc);

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(wakeCount.load(), 0);

    atomicPtr.store(sp2);
    atomicPtr.notify_all();

    t1.join();
    t2.join();

    EXPECT_EQ(wakeCount.load(), 2);
}

// DESIGN 1137 and 1122: the operations that store a value, taken by
// reference, under many threads at once (twice the cores, at least 32) with
// full collections running meanwhile: a store, an exchange and a
// compare-exchange of words shared by all, atomic_ref's store into plain
// words of a managed object, the handle's store, exchange and
// compare-exchange, and a Treiber stack whose every node is pushed once and
// popped at most once. A value read from any of them is an object never
// destroyed (an item's destructor clears its check, a string's text is the
// one it was made with), and the stack loses and doubles nothing.
namespace {
    struct ManyItem {
        long id;
        long check;
        explicit ManyItem(long id)
        : id(id), check(~id) {
        }
        ~ManyItem() {
            check = 0;
        }
    };

    struct ManyNode {
        long id;
        sgcl::tracked_ptr<ManyNode> next;
    };

    struct ManyShared {
        static constexpr int Words = 16;
        sgcl::array<sgcl::atomic<sgcl::tracked_ptr<ManyItem>>, Words> words;
        sgcl::array<sgcl::tracked_ptr<ManyItem>, Words> plain;
        sgcl::array<sgcl::atomic<sgcl::string>, Words> texts;
        sgcl::atomic<sgcl::tracked_ptr<ManyNode>> head;
    };

    bool whole(const sgcl::tracked_ptr<ManyItem>& p) {
        return !p || p->check == ~p->id;
    }

    bool whole(const sgcl::string& s) {
        const sgcl::string_view v = s;
        return v.empty() || (v.size() == 24 && v.find_first_not_of(v[0]) == sgcl::string_view::npos);
    }
}

TEST(Atomic_Test, ManyThreadsStoreExchangeAndCompareExchangeWithCollections) {
    const int threads = std::max(32, 2 * int(std::max(1u, std::thread::hardware_concurrency())));
    constexpr int Rounds = 10000;
    sgcl::tracked_ptr<ManyShared> shared = sgcl::make_tracked<ManyShared>();
    std::atomic<int> running{threads};
    std::atomic<long> broken{0};
    std::vector<std::vector<long>> popped(threads);   // plain ids, per thread
    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t) {
        ts.emplace_back([&, t] {
            long bad = 0;
            for (int r = 0; r < Rounds; ++r) {
                const long id = long(t) * Rounds + r;
                const int k = (r + t) % ManyShared::Words;
                sgcl::tracked_ptr<ManyItem> mine = sgcl::make_tracked<ManyItem>(id);
                auto& w = shared->words[k];
                w.store(mine, std::memory_order_release);
                sgcl::tracked_ptr<ManyItem> old = w.exchange(mine, std::memory_order_acq_rel);
                bad += !whole(old);
                sgcl::tracked_ptr<ManyItem> e = w.load(std::memory_order_acquire);
                bad += !whole(e);
                if (!w.compare_exchange_strong(e, mine, std::memory_order_acq_rel)) {
                    bad += !whole(e);
                }
                sgcl::atomic_ref<sgcl::tracked_ptr<ManyItem>> view(shared->plain[k]);
                view.store(mine, std::memory_order_release);
                bad += !whole(view.load(std::memory_order_acquire));

                const sgcl::string text = sgcl::string(std::string(24, char('a' + id % 26)));
                auto& h = shared->texts[k];
                h.store(text, std::memory_order_release);
                bad += !whole(h.exchange(text, std::memory_order_acq_rel));
                sgcl::string expected = h.load(std::memory_order_acquire);
                bad += !whole(expected);
                if (!h.compare_exchange_weak(expected, text, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    bad += !whole(expected);
                }

                sgcl::tracked_ptr<ManyNode> n = sgcl::make_tracked<ManyNode>(id);
                n->next = shared->head.load(std::memory_order_relaxed);
                while (!shared->head.compare_exchange_weak(n->next, n, std::memory_order_release)) {
                }
                if (r % 2) {
                    sgcl::tracked_ptr<ManyNode> top = shared->head.load(std::memory_order_acquire);
                    while (top && !shared->head.compare_exchange_weak(top, top->next, std::memory_order_acquire)) {
                    }
                    if (top) {
                        popped[t].push_back(top->id);
                    }
                }
            }
            broken.fetch_add(bad);
            running.fetch_sub(1);
        });
    }
    int collections = 0;
    do {   // at least one full collection while the workers run or after they end (not a scheduling outcome)
        sgcl::collector::force_collect(true);
        ++collections;
    } while (running.load() > 0);
    for (auto& t : ts) {
        t.join();
    }
    sgcl::collector::force_collect(true);
    EXPECT_EQ(broken.load(), 0);
    EXPECT_GE(collections, 1);
    std::vector<int> seen(size_t(threads) * Rounds, 0);
    for (auto& ids : popped) {
        for (long id : ids) {
            ++seen[size_t(id)];
        }
    }
    for (sgcl::tracked_ptr<ManyNode> n = shared->head.load(); n; n = n->next) {
        ++seen[size_t(n->id)];
    }
    long lost = 0;
    long doubled = 0;
    for (int c : seen) {
        lost += c == 0;
        doubled += c > 1;
    }
    EXPECT_EQ(lost, 0);
    EXPECT_EQ(doubled, 0);
    for (int k = 0; k < ManyShared::Words; ++k) {
        EXPECT_TRUE(whole(shared->words[k].load()));
        EXPECT_TRUE(whole(shared->plain[k]));
        EXPECT_TRUE(whole(shared->texts[k].load()));
    }
}

// DESIGN 1377: an object a unique_ptr hands to an atomic word has left its
// unique state before the word holds it. The removed
// store(unique_ptr<T>&&) released it on the shared word itself, in two
// states around it (Releasing, the word, the card, the released state), so a
// thread that read the word between the two found the object Releasing, and
// its load or exchange copied it through the ordinary barrier, which stores
// the reachable state over Releasing; the releasing thread's last store then
// landed on whatever the slot held by then. Writers store new objects
// through every form that takes a unique_ptr (atomic's store and operator=,
// atomic_ref's store and operator=), each form into a word of its own, at
// least as many writers as cores; as many readers sample the words with
// the plain read a load starts with and read the state of the object found
// (page.h: state_of). A stepper stands for the whole run: no cycle runs, so
// no slot is freed or reused, and an address read from a word is an object
// stored there. On the old code the readers find objects Releasing (the
// figures in the failure message); on this code an object read from a word
// is never Releasing nor unique.
namespace {
    struct ReleaseWords {
        sgcl::atomic<sgcl::tracked_ptr<long>> stored;
        sgcl::atomic<sgcl::tracked_ptr<long>> assigned;
        sgcl::tracked_ptr<long> ref_stored;
        sgcl::tracked_ptr<long> ref_assigned;
    };

    constexpr int ReleaseForms = 4;

    // The word of a form, read as the hazard loop of a load reads it first
    // (atomic_word.h: _load), before any barrier
    const void* sample_word(const ReleaseWords& w, int form) {
        const void* word = form == 0 ? static_cast<const void*>(&w.stored)
                         : form == 1 ? static_cast<const void*>(&w.assigned)
                         : form == 2 ? static_cast<const void*>(&w.ref_stored)
                         : static_cast<const void*>(&w.ref_assigned);
        return static_cast<const sgcl::detail::Pointer*>(word)->load(std::memory_order_acquire);
    }

    void store_new(ReleaseWords& w, int form, long i) {
        switch (form) {
        case 0:
            w.stored.store(sgcl::make_tracked<long>(i), std::memory_order_release);
            break;
        case 1:
            w.assigned = sgcl::make_tracked<long>(i);
            break;
        case 2:
            sgcl::atomic_ref<sgcl::tracked_ptr<long>>(w.ref_stored).store(sgcl::make_tracked<long>(i), std::memory_order_release);
            break;
        default:
            sgcl::atomic_ref<sgcl::tracked_ptr<long>>(w.ref_assigned) = sgcl::make_tracked<long>(i);
            break;
        }
    }
}

TEST(Atomic_Test, ManyThreadsStoreFromAUniquePtrPublishNoReleasingObject) {
    const int writers = std::max(16, int(std::max(1u, std::thread::hardware_concurrency())));
    const int readers = writers;
    constexpr long Stores = 100000;   // per writer
    sgcl::tracked_ptr<ReleaseWords> words = sgcl::make_tracked<ReleaseWords>();
    ReleaseWords& w = *words;   // held by `words` for the whole test
    long samples = 0;
    long releasing[ReleaseForms] = {};
    long unique = 0;
    long stores_at_first = -1;
    {
        sgcl::collector::stepper hold;   // no cycle while it exists
        std::atomic<int> writing{writers};
        std::atomic<long> progress{0};   // stores done, in steps of 1024
        std::atomic<long> sampled{0};
        std::atomic<long> found[ReleaseForms] = {};
        std::atomic<long> found_unique{0};
        std::atomic<long> first{-1};
        std::vector<std::thread> ts;
        for (int t = 0; t < writers; ++t) {
            ts.emplace_back([&, t] {
                const int form = t % ReleaseForms;
                for (long i = 0; i < Stores; ++i) {
                    store_new(w, form, i);
                    if ((i & 1023) == 1023) {
                        progress.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                writing.fetch_sub(1, std::memory_order_release);
            });
        }
        for (int t = 0; t < readers; ++t) {
            ts.emplace_back([&] {
                long n = 0;
                long seen[ReleaseForms] = {};
                long seen_unique = 0;
                do {
                    for (int f = 0; f < ReleaseForms; ++f) {
                        if (const void* p = sample_word(w, f)) {
                            const auto s = sgcl::detail::Page::state_of(p);
                            if (sgcl::detail::State(s & ~sgcl::detail::State::Parity) == sgcl::detail::State::Releasing) {
                                ++seen[f];
                                long none = -1;
                                first.compare_exchange_strong(none, progress.load(std::memory_order_relaxed) * 1024, std::memory_order_relaxed);
                            }
                            seen_unique += sgcl::detail::Page::is_unique_state(s);
                            ++n;
                        }
                    }
                } while (writing.load(std::memory_order_acquire) > 0);
                sampled.fetch_add(n, std::memory_order_relaxed);
                for (int f = 0; f < ReleaseForms; ++f) {
                    found[f].fetch_add(seen[f], std::memory_order_relaxed);
                }
                found_unique.fetch_add(seen_unique, std::memory_order_relaxed);
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        samples = sampled.load();
        for (int f = 0; f < ReleaseForms; ++f) {
            releasing[f] = found[f].load();
        }
        unique = found_unique.load();
        stores_at_first = first.load();
    }
    const long total = releasing[0] + releasing[1] + releasing[2] + releasing[3];
    EXPECT_EQ(total, 0) << "objects found Releasing in an atomic word: atomic store " << releasing[0] << ", atomic operator= " << releasing[1]
                        << ", atomic_ref store " << releasing[2] << ", atomic_ref operator= " << releasing[3] << "; " << samples << " samples of "
                        << long(writers) * Stores << " stores by " << writers << " writers and " << readers << " readers; the first after about "
                        << stores_at_first << " stores";
    EXPECT_EQ(unique, 0);
    EXPECT_GT(samples, 0);
    for (int f = 0; f < ReleaseForms; ++f) {
        EXPECT_NE(sample_word(w, f), nullptr);
    }
    EXPECT_EQ(*w.stored.load(), Stores - 1);
    EXPECT_EQ(*w.assigned.load(), Stores - 1);
}
