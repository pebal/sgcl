//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/concurrent/together.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

TEST(ConcurrentQueue_Test, PushPopOrder) {
    sgcl::concurrent::queue<int> q;
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size(), 0u);
    EXPECT_FALSE(q.try_pop());
    q.push(1);
    int two = 2;
    q.push(two);
    q.emplace(3);
    EXPECT_FALSE(q.empty());
    EXPECT_EQ(q.size(), 3u);
    EXPECT_EQ(*q.try_pop(), 1);
    EXPECT_EQ(*q.try_pop(), 2);
    EXPECT_EQ(q.pop(), 3);
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.try_pop());
    q.push(4);   // usable again after running empty
    EXPECT_EQ(*q.try_pop(), 4);
}

TEST(ConcurrentQueue_Test, EmplaceAndClear) {
    sgcl::concurrent::queue<std::string> q;
    q.emplace(3, 'x');
    q.emplace("abc");
    EXPECT_EQ(*q.try_pop(), "xxx");
    EXPECT_EQ(*q.try_pop(), "abc");
    for (int i = 0; i < 10; ++i) {
        q.push(std::to_string(i));
    }
    EXPECT_EQ(q.size(), 10u);
    q.clear();
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size(), 0u);
}

TEST(ConcurrentQueue_Test, ElementDestroyedByPop) {
    const size_t before = Int::counter;
    sgcl::concurrent::queue<Int> q;
    q.push(Int(1));
    q.emplace(2);
    q.push(Int(3));
    EXPECT_EQ(Int::counter, before + 3);
    {
        auto v = q.try_pop();
        EXPECT_EQ(*v, 1);
        EXPECT_EQ(Int::counter, before + 3);   // moved out of the node, alive in v
    }
    EXPECT_EQ(Int::counter, before + 2);
    q.clear();
    EXPECT_EQ(Int::counter, before);
}

TEST(ConcurrentQueue_Test, NodesAndObjectsReclaimed) {
    const size_t before = collector::get_live_object_count();
    sgcl::concurrent::queue<tracked_ptr<Baz>> q;
    EXPECT_EQ(collector::get_live_object_count(), before + 1u);   // the dummy
    off_frame([&] {
        for (int i = 0; i < 100; ++i) {
            q.push(make_tracked<Baz>(i));
        }
    });
    EXPECT_EQ(collector::get_live_object_count(), before + 201u);   // the dummy, 100 nodes, 100 Baz
    off_frame([&] {
        tracked_ptr<Baz> kept;
        off_frame([&] {   // the pops in a frame of their own: inlined, try_pop's locals would stay in this one
            for (int i = 0; i < 100; ++i) {
                auto v = q.try_pop();
                ASSERT_TRUE(v);
                EXPECT_EQ((*v)->value, i);
                if (i == 0) {
                    kept = *v;
                }
            }
        });
        EXPECT_TRUE(q.empty());
        EXPECT_EQ(collector::get_live_object_count(), before + 2u);   // the last node as the dummy, the Baz still held
    });
    EXPECT_EQ(collector::get_live_object_count(), before + 1u);
}

TEST(ConcurrentQueue_Test, QueueInsideManagedObject) {
    struct Holder {
        sgcl::concurrent::queue<int> q;
    };
    tracked_ptr h = make_tracked<Holder>();
    h->q.push(1);
    h->q.push(2);
    EXPECT_EQ(*h->q.try_pop(), 1);
    EXPECT_EQ(h->q.size(), 1u);
}

TEST(ConcurrentQueue_Test, MixedPushPopManyThreads) {
    const int threads = 8;
    const long n = 20000;
    const size_t before = collector::get_live_object_count();
    off_frame([&] {
        sgcl::concurrent::queue<tracked_ptr<Baz>> q;
        sgcl::atomic<long> popped = {0};
        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                long sum = 0;
                for (long i = 0; i < n; ++i) {
                    q.push(make_tracked<Baz>(int(t * n + i)));
                    if (auto v = q.try_pop()) {
                        sum += (*v)->value;
                        ++popped;
                    }
                    if (t == 0 && i % 5000 == 0) {
                        collector::force_collect();
                    }
                }
                if (sum < 0) {
                    ADD_FAILURE();
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        EXPECT_EQ(q.size() + size_t(popped.load()), size_t(threads * n));
        q.clear();
        EXPECT_TRUE(q.empty());
    });
    // a cycle forced during the run may be half done: two full ones, so
    // that no sticky mark of a young cycle is left on a popped node
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(collector::get_live_object_count(), before);
}

// Every producer's elements come out in the order it pushed them, at
// every consumer, and every element comes out once.
TEST(ConcurrentQueue_Test, ProducersAndBlockingConsumersFifo) {
    const int pairs = 4;
    const int n = 20000;
    std::vector<sgcl::atomic<int>> seen(size_t(pairs * n));
    sgcl::atomic<bool> out_of_order = {false};
    off_frame([&] {
        sgcl::concurrent::queue<tracked_ptr<Baz>> q;
        std::vector<std::thread> ws;
        for (int t = 0; t < pairs; ++t) {
            ws.emplace_back([&, t] {
                for (int i = 0; i < n; ++i) {
                    q.emplace(make_tracked<Baz>(t * n + i));
                }
            });
            ws.emplace_back([&] {
                std::vector<int> last(pairs, -1);
                for (int i = 0; i < n; ++i) {
                    tracked_ptr<Baz> v = q.pop();   // blocks while the queue is empty
                    int producer = v->value / n;
                    if (v->value <= last[size_t(producer)]) {
                        out_of_order = true;
                    }
                    last[size_t(producer)] = v->value;
                    ++seen[size_t(v->value)];
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        EXPECT_TRUE(q.empty());
    });
    EXPECT_FALSE(out_of_order.load());
    for (auto& c : seen) {
        ASSERT_EQ(c.load(), 1);
    }
}

TEST(ConcurrentQueue_Test, PushRangeInOrder) {
    sgcl::concurrent::queue<int> q;
    int none[1] = {};
    q.push_range(none, none);   // an empty range links nothing
    EXPECT_TRUE(q.empty());
    q.push(1);
    int chain[] = {2, 3, 4};
    q.push_range(chain, chain + 3);
    q.push(5);
    int one[] = {6};
    q.push_range(one, one + 1);
    EXPECT_EQ(q.size(), 6u);
    for (int i = 1; i <= 6; ++i) {
        EXPECT_EQ(*q.try_pop(), i);
    }
    EXPECT_TRUE(q.empty());
    q.push_range(chain, chain + 3);   // after the queue ran empty
    EXPECT_EQ(*q.try_pop(), 2);
    EXPECT_EQ(*q.try_pop(), 3);
    EXPECT_EQ(*q.try_pop(), 4);
    EXPECT_FALSE(q.try_pop());
}

// Producers mixing chains of 1 to 17 elements with single pushes, one
// consumer: every element once, each producer's in its order, and a
// chain whole, nothing of another thread's between its elements
TEST(ConcurrentQueue_Test, PushRangeChainsStayWhole) {
    const int producers = 4;
    const int n = 30000;
    std::vector<sgcl::atomic<int>> seen(size_t(producers * n));
    std::vector<char> last_of_chain(size_t(producers * n));   // written by a producer before the push that publishes the element
    sgcl::atomic<bool> out_of_order = {false}, cut = {false};
    off_frame([&] {
        sgcl::concurrent::queue<tracked_ptr<Baz>> q;
        std::vector<std::thread> ws;
        for (int t = 0; t < producers; ++t) {
            ws.emplace_back([&, t] {
                tracked_ptr<Baz> chain[17];
                int i = 0, round = 0;
                while (i < n) {
                    int len = std::min(1 + (round * 7 + t) % 17, n - i);
                    for (int k = 0; k < len; ++k) {
                        last_of_chain[size_t(t * n + i + k)] = k == len - 1;
                        chain[k] = make_tracked<Baz>(t * n + i + k);
                    }
                    if (round++ % 3 == 2) {
                        for (int k = 0; k < len; ++k) {
                            last_of_chain[size_t(t * n + i + k)] = 1;   // single pushes: no chain to keep whole
                            q.push(chain[k]);
                        }
                    } else {
                        q.push_range(chain, chain + len);
                    }
                    i += len;
                }
            });
        }
        std::vector<int> last(producers, -1);
        int open = -1;   // the element that must come next: the rest of a chain under way
        for (int got = 0; got < producers * n;) {
            auto v = q.try_pop();
            if (!v) {
                continue;
            }
            int value = (*v)->value;
            if (open >= 0 && value != open) {
                cut = true;
            }
            open = last_of_chain[size_t(value)] ? -1 : value + 1;
            int producer = value / n;
            if (value <= last[size_t(producer)]) {
                out_of_order = true;
            }
            last[size_t(producer)] = value;
            ++seen[size_t(value)];
            ++got;
        }
        for (auto& w : ws) {
            w.join();
        }
        EXPECT_TRUE(q.empty());
    });
    EXPECT_FALSE(out_of_order.load());
    EXPECT_FALSE(cut.load());
    for (auto& c : seen) {
        ASSERT_EQ(c.load(), 1);
    }
}

// Consumers blocked in pop() are woken by a chain as by one element
// (the gate of emplace, shared with push_range)
TEST(ConcurrentQueue_Test, PushRangeWakesBlockedConsumers) {
    const int producers = 3;
    const int consumers = 3;
    const int n = 20000;
    std::vector<sgcl::atomic<int>> seen(size_t(producers * n));
    off_frame([&] {
        sgcl::concurrent::queue<tracked_ptr<Baz>> q;
        std::vector<std::thread> ws;
        for (int c = 0; c < consumers; ++c) {
            ws.emplace_back([&] {
                for (int i = 0; i < producers * n / consumers; ++i) {
                    tracked_ptr<Baz> v = q.pop();   // blocks while the queue is empty
                    ++seen[size_t(v->value)];
                }
            });
        }
        for (int t = 0; t < producers; ++t) {
            ws.emplace_back([&, t] {
                tracked_ptr<Baz> chain[8];
                for (int i = 0; i < n; i += 8) {
                    for (int k = 0; k < 8; ++k) {
                        chain[k] = make_tracked<Baz>(t * n + i + k);
                    }
                    q.push_range(chain, chain + 8);
                    if (i % 512 == 0) {
                        std::this_thread::yield();   // let the consumers run dry and block now and then
                    }
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        EXPECT_TRUE(q.empty());
    });
    for (auto& c : seen) {
        ASSERT_EQ(c.load(), 1);
    }
}

TEST(ConcurrentQueue_Test, SingleProducerSingleConsumerExactOrder) {
    const int n = 100000;
    off_frame([&] {
        sgcl::concurrent::queue<int> q;
        std::thread producer([&] {
            for (int i = 0; i < n; ++i) {
                q.push(i);
            }
        });
        int expected = 0;
        while (expected < n) {
            if (auto v = q.try_pop()) {
                ASSERT_EQ(*v, expected);
                ++expected;
            }
        }
        producer.join();
        EXPECT_TRUE(q.empty());
    });
}

// Boundaries (DESIGN 408)

// An empty queue and a queue of one: the pops of nothing, clear of
// nothing, push_range of no element and of one, from a single-pass input
// range, the queue usable after clear
TEST(ConcurrentQueue_Test, EmptyAndOneElement) {
    sgcl::concurrent::queue<int> q;
    q.clear();
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size(), 0u);
    EXPECT_FALSE(q.try_pop());
    std::vector<int> none, one = {7};
    q.push_range(none.begin(), none.end());
    EXPECT_TRUE(q.empty());
    q.push_range(one.begin(), one.end());
    EXPECT_EQ(q.size(), 1u);
    EXPECT_EQ(q.pop(), 7);
    EXPECT_TRUE(q.empty());
    std::istringstream in("1 2 3");
    q.push_range(std::istream_iterator<int>(in), std::istream_iterator<int>());   // read once, element by element
    std::istringstream nothing("");
    q.push_range(std::istream_iterator<int>(nothing), std::istream_iterator<int>());
    EXPECT_EQ(q.size(), 3u);
    q.clear();
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.try_pop());
    q.push(8);
    EXPECT_EQ(*q.try_pop(), 8);
    sgcl::concurrent::queue<tracked_ptr<Baz>> p;
    p.push(nullptr);
    auto null = p.try_pop();
    ASSERT_TRUE(null);
    EXPECT_EQ(*null, nullptr);
}

// Many threads at the empty queue find nothing; the one element pushed
// into it goes to exactly one of them; a pop against a clear at the last
// element: one of them has it
TEST(ConcurrentQueue_Test, ThreadsAtTheLastElement) {
    sgcl::concurrent::queue<int> q;
    for (int round = 0; round < together::Rounds; ++round) {
        std::atomic<int> got = {0}, empty = {0};
        together::run(4, [&](int) {
            empty += !q.try_pop();
        });
        EXPECT_EQ(empty.load(), 4);
        q.push(round);
        together::run(4, [&](int) {
            if (auto v = q.try_pop()) {
                EXPECT_EQ(*v, round);
                ++got;
            }
        });
        EXPECT_EQ(got.load(), 1);
        EXPECT_TRUE(q.empty());
        EXPECT_EQ(q.size(), 0u);
        q.push(round);
        together::run(2, [&](int i) {
            if (i == 0) {
                (void)q.try_pop();
            } else {
                q.clear();
            }
        });
        EXPECT_TRUE(q.empty());
        q.push(round);   // a push and a pop at the empty boundary: the element comes out at most once
        std::atomic<int> popped = {0};
        together::run(2, [&](int i) {
            if (i == 0) {
                q.push(-1);
            } else {
                popped += q.try_pop().has_value();
                popped += q.try_pop().has_value();
            }
        });
        popped += int(q.size());
        EXPECT_EQ(popped.load(), 2);
        q.clear();
    }
}

// clear while threads wait in pop: it takes nothing from them and wakes
// none for good; each element pushed afterwards goes to one waiter, and
// a chain of push_range to as many
TEST(ConcurrentQueue_Test, ClearWhileOthersWait) {
    const int waiters = 4;
    sgcl::concurrent::queue<int> q;
    std::atomic<int> sum = {0}, done = {0};
    std::vector<std::thread> ts;
    for (int i = 0; i < waiters; ++i) {
        ts.emplace_back([&] {
            sum += q.pop();
            ++done;
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    q.clear();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(done.load(), 0);
    q.push(1);
    int rest[] = {2, 3, 4};
    q.push_range(rest, rest + 3);
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(sum.load(), 10);
    EXPECT_TRUE(q.empty());
}

// remove_if, the library's own (the async module's lists of waiters sweep
// their dead entries with it): the matching elements taken out wherever
// they stand, the others left in their order, the taken nodes unlinked
TEST(ConcurrentQueue_Test, RemoveIfTakesFromAnywhereAndKeepsTheOrder) {
    using sgcl::concurrent::detail::QueueAccess;
    sgcl::concurrent::queue<int> q;
    auto none = QueueAccess::remove_if(q, [](const int&) noexcept { return true; });   // empty
    EXPECT_EQ(none.first, 0u);
    EXPECT_EQ(none.second, 0u);
    for (int i : range(100)) {
        q.push(i);
    }
    auto [removed, kept] = QueueAccess::remove_if(q, [](const int& v) noexcept { return v % 2 == 0; });
    EXPECT_EQ(removed, 50u);
    EXPECT_EQ(kept, 50u);
    EXPECT_EQ(q.size(), 50u);
    EXPECT_EQ(QueueAccess::linked_nodes(q), 50u);   // the taken ones unlinked, the head past the first
    for (int i : range(50)) {
        auto v = q.try_pop();
        ASSERT_TRUE(v);
        EXPECT_EQ(*v, 2 * i + 1);
    }
    EXPECT_TRUE(q.empty());
    q.push(7);   // usable after: the last node stayed linked
    EXPECT_EQ(*q.try_pop(), 7);
}

// A live head that never leaves and the dead behind it, the case a sweep is
// for (a waiter for a stop at the head of a stop channel's list): the nodes
// between the two live ones unlinked, nothing left but them
TEST(ConcurrentQueue_Test, RemoveIfBehindALiveHead) {
    using sgcl::concurrent::detail::QueueAccess;
    sgcl::concurrent::queue<int> q;
    for (int i : range(1000)) {
        q.push(i);
    }
    auto [removed, kept] = QueueAccess::remove_if(q, [](const int& v) noexcept { return v != 0 && v != 999; });
    EXPECT_EQ(removed, 998u);
    EXPECT_EQ(kept, 2u);
    EXPECT_EQ(QueueAccess::linked_nodes(q), 2u);
    EXPECT_EQ(q.size(), 2u);
    auto again = QueueAccess::remove_if(q, [](const int&) noexcept { return false; });
    EXPECT_EQ(again.first, 0u);
    EXPECT_EQ(again.second, 2u);
    EXPECT_EQ(*q.try_pop(), 0);
    EXPECT_EQ(*q.try_pop(), 999);
    EXPECT_FALSE(q.try_pop());
    // the last node taken by the sweep: it stays linked, a push links after it
    q.push(5);
    auto last = QueueAccess::remove_if(q, [](const int&) noexcept { return true; });
    EXPECT_EQ(last.first, 1u);
    EXPECT_TRUE(q.empty());
    EXPECT_LE(QueueAccess::linked_nodes(q), 1u);
    q.push(6);
    EXPECT_EQ(*q.try_pop(), 6);
}

// Sweeps at the same time as pushes and pops on every side: every element
// either popped or removed, exactly once; what a consumer pops of one
// producer comes in that producer's order; the removed are only the ones
// the predicate names
TEST(ConcurrentQueue_Test, RemoveIfAmongPushersAndPoppers) {
    using sgcl::concurrent::detail::QueueAccess;
    const int producers = 3;
    const int consumers = 3;
    const int n = 20000;
    sgcl::concurrent::queue<int> q;
    std::atomic<int> producing = producers;
    std::atomic<long> removed = 0;
    std::vector<std::vector<int>> popped(consumers);
    std::atomic<bool> order_broken = false;
    std::vector<std::thread> ts;
    for (int p : range(producers)) {
        ts.emplace_back([&, p] {
            for (int i : range(n)) {
                q.push(p * n + i);
            }
            --producing;
        });
    }
    for (int c : range(consumers)) {
        ts.emplace_back([&, c] {
            std::vector<int> last(producers, -1);
            for (;;) {
                auto v = q.try_pop();
                if (!v) {
                    if (producing.load() == 0 && q.empty()) {
                        break;
                    }
                    std::this_thread::yield();
                    continue;
                }
                int p = *v / n;
                if (*v <= last[p]) {
                    order_broken = true;
                }
                last[p] = *v;
                popped[c].push_back(*v);
            }
        });
    }
    ts.emplace_back([&] {
        while (producing.load() != 0) {
            auto [r, k] = QueueAccess::remove_if(q, [](const int& v) noexcept { return v % 3 == 0; });
            (void)k;
            removed += long(r);
        }
    });
    for (auto& t : ts) {
        t.join();
    }
    removed += long(QueueAccess::remove_if(q, [](const int& v) noexcept { return v % 3 == 0; }).first);
    while (auto v = q.try_pop()) {
        popped[0].push_back(*v);
    }
    EXPECT_FALSE(order_broken.load());
    std::vector<int> seen(size_t(producers) * n, 0);
    long divisible_popped = 0;
    for (auto& list : popped) {
        for (int v : list) {
            ++seen[size_t(v)];
            if (v % 3 == 0) {
                ++divisible_popped;
            }
        }
    }
    long divisible = 0;
    for (int v : range(producers * n)) {
        if (v % 3 == 0) {
            ++divisible;
            EXPECT_LE(seen[size_t(v)], 1) << v;   // popped at most once; or removed
        } else {
            EXPECT_EQ(seen[size_t(v)], 1) << v;   // never removed, popped once
        }
    }
    EXPECT_EQ(divisible_popped + removed.load(), divisible);
    EXPECT_TRUE(q.empty());
}
