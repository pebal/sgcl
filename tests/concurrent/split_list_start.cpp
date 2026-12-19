//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// begin() and empty() of the split-ordered list under concurrent::map,
// set, weak_map, weak_set and intern (detail/split_list.h: _first), and
// the buckets in use following the elements down (DESIGN 800, 864). The
// dummy node of every bucket ever used stayed in the list for good;
// begin() and empty() walked them all from the head, so that after a map
// of n elements was emptied each call cost O(n) (3.5 ms at 100 000, 15 ms
// at 400 000) and a loop `while (!m.empty()) m.erase(m.begin())` was
// quadratic (DESIGN 798). They now walk from a start that a long walk
// moves up and an insertion before it moves down; the buckets in use are
// a count that an erasure lowers, one word, once the elements fall below
// a quarter of them (the array never shrinks), and the dummies of the
// buckets given up are dead: taken out of the list, as erased elements
// are, by the next insertion, erasure or traversal that passes them, each
// once, their slots released, so that no erasure walks the list and the
// memory of a peak returns (DESIGN 864; DESIGN 800's shrink walked the
// list twice inside the erasure that tripped it). The weak containers'
// sweep, a walk of all the buckets, waits for as many insertions as there
// are buckets in use, not only entries.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/concurrent/split_list_check.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using Check = concurrent::detail::SplitListCheck;

    template<class M>
    std::vector<int> sorted_keys(const M& m) {
        std::vector<int> keys;
        for (auto& e : m) {
            if constexpr (requires { e.first; }) {
                keys.push_back(e.first);
            } else {
                keys.push_back(e);
            }
        }
        std::sort(keys.begin(), keys.end());
        return keys;
    }

    template<class M>
    void fill_and_erase(M& m, int n) {
        for (int i = 0; i < n; ++i) {
            if constexpr (requires { typename M::mapped_type; }) {
                m.insert({i, i});
            } else {
                m.insert(i);
            }
        }
        for (int i = 0; i < n; ++i) {
            m.erase(i);
        }
    }

    // A thousand calls: above the meter's resolution for the cheap form,
    // a few hundred milliseconds for the walk over 20 000 dummies
    constexpr int Calls = 1000;
    constexpr int Emptied = 20'000;
    constexpr int Few = 64;
    const linearity::Options Ratio{.repeats = 3, .attempts = 2};

    struct Node {
        explicit Node(int v)
        : value(v) {
        }
        int value;
    };

    // The live objects whose type's name holds both parts (a list's node
    // type and the hash's name: the test's own list among the others of
    // the process), after a full cycle (tests/types.h: live_objects_named)
    size_t live_named(const char* part, const char* also) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            std::string name = s.type->name();
            if (name.find(part) != std::string::npos && name.find(also) != std::string::npos) {
                n += s.live_objects;
            }
        }
        return n;
    }

    // The pages of the dummies of the lists whose type's name holds `part`
    // (the hash's name, the key's), after a full cycle: what a peak of
    // dummies left in the heap
    size_t dummy_pages_named(const char* part) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            std::string name = s.type->name();
            if (name.find("DummyNode") != std::string::npos && name.find(part) != std::string::npos) {
                n += s.pages;
            }
        }
        return n;
    }

    // A hash that scatters the keys over the buckets, std::hash<int> being
    // the identity: the hard case of the memory a peak leaves (DESIGN 800),
    // where the dummies made while the array had 2n slots lie on every
    // page, so that none of their pages is free until all of them are
    // retired
    struct MixingHash {
        size_t operator()(int k) const noexcept {
            uint64_t x = uint64_t(uint32_t(k)) * 0x9E3779B97F4A7C15ull;
            return size_t(x ^ (x >> 29));
        }
    };

    // The identity hash under a name of its own, so that a count of the
    // list's nodes by type name is the test's list alone
    struct FreshHash {
        size_t operator()(int k) const noexcept {
            return size_t(uint32_t(k));
        }
    };

    // The identity hash under another name: the list of the memory test
    // whose start stays above the head (TheMemoryOfAPeakReturns)
    struct StartAboveHash {
        size_t operator()(int k) const noexcept {
            return size_t(uint32_t(k));
        }
    };

    // A map after a peak, with keys kept in buckets the lowering gives up:
    // the keys 0 to 32767 put in (32768 buckets, every one with a dummy)
    // and all but the 64 keys 511 mod 512 erased, so that the buckets in
    // use fall to 256 (bit_floor(4 * 64)) and the kept keys lie in buckets
    // 511, 1023, ... of the peak's count, whose dummies are dead: the
    // array keeps its 32768 slots, the dummies of the buckets 256 and up
    // stay in the list until something passes them
    void peak_with_64_kept(concurrent::map<int, int>& m) {
        constexpr int n = 32768;
        for (int k = 0; k < n; ++k) {
            m.insert({k, k});
        }
        EXPECT_EQ(m.bucket_count(), size_t(n));
        for (int k = 0; k < n; ++k) {
            if ((k & 511) != 511) {
                m.erase(k);
            }
        }
        EXPECT_EQ(m.size(), 64u);
        EXPECT_EQ(m.bucket_count(), 256u);
        EXPECT_EQ(Check::slots(m), size_t(n));
    }
}

// The fix's case: a map whose 20 000 elements are erased answers empty()
// for what it holds, about as a map that held Few does (its start moved
// off the head too, so that both calls take the same path and only the
// size differs). The walk from the head took about 0.35 ms a call here,
// 316 times the call on the map of 64 (the old code, counted in
// instructions; begin() 315, the weak map 325 to 417 by the build); the
// bound leaves room for the meter, not for a walk
TEST(ConcurrentMapStart_Tests, EmptyAfterTheElementsAreErasedCostsWhatIsThere) {
    concurrent::map<int, int> fresh;
    fill_and_erase(fresh, Few);
    concurrent::map<int, int> emptied;
    fill_and_erase(emptied, Emptied);
    auto calls = [](const auto& m) {
        long n = 0;
        for (int i = 0; i < Calls; ++i) {
            n += m.empty();
        }
        return n;
    };
    EXPECT_EQ(calls(emptied), Calls);
    EXPECT_TIME_RATIO([&] { return calls(fresh); }, [&] { return calls(emptied); }, 3.0, Ratio);
}

TEST(ConcurrentMapStart_Tests, BeginAfterTheElementsAreErasedCostsWhatIsThere) {
    concurrent::set<int> fresh;
    fill_and_erase(fresh, Few);
    concurrent::set<int> emptied;
    fill_and_erase(emptied, Emptied);
    auto calls = [](const auto& s) {
        long n = 0;
        for (int i = 0; i < Calls; ++i) {
            n += s.begin() == s.end();
        }
        return n;
    };
    EXPECT_EQ(calls(emptied), Calls);
    EXPECT_TIME_RATIO([&] { return calls(fresh); }, [&] { return calls(emptied); }, 3.0, Ratio);
}

// The weak containers ask the same list (detail/concurrent_weak_table.h)
TEST(ConcurrentMapStart_Tests, WeakMapEmptyAfterTheEntriesAreErasedCostsWhatIsThere) {
    sgcl::vector<tracked_ptr<Node>> objects;
    for (int i = 0; i < Emptied; ++i) {
        objects.push_back(make_tracked<Node>(i));
    }
    concurrent::weak_map<Node, int> fresh;
    for (int i = 0; i < Few; ++i) {
        fresh.insert(objects[size_t(i)], i);
    }
    for (int i = 0; i < Few; ++i) {
        fresh.erase(objects[size_t(i)]);
    }
    concurrent::weak_map<Node, int> emptied;
    for (auto& o : objects) {
        emptied.insert(o, o->value);
    }
    for (auto& o : objects) {
        emptied.erase(o);
    }
    auto calls = [](const auto& m) {
        long n = 0;
        for (int i = 0; i < Calls; ++i) {
            n += m.empty();
        }
        return n;
    };
    EXPECT_EQ(calls(emptied), Calls);
    EXPECT_TIME_RATIO([&] { return calls(fresh); }, [&] { return calls(emptied); }, 3.0, Ratio);
}

// The weak containers' sweep is a walk of the whole list, dummies included,
// run by every so many insertions (detail/concurrent_weak_table.h). Its
// threshold counted the entries alone: after a mass death every 16th
// insertion walked the dummies of all the buckets the set once needed. The
// insertions into a set that held 20 000 entries cost about as much as into one
// that held Few (the old code: 29.7 times, 31.1 with only the threshold old)
TEST(ConcurrentMapStart_Tests, WeakSetInsertingAfterTheEntriesAreErasedCostsWhatIsThere) {
    constexpr int Inserts = 2048;
    sgcl::vector<tracked_ptr<Node>> objects;
    for (int i = 0; i < Emptied + Inserts; ++i) {
        objects.push_back(make_tracked<Node>(i));
    }
    concurrent::weak_set<Node> fresh;
    concurrent::weak_set<Node> emptied;
    for (int i = 0; i < Emptied; ++i) {
        if (i < Few) {
            fresh.insert(objects[size_t(i)]);
        }
        emptied.insert(objects[size_t(i)]);
    }
    for (int i = 0; i < Emptied; ++i) {
        if (i < Few) {
            fresh.erase(objects[size_t(i)]);
        }
        emptied.erase(objects[size_t(i)]);
    }
    fresh.sweep();
    emptied.sweep();
    auto inserts = [&](auto& s) {
        long n = 0;
        for (int i = Emptied; i < Emptied + Inserts; ++i) {
            n += s.insert(objects[size_t(i)]).second;
            s.erase(objects[size_t(i)]);
        }
        return n;
    };
    EXPECT_EQ(inserts(emptied), Inserts);
    EXPECT_TIME_RATIO([&] { return inserts(fresh); }, [&] { return inserts(emptied); }, 3.0, Ratio);
}

// erase(begin()) until empty(): linear in the elements (the start follows
// the first element up, and the dead dummies on the way are taken out
// once each); with the walk from the head the k-th call passed the
// dummies of the k buckets emptied before it, quadratic in all (the old
// code: 15.9 from 2048 elements to 8192)
TEST(ConcurrentMapStart_Tests, DrainingThroughBeginIsLinear) {
    EXPECT_LINEAR([](size_t n) {
                      tracked_ptr<concurrent::map<int, int>> m = make_tracked<concurrent::map<int, int>>();
                      for (size_t i = 0; i < n; ++i) {
                          m->insert({int(i), int(i)});
                      }
                      return m;
                  },
                  [](const tracked_ptr<concurrent::map<int, int>>& m) {
                      long erased = 0;
                      while (!m->empty()) {
                          m->erase(m->begin());
                          ++erased;
                      }
                      return erased;
                  },
                  linearity::Options{.n = 2048, .max_n = size_t(1) << 20, .repeats = 3, .attempts = 2});
}

// A start whose bucket has no slot in the newest array: an insertion that
// loaded the array before a doubling made its bucket's dummy in the old
// array after the copy and lowered the start to that bucket. The first
// call sets the slot, as a lookup does; the calls after walk from the
// bucket's own dummy. The walk from the nearest ancestor that has a slot
// cost every call the dummies between, here the 8192 of the buckets 0 mod
// 4 (the old code: the slot never set, the ratio 5751, counted in
// instructions). The floor is raised first, so that the erasures leave the
// 32768 buckets in use and the walks move the start past bucket 2: the
// scenario is the start's slot, not the lowering
TEST(ConcurrentMapStart_Tests, AStartWhoseSlotTheNewestArrayLacksIsSetByTheFirstCall) {
    // The buckets 0 mod 4 and the odd ones used, those 2 mod 4 never:
    // bucket 2's dummy comes after every dummy of a bucket 0 mod 4
    const int n = 4 * 8192;
    concurrent::map<int, int> m;
    Check::set_floor(m, size_t(1) << 20);
    for (int k = 0; k < n; ++k) {
        if (k % 4 != 2) {
            m.insert({k, k});
        }
    }
    for (int k = 0; k < n; ++k) {
        if (k % 4 != 2) {
            m.erase(k);   // an erasure by key makes its bucket's dummy, as a lookup does: only the keys there
        }
    }
    EXPECT_TRUE(m.empty());
    const size_t buckets = m.bucket_count();
    ASSERT_EQ(buckets, size_t(n));
    Check::with_the_array_before_a_doubling(m, [&] { m.insert({2, 20}); });
    ASSERT_EQ(m.bucket_count(), 2 * buckets);
    ASSERT_EQ(Check::start(m), 2u);
    ASSERT_FALSE(Check::slot_set(m, 2));
    EXPECT_FALSE(m.empty());
    EXPECT_TRUE(Check::slot_set(m, 2));
    ASSERT_TRUE(m.begin() != m.end());
    EXPECT_EQ(m.begin()->first, 2);
    EXPECT_EQ(m.begin()->second, 20);
    EXPECT_TRUE(std::next(m.begin()) == m.end());
    concurrent::map<int, int> one;
    one.insert({2, 20});
    auto calls = [](const auto& c) {
        long k = 0;
        for (int i = 0; i < Calls; ++i) {
            k += c.empty();
            k += c.begin() == c.end();
        }
        return k;
    };
    EXPECT_EQ(calls(m), 0);
    EXPECT_TIME_RATIO([&] { return calls(one); }, [&] { return calls(m); }, 3.0, Ratio);
    m.erase(2);
    EXPECT_TRUE(m.empty());
    EXPECT_TRUE(m.begin() == m.end());
}

TEST(ConcurrentMapStart_Tests, BeginAndEmptyAtTheBoundaries) {
    concurrent::map<int, int> m;
    EXPECT_TRUE(m.empty());                // new
    EXPECT_TRUE(m.begin() == m.end());
    m.insert({5, 50});                     // one element
    EXPECT_FALSE(m.empty());
    ASSERT_TRUE(m.begin() != m.end());
    EXPECT_EQ(m.begin()->first, 5);
    EXPECT_TRUE(std::next(m.begin()) == m.end());
    m.erase(5);                            // all erased
    EXPECT_TRUE(m.empty());
    EXPECT_TRUE(m.begin() == m.end());

    const int n = 4096;                    // erased in bulk: the buckets in use fall back to the floor
    fill_and_erase(m, n);
    EXPECT_TRUE(m.empty());
    EXPECT_TRUE(m.begin() == m.end());
    EXPECT_TRUE(m.cbegin() == m.cend());
    EXPECT_EQ(m.bucket_count(), 16u);
    // One key at a time after that, each in a bucket at another place of
    // the list (the order is the bit reversal of the bucket's number):
    // the first bucket (the head), the last, the second, the middle; each
    // found by begin() and counted by empty() although its bucket lies
    // before the start the walks left
    for (int k : {0, 1, n / 2, n / 4, 3 * n / 4, n - 1, 3000, 17}) {
        m.insert({k, -k});
        EXPECT_FALSE(m.empty()) << k;
        ASSERT_TRUE(m.begin() != m.end()) << k;
        EXPECT_EQ(m.begin()->first, k);
        EXPECT_EQ(m.begin()->second, -k);
        EXPECT_TRUE(std::next(m.begin()) == m.end()) << k;
        m.erase(k);
        EXPECT_TRUE(m.empty()) << k;
        EXPECT_TRUE(m.begin() == m.end()) << k;
    }
    // Refilled: every key seen from begin()
    std::vector<int> all;
    for (int i = 0; i < n; ++i) {
        m.insert({i, i});
        all.push_back(i);
    }
    EXPECT_FALSE(m.empty());
    EXPECT_EQ(sorted_keys(m), all);
    EXPECT_EQ(m.size(), size_t(n));
    // Erased from the back of the list forward: the first element stays
    // until the end and begin() keeps finding it
    std::vector<int> order;
    for (auto& e : m) {
        order.push_back(e.first);
    }
    for (size_t i = order.size(); i-- > 1;) {
        m.erase(order[i]);
        ASSERT_FALSE(m.empty());
        ASSERT_EQ(m.begin()->first, order[0]);
    }
    m.erase(order[0]);
    EXPECT_TRUE(m.empty());
    // Refilled and cleared: clear() walks from the start as begin() does
    for (int i = 0; i < n; ++i) {
        m.insert({i, i});
    }
    m.clear();
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.size(), 0u);
    for (int i = 0; i < n; i += 7) {
        m.insert({i, i});
    }
    std::vector<int> sevens;
    for (int i = 0; i < n; i += 7) {
        sevens.push_back(i);
    }
    EXPECT_EQ(sorted_keys(m), sevens);
    // The erasing loop through iterators sees every element
    size_t erased = 0;
    for (auto it = m.begin(); it != m.end();) {
        it = m.erase(it);
        ++erased;
    }
    EXPECT_EQ(erased, sevens.size());
    EXPECT_TRUE(m.empty());
}

TEST(ConcurrentMapStart_Tests, WeakContainersAtTheBoundaries) {
    sgcl::vector<tracked_ptr<Node>> objects;
    for (int i = 0; i < 2048; ++i) {
        objects.push_back(make_tracked<Node>(i));
    }
    concurrent::weak_set<Node> s;
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.begin() == s.end());
    s.insert(objects[0]);
    EXPECT_FALSE(s.empty());
    EXPECT_TRUE(s.begin() != s.end());
    s.erase(objects[0]);
    EXPECT_TRUE(s.empty());
    for (auto& o : objects) {
        s.insert(o);
    }
    for (auto& o : objects) {
        s.erase(o);
    }
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.begin() == s.end());
    for (size_t i : {size_t(0), size_t(1), objects.size() / 2, objects.size() - 1}) {
        s.insert(objects[i]);
        EXPECT_FALSE(s.empty()) << i;
        ASSERT_TRUE(s.begin() != s.end()) << i;
        EXPECT_EQ(*s.begin(), objects[i]);
        s.erase(objects[i]);
        EXPECT_TRUE(s.empty()) << i;
    }
}

// The start against the insertions of other threads: one thread inserts a
// key, then tells a reader, which must find the key from begin() and see
// the map not empty, while two more threads insert and erase keys of their
// own in waves of 512 and call empty() and begin() all along, so that the
// buckets in use rise and fall under the start, which is moved up by
// their walks and down by the insertions, and the moves race the key's
// insertion (an advance that missed it would hide it from every walk
// after; a start dummy retired under an advance has to make it give up)
TEST(ConcurrentMapStart_Tests, AKeyInsertedBeforeTheCallIsSeenWhileOtherThreadsMoveTheStart) {
    concurrent::map<int, int> m;
    const int base = 1 << 14;
    const int wave = 512;
    fill_and_erase(m, base);
    const int rounds = 4000;
    std::atomic<int> posted = {-1};
    std::atomic<int> seen = {-1};
    std::atomic<bool> done = {false};
    std::atomic<long> missed_empty = {0};
    std::atomic<long> missed_key = {0};
    std::vector<std::thread> threads;
    threads.emplace_back([&] {             // the writer
        std::mt19937 rng(7);
        for (int r = 0; r < rounds; ++r) {
            const int k = int(rng() % uint32_t(base));
            m.insert({k, r});
            posted.store(r, std::memory_order_release);
            while (seen.load(std::memory_order_acquire) != r) {
                std::this_thread::yield();
            }
            m.erase(k);
        }
    });
    threads.emplace_back([&] {             // the reader
        for (int r = 0; r < rounds; ++r) {
            while (posted.load(std::memory_order_acquire) != r) {
                std::this_thread::yield();
            }
            if (m.empty()) {
                missed_empty.fetch_add(1, std::memory_order_relaxed);
            }
            bool found = false;
            for (auto& e : m) {
                if (e.second == r) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                missed_key.fetch_add(1, std::memory_order_relaxed);
            }
            seen.store(r, std::memory_order_release);
        }
    });
    for (int t = 0; t < 2; ++t) {          // the others: waves of keys of their own, above the writer's
        threads.emplace_back([&, t] {
            const int from = base * (t + 1);
            long sink = 0;
            while (!done.load(std::memory_order_acquire)) {
                for (int k = from; k < from + wave; ++k) {
                    m.insert({k, -1});
                    sink += m.empty();
                }
                sink += m.begin() == m.end();
                for (int k = from; k < from + wave; ++k) {
                    m.erase(k);
                    sink += m.empty();
                }
                sink += m.begin() == m.end();
            }
            linearity::keep(sink);
        });
    }
    threads[0].join();
    threads[1].join();
    done.store(true, std::memory_order_release);
    threads[2].join();
    threads[3].join();
    EXPECT_EQ(missed_empty.load(), 0);
    EXPECT_EQ(missed_key.load(), 0);
}


// DESIGN 798's limit, lifted: a key inserted before the first element and
// erased again (the churn of a map nearly empty after a peak) made the
// next empty() walk the dummies of the peak's buckets, linear in them
// (the code before DESIGN 800: a round on a map that held 20 000 cost 252
// times one on a map that held 64, counted in instructions). The buckets
// in use fall to the floor as the elements go, and the dummies of the
// buckets given up leave the list with the first walk that passes them:
// a round costs the floor's dummies, the same on both maps
TEST(ConcurrentMapBuckets_Tests, ChurnAfterAPeakCostsAConstant) {
    concurrent::map<int, int> fresh;
    fill_and_erase(fresh, Few);
    concurrent::map<int, int> emptied;
    fill_and_erase(emptied, Emptied);
    EXPECT_TRUE(emptied.empty());
    EXPECT_EQ(emptied.bucket_count(), 16u);
    EXPECT_EQ(fresh.bucket_count(), 16u);
    auto rounds = [](auto& m) {
        std::mt19937 rng(1);
        long n = 0;
        for (int i = 0; i < Calls; ++i) {
            const int k = Emptied + int(rng() % 65536u);   // a new key, of any bucket (the hash of an int is the int)
            m.insert({k, k});
            m.erase(k);
            n += m.empty();
        }
        return n;
    };
    EXPECT_EQ(rounds(emptied), Calls);
    EXPECT_TIME_RATIO([&] { return rounds(fresh); }, [&] { return rounds(emptied); }, 3.0, Ratio);
}

// The buckets in use follow the elements down: to the floor when all go,
// to at most four times the elements and the lowering's lag (an erasure
// looks at the load every 16, or buckets / 128) when some stay, the
// erasures in a random order; the keys left are all found, and the whole
// fill and erasure is linear in the peak (each dead dummy is taken out
// once, by the first pass over it)
TEST(ConcurrentMapBuckets_Tests, TheBucketsInUseFollowTheElementsDown) {
    constexpr int n = Emptied;
    concurrent::map<int, int> m;
    for (int i = 0; i < n; ++i) {
        m.insert({i, i});
    }
    EXPECT_EQ(m.bucket_count(), 32768u);
    std::vector<int> order(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        order[size_t(i)] = i;
    }
    std::shuffle(order.begin(), order.end(), std::mt19937(5));
    for (size_t i = 0; i < order.size() * 9 / 10; ++i) {
        m.erase(order[i]);
    }
    EXPECT_EQ(m.size(), size_t(n - n * 9 / 10));
    EXPECT_LE(m.bucket_count(), std::max<size_t>(16, 8 * m.size()));
    EXPECT_LE(m.bucket_count(), 4 * (m.size() + std::max<size_t>(16, m.bucket_count() / 128)));   // the look's interval: SplitListCheck::consistent
    EXPECT_GE(m.bucket_count(), 16u);
    EXPECT_EQ(Check::slots(m), 32768u);   // the array never shrinks
    std::vector<int> left(order.begin() + long(order.size() * 9 / 10), order.end());
    for (int k : left) {
        ASSERT_TRUE(m.find(k) != m.end()) << k;
        ASSERT_TRUE(m.contains(k)) << k;
    }
    std::sort(left.begin(), left.end());
    EXPECT_EQ(sorted_keys(m), left);
    EXPECT_EQ(Check::consistent(m), "");
    for (int k : left) {
        m.erase(k);
    }
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_EQ(Check::consistent(m), "");
    EXPECT_LINEAR([](size_t k) { return k; },
                  [](size_t k) {
                      concurrent::map<int, int> w;
                      for (size_t i = 0; i < k; ++i) {
                          w.insert({int(i), int(i)});
                      }
                      for (size_t i = 0; i < k; ++i) {
                          w.erase(int(i));
                      }
                      return long(w.bucket_count());
                  },
                  linearity::Options{.n = 4096, .max_n = size_t(1) << 18, .repeats = 3, .attempts = 2});
}

// No erasure walks the list: a chain of 2^17 erasures of a map of 2^17
// keys (every bucket of the peak with a dummy), each erasure's search
// bounded by its segment (the nodes from its bucket's dummy, or the
// nearest ancestor's, to the key's place, counted by the check as the
// search counts them: at most the dead dummies of the buckets merged
// into its own not yet taken out, the peak over the buckets in use, 512
// for the last erasures of this chain, 103 measured; all the searches
// of the chain together at most four times the keys, each dead dummy
// paid once) and the erasure that lowers the buckets in use taking no
// dummy out:
// right after it the list still holds the dummies of the buckets given
// up, at least as many as the buckets left in use (DESIGN 800's shrink
// retired them all inside that erasure, two walks of the list, 11 to 20
// ms at 100 000 keys: there the dummies in the list were fewer than the
// buckets after it, which fails this test on that code). No clock: the
// work of every erasure is counted (the nodes its search passes, the
// dummies left right after a lowering), and a hang is the test run's
// timeout (RULES 7: under load a single call may be preempted for
// milliseconds, so a time per erasure asserts nothing; DESIGN 874)
TEST(ConcurrentMapBuckets_Tests, NoErasureWalksTheList) {
    constexpr int n = 1 << 17;
    concurrent::map<int, int> m;
    for (int i = 0; i < n; ++i) {
        m.insert({i, i});
    }
    ASSERT_EQ(m.bucket_count(), size_t(n));
    ASSERT_GT(Check::dummies(m), size_t(n) / 2);   // every bucket but the lag of the doublings' looks (the keys inserted between a count outnumbered and the look that doubles it)
    size_t most_passed = 0;
    size_t total_passed = 0;
    int lowerings = 0;
    for (int i = 0; i < n; ++i) {
        const size_t passed = Check::passed_by_find(m, i);
        most_passed = std::max(most_passed, passed);
        total_passed += passed;
        const size_t before = m.bucket_count();
        ASSERT_EQ(m.erase(i), 1u) << i;
        const size_t after = m.bucket_count();
        if (after < before) {
            ++lowerings;
            // the dummies of the buckets given up, as many as stay in use,
            // are still in the list (dead, for the passes to take out):
            // the erasure retired none; DESIGN 800's shrink took them all
            // out inside this erasure and left at most `after` fresh ones
            const size_t dummies = Check::dummies(m);
            EXPECT_GT(dummies, after + after / 2) << "the erasure that lowered the buckets in use from " << before << " to " << after << " left " << dummies << " dummies in the list";
        }
    }
    linearity::report("most nodes a search of the chain passed: " + std::to_string(most_passed) + ", in all " + std::to_string(total_passed) + ", lowerings: " + std::to_string(lowerings));
    EXPECT_LE(most_passed, 1024u);
    EXPECT_LE(total_passed, 4 * size_t(n));
    EXPECT_GE(lowerings, 1);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_EQ(Check::slots(m), size_t(n));
}

// A dead dummy leaves when passed: after the keys 0 to 4095 go, the 16
// buckets of the floor stay in use and the 4080 dummies above them are
// dead but in the list, in their slots, until one begin() from the head
// takes them all out (no stray, every slot 16 and up null, 15 dummies at
// most); the same through an insertion into a merged bucket, which takes
// out only the dummies of its own bucket's segment that it passes (the
// key at the end of bucket 5's segment: the 255 dummies of the buckets
// 5 mod 16 before it), the rest staying until an iterator's steps pass
// them
TEST(ConcurrentMapBuckets_Tests, ADeadDummyLeavesWhenPassed) {
    constexpr int n = 4096;
    {
        concurrent::map<int, int> m;
        fill_and_erase(m, n);
        EXPECT_EQ(m.bucket_count(), 16u);
        EXPECT_GT(Check::dummies(m), 16u);   // the erasures took out the dead dummies they passed, those whose keys went before their bucket fell stay
        EXPECT_EQ(Check::strays(m), 0u);
        size_t set = 0;
        for (size_t b = 16; b < n; ++b) {
            set += Check::slot_set(m, b);
        }
        EXPECT_EQ(set, Check::dummies(m) - 15);
        EXPECT_TRUE(m.begin() == m.end());
        EXPECT_LE(Check::dummies(m), 15u);
        EXPECT_EQ(Check::strays(m), 0u);
        for (size_t b = 16; b < n; ++b) {
            ASSERT_FALSE(Check::slot_set(m, b)) << b;
        }
        EXPECT_EQ(Check::consistent(m), "");
    }
    {
        concurrent::map<int, int> m;
        fill_and_erase(m, n);
        const size_t before = Check::dummies(m);
        EXPECT_GT(before, 16u);
        auto set_of = [&](size_t residue) {   // the slots still set of the buckets of that residue mod 16: the dead dummies of one segment of the 16
            size_t set = 0;
            for (size_t b = residue + 16; b < n; b += 16) {
                set += Check::slot_set(m, b);
            }
            return set;
        };
        const size_t of_5 = set_of(5);
        const size_t of_7 = set_of(7);
        EXPECT_GT(of_5, 0u);
        EXPECT_GT(of_7, 0u);
        const int last_of_5 = 5 + 16 * 4095;   // bucket 5 of 16, the largest key of it: its split key follows every dummy of the buckets 5 mod 16
        EXPECT_TRUE(m.insert({last_of_5, 1}).second);
        EXPECT_EQ(Check::dummies(m), before - of_5);
        EXPECT_EQ(Check::strays(m), 0u);
        EXPECT_EQ(set_of(5), 0u);
        EXPECT_EQ(set_of(7), of_7);
        auto it = m.begin();   // the walk to the first element takes out the dummies before it
        ASSERT_TRUE(it != m.end());
        EXPECT_EQ(it->first, last_of_5);
        ++it;                  // the step to the end takes out the rest
        EXPECT_TRUE(it == m.end());
        EXPECT_LE(Check::dummies(m), 15u);
        for (size_t b = 16; b < n; ++b) {
            ASSERT_FALSE(Check::slot_set(m, b)) << b;
        }
        EXPECT_EQ(Check::strays(m), 0u);
        ASSERT_TRUE(m.find(last_of_5) != m.end());
        EXPECT_EQ(Check::consistent(m), "");
    }
}

// A bucket back in use gets a fresh dummy, never a reused node: after the
// chain and the walk that took the dead dummies out, the buckets in use
// raised to 32 by 17 insertions, bucket 20 revived by a key of it: one
// more DummyNode of the list alive (counted by type name after a cycle,
// the map touched off the counting frame), its slot set and unmarked,
// the keys of the bucket found, the structure consistent
TEST(ConcurrentMapBuckets_Tests, ABucketBackInUseGetsAFreshDummy) {
    concurrent::map<int, int, FreshHash> m;
    off_frame([&] {
        fill_and_erase(m, 4096);
        EXPECT_TRUE(m.empty());   // the walk retires the dead dummies
    });
    EXPECT_EQ(m.bucket_count(), 16u);
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t before = live_named("DummyNode", "FreshHash");
    EXPECT_LE(before, 16u);
    off_frame([&] {
        for (int k = 0; k <= 16; ++k) {
            m.insert({k, k});
        }
        EXPECT_EQ(m.bucket_count(), 32u);
        EXPECT_FALSE(Check::slot_set(m, 20));
        EXPECT_TRUE(m.insert({20, 200}).second);
        EXPECT_TRUE(Check::slot_set(m, 20));
        EXPECT_FALSE(Check::slot_marked(m, 20));
        EXPECT_TRUE(m.insert({52, 520}).second);
    });
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(live_named("DummyNode", "FreshHash"), before + 1);
    ASSERT_TRUE(m.find(20) != m.end());
    EXPECT_EQ(m.find(20)->second, 200);
    ASSERT_TRUE(m.find(52) != m.end());
    EXPECT_EQ(m.find(52)->second, 520);
    EXPECT_EQ(m.size(), 19u);
    EXPECT_EQ(Check::strays(m), 0u);
    EXPECT_EQ(Check::consistent(m), "");
}

// A lookup into a bucket whose dummy died finds every key: the 64 kept
// keys lie in buckets of the peak's count whose dummies are dead once
// the buckets in use fell to 256; find and contains reach them through
// the dummy of the bucket under the count there is, before and after the
// first traversal, and intern's lookup (_search_with) the same way. A
// lookup whose start dummy was marked before the walk re-makes it, and
// finds the key inserted after the mark along with the old ones
TEST(ConcurrentMapBuckets_Tests, ALookupIntoARetiredBucketFindsEveryKey) {
    concurrent::map<int, int> m;
    peak_with_64_kept(m);
    std::vector<int> keys;
    for (int k = 511; k < 32768; k += 512) {
        keys.push_back(k);
    }
    for (int k : keys) {
        ASSERT_TRUE(m.find(k) != m.end()) << k;
        ASSERT_TRUE(m.contains(k)) << k;
        EXPECT_EQ(m.find(k)->second, k);
    }
    EXPECT_FALSE(m.contains(510));
    EXPECT_EQ(sorted_keys(m), keys);   // the traversal
    for (int k : keys) {
        ASSERT_TRUE(m.find(k) != m.end()) << k;
    }
    EXPECT_FALSE(m.contains(1022));
    EXPECT_EQ(Check::consistent(m), "");
    // a start dummy marked before the walk: bucket 255 of 256, which
    // every kept key hashes into (511 mod 512 is 255 mod 256)
    Check::mark_dummy(m, 255);
    ASSERT_TRUE(m.find(511) != m.end());
    EXPECT_FALSE(Check::slot_marked(m, 255));
    EXPECT_TRUE(m.insert({255 + 256 * 200, -1}).second);
    Check::mark_dummy(m, 255);
    EXPECT_TRUE(m.insert({255 + 256 * 201, -2}).second);   // the search answers Retired, the bucket's dummy is re-made
    EXPECT_FALSE(Check::slot_marked(m, 255));
    ASSERT_TRUE(m.find(255 + 256 * 200) != m.end());
    ASSERT_TRUE(m.find(255 + 256 * 201) != m.end());
    EXPECT_EQ(m.find(255 + 256 * 201)->second, -2);
    for (int k : keys) {
        ASSERT_TRUE(m.contains(k)) << k;
    }
    EXPECT_EQ(m.size(), 66u);
    EXPECT_EQ(sorted_keys(m).size(), 66u);
    EXPECT_EQ(Check::consistent(m), "");
    // intern: the kept strings found after the others died and the
    // sweep erased their entries
    concurrent::intern<string> pool;
    sgcl::vector<string> kept;
    off_frame([&] {
        for (int i = 0; i < 32768; ++i) {
            string s = pool.of("v" + std::to_string(i));
            if (i % 512 == 511) {
                kept.push_back(s);
            }
        }
    });
    collector::force_collect(true);
    EXPECT_GT(pool.sweep(), 0u);
    for (auto& s : kept) {
        ASSERT_EQ(pool.find(s.as_string_view()).object(), s.object());
        ASSERT_EQ(pool.of(s.as_string_view()).object(), s.object());
    }
    EXPECT_EQ(pool.size(), kept.size());
}

// A parent whose dummy was retired in its slot is re-made by the first use
// of a child bucket: the child's dummy is made after its parent's, the
// parent is taken as its slot holds it and not asked first whether it is
// marked (DESIGN 874: that load cost 80 to 115 instructions on every
// insertion that makes a dummy), the search from it answers Retired, and
// the parent is re-made from the value read before the child is linked.
// Bucket 5's dummy marked by hand in its slot, then a key of bucket 13
// (whose parent is 5) and one of bucket 37 (parent 5) inserted: both
// linked, bucket 5's slot holds a live dummy, every key found
TEST(ConcurrentMapBuckets_Tests, AParentRetiredInItsSlotIsReMadeByTheChild) {
    concurrent::map<int, int> m;
    m.reserve(64);
    ASSERT_EQ(m.bucket_count(), 64u);
    EXPECT_TRUE(m.insert({5, 5}).second);
    ASSERT_TRUE(Check::slot_set(m, 5));
    ASSERT_FALSE(Check::slot_set(m, 13));
    Check::mark_dummy(m, 5);
    ASSERT_TRUE(Check::slot_marked(m, 5));
    EXPECT_TRUE(m.insert({13, 13}).second);
    EXPECT_FALSE(Check::slot_marked(m, 5));
    EXPECT_TRUE(Check::slot_set(m, 13));
    EXPECT_FALSE(Check::slot_marked(m, 13));
    Check::mark_dummy(m, 5);
    EXPECT_TRUE(m.insert({37, 37}).second);
    EXPECT_FALSE(Check::slot_marked(m, 5));
    for (int k : {5, 13, 37}) {
        ASSERT_TRUE(m.find(k) != m.end()) << k;
        EXPECT_EQ(m.find(k)->second, k);
    }
    EXPECT_EQ(m.size(), 3u);
    EXPECT_EQ(sorted_keys(m), (std::vector<int>{5, 13, 37}));
    EXPECT_EQ(Check::strays(m), 0u);
    EXPECT_EQ(Check::consistent(m), "");
}

// Two threads revive one bucket at once: each makes the bucket's dummy as
// the first use of a bucket does, the one that links first is found and
// adopted by the other, one dummy per bucket and its ancestors is in the
// list after, in its slot, no stray; the keys of the bucket found. A
// thousand buckets of an array reserved with no dummies, pairs of threads
// meeting at a barrier before each
TEST(ConcurrentMapBuckets_Tests, TwinsLeave) {
    concurrent::map<int, int> m;
    m.reserve(1 << 12);
    EXPECT_EQ(m.bucket_count(), 4096u);
    std::set<size_t> made;
    for (size_t b = 17; b < 17 + 1000; ++b) {
        std::atomic<int> arrived = {0};
        auto revive = [&] {
            arrived.fetch_add(1, std::memory_order_acq_rel);
            while (arrived.load(std::memory_order_acquire) < 2) {
            }
            Check::make_bucket(m, b);
        };
        std::thread t1(revive);
        std::thread t2(revive);
        t1.join();
        t2.join();
        for (size_t a = b; a != 0; a &= ~(size_t(1) << (std::bit_width(a) - 1))) {
            made.insert(a);
        }
        ASSERT_EQ(Check::strays(m), 0u) << b;
        ASSERT_EQ(Check::dummies(m), made.size()) << b;
        ASSERT_TRUE(Check::slot_set(m, b)) << b;
        ASSERT_FALSE(Check::slot_marked(m, b)) << b;
    }
    for (size_t b = 17; b < 17 + 1000; ++b) {
        EXPECT_TRUE(m.insert({int(b), int(b)}).second);
        EXPECT_TRUE(m.insert({int(b + 4096), int(b)}).second);
    }
    for (size_t b = 17; b < 17 + 1000; ++b) {
        ASSERT_TRUE(m.find(int(b)) != m.end()) << b;
        ASSERT_TRUE(m.find(int(b + 4096)) != m.end()) << b;
    }
    EXPECT_EQ(m.size(), 2000u);
    EXPECT_EQ(Check::consistent(m), "");
}

// A full iteration after a peak is linear in the live elements, once the
// first one took the dead dummies out: 100 keys left of 100 000; before
// the first iteration the list holds the dummies of the peak not yet
// passed (more than the buckets in use), after it at most the live
// elements and the dummies of the buckets in use; every iteration sees
// the 100
TEST(ConcurrentMapBuckets_Tests, IterationAfterAPeakIsLinearInTheLive) {
    constexpr int n = 100'000;
    constexpr int live = 100;
    concurrent::map<int, int> m;
    for (int i = 0; i < n; ++i) {
        m.insert({i, i});
    }
    for (int i = live; i < n; ++i) {
        m.erase(i);
    }
    EXPECT_EQ(m.size(), size_t(live));
    EXPECT_LE(m.bucket_count(), 1024u);
    EXPECT_GT(Check::nodes(m), m.bucket_count() + live);
    auto count = [&] {
        size_t seen = 0;
        for (auto& e : m) {
            seen += e.first < live;
        }
        return seen;
    };
    EXPECT_EQ(count(), size_t(live));
    EXPECT_LE(Check::nodes(m), live + m.bucket_count());
    EXPECT_EQ(count(), size_t(live));
    EXPECT_LE(Check::nodes(m), live + m.bucket_count());
    EXPECT_EQ(Check::consistent(m), "");
}

// The weak containers' sweep after a mass death is linear: the entries
// of 20 000 objects that died, erased by one sweep, whose erasures lower
// the buckets in use as map's do and whose steps take the dead dummies
// out; the table holds after it at most the dummies of the buckets in
// use, so the next sweep walks a constant, and the buckets are the floor
TEST(ConcurrentMapBuckets_Tests, TheWeakSweepAfterAMassDeathIsLinear) {
    concurrent::weak_map<Node, int> w;
    off_frame([&] {
        sgcl::vector<tracked_ptr<Node>> objects;
        for (int i = 0; i < Emptied; ++i) {
            objects.push_back(make_tracked<Node>(i));
            w.insert(objects.back(), i);
        }
        EXPECT_EQ(w.size(), size_t(Emptied));
        EXPECT_EQ(Check::used(Check::table(w)), 32768u);
    });
    collector::force_collect(true);
    EXPECT_GT(w.sweep(), 0u);
    EXPECT_TRUE(w.empty());
    EXPECT_EQ(w.size(), 0u);
    EXPECT_EQ(Check::used(Check::table(w)), 16u);
    EXPECT_LE(Check::nodes(Check::table(w)), 16u);
    EXPECT_EQ(w.sweep(), 0u);
    EXPECT_LE(Check::nodes(Check::table(w)), 16u);
    EXPECT_EQ(Check::consistent(Check::table(w)), "");
    tracked_ptr<Node> one = make_tracked<Node>(1);
    w.insert(one, 1);
    EXPECT_EQ(w.size(), 1u);
    EXPECT_FALSE(w.empty());
}

// The memory of a peak returns: a map with a mixing hash, filled to n and
// to 4n and erased, keeps after the chain, one begin() and two
// collections the same pages of dummies, within a page, whatever the peak
// (the array stays, 8 bytes a slot: not counted); sequential keys would
// return the pages whatever the form, so the test mixes. And after clear()
// of a map of a million keys refilled after its chain, the live dummies
// and markers of the list fall to the floor's: what DESIGN 864's sketch
// found doubtful on the code before it (933 676 dummies and their markers
// alive after clear(), or the probe's own frame holding the chain), run
// with the map touched off the counting frame. The figures are printed.
// Managed pages are counted in every build (collector::get_type_statistics)
TEST(ConcurrentMapBuckets_Tests, TheMemoryOfAPeakReturns) {
    auto pages_after = [](int n) {
        concurrent::map<int, int, MixingHash> m;   // this frame holds the map's three words only
        size_t peak = 0;
        off_frame([&] {
            for (int i = 0; i < n; ++i) {
                m.insert({i, i});
            }
            peak = dummy_pages_named("MixingHash");
            for (int i = 0; i < n; ++i) {
                m.erase(i);
            }
            EXPECT_TRUE(m.begin() == m.end());   // the walk takes the dead dummies the chain left out
        });
        EXPECT_EQ(m.bucket_count(), 16u);
        collector::force_collect(true);
        collector::force_collect(true);
        const size_t after = dummy_pages_named("MixingHash");
        linearity::report("peak " + std::to_string(n) + ": " + std::to_string(peak) + " pages of dummies at the peak, " + std::to_string(after) + " after");
        EXPECT_GE(peak, size_t(n) / 4096);   // 24-byte dummies in 32-byte slots, 2048 a page, about half the keys' buckets used
        return after;
    };
    pages_after(20'000);   // what a process makes once
    const size_t small = pages_after(50'000);
    const size_t large = pages_after(200'000);
    EXPECT_LE(small, 2u);
    EXPECT_LE(large, small + 1);
    // clear() of a refilled million: the dummies and markers alive after
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t dummies_before = live_named("DummyNode", "MixingHash");
    const size_t markers_before = live_named("NodeBase", "MixingHash");
    concurrent::map<int, int, MixingHash> m;
    off_frame([&] {
        constexpr int n = 1'000'000;
        for (int i = 0; i < n; ++i) {
            m.insert({i, i});
        }
        for (int i = 0; i < n; ++i) {
            m.erase(i);
        }
        for (int i = 0; i < n; ++i) {
            m.insert({i, i});
        }
        m.clear();
        EXPECT_TRUE(m.empty());
    });
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t dummies_after = live_named("DummyNode", "MixingHash");
    const size_t markers_after = live_named("NodeBase", "MixingHash");
    linearity::report("after clear() of a refilled million: " + std::to_string(dummies_after) + " dummies alive (" + std::to_string(dummies_before) + " before the map), " + std::to_string(markers_after) + " markers (" + std::to_string(markers_before) + ")");
    EXPECT_LE(dummies_after, dummies_before + 16);
    EXPECT_LE(markers_after, markers_before + 16);
    EXPECT_EQ(m.bucket_count(), 16u);
    // A key set that keeps the start above the head (no key lands in the
    // buckets whose dummies come first): the odd keys 1 to 39 999 under
    // the identity hash, all but those 15 mod 32 erased, one empty() (the
    // start moves to bucket 15), clear(). The dead dummies before the
    // start are passed by no traversal from the start; clear() walks from
    // the head and takes them out, so after it the list's dummies fall to
    // the floor's (c71907527: 1 785 dead dummies stayed, rooted by their
    // slots, DESIGN 874)
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t above_before = live_named("DummyNode", "StartAboveHash");
    concurrent::map<int, int, StartAboveHash> a;
    size_t start = 0;
    off_frame([&] {
        constexpr int n = 20'000;
        for (int k = 1; k < 2 * n; k += 2) {
            a.insert({k, k});
        }
        for (int k = 1; k < 2 * n; k += 2) {
            if (k % 32 != 15) {
                a.erase(k);
            }
        }
        EXPECT_FALSE(a.empty());
        start = Check::start(a);
        a.clear();
        EXPECT_TRUE(a.empty());
    });
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t above_after = live_named("DummyNode", "StartAboveHash");
    linearity::report("after clear() with the start at bucket " + std::to_string(start) + ": " + std::to_string(above_after) + " dummies alive (" + std::to_string(above_before) + " before the map)");
    EXPECT_EQ(start, 15u);
    EXPECT_LE(above_after, above_before + 16);
    EXPECT_EQ(a.bucket_count(), 16u);
}

// Retiring under threads: four writers insert and erase waves of 4096
// keys of their own, the buckets in use rising and falling and the dead
// dummies retired by whichever thread passes them, while two readers
// find the 16 keys present throughout, by find and from begin()'s walk,
// and see the map not empty; joined, the count is exact, the buckets in
// use a few at most, the structure consistent with the lag of 16 stripes
TEST(ConcurrentMapBuckets_Tests, RetiringUnderThreads) {
    concurrent::map<int, int> m;
    constexpr int Fixed = 16;
    for (int k = 0; k < Fixed; ++k) {
        m.insert({k, k});
    }
    constexpr int Writers = 4;
    constexpr int Wave = 4096;
    constexpr int Rounds = 12;
    std::atomic<bool> done = {false};
    std::atomic<long> missed = {0};
    std::atomic<long> reads = {0};
    std::vector<std::thread> threads;
    for (int t = 0; t < Writers; ++t) {
        threads.emplace_back([&, t] {
            const int from = 1'000'000 * (t + 1);
            for (int r = 0; r < Rounds; ++r) {
                for (int k = from; k < from + Wave; ++k) {
                    m.insert({k, r});
                }
                for (int k = from + Wave / 8; k < from + Wave; ++k) {
                    m.erase(k);
                }
                for (int k = from; k < from + Wave / 8; ++k) {
                    m.erase(k);
                }
            }
        });
    }
    for (int t = 0; t < 2; ++t) {
        threads.emplace_back([&] {
            while (!done.load(std::memory_order_acquire)) {
                for (int k = 0; k < Fixed; ++k) {
                    if (m.find(k) == m.end()) {
                        missed.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                if (m.empty() || m.begin() == m.end()) {
                    missed.fetch_add(1, std::memory_order_relaxed);
                }
                unsigned seen = 0;
                for (auto& e : m) {
                    if (e.first < Fixed) {
                        seen |= 1u << e.first;
                    }
                }
                if (seen != 0xFFFFu) {
                    missed.fetch_add(1, std::memory_order_relaxed);
                }
                reads.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (int t = 0; t < Writers; ++t) {
        threads[size_t(t)].join();
    }
    done.store(true, std::memory_order_release);
    threads[Writers].join();
    threads[Writers + 1].join();
    EXPECT_EQ(missed.load(), 0);
    EXPECT_GT(reads.load(), 0);
    EXPECT_EQ(m.size(), size_t(Fixed));
    EXPECT_LE(m.bucket_count(), 1024u);
    EXPECT_EQ(Check::consistent(m, 16), "");
    for (int k = 0; k < Fixed; ++k) {
        ASSERT_TRUE(m.find(k) != m.end()) << k;
    }
    EXPECT_EQ(sorted_keys(m).size(), size_t(Fixed));
}

// A stale count is repaired: a thread that read the buckets in use as 16
// while they are 64 retires, as dead, the dummies of the buckets 16 to 63
// it passes (the check's pass with that count), buckets in use whose
// slots are then released; every key is still found (a lookup into such
// a bucket makes it a fresh dummy, from its parent), an insertion into
// one re-makes it, and the structure is consistent
TEST(ConcurrentMapBuckets_Tests, AStaleCountIsRepaired) {
    concurrent::map<int, int> m;
    for (int k = 0; k < 48; ++k) {
        m.insert({k, k});
    }
    ASSERT_EQ(m.bucket_count(), 64u);
    const size_t before = Check::dummies(m);   // the buckets 1 to 47 but the lag of the doubling's look
    EXPECT_GT(before, 40u);
    EXPECT_EQ(Check::retire_now(m, 16), before - 15);   // the dummies of 16 to 47: retired under the stale count
    EXPECT_EQ(Check::dummies(m), 15u);
    for (size_t b = 16; b < 48; ++b) {
        ASSERT_FALSE(Check::slot_set(m, b)) << b;
    }
    EXPECT_EQ(m.bucket_count(), 64u);
    for (int k = 0; k < 48; ++k) {
        ASSERT_TRUE(m.find(k) != m.end()) << k;   // through the bucket's dummy made fresh, from its parent
        EXPECT_EQ(m.find(k)->second, k);
    }
    EXPECT_TRUE(Check::slot_set(m, 20));
    EXPECT_FALSE(Check::slot_marked(m, 20));
    EXPECT_GE(Check::dummies(m), before);   // re-made, and the lookups made the dummies of the buckets the lag had left without
    EXPECT_LE(Check::dummies(m), 47u);
    EXPECT_TRUE(m.insert({84, 840}).second);
    ASSERT_TRUE(m.find(84) != m.end());
    EXPECT_EQ(m.find(84)->second, 840);
    EXPECT_EQ(m.size(), 49u);
    EXPECT_EQ(sorted_keys(m).size(), 49u);
    EXPECT_EQ(Check::strays(m), 0u);
    EXPECT_EQ(Check::consistent(m), "");
}

// clear() lowers the buckets in use to the floor before its walk, and the
// walk takes every dead dummy out as it erases: the map is at the floor
// after, with the floor's dummies at most, the doubling's flag free; a
// floor set by reserve holds; clear() of an empty map changes nothing
TEST(ConcurrentMapBuckets_Tests, ClearLowersTheBucketsInUseFirst) {
    concurrent::map<int, int> m;
    for (int i = 0; i < Emptied; ++i) {
        m.insert({i, i});
    }
    EXPECT_EQ(m.bucket_count(), 32768u);
    m.clear();
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.size(), 0u);
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_LE(Check::dummies(m), 15u);
    for (size_t b = 16; b < Check::slots(m); ++b) {
        ASSERT_FALSE(Check::slot_set(m, b)) << b;   // every slot of the buckets given up released in the walk
    }
    EXPECT_FALSE(Check::growing(m));
    EXPECT_EQ(Check::consistent(m), "");
    m.clear();
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_EQ(Check::consistent(m), "");
    concurrent::map<int, int> r;
    r.reserve(1024);
    for (int i = 0; i < Emptied; ++i) {
        r.insert({i, i});
    }
    r.clear();
    EXPECT_TRUE(r.empty());
    EXPECT_EQ(r.bucket_count(), 1024u);
    EXPECT_EQ(Check::consistent(r), "");
}

// clear() takes out the dead dummies that lie before the start, too: a
// map of the 20 000 odd keys 1 to 39 999 (the identity hash: their
// buckets odd, every even bucket but 0 without a dummy), all but the
// 1 250 keys 15 mod 32 erased (the buckets in use 32 768 -> 4096, the
// dummies of the odd buckets of the peak dead or in use), one empty()
// (the start moves off the head, to bucket 15: the keys 15 mod 32 come
// first in the list, after the dummies of the odd buckets whose split
// keys are below bucket 15's), then clear(). The walk from the start
// passed none of the dummies before bucket 15's, and no later traversal
// does: on c71907527 clear() left 1 793 dummies in the list, 1 785 of
// buckets 16 and up with their slots set (the probe of the review of
// DESIGN 864, L1), and the empty(), begin(), insert(15) and clear()
// after left them all. From the head, the floor's dummies at most stay
// and no slot of the buckets given up is set, before any lookup (the
// check's consistent() retires on its own, so the slots are read first)
TEST(ConcurrentMapBuckets_Tests, ClearTakesOutTheDeadDummiesBeforeTheStart) {
    constexpr int n = 20'000;
    concurrent::map<int, int> m;
    for (int k = 1; k < 2 * n; k += 2) {
        m.insert({k, k});
    }
    ASSERT_EQ(m.bucket_count(), 32768u);
    for (int k = 1; k < 2 * n; k += 2) {
        if (k % 32 != 15) {
            m.erase(k);
        }
    }
    ASSERT_EQ(m.size(), 1250u);
    ASSERT_EQ(m.bucket_count(), 4096u);
    ASSERT_FALSE(m.empty());
    ASSERT_EQ(Check::start(m), 15u);   // the start above the head: what the scenario needs
    auto set_above_floor = [&] {
        size_t set = 0;
        for (size_t b = 16; b < Check::slots(m); ++b) {
            set += Check::slot_set(m, b);
        }
        return set;
    };
    ASSERT_GT(set_above_floor(), 1000u);   // the dead dummies before the start, in their slots
    m.clear();
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_EQ(set_above_floor(), 0u);
    EXPECT_LE(Check::dummies(m), 15u);
    EXPECT_TRUE(m.begin() == m.end());
    EXPECT_TRUE(m.insert({15, 15}).second);
    m.clear();
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(set_above_floor(), 0u);
    EXPECT_LE(Check::dummies(m), 15u);
    EXPECT_EQ(Check::strays(m), 0u);
    EXPECT_EQ(Check::consistent(m), "");
}

// reserve raises the buckets in use and fixes the floor: the array grown
// to the count when it is smaller, that many buckets in use at once, and
// never fewer again; the constructor's bucket count is the floor too,
// while a range constructor's array, sized for its items, leaves the
// floor at the count given; a reserve below the array's slots after a
// peak grows nothing and raises the buckets in use within it
TEST(ConcurrentMapBuckets_Tests, ReserveRaisesTheBucketsInUse) {
    concurrent::map<int, int> r;
    r.reserve(1 << 16);
    EXPECT_EQ(r.bucket_count(), 65536u);
    EXPECT_EQ(Check::floor(r), 65536u);
    EXPECT_EQ(Check::slots(r), 65536u);
    fill_and_erase(r, 1000);
    EXPECT_TRUE(r.empty());
    EXPECT_EQ(r.bucket_count(), 65536u);
    r.reserve(8);                          // never lowers it
    EXPECT_EQ(Check::floor(r), 65536u);
    EXPECT_EQ(r.bucket_count(), 65536u);
    EXPECT_EQ(Check::consistent(r), "");

    concurrent::map<int, int> b(1024);
    EXPECT_EQ(b.bucket_count(), 1024u);
    fill_and_erase(b, 5000);
    EXPECT_EQ(b.bucket_count(), 1024u);
    EXPECT_EQ(Check::floor(b), 1024u);
    EXPECT_EQ(Check::consistent(b), "");

    std::vector<std::pair<int, int>> items;
    for (int i = 0; i < 10'000; ++i) {
        items.emplace_back(i, i);
    }
    concurrent::map<int, int> c(items.begin(), items.end());
    EXPECT_EQ(c.bucket_count(), 16384u);
    EXPECT_EQ(Check::floor(c), 16u);
    for (int i = 0; i < 10'000; ++i) {
        c.erase(i);
    }
    EXPECT_EQ(c.bucket_count(), 16u);
    EXPECT_EQ(Check::slots(c), 16384u);
    EXPECT_EQ(Check::consistent(c), "");

    concurrent::map<int, int> d(items.begin(), items.end(), 2048);
    EXPECT_EQ(Check::floor(d), 2048u);
    for (int i = 0; i < 10'000; ++i) {
        d.erase(i);
    }
    EXPECT_EQ(d.bucket_count(), 2048u);

    concurrent::map<int, int> p;
    fill_and_erase(p, 4096);
    EXPECT_EQ(p.bucket_count(), 16u);
    EXPECT_EQ(Check::slots(p), 4096u);
    p.reserve(1000);
    EXPECT_EQ(p.bucket_count(), 1024u);
    EXPECT_EQ(Check::slots(p), 4096u);
    EXPECT_EQ(Check::floor(p), 1024u);
    for (int i = 0; i < 100; ++i) {
        p.insert({i, i});
    }
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(p.find(i) != p.end()) << i;
    }
    fill_and_erase(p, 100);
    EXPECT_EQ(p.bucket_count(), 1024u);
    EXPECT_EQ(Check::consistent(p), "");
}

// A start above the buckets in use is folded to its ancestor: a thread
// with a stale, larger count (the count set back to the peak's by hand)
// inserts a key of bucket 258 and lowers the start to 258 while the
// buckets in use are 256 again; begin() and empty() fold it to bucket 2,
// whose dummy precedes it, and find the one element after it. The start
// stood at 255 before: in split order every dummy of the 256 but bucket
// 255's precedes the first element, key 511 (bucket 255 of 256), and
// bucket 255's dummy is the last before it
TEST(ConcurrentMapBuckets_Tests, AStartAboveTheBucketsInUseIsFoldedToItsAncestor) {
    concurrent::map<int, int> m;
    peak_with_64_kept(m);
    EXPECT_FALSE(m.empty());               // the walk passes the dummies before bucket 255's: the start moves up to 255
    EXPECT_EQ(Check::start(m), 255u);
    Check::set_used(m, 32768);
    EXPECT_TRUE(m.insert({32768 + 258, 7}).second);
    EXPECT_EQ(Check::start(m), 258u);      // the bucket of the stale count: above the 256 in use
    EXPECT_FALSE(Check::start_flagged(m));
    Check::set_used(m, 256);
    EXPECT_FALSE(m.empty());
    ASSERT_TRUE(m.begin() != m.end());
    EXPECT_EQ(m.begin()->first, 32768 + 258);
    EXPECT_EQ(m.begin()->second, 7);
    EXPECT_EQ(m.size(), 65u);
    EXPECT_EQ(sorted_keys(m).size(), 65u);
    EXPECT_EQ(Check::consistent(m), "");
    m.erase(32768 + 258);
    EXPECT_FALSE(m.empty());
    EXPECT_EQ(m.begin()->first, 511);
}

// An advance from a start dummy retired meanwhile gives up: the element
// linked after the unlink, between the dummy's predecessor and its frozen
// successor, is off the chain the re-walk follows. A map of 64 buckets
// whose even keys are erased (32 stay: nothing lowered) has the 31
// dummies of the even buckets before every odd bucket's in split order,
// so the first walk moves the start to bucket 1, the last dummy before
// the first element; an advance from there has nothing to gain and leaves
// it; with bucket 1's dummy marked by hand, as a retirement marks one
// between a walk's claim and its re-walk, the advance leaves the start as
// it was and unclaimed, and the next walk re-makes the dummy and still
// finds every element
TEST(ConcurrentMapBuckets_Tests, AnAdvanceFromARetiredStartDummyGivesUp) {
    concurrent::map<int, int> m;
    for (int k = 0; k < 64; ++k) {
        m.insert({k, k});
    }
    for (int k = 0; k < 64; k += 2) {
        m.erase(k);
    }
    ASSERT_EQ(m.bucket_count(), 64u);
    ASSERT_EQ(Check::start(m), 0u);
    EXPECT_FALSE(m.empty());
    EXPECT_EQ(Check::start(m), 1u);
    EXPECT_FALSE(Check::start_flagged(m));
    Check::advance(m);
    EXPECT_EQ(Check::start(m), 1u);
    EXPECT_FALSE(Check::start_flagged(m));
    Check::mark_start_dummy(m);
    Check::advance(m);
    EXPECT_EQ(Check::start(m), 1u);
    EXPECT_FALSE(Check::start_flagged(m));
    EXPECT_FALSE(m.empty());
    EXPECT_FALSE(Check::slot_marked(m, 1));   // re-made by the walk
    std::vector<int> odd;
    for (int k = 1; k < 64; k += 2) {
        odd.push_back(k);
    }
    EXPECT_EQ(sorted_keys(m), odd);
    EXPECT_EQ(Check::consistent(m), "");
}

// A dummy made in an old array after a doubling's copy, in no slot of the
// newest array: a lookup in its bucket finds it in the list and takes it
// for the slot; one nobody looks up is a stray until a pass retires it,
// dead under the count that fell
TEST(ConcurrentMapBuckets_Tests, ADummyMadeInTheOldArrayIsTakenOrRetired) {
    concurrent::map<int, int> m;
    for (int k = 0; k < 64; ++k) {
        if (k % 4 != 2) {
            m.insert({k, k});   // 48 keys in 64 buckets, those 2 mod 4 unused
        }
    }
    ASSERT_EQ(m.bucket_count(), 64u);
    Check::with_the_array_before_a_doubling(m, [&] { m.insert({2, 20}); });
    ASSERT_EQ(m.bucket_count(), 128u);
    EXPECT_FALSE(Check::slot_set(m, 2));
    EXPECT_EQ(Check::strays(m), 1u);
    ASSERT_TRUE(m.find(2) != m.end());     // the lookup takes the dummy found in the list for the empty slot
    EXPECT_EQ(m.find(2)->second, 20);
    EXPECT_TRUE(Check::slot_set(m, 2));
    EXPECT_EQ(Check::strays(m), 0u);
    EXPECT_EQ(Check::consistent(m), "");
    Check::with_the_array_before_a_doubling(m, [&] { m.insert({6, 60}); });
    ASSERT_EQ(m.bucket_count(), 256u);
    EXPECT_FALSE(Check::slot_set(m, 6));
    EXPECT_EQ(Check::strays(m), 1u);
    for (int k = 16; k < 64; ++k) {
        m.erase(k);                        // down to 14 elements: below a quarter of 256, the buckets in use fall
    }
    EXPECT_LT(m.bucket_count(), 256u);
    EXPECT_TRUE(m.begin() != m.end());     // the walk retires the dead dummies, the stray among them when its bucket fell out of use
    EXPECT_EQ(Check::consistent(m), "");
    EXPECT_EQ(Check::strays(m), 0u);
    ASSERT_TRUE(m.find(2) != m.end());
    ASSERT_TRUE(m.find(6) != m.end());
    EXPECT_EQ(m.find(6)->second, 60);
    EXPECT_EQ(m.size(), 14u);
    EXPECT_EQ(sorted_keys(m).size(), 14u);
}

// An iterator from before a doubling retires nothing through the array
// it holds: the count of that array is the old slots, under which every
// dummy of the newest array's new half would be dead, and a retirement
// releases slots only in the array it is given, which lacks theirs. On
// the code before the fix its steps retired the 16 256 live dummies of
// the new half and left each marked in the newest array's slot, the
// structure inconsistent until each bucket's next lookup (the review of
// DESIGN 864, F2). After the fix: no slot marked, no dummy taken, the
// structure consistent without a lookup, every key found
TEST(ConcurrentMapBuckets_Tests, AnIteratorFromBeforeADoublingRetiresNothing) {
    constexpr int n = 16384;
    concurrent::map<int, int> m;
    for (int k = 0; k < n; ++k) {
        m.insert({k, k});
    }
    ASSERT_EQ(m.bucket_count(), size_t(n));
    ASSERT_EQ(Check::slots(m), size_t(n));
    auto it = m.begin();   // holds the array of now, n slots, all in use
    for (int k = n; k < 2 * n; ++k) {
        m.insert({k, k});
    }
    ASSERT_EQ(m.bucket_count(), size_t(2 * n));
    ASSERT_EQ(Check::slots(m), size_t(2 * n));
    const size_t before = Check::dummies(m);
    size_t steps = 0;
    for (; it != m.end(); ++it) {
        ++steps;
    }
    EXPECT_GE(steps, size_t(n) - 1);
    size_t marked = 0;
    for (size_t b = n; b < size_t(2 * n); ++b) {
        marked += Check::slot_marked(m, b);
    }
    EXPECT_EQ(marked, 0u);
    EXPECT_EQ(Check::dummies(m), before);
    EXPECT_EQ(Check::consistent(m), "");   // before any lookup
    for (int k = 0; k < 2 * n; ++k) {
        ASSERT_TRUE(m.contains(k)) << k;
    }
    EXPECT_EQ(m.size(), size_t(2 * n));
    EXPECT_EQ(Check::consistent(m), "");
}

// A step that read its mask before a doubling's publish and walked after
// it retires nothing through the array the doubling replaced: the step
// reads the replaced flag before its walk (_step_mask), and one that read
// it false and then met the dummies the new half got after the publish
// would take them for dead under the old count and leave each marked in
// the newest array's slot (the residual window of the review of DESIGN
// 864, F2 and L4). Replayed here: the mask of the old array kept before
// the doubling, the retiring pass of a step run through that array after
// it. The retirement reads the flag itself (DESIGN 874): no slot of the
// new half marked, no dummy taken. On c71907527 the pass took the 16 256
// live dummies of the new half out
TEST(ConcurrentMapBuckets_Tests, AStepThatReadTheFlagBeforeADoublingRetiresNothing) {
    constexpr int n = 16384;
    concurrent::map<int, int> m;
    for (int k = 0; k < n; ++k) {
        m.insert({k, k});
    }
    ASSERT_EQ(Check::slots(m), size_t(n));
    auto old = Check::array(m);
    const uint64_t mask = Check::step_mask(m, old);   // read before the doubling: the old count's
    ASSERT_NE(mask, 0u);
    for (int k = n; k < 2 * n; ++k) {
        m.insert({k, k});
    }
    ASSERT_EQ(Check::slots(m), size_t(2 * n));
    ASSERT_EQ(Check::step_mask(m, old), 0u);   // replaced: a step that reads the flag now retires nothing
    const size_t before = Check::dummies(m);
    ASSERT_GT(before, size_t(n));
    Check::retire_through(m, old, mask);
    size_t marked = 0;
    for (size_t b = n; b < size_t(2 * n); ++b) {
        marked += Check::slot_marked(m, b);
    }
    EXPECT_EQ(marked, 0u);
    EXPECT_EQ(Check::dummies(m), before);
    EXPECT_EQ(Check::consistent(m), "");   // before any lookup
    for (int k = 0; k < 2 * n; ++k) {
        ASSERT_TRUE(m.contains(k)) << k;
    }
    EXPECT_EQ(m.size(), size_t(2 * n));
}

// The boundaries: a map at the floor never resizes (the array object
// stays), also through erasures of absent keys; exactly a quarter does
// not lower the count and one less does at the next look; one element, a
// key of bucket 0, keys all of one bucket (0 mod 16: every dead dummy in
// the head's segment, taken out by one empty()); reserve(0); the map
// works as before after a lowering; the weak containers' table lowers its
// buckets with the sweep after a mass death and gives the dummies' pages
// back; intern's table keeps its buckets and its dummies, as before
// DESIGN 800, its slots write-once for the lookup's plain read. A
// default-constructed map has the floor's 16 buckets; the lists are not
// movable (concurrent/README: a structure has one place). reserve of
// MaxBuckets is not run: an array the heap refuses ends the program
TEST(ConcurrentMapBuckets_Tests, AtTheBoundaries) {
    concurrent::map<int, int> m;
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_EQ(Check::floor(m), 16u);
    auto array = Check::array(m);
    for (int i = 0; i < 10'000; ++i) {
        EXPECT_EQ(m.erase(i), 0u);
    }
    for (int round = 0; round < 100; ++round) {
        for (int i = 0; i < 8; ++i) {
            m.insert({i, i});
        }
        for (int i = 0; i < 8; ++i) {
            m.erase(i);
        }
    }
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_TRUE(Check::array(m) == array);
    EXPECT_EQ(Check::consistent(m), "");
    m.reserve(0);
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_TRUE(Check::array(m) == array);
    // the hysteresis at 64 buckets: 16 elements, a quarter, stay at 64; the
    // look that finds fewer (the stripe's count at its next multiple of 16,
    // here 0) lowers
    for (int i = 0; i < 64; ++i) {
        m.insert({i, i});
    }
    EXPECT_EQ(m.bucket_count(), 64u);
    for (int i = 16; i < 64; ++i) {
        m.erase(i);
    }
    EXPECT_EQ(m.size(), 16u);
    EXPECT_EQ(m.bucket_count(), 64u);
    for (int i = 0; i < 16; ++i) {
        m.erase(i);
    }
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_EQ(Check::slots(m), 64u);
    EXPECT_EQ(Check::consistent(m), "");
    // one element, of bucket 0
    m.insert({0, 0});
    EXPECT_FALSE(m.empty());
    ASSERT_TRUE(m.find(0) != m.end());
    EXPECT_EQ(m.begin()->first, 0);
    EXPECT_EQ(m.bucket_count(), 16u);
    m.erase(0);
    EXPECT_TRUE(m.empty());
    // keys all of one bucket: 0 mod 16, 4096 of them (the count rises to
    // 4096 with them: every bucket 0 mod 16 gets a dummy, all in the
    // head's segment, all dead once they go and taken out by one empty())
    for (int i = 0; i < 4096 * 16; i += 16) {
        m.insert({i, i});
    }
    EXPECT_EQ(m.size(), 4096u);
    EXPECT_EQ(m.bucket_count(), 4096u);
    for (int i = 0; i < 4096 * 16; i += 16) {
        ASSERT_TRUE(m.find(i) != m.end()) << i;
    }
    for (int i = 0; i < 4096 * 16; i += 16) {
        m.erase(i);
    }
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_GT(Check::dummies(m), 16u);
    EXPECT_TRUE(m.empty());
    EXPECT_LE(Check::dummies(m), 15u);   // the floor's, made by the 64 keys before
    EXPECT_EQ(Check::consistent(m), "");
    // as before after the lowerings
    std::vector<int> some;
    for (int i = 0; i < 300; i += 3) {
        m.insert({i, -i});
        some.push_back(i);
    }
    EXPECT_EQ(sorted_keys(m), some);
    EXPECT_EQ(m.bucket_count(), 128u);
    for (int i : some) {
        ASSERT_TRUE(m.find(i) != m.end()) << i;
        EXPECT_EQ(m.find(i)->second, -i);
    }
    EXPECT_EQ(Check::consistent(m), "");
    size_t erased = 0;
    for (auto it = m.begin(); it != m.end();) {
        it = m.erase(it);
        ++erased;
    }
    EXPECT_EQ(erased, some.size());
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), 16u);
    EXPECT_EQ(Check::consistent(m), "");
    // the weak containers: a mass death, the sweep that erases the dead
    // entries lowers the buckets in use and takes the dead dummies out,
    // and the dummies' pages go back. The pages are counted against those
    // before the peak (the lists of the tests before, as far as they are
    // alive, and the thread's pages of the same types): a live list keeps
    // at most three — the head's, the page of the floor's dummies and the
    // thread's current page of the type
    {
        collector::force_collect(true);
        collector::force_collect(true);
        const size_t before = dummy_pages_named("ConcurrentWeakHash");
        sgcl::vector<tracked_ptr<Node>> objects;
        concurrent::weak_set<Node> s;
        off_frame([&] {
            for (int i = 0; i < 10 * Emptied; ++i) {
                objects.push_back(make_tracked<Node>(i));
                s.insert(objects.back());
            }
        });
        const size_t peak = dummy_pages_named("ConcurrentWeakHash");
        EXPECT_GT(peak, before + 10);
        objects.clear();
        collector::force_collect(true);
        EXPECT_GT(s.sweep(), 0u);
        EXPECT_TRUE(s.empty());
        EXPECT_EQ(Check::used(Check::table(s)), 16u);
        collector::force_collect(true);
        collector::force_collect(true);
        const size_t after = dummy_pages_named("ConcurrentWeakHash");
        linearity::report("weak_set: " + std::to_string(before) + " pages of dummies before, " + std::to_string(peak) + " at the peak, " + std::to_string(after) + " after the sweep");
        EXPECT_LE(after, before + 3);
    }
    {
        collector::force_collect(true);
        collector::force_collect(true);
        const size_t before = dummy_pages_named("InternHash");
        concurrent::intern<string> pool;
        off_frame([&] {
            for (int i = 0; i < 10 * Emptied; ++i) {
                (void)pool.of("v" + std::to_string(i));   // dropped at once: dead entries, swept by the pool's own sweeps on the way
            }
        });
        const size_t peak = dummy_pages_named("InternHash");
        EXPECT_GT(peak, before + 10);
        collector::force_collect(true);
        EXPECT_GT(pool.sweep(), 0u);
        EXPECT_TRUE(pool.empty());
        collector::force_collect(true);
        collector::force_collect(true);
        const size_t after = dummy_pages_named("InternHash");
        linearity::report("intern: " + std::to_string(before) + " pages of dummies before, " + std::to_string(peak) + " at the peak, " + std::to_string(after) + " after the sweep");
        EXPECT_GE(after, before + 10);   // the peak's dummies stay
        string kept = pool.of("kept");
        EXPECT_FALSE(pool.empty());
        EXPECT_EQ(pool.find("kept").object(), kept.object());
        EXPECT_EQ(pool.size(), 1u);
        pool.clear();
        EXPECT_TRUE(pool.empty());
        EXPECT_EQ(dummy_pages_named("InternHash"), after);   // the buckets never lowered: the slots stay write-once, the dummies with them
    }
}

namespace {
    // A scattering hash with its top bit set, and one with it clear: the bit
    // an element's split key does not keep (split_list.h: _placed_hash)
    struct TopSetHash {
        size_t operator()(int k) const noexcept {
            return MixingHash{}(k) | ~(~size_t(0) >> 1);
        }
    };

    struct TopClearHash {
        size_t operator()(int k) const noexcept {
            return MixingHash{}(k) & (~size_t(0) >> 1);
        }
    };

    template<class Hash>
    void erase_by_place(int n) {
        concurrent::map<int, int, Hash> m;
        for (int i = 0; i < n; ++i) {
            m.insert({i, -i});
        }
        ASSERT_GE(m.bucket_count(), size_t(n) / 2);
        EXPECT_TRUE(Check::placed_hashes_agree(m));
        size_t erased = 0;
        for (auto it = m.begin(); it != m.end();) {   // every other element through its iterator
            if (it->first % 2) {
                it = m.erase(it);
                ++erased;
                ASSERT_EQ(Check::marked(m), 0u) << "an erasure by place left its node in the list";
            } else {
                ++it;
            }
        }
        EXPECT_EQ(erased, size_t(n / 2));
        EXPECT_EQ(m.size(), size_t(n - n / 2));
        for (int i = 0; i < n; ++i) {
            ASSERT_EQ(m.contains(i), i % 2 == 0) << i;
        }
        EXPECT_EQ(Check::consistent(m), "");
        m.clear();                                     // the rest by clear's walk, by place too
        EXPECT_EQ(Check::marked(m), 0u);
        EXPECT_TRUE(m.empty());
        EXPECT_EQ(Check::consistent(m), "");
    }
}

// An erasure by a node's place (through an iterator, clear) hashes no key:
// it takes the hash the node was placed with from its split key, which
// keeps every bit of the hash but the top one, and unlinks the node from
// its bucket under the count of now, so no marked node is left for a later
// search; with the top bit of the hashes set and clear, after the buckets
// grew past the count of the insertions (package 1392)
TEST(ConcurrentMapBuckets_Tests, AnErasureByPlaceTakesTheHashTheNodeWasPlacedWith) {
    erase_by_place<TopSetHash>(5000);
    erase_by_place<TopClearHash>(5000);
    erase_by_place<MixingHash>(1);
    erase_by_place<MixingHash>(2);
}

namespace {
    // Every key one hash: the elements share one split key, told apart by
    // the map's equality alone
    struct OneHash {
        size_t operator()(int) const noexcept {
            return 0x5a5a;
        }
    };
}

// The structure's check (SplitListCheck::consistent) holds the elements of
// one split key to the list's equality: distinct keys of one hash are a
// list in order, as the weak tables hold for objects under 16 bytes apart
// and for a dead entry and the object that took its slot; two nodes of one
// key, which no operation links, are refused, of a shared split key and of
// a key's own (package 1392, round 1)
TEST(ConcurrentMapBuckets_Tests, TheStructureCheckHoldsKeysOfOneSplitKeyToTheListsEquality) {
    {
        concurrent::map<int, int, OneHash> m;
        for (int i = 0; i < 8; ++i) {
            ASSERT_TRUE(m.insert({i, i * 10}).second);
        }
        EXPECT_EQ(Check::ties(m), 7u);
        EXPECT_EQ(Check::consistent(m), "");
        for (int i = 0; i < 8; ++i) {
            ASSERT_EQ(m.find(i)->second, i * 10);
        }
        ASSERT_TRUE(Check::link_duplicate(m, {3, 30}));
        EXPECT_NE(Check::consistent(m).find("two elements of one key"), std::string::npos) << Check::consistent(m);
    }
    {
        concurrent::map<int, int, MixingHash> m;
        for (int i = 0; i < 100; ++i) {
            ASSERT_TRUE(m.insert({i, i}).second);
        }
        EXPECT_EQ(Check::ties(m), 0u);
        EXPECT_EQ(Check::consistent(m), "");
        EXPECT_FALSE(Check::link_duplicate(m, {1000, 0}));   // no element of that key
        ASSERT_TRUE(Check::link_duplicate(m, {42, 0}));
        EXPECT_NE(Check::consistent(m).find("two elements of one key"), std::string::npos) << Check::consistent(m);
    }
}
