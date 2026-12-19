//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    // A coroutine made ready runs on a worker of the scheduler, soon:
    // the test waits for what it expects, with a bound
    template<class F>
    bool soon(F&& f) {
        auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (!f()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    template<class T>
    const sgcl::async::detail::ChannelState<T>& state_of(const sgcl::async::channel<T>& ch) {
        return *sgcl::async::detail::ChannelAccess::state(ch);
    }
}

TEST(Channel_Test, BufferedSendReceive) {
    sgcl::async::channel<int> ch(4);
    EXPECT_EQ(ch.capacity(), 4u);
    EXPECT_TRUE(ch.empty());
    EXPECT_FALSE(ch.try_receive());
    EXPECT_TRUE(ch.send(1).wait());
    int two = 2;
    EXPECT_TRUE(ch.send(two).wait());
    EXPECT_TRUE(ch.try_send(3));
    EXPECT_TRUE(ch.try_send(4));
    EXPECT_FALSE(ch.try_send(5));   // full
    EXPECT_EQ(ch.size(), 4u);
    EXPECT_FALSE(ch.empty());
    EXPECT_EQ(*ch.receive().wait(), 1);
    EXPECT_EQ(*ch.try_receive(), 2);
    EXPECT_EQ(*ch.receive().wait(), 3);
    EXPECT_EQ(*ch.receive().wait(), 4);
    EXPECT_FALSE(ch.try_receive());
    EXPECT_TRUE(ch.empty());
    EXPECT_FALSE(ch.closed());
}

// A try_send that fails, on a full buffer, on a rendezvous with nobody
// receiving, or on a closed channel, leaves its argument as it was: the
// element is moved only when it is delivered
TEST(Channel_Test, AFailedTrySendLeavesTheElement) {
    sgcl::async::channel<std::unique_ptr<int>> full(1);
    EXPECT_TRUE(full.try_send(std::make_unique<int>(1)));
    auto two = std::make_unique<int>(2);
    EXPECT_FALSE(full.try_send(std::move(two)));
    ASSERT_TRUE(two);
    EXPECT_EQ(*two, 2);
    sgcl::async::channel<std::unique_ptr<int>> rendezvous;
    auto three = std::make_unique<int>(3);
    EXPECT_FALSE(rendezvous.try_send(std::move(three)));
    ASSERT_TRUE(three);
    EXPECT_EQ(*three, 3);
    full.close();
    EXPECT_FALSE(full.try_send(std::move(two)));
    ASSERT_TRUE(two);
    EXPECT_EQ(**full.try_receive(), 1);
    auto four = std::make_unique<int>(4);
    sgcl::async::channel<std::unique_ptr<int>> open(1);
    EXPECT_TRUE(open.try_send(std::move(four)));
    EXPECT_FALSE(four);   // delivered: moved into the channel
    EXPECT_EQ(**open.try_receive(), 4);
}

TEST(Channel_Test, CloseDrainsThenEnds) {
    sgcl::async::channel<std::string> ch(8);
    ch.send("a").wait();
    ch.send("b").wait();
    ch.close();
    EXPECT_TRUE(ch.closed());
    EXPECT_FALSE(ch.send("c").wait());       // closed: refused
    EXPECT_FALSE(ch.try_send("c"));
    EXPECT_EQ(*ch.receive().wait(), "a");    // what was sent is still received
    EXPECT_EQ(*ch.receive().wait(), "b");
    EXPECT_FALSE(ch.receive().wait());       // then nothing, at once
    EXPECT_FALSE(ch.try_receive());
    ch.close();                       // again: nothing happens
    EXPECT_TRUE(ch.empty());
}

TEST(Channel_Test, RangeFor) {
    sgcl::async::channel<int> ch(2);
    std::thread p([&] {
        for (int i = 0; i < 100; ++i) {
            ch.send(i).wait();               // waits whenever the buffer of two is full
        }
        ch.close();
    });
    int sum = 0, count = 0, last = -1;
    for (int v : ch) {
        EXPECT_EQ(v, last + 1);       // the order of the sends
        last = v;
        sum += v;
        ++count;
    }
    p.join();
    EXPECT_EQ(count, 100);
    EXPECT_EQ(sum, 4950);
}

// The iterator is a std::input_iterator, so std::views take the channel
// (it was not: operator* was not const, so not indirectly_readable); the end
// is std::default_sentinel, so a channel of a move-only T is a range too
static_assert(std::input_iterator<sgcl::async::channel<int>::iterator>);
static_assert(std::ranges::input_range<sgcl::async::channel<int>&>);
static_assert(std::ranges::input_range<const sgcl::async::channel<int>&>);
static_assert(std::ranges::input_range<sgcl::async::receive_channel<int>&>);
static_assert(std::ranges::input_range<sgcl::async::channel<std::unique_ptr<int>>&>);
static_assert(std::ranges::input_range<sgcl::async::receive_channel<std::unique_ptr<int>>&>);
static_assert(std::same_as<std::ranges::sentinel_t<sgcl::async::channel<int>&>, std::default_sentinel_t>);

TEST(Channel_Test, StdViews) {
    sgcl::async::channel<int> ch(2);
    std::thread p([&] {
        for (int i = 0; i < 100; ++i) {
            ch.send(i).wait();
        }
        ch.close();
    });
    int sum = 0, count = 0;
    auto even_squares = ch | std::views::filter([](int v) { return v % 2 == 0; })
                           | std::views::transform([](int v) { return v * v; });
    for (int v : even_squares) {
        sum += v;
        ++count;
    }
    p.join();
    EXPECT_EQ(count, 50);
    EXPECT_EQ(sum, 161700);           // 0² + 2² + ... + 98²
}

// views::take(n) receives n elements and no more: the iterator is lazy, so
// the step past the n-th one takes nothing, and the next receiver gets it
TEST(Channel_Test, StdViewsTakeLosesNothing) {
    sgcl::async::channel<int> ch(10);
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(ch.try_send(i));
    }
    int sum = 0;
    for (int v : ch | std::views::take(3)) {
        sum += v;
    }
    EXPECT_EQ(sum, 0 + 1 + 2);
    EXPECT_EQ(ch.size(), 7u);
    auto next = ch.receive().wait();  // the second receiver: the fourth element
    ASSERT_TRUE(next);
    EXPECT_EQ(*next, 3);
}

// A break leaves the rest in the channel as well
TEST(Channel_Test, BreakLosesNothing) {
    sgcl::async::channel<int> ch(10);
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(ch.try_send(i));
    }
    for (int v : ch) {
        if (v == 1) {
            break;
        }
    }
    auto next = ch.receive().wait();
    ASSERT_TRUE(next);
    EXPECT_EQ(*next, 2);
}

// A channel of a move-only element through the views, each element moved out
TEST(Channel_Test, StdViewsMoveOnly) {
    sgcl::async::channel<std::unique_ptr<int>> ch(2);
    std::thread p([&] {
        for (int i = 0; i < 10; ++i) {
            ch.send(std::make_unique<int>(i)).wait();
        }
        ch.close();
    });
    std::vector<int> got;
    for (auto& e : ch | std::views::filter([](const std::unique_ptr<int>& q) { return *q >= 5; })) {
        std::unique_ptr<int> mine = std::move(e);
        got.push_back(*mine);
    }
    p.join();
    EXPECT_EQ(got, (std::vector<int>{5, 6, 7, 8, 9}));
}

// The end of a closed and drained channel, and of an empty one closed later
TEST(Channel_Test, IteratorAtTheEnd) {
    sgcl::async::channel<int> ch(2);
    ch.close();
    EXPECT_TRUE(ch.begin() == ch.end());
    sgcl::async::channel<int> later(2);
    ASSERT_TRUE(later.try_send(7));
    auto it = later.begin();
    EXPECT_EQ(later.size(), 1u);      // begin() takes nothing yet
    EXPECT_FALSE(it == later.end());  // the look receives the 7
    EXPECT_EQ(later.size(), 0u);
    EXPECT_EQ(*it, 7);
    later.close();
    ++it;
    EXPECT_TRUE(it == later.end());
}

TEST(Channel_Test, RendezvousWaitsForTheReceiver) {
    sgcl::async::channel<int> ch;            // capacity 0
    EXPECT_EQ(ch.capacity(), 0u);
    EXPECT_FALSE(ch.try_send(1));     // no receiver waiting
    sgcl::atomic<bool> sent = {false};
    std::thread s([&] {
        ch.send(7).wait();
        sent = true;
    });
    // the sender's element there, waited for and not slept for (20 ms
    // before, which a sender thread not yet run did not meet)
    EXPECT_TRUE(soon([&] { return !ch.empty(); }));   // a sender holds an element
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(sent.load());        // the send waits for the receive
    EXPECT_EQ(*ch.receive().wait(), 7);
    s.join();
    EXPECT_TRUE(sent.load());

    std::thread r([&] {
        EXPECT_EQ(*ch.receive().wait(), 8);
    });
    // refused until the receiver waits, then handed over at once (a sleep
    // of 20 ms for the receiver to wait before)
    EXPECT_TRUE(soon([&] { return ch.try_send(8); }));
    r.join();
}

TEST(Channel_Test, BackPressure) {
    sgcl::async::channel<int> ch(2);
    sgcl::atomic<int> sent = {0};
    std::thread p([&] {
        for (int i = 0; i < 10; ++i) {
            ch.send(i).wait();
            ++sent;
        }
    });
    // each count waited for, then held a moment (sleeps of 20 ms before
    // each, which a producer not yet run did not meet)
    EXPECT_TRUE(soon([&] { return sent.load() == 2; }));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(sent.load(), 2);        // two in the buffer, the third send waits
    EXPECT_EQ(*ch.receive().wait(), 0);
    EXPECT_TRUE(soon([&] { return sent.load() == 3; }));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(sent.load(), 3);        // room for one more
    for (int i = 1; i < 10; ++i) {
        EXPECT_EQ(*ch.receive().wait(), i);
    }
    p.join();
    EXPECT_EQ(sent.load(), 10);
}

TEST(Channel_Test, CloseWakesWaitingReceivers) {
    sgcl::async::channel<int> ch(1);
    sgcl::atomic<int> got_nothing = {0};
    std::vector<std::thread> receivers;
    for (int i = 0; i < 4; ++i) {
        receivers.emplace_back([&] {
            if (!ch.receive().wait()) {      // waits: nothing to receive
                ++got_nothing;
            }
        });
    }
    std::this_thread::sleep_for(30ms);
    EXPECT_EQ(got_nothing.load(), 0);
    ch.close();
    for (auto& t : receivers) {
        t.join();
    }
    EXPECT_EQ(got_nothing.load(), 4);
    EXPECT_FALSE(ch.receive().wait());
}

TEST(Channel_Test, CloseRefusesWaitingSenders) {
    sgcl::async::channel<int> ch(1);
    ch.send(1).wait();                       // fills the buffer
    sgcl::atomic<int> refused = {0};
    std::vector<std::thread> senders;
    for (int i = 0; i < 3; ++i) {
        senders.emplace_back([&] {
            if (!ch.send(2).wait()) {        // waits: the buffer is full and nobody receives
                ++refused;
            }
        });
    }
    std::this_thread::sleep_for(30ms);
    EXPECT_EQ(refused.load(), 0);
    ch.close();
    for (auto& t : senders) {
        t.join();
    }
    EXPECT_EQ(refused.load(), 3);     // the elements in their hands were not delivered
    EXPECT_EQ(*ch.receive().wait(), 1);      // the buffer is drained
    EXPECT_FALSE(ch.receive().wait());
}

// A send hands its element to a waiting receiver whatever the buffer:
// four receivers waiting, four sends into a channel of capacity one
TEST(Channel_Test, WaitingReceiversAreServedDirectly) {
    sgcl::async::channel<int> ch(1);
    sgcl::atomic<int> served = {0};
    std::vector<std::thread> receivers;
    for (int i = 0; i < 4; ++i) {
        receivers.emplace_back([&] {
            if (ch.receive().wait()) {
                ++served;
            }
        });
    }
    std::this_thread::sleep_for(30ms);
    for (int i = 0; i < 4; ++i) {
        EXPECT_TRUE(ch.send(i).wait());      // none of them waits
    }
    for (auto& t : receivers) {
        t.join();
    }
    EXPECT_EQ(served.load(), 4);
    EXPECT_TRUE(ch.empty());
}

TEST(Channel_Test, ManyProducersManyConsumers) {
    const int producers = 4, consumers = 4, n = 5000;
    sgcl::async::channel<int> ch(16);
    std::vector<sgcl::atomic<int>> seen(size_t(producers * n));
    sgcl::atomic<bool> out_of_order = {false};
    std::vector<std::thread> ws;
    for (int p = 0; p < producers; ++p) {
        ws.emplace_back([&, p] {
            for (int i = 0; i < n; ++i) {
                ch.send(p * n + i).wait();
            }
        });
    }
    std::vector<std::thread> cs;
    for (int c = 0; c < consumers; ++c) {
        cs.emplace_back([&] {
            std::vector<int> last(producers, -1);
            while (auto v = ch.receive().wait()) {
                int p = *v / n;
                if (*v <= last[size_t(p)]) {
                    out_of_order = true;
                }
                last[size_t(p)] = *v;
                ++seen[size_t(*v)];
            }
        });
    }
    for (auto& w : ws) {
        w.join();
    }
    ch.close();
    for (auto& c : cs) {
        c.join();
    }
    for (auto& s : seen) {
        ASSERT_EQ(s.load(), 1);       // every element received once
    }
    EXPECT_FALSE(out_of_order.load());   // and in each producer's order
}

TEST(Channel_Test, ElementsHeldAndReclaimed) {
    const size_t before = collector::get_live_object_count();
    sgcl::async::channel<tracked_ptr<Baz>> ch(100);
    const size_t empty = collector::get_live_object_count();   // the state and its ring of 128 slots (the waiter lists' first nodes lie in the state)
    off_frame([&] {
        for (int i = 0; i < 100; ++i) {
            ch.send(make_tracked<Baz>(i)).wait();
        }
    });
    EXPECT_EQ(collector::get_live_object_count(), empty + 100u);   // 100 Baz in the ring, nothing allocated for them
    off_frame([&] {
        for (int i = 0; i < 100; ++i) {
            auto v = ch.receive().wait();
            ASSERT_TRUE(v);
            EXPECT_EQ((*v)->value, i);
        }
    });
    EXPECT_EQ(collector::get_live_object_count(), empty);
    EXPECT_GE(empty, before + 2u);
}

namespace {
    // A coroutine that receives from one channel and sends to another
    // until the first closes, then closes the second
    sgcl::async::task<> worker(sgcl::async::channel<tracked_ptr<Baz>>& in, sgcl::async::channel<int>& out) {
        while (auto job = co_await in.receive()) {
            if (!co_await out.send((*job)->value * 2)) {
                break;
            }
        }
        out.close();
    }

    sgcl::async::task<int> summer(sgcl::async::channel<int>& in) {
        int sum = 0;
        while (auto v = co_await in.receive()) {
            sum += *v;
        }
        co_return sum;
    }
}

TEST(Channel_Test, CoroutinePipeline) {
    sgcl::async::channel<tracked_ptr<Baz>> jobs(4);
    sgcl::async::channel<int> results(4);
    sgcl::async::task<> w = sgcl::async::spawn(worker(jobs, results));   // on the scheduler: to its first co_await, waiting on jobs
    sgcl::async::task<int> s = sgcl::async::spawn(summer(results));      // waiting on results
    std::thread producer([&] {
        for (int i = 0; i < 100; ++i) {
            jobs.send(make_tracked<Baz>(i)).wait();   // each send makes the worker ready; a worker thread runs it
        }
        jobs.close();
    });
    producer.join();
    w.wait();
    EXPECT_EQ(s.wait(), 9900);
    EXPECT_TRUE(results.closed());
    sgcl::async::scheduler::stop();          // the workers joined and the queue gone: the tests after count live objects from zero
}

TEST(Channel_Test, CoroutineSuspendedOnFullChannelAndOnClose) {
    sgcl::async::channel<int> out(1);
    auto sender = [](sgcl::async::channel<int>& ch, int n, sgcl::atomic<int>& sent) -> sgcl::async::task<> {
        for (int i = 0; i < n; ++i) {
            if (!co_await ch.send(i)) {
                co_return;
            }
            ++sent;
        }
    };
    sgcl::atomic<int> sent = {0};
    sgcl::async::task<> t = sgcl::async::spawn(sender(out, 5, sent));
    EXPECT_TRUE(soon([&] { return sent.load() == 1; }));   // one in the buffer, the second send suspended
    EXPECT_FALSE(t.done());
    EXPECT_EQ(*out.receive().wait(), 0);     // the receive makes the coroutine ready: it sends the next and suspends again
    EXPECT_TRUE(soon([&] { return sent.load() == 2; }));
    EXPECT_EQ(*out.receive().wait(), 1);
    EXPECT_EQ(*out.receive().wait(), 2);
    EXPECT_EQ(*out.receive().wait(), 3);
    EXPECT_TRUE(soon([&] { return sent.load() == 5; }));
    EXPECT_EQ(*out.receive().wait(), 4);
    t.wait();

    sgcl::async::channel<int> in;
    auto receiver = [](sgcl::async::channel<int>& ch, sgcl::atomic<int>& state) -> sgcl::async::task<> {
        auto v = co_await ch.receive();
        state = v ? 1 : 2;
    };
    sgcl::atomic<int> state = {0};
    sgcl::async::task<> r = sgcl::async::spawn(receiver(in, state));
    EXPECT_EQ(state.load(), 0);       // suspended on the empty channel
    in.close();                       // wakes it with nothing
    r.wait();
    EXPECT_EQ(state.load(), 2);

    sgcl::async::channel<int> full(1);
    full.send(1).wait();
    sgcl::atomic<int> sent2 = {0};
    sgcl::async::task<> t2 = sgcl::async::spawn(sender(full, 1, sent2));   // suspended: full
    EXPECT_EQ(sent2.load(), 0);
    full.close();                     // refused
    t2.wait();
    EXPECT_EQ(sent2.load(), 0);
    sgcl::async::scheduler::stop();
}

TEST(Channel_Test, SignalChannel) {
    sgcl::async::channel<void> sig(1);
    EXPECT_FALSE(sig.try_receive());
    EXPECT_TRUE(sig.send().wait());
    EXPECT_TRUE(sig.receive().wait());
    std::thread t([&] {
        std::this_thread::sleep_for(10ms);
        sig.send().wait();
    });
    EXPECT_TRUE(sig.receive().wait());       // waits for it
    t.join();
    sig.close();
    EXPECT_FALSE(sig.receive().wait());
    EXPECT_FALSE(sig.send().wait());

    sgcl::async::channel<void> done;
    auto waiter = [](sgcl::async::channel<void>& ch, sgcl::atomic<int>& got) -> sgcl::async::task<> {
        got = co_await ch.receive() ? 1 : 2;
    };
    sgcl::atomic<int> got = {0};
    sgcl::async::task<> w = sgcl::async::spawn(waiter(done, got));
    EXPECT_EQ(got.load(), 0);
    done.send().wait();                      // a rendezvous with the coroutine
    w.wait();
    EXPECT_EQ(got.load(), 1);
    sgcl::async::scheduler::stop();
}

TEST(Channel_Test, InsideManagedObject) {
    struct Holder {
        sgcl::async::channel<int> ch{2};
    };
    tracked_ptr h = make_tracked<Holder>();
    h->ch.send(1).wait();
    EXPECT_EQ(*h->ch.receive().wait(), 1);
}

// The channel may go as soon as the side it served is done with it: the
// coroutine on the other side may still be inside its suspension, and the
// look it takes at the channel after registering must not read a channel
// that is gone. The channel lives on a thread's stack, in a function that
// serves the coroutine and returns; the thread then calls a function of
// the same depth that writes over that stack: what the old look read
// (under TSan, a race between the look and those writes; in release, a
// pointer of the channel read as whatever the writes left)
namespace {
    SGCL_NOINLINE void scribble() {
        volatile char buf[8192];
        for (auto& c : buf) {
            c = 0x5a;
        }
    }

    sgcl::async::task<> sends(sgcl::async::channel<int>& ch, sgcl::atomic<int>& done) {
        done = co_await ch.send(1) ? 1 : -1;
    }

    sgcl::async::task<> receives(sgcl::async::channel<int>& ch, sgcl::atomic<int>& got) {
        auto v = co_await ch.receive();
        got = v ? *v : -1;
    }

    SGCL_NOINLINE void serve_a_sender(sgcl::atomic<int>& done) {
        sgcl::async::channel<int> ch;                           // a rendezvous on this stack
        sgcl::async::go(sends(ch, done));
        std::this_thread::sleep_for(50us);               // the sender registered first, usually
        EXPECT_EQ(*ch.receive().wait(), 1);                     // served: the channel goes with the return
    }

    SGCL_NOINLINE void serve_a_receiver(sgcl::atomic<int>& got) {
        sgcl::async::channel<int> ch;
        sgcl::async::go(receives(ch, got));
        std::this_thread::sleep_for(50us);
        EXPECT_TRUE(ch.send(2).wait());
    }
}

TEST(Channel_Test, TheChannelMayGoOnceTheWaiterIsServed) {
    for (int i = 0; i < 300; ++i) {
        sgcl::atomic<int> done = {0}, got = {0};
        std::thread th([&] {
            serve_a_sender(done);
            scribble();
            serve_a_receiver(got);
            scribble();
        });
        th.join();
        (void)test_wait::eventually([&] { return done.load() != 0 && got.load() != 0; });
        EXPECT_EQ(done.load(), 1);
        EXPECT_EQ(got.load(), 2);
    }
    sgcl::async::scheduler::stop();
}

// A rendezvous sender is released by the receive that takes its element
// and by nothing else: with two senders waiting, one receive releases
// exactly one of them (before, the receive that took the first element
// moved the second's into the ring and released it too, its element
// taken by nobody yet)
TEST(Channel_Test, ARendezvousReleasesASenderOnlyWhenItsElementIsTaken) {
    sgcl::async::channel<int> ch;                                   // capacity 0
    sgcl::atomic<int> sent = {0};
    auto sender = [](sgcl::async::channel<int>& ch, sgcl::atomic<int>& sent, int v) -> sgcl::async::task<> {
        co_await ch.send(v);
        ++sent;
    };
    auto a = sgcl::async::spawn(sender(ch, sent, 1));
    auto b = sgcl::async::spawn(sender(ch, sent, 2));
    // both waiting, seen on the channel's list of senders and not slept
    // for (10 ms before: a sender not yet there took the release on the
    // old code away from the case it is about)
    ASSERT_TRUE(soon([&] { return state_of(ch).waiter_entries() == 2; }));
    EXPECT_EQ(sent.load(), 0);
    EXPECT_TRUE(ch.receive().wait().has_value());                   // one taken
    EXPECT_TRUE(soon([&] { return sent.load() == 1; }));
    std::this_thread::sleep_for(10ms);
    EXPECT_EQ(sent.load(), 1);                               // one released, the other still waiting with its element
    EXPECT_TRUE(ch.receive().wait().has_value());
    a.wait();
    b.wait();
    EXPECT_EQ(sent.load(), 2);
    sgcl::async::scheduler::stop();
}

#ifndef NDEBUG
// A range-for over a channel on a worker blocks the worker at every
// element: asserted, as every blocking wait of the module is (audit async 16)
TEST(Channel_DeathTest, ARangeForOnAWorkerAsserts) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        channel<int> ch(1);
        (void)ch.try_send(1);
        (void)spawn([](channel<int> ch) -> task<int> {
            int sum = 0;
            for (int v : ch) {
                sum += v;
                break;
            }
            co_return sum;
        }(ch)).wait();
    }, "a range-for over a channel blocks the worker");
}
#endif

namespace {
    bool refuse_worker(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }
}

// A close whose wake of a waiting task has to start the workers and cannot:
// every waiter is woken all the same (each task queued for the next start),
// and the std::system_error comes after. The first wake's throw ended the
// walk: the waiters after it stayed on the list, and no close came again
TEST(Channel_Test, ACloseThatCannotStartTheWorkersWakesEveryWaiter) {
    sgcl::async::scheduler::stop();
    sgcl::async::channel<int> ch(1);
    auto receiver = [](sgcl::async::channel<int> ch) -> sgcl::async::task<int> {
        auto v = co_await ch.receive();
        co_return v ? *v : -1;
    };
    auto a = receiver(ch);
    auto b = receiver(ch);
    auto c = receiver(ch);
    a.resume();   // by hand, on this thread, to their waits
    b.resume();
    c.resume();
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker);
    EXPECT_THROW(ch.close(), std::system_error);
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_TRUE(ch.closed());
    (void)sgcl::async::scheduler::workers();   // started: the tasks queued run
    ASSERT_TRUE(soon([&] { return a.done() && b.done() && c.done(); })) << "a waiter after the failed wake was never woken";
    EXPECT_EQ(a.result(), -1);
    EXPECT_EQ(b.result(), -1);
    EXPECT_EQ(c.result(), -1);
    sgcl::async::scheduler::stop();
}

// A receive from a full buffered channel releases the sender waiting
// behind it (its element moved into the buffer), and that wake has to start
// the workers and cannot: the receive returns the element it popped all the
// same, and the sender's task runs at the workers' next start. The wake's
// std::system_error came out of the receive, and the popped element was
// lost with it
TEST(Channel_Test, AReceiveWhoseSenderCannotBeWokenKeepsItsElement) {
    sgcl::async::scheduler::stop();
    sgcl::async::channel<int> ch(1);
    ASSERT_TRUE(ch.try_send(1));   // the buffer full
    auto sender = [](sgcl::async::channel<int> ch) -> sgcl::async::task<bool> {
        co_return co_await ch.send(2);
    }(ch);
    sender.resume();   // by hand, on this thread, to its wait behind the full buffer
    ASSERT_FALSE(sender.done());
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker);
    sgcl::optional<int> first;
    EXPECT_NO_THROW(first = ch.try_receive());
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    ASSERT_TRUE(first.has_value()) << "the popped element was lost with the sender's wake";
    EXPECT_EQ(*first, 1);
    auto second = ch.try_receive();   // the sender's element, moved into the buffer by the first receive
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second, 2);
    (void)sgcl::async::scheduler::workers();   // started: the sender's task queued runs
    ASSERT_TRUE(soon([&] { return sender.done(); })) << "the released sender was never woken";
    EXPECT_TRUE(sender.result());
    sgcl::async::scheduler::stop();
}

// try_receive throws nothing when the element's move cannot throw (the
// senders it releases are woken quietly), and a signal's never does
namespace {
    struct MoveMayThrow {
        MoveMayThrow() = default;
        MoveMayThrow(MoveMayThrow&&) noexcept(false) {
        }
        MoveMayThrow& operator=(MoveMayThrow&&) noexcept(false) {
            return *this;
        }
    };

    static_assert(noexcept(std::declval<const sgcl::async::channel<int>&>().try_receive()));
    static_assert(noexcept(std::declval<const sgcl::async::channel<void>&>().try_receive()));
    static_assert(noexcept(std::declval<const sgcl::async::receive_channel<int>&>().try_receive()));
    static_assert(noexcept(std::declval<const sgcl::async::receive_channel<void>&>().try_receive()));
    static_assert(!noexcept(std::declval<const sgcl::async::channel<MoveMayThrow>&>().try_receive()));
    static_assert(!noexcept(std::declval<const sgcl::async::receive_channel<MoveMayThrow>&>().try_receive()));

    // The range-for's looks (*it, it->, it == end): noexcept when T's move
    // construction is (the receive, and the element constructed in the
    // iterator); T's move assignment plays no part
    struct AssignMayThrow {
        AssignMayThrow() = default;
        AssignMayThrow(AssignMayThrow&&) noexcept {
        }
        AssignMayThrow& operator=(AssignMayThrow&&) noexcept(false) {
            return *this;
        }
    };

    template<class C>
    constexpr bool nothrow_looks() {
        using It = typename C::iterator;
        return noexcept(*std::declval<const It&>()) && noexcept(std::declval<const It&>().operator->())
            && noexcept(std::declval<const It&>() == std::default_sentinel);
    }

    template<class C>
    constexpr bool throwing_looks() {
        using It = typename C::iterator;
        return !noexcept(*std::declval<const It&>()) && !noexcept(std::declval<const It&>().operator->())
            && !noexcept(std::declval<const It&>() == std::default_sentinel);
    }

    static_assert(nothrow_looks<sgcl::async::channel<int>>());
    static_assert(nothrow_looks<sgcl::async::receive_channel<int>>());
    static_assert(throwing_looks<sgcl::async::channel<MoveMayThrow>>());
    static_assert(nothrow_looks<sgcl::async::channel<AssignMayThrow>>());   // the element is constructed in the iterator, never assigned
    static_assert(nothrow_looks<sgcl::async::receive_channel<AssignMayThrow>>());
    static_assert(throwing_looks<sgcl::async::receive_channel<MoveMayThrow>>());
}

namespace {
    // An element whose move, once armed, holds its sender inside the push
    // into the buffer (the slot reserved, not yet written) until `go`
    struct Held {
        explicit Held(int id = 0) noexcept
        : id(id) {
        }

        Held(Held&& o) noexcept
        : id(o.id) {
            if (armed.exchange(false)) {
                inside = true;
                (void)test_wait::eventually([&] { return go.load(); });
            }
        }

        Held& operator=(Held&& o) noexcept {
            id = o.id;
            return *this;
        }

        int id;
        inline static std::atomic<bool> armed = false;
        inline static std::atomic<bool> inside = false;
        inline static std::atomic<bool> go = false;
    };
}

// A send reserves a slot of the empty buffer and has not written it when
// two receivers come to wait; a second send pushes behind it and can serve
// neither. The first
// send then finishes and serves both from the buffer, and the first wake
// cannot start the workers: the second receiver is served all the same and
// both run at the workers' next start. The wake's std::system_error ended
// the send's loop, and the second receiver stayed parked with the second
// element in the buffer
TEST(Channel_Test, ASendServingTheBufferGoesOnPastAWakeThatCannotStartTheWorkers) {
    Held::armed = false;   // whatever an earlier run that failed left
    Held::inside = false;
    Held::go = false;
    sgcl::async::scheduler::stop();
    sgcl::async::channel<Held> ch(2);
    auto receiver = [](sgcl::async::channel<Held> ch) -> sgcl::async::task<int> {
        auto v = co_await ch.receive();
        co_return v ? v->id : -1;
    };
    auto r1 = receiver(ch);
    auto r2 = receiver(ch);
    std::atomic<bool> threw = false;
    std::atomic<bool> sent = false;
    Held::armed = true;
    std::thread first([&] {
        auto mine = ch;
        Held h(1);
        try {
            sent = mine.try_send(std::move(h));   // no receiver yet: into the buffer, held inside its push until `go`
        } catch (const std::system_error&) {
            threw = true;
        }
    });
    (void)test_wait::eventually([&] { return Held::inside.load(); });
    bool reached = Held::inside.load();
    r1.resume();   // by hand, on this thread, to their waits: the reserved slot is not an element yet
    r2.resume();
    bool second = ch.try_send(Held(2));   // behind the reserved slot: no receiver can be served from it yet
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker);
    Held::go = true;
    first.join();   // the first send finishes its push and serves the receivers
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_TRUE(reached);
    EXPECT_TRUE(second);
    EXPECT_FALSE(threw.load()) << "the wake's std::system_error ended the send's loop";
    EXPECT_TRUE(sent.load());
    (void)sgcl::async::scheduler::workers();   // started: the receivers' tasks queued run
    ASSERT_TRUE(soon([&] { return r1.done() && r2.done(); })) << "a receiver after the failed wake stayed parked";
    EXPECT_EQ(r1.result() + r2.result(), 3);
    sgcl::async::scheduler::stop();
    Held::armed = false;
    Held::inside = false;
    Held::go = false;
}

// A send that runs at the same moment as close() is either before the close,
// and its element is received, or after it, and it returns false: never true
// with its element left in the buffer after every receiver saw the channel
// closed and empty (review of perf-async-go, F1). Two windows lost an
// element: a sender that read the channel open, then the close and every
// receiver's end, then its push; and a slot reserved before the close and
// written after it, which a receiver that came to it took for an empty ring.
// The element's move is slowed (a bounded loop of volatile writes, no clock)
// so that the second window is wide; every form of both sides runs in every
// round, threads and tasks, and the close comes once the receivers took a
// few elements (a count, not a time). Counted: every send that returned
// true is received by a receiver, by value, and nothing is left behind.
// On the code before the fix (0673904cc) it failed in 6 runs of 6: elements
// left in 5 to 10 rounds of 250 at capacity 1, 1 to 3 at 4, 0 or 1 at 64
// (a rendezvous lost none: its elements pass the ring inside one receive)
namespace {
    struct SlowMove {
        uint64_t v = 0;

        explicit SlowMove(uint64_t v) noexcept
        : v(v) {
        }

        SlowMove(SlowMove&& o) noexcept
        : v(o.v) {
            volatile int spin = 0;   // the move between the slot's claim and its publication, made longer
            for (int i = 0; i < 256; ++i) {
                spin = spin + 1;
            }
        }

        SlowMove& operator=(SlowMove&& o) noexcept {
            v = o.v;
            return *this;
        }
    };

    struct CloseTally {
        std::atomic<long> sent{0}, sent_sum{0}, got{0}, got_sum{0};

        void sent_one(uint64_t v) noexcept {
            sent.fetch_add(1, std::memory_order_relaxed);
            sent_sum.fetch_add(long(v), std::memory_order_relaxed);
        }

        void got_one(uint64_t v) noexcept {
            got.fetch_add(1, std::memory_order_relaxed);
            got_sum.fetch_add(long(v), std::memory_order_relaxed);
        }
    };

    constexpr uint64_t CloseRaceStride = uint64_t(1) << 32;   // each sender's values apart

    sgcl::async::task<> close_race_sender(sgcl::async::channel<SlowMove> ch, CloseTally& t, uint64_t base) {
        for (uint64_t i = 0;; ++i) {
            if (!co_await ch.send(SlowMove(base + i))) {
                co_return;
            }
            t.sent_one(base + i);
        }
    }

    sgcl::async::task<> close_race_select_sender(sgcl::async::channel<SlowMove> ch, CloseTally& t, uint64_t base) {
        for (uint64_t i = 0;; ++i) {
            bool delivered = false;
            co_await sgcl::async::select(ch.on_send(SlowMove(base + i), [&] { delivered = true; }));
            if (!delivered) {
                co_return;   // served as closed
            }
            t.sent_one(base + i);
        }
    }

    sgcl::async::task<> close_race_receiver(sgcl::async::channel<SlowMove> ch, CloseTally& t) {
        while (auto v = co_await ch.receive()) {
            t.got_one(v->v);
        }
    }

    sgcl::async::task<> close_race_select_receiver(sgcl::async::channel<SlowMove> ch, CloseTally& t) {
        for (bool open = true; open;) {
            co_await sgcl::async::select(ch.on_receive([&](sgcl::optional<SlowMove> v) {
                if (v) {
                    t.got_one(v->v);
                } else {
                    open = false;
                }
            }));
        }
    }

    // try_receive until it gives nothing after the close was seen: the
    // close looked at first, so that nothing given after it is the end
    // (try_receive's nothing does not tell an empty channel from a closed
    // one); the drain of the library's own users (net: tls, proxy
    // protocol, ssh channels, the simulated network)
    void close_race_try_drain(sgcl::async::channel<SlowMove>& ch, CloseTally& t) {
        for (;;) {
            bool closed = ch.closed();
            if (auto v = ch.try_receive()) {
                t.got_one(v->v);
            } else if (closed) {
                return;
            }
        }
    }

    // One round: returns the elements left in the buffer after every
    // receiver ended; got and sent compared by the caller. try_only: the
    // receivers are try_receive drains alone (with the others beside
    // them, a waiting receive took what a drain left)
    long close_race_round(size_t capacity, CloseTally& t, bool try_only) {
        sgcl::async::channel<SlowMove> ch(capacity);
        std::vector<std::thread> senders;
        senders.emplace_back([&] {   // try_send until the close refuses it
            uint64_t base = 1 * CloseRaceStride;
            for (uint64_t i = 0;; ++i) {
                if (ch.try_send(SlowMove(base + i))) {
                    t.sent_one(base + i);
                } else if (ch.closed()) {
                    return;
                }
            }
        });
        senders.emplace_back([&] {   // the blocking send
            uint64_t base = 2 * CloseRaceStride;
            for (uint64_t i = 0; ch.send(SlowMove(base + i)).wait(); ++i) {
                t.sent_one(base + i);
            }
        });
        senders.emplace_back([&] {   // a thread's select
            uint64_t base = 3 * CloseRaceStride;
            for (uint64_t i = 0;; ++i) {
                bool delivered = false;
                (void)sgcl::async::select(ch.on_send(SlowMove(base + i), [&] { delivered = true; })).wait();
                if (!delivered) {
                    return;
                }
                t.sent_one(base + i);
            }
        });
        std::vector<sgcl::async::task<>> tasks;
        tasks.push_back(sgcl::async::spawn(close_race_sender(ch, t, 4 * CloseRaceStride)));
        tasks.push_back(sgcl::async::spawn(close_race_select_sender(ch, t, 5 * CloseRaceStride)));
        std::vector<std::thread> receivers;
        receivers.emplace_back([&] {   // try_receive
            close_race_try_drain(ch, t);
        });
        if (try_only) {
            receivers.emplace_back([&] {
                close_race_try_drain(ch, t);
            });
        } else {
            tasks.push_back(sgcl::async::spawn(close_race_receiver(ch, t)));
            tasks.push_back(sgcl::async::spawn(close_race_receiver(ch, t)));
            tasks.push_back(sgcl::async::spawn(close_race_select_receiver(ch, t)));
            receivers.emplace_back([&] {   // the blocking receive
                while (auto v = ch.receive().wait()) {
                    t.got_one(v->v);
                }
            });
            receivers.emplace_back([&] {   // a thread's select
                for (bool open = true; open;) {
                    (void)sgcl::async::select(ch.on_receive([&](sgcl::optional<SlowMove> v) {
                        if (v) {
                            t.got_one(v->v);
                        } else {
                            open = false;
                        }
                    })).wait();
                }
            });
        }
        long at_close = t.got.load() + 32;   // the close in the middle of the traffic, once 32 more elements went through
        EXPECT_TRUE(test_wait::eventually([&] { return t.got.load() >= at_close; })) << "no traffic before the close";
        ch.close();
        for (auto& s : senders) {
            s.join();
        }
        for (auto& r : receivers) {
            r.join();
        }
        for (auto& k : tasks) {
            k.wait();
        }
        long left = 0;
        while (auto v = ch.try_receive()) {   // what no receiver took: sent, and lost to them
            ++left;
            t.got_one(v->v);
        }
        return left;
    }
}

TEST(Channel_Test, ASendRacingTheCloseIsReceivedOrRefused) {
    const int Rounds = 250;
    for (bool try_only : {false, true}) {
        for (size_t capacity : {size_t(0), size_t(1), size_t(4), size_t(64)}) {
            CloseTally t;
            long left = 0, rounds_lost = 0;
            for (int round = 0; round < Rounds; ++round) {
                long l = close_race_round(capacity, t, try_only);
                left += l;
                rounds_lost += l != 0;
            }
            const char* receivers = try_only ? "try_receive drains" : "every form";
            EXPECT_EQ(left, 0) << receivers << ", capacity " << capacity << ": elements sent (true) and left in the buffer after every receiver ended, in " << rounds_lost << " of " << Rounds << " rounds";
            EXPECT_EQ(t.got.load(), t.sent.load()) << receivers << ", capacity " << capacity;
            EXPECT_EQ(t.got_sum.load(), t.sent_sum.load()) << receivers << ", capacity " << capacity;
        }
    }
}

// The ring's window in the channel's buffer (DESIGN 1235): a send that has
// won the tail and is still moving its element into the slot holds up the
// receivers at that slot. The element's move stops at a gate the test
// opens; the wait for the thread is on a condition with the hang net, and
// every way out of the test opens the gate and joins the thread
namespace {
    struct RingGate {
        std::atomic<bool> entered = {false};
        std::atomic<bool> open = {false};

        void pass() noexcept {
            entered.store(true, std::memory_order_release);
            open.wait(false, std::memory_order_acquire);
        }

        void release() noexcept {
            open.store(true, std::memory_order_release);
            open.notify_all();
        }
    };

    struct RingGateOpened {
        RingGate& gate;
        std::thread& thread;

        ~RingGateOpened() {
            gate.release();
            if (thread.joinable()) {
                thread.join();
            }
        }
    };

    // An element that stops at its gate when it is first moved: the move
    // into the ring's slot
    struct GatedMove {
        explicit GatedMove(int v, RingGate* gate = nullptr) noexcept
        : value(v)
        , gate(gate) {
        }

        GatedMove(GatedMove&& other) noexcept
        : value(other.value)
        , gate(nullptr) {   // the gate stays with the element moved first: a moved-to element never stops (left unset, a build with assertions met an old gate's address in the slot and stopped the receive at it)
            if (RingGate* g = std::exchange(other.gate, nullptr)) {
                g->pass();
            }
        }

        GatedMove& operator=(GatedMove&& other) noexcept {
            value = other.value;
            gate = std::exchange(other.gate, nullptr);
            return *this;
        }

        int value;
        RingGate* gate;
    };
}

// The first send has taken slot 0 and is moving its element in; a later send
// takes slot 1 and returns; try_receive answers nothing, the slot at the head
// not written, though an element stands behind it. Once the first send ends,
// both come out in the order of their slots
TEST(Channel_Test, AReceiveStopsAtASlotWhoseSendHasNotEnded) {
    sgcl::async::channel<GatedMove> ch(4);
    RingGate gate;
    std::atomic<bool> sent = {false};
    std::thread first([&] {
        sent = ch.try_send(GatedMove(1, &gate));
    });
    {
        RingGateOpened opened{gate, first};
        ASSERT_TRUE(test_wait::eventually([&] { return gate.entered.load(std::memory_order_acquire); }));
        EXPECT_TRUE(ch.try_send(GatedMove(2)));
        EXPECT_FALSE(ch.try_receive().has_value());
        EXPECT_FALSE(ch.try_receive().has_value());
    }
    EXPECT_TRUE(sent.load());
    auto a = ch.try_receive();
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->value, 1);
    auto b = ch.try_receive();
    ASSERT_TRUE(b.has_value());
    EXPECT_EQ(b->value, 2);
    EXPECT_FALSE(ch.try_receive().has_value());
}
