//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::detail::Backlog and Admission (net/detail/limits.h, DESIGN 540 group
// (h)): the backlog's mark (at it the wait waits, at half it ends, set and
// add/remove alike, a zero mark taken as 1), poke waking a wait with the
// count unchanged and a poke before wait(seen) not lost, a wait woken by close and every wait after it false at
// once, many waiters woken together, no wake lost; the admission's places
// (taken to the limit and refused past it, given back, counted with no
// limit too), a wait for a place granted by a leave, close refusing the
// waiters and every later try. Every wait bounded: a lost wake fails.
// Each Backlog and Admission lives in a managed object, as the library's do
// (a member of the HTTP/2 connection, of the server's settings): a wait or a
// wake, run on a worker or another thread, makes and drops the handles inside
// it (the backlog's event), which a frame of the test's thread cannot hold.
#include <tests/types.h>
#include <src/net/detail/limits.h>

#include <chrono>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;
using sgcl::net::detail::Admission;
using sgcl::net::detail::Backlog;

namespace {
    // Whether a spawned task ends within `within` (a wait that would hang
    // on a lost wake fails instead; 30 s a net, RULES tests under
    // load, not a measure)
    template<class T>
    bool done_within(const async::task<T>& t, std::chrono::milliseconds within = 30000ms) {
        auto until = std::chrono::steady_clock::now() + within;
        while (!t.done() && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(1ms);
        }
        return t.done();
    }

    // Until a wait is registered on the backlog (bounded: 30 s a net)
    bool registered(const Backlog& b) {
        for (int i = 0; i < 30000 && !b.waiting(); ++i) {
            std::this_thread::sleep_for(1ms);
        }
        return b.waiting();
    }

    // A wait that must not end yet: given time, then looked at
    bool still_waiting(const async::task<bool>& t) {
        std::this_thread::sleep_for(20ms);
        return !t.done();
    }
}

TEST(NetLimits_Tests, BacklogBelowTheMarkDoesNotWait) {
    tracked_ptr<Backlog> b_owner = make_tracked<Backlog>(100);
    Backlog& b = *b_owner;
    EXPECT_EQ(b.high_water(), 100u);
    EXPECT_EQ(b.size(), 0u);
    EXPECT_FALSE(b.over());
    EXPECT_FALSE(b.waiting());
    auto at_once = async::spawn(b.wait());
    ASSERT_TRUE(done_within(at_once));
    EXPECT_TRUE(at_once.wait());
    b.set(99);
    EXPECT_FALSE(b.over());
    auto below = async::spawn(b.wait());
    ASSERT_TRUE(done_within(below));
    EXPECT_TRUE(below.wait());
    b.set(100);   // at the mark: over
    EXPECT_TRUE(b.over());
    b.set(0);
    // the default mark, and a mark of zero taken as 1
    EXPECT_EQ(make_tracked<Backlog>()->high_water(), Backlog::DefaultHighWater);
    tracked_ptr<Backlog> one_owner = make_tracked<Backlog>(0);
    Backlog& one = *one_owner;
    EXPECT_EQ(one.high_water(), 1u);
    one.add(1);
    EXPECT_TRUE(one.over());
    one.remove(1);
    EXPECT_FALSE(one.over());
}

TEST(NetLimits_Tests, BacklogWaitsUntilHalfTheMark) {
    tracked_ptr<Backlog> b_owner = make_tracked<Backlog>(100);
    Backlog& b = *b_owner;
    b.set(150);
    auto waiting = async::spawn(b.wait());
    ASSERT_TRUE(registered(b));
    EXPECT_TRUE(still_waiting(waiting));
    b.set(99);   // below the mark, above half: the wait goes on (hysteresis)
    EXPECT_TRUE(still_waiting(waiting));
    b.set(51);
    EXPECT_TRUE(still_waiting(waiting));
    b.set(50);   // half: woken
    ASSERT_TRUE(done_within(waiting));
    EXPECT_TRUE(waiting.wait());
    EXPECT_FALSE(b.waiting());
    EXPECT_FALSE(b.closed());
}

TEST(NetLimits_Tests, BacklogAddAndRemove) {
    tracked_ptr<Backlog> b_owner = make_tracked<Backlog>(1000);
    Backlog& b = *b_owner;
    b.add(600);
    b.add(600);
    EXPECT_EQ(b.size(), 1200u);
    EXPECT_TRUE(b.over());
    auto first = async::spawn(b.wait());
    ASSERT_TRUE(registered(b));
    auto second = async::spawn(b.wait());   // every waiter is woken by the one fall to half
    EXPECT_TRUE(still_waiting(first));
    EXPECT_TRUE(still_waiting(second));
    b.remove(600);
    EXPECT_TRUE(still_waiting(first));   // 600: below the mark, above half
    b.remove(100);
    EXPECT_EQ(b.size(), 500u);
    ASSERT_TRUE(done_within(first));
    ASSERT_TRUE(done_within(second));
    EXPECT_TRUE(first.wait());
    EXPECT_TRUE(second.wait());
    b.remove(500);
    EXPECT_EQ(b.size(), 0u);
}

// poke wakes the waiters with the count unchanged: each wait is one wake, its
// caller looks at its own state and waits again while over
TEST(NetLimits_Tests, BacklogPokeWakesWithoutAChange) {
    tracked_ptr<Backlog> b_owner = make_tracked<Backlog>(10);
    Backlog& b = *b_owner;
    b.poke();   // nobody waits: nothing
    b.set(20);
    auto waiting = async::spawn(b.wait());
    ASSERT_TRUE(registered(b));
    b.poke();
    ASSERT_TRUE(done_within(waiting));
    EXPECT_TRUE(waiting.wait());
    EXPECT_TRUE(b.over());   // still over: the caller waits again
    auto again = async::spawn(b.wait());
    ASSERT_TRUE(registered(b));
    EXPECT_TRUE(still_waiting(again));
    b.set(0);
    ASSERT_TRUE(done_within(again));
    EXPECT_TRUE(again.wait());
    // a poke between the owner's look (pokes(), read with its state) and its
    // wait is not lost: wait(seen) ends at once; with no poke since, it waits
    const uint64_t seen = b.pokes();
    b.set(20);
    b.poke();
    auto late = async::spawn(b.wait(seen));
    ASSERT_TRUE(done_within(late));
    EXPECT_TRUE(late.wait());
    auto unpoked = async::spawn(b.wait(b.pokes()));
    ASSERT_TRUE(registered(b));
    EXPECT_TRUE(still_waiting(unpoked));
    b.set(0);
    ASSERT_TRUE(done_within(unpoked));
    EXPECT_TRUE(unpoked.wait());
}

TEST(NetLimits_Tests, BacklogCloseEndsTheWaits) {
    tracked_ptr<Backlog> b_owner = make_tracked<Backlog>(10);
    Backlog& b = *b_owner;
    b.set(10);
    auto waiting = async::spawn(b.wait());
    ASSERT_TRUE(registered(b));
    b.close();
    ASSERT_TRUE(done_within(waiting));
    EXPECT_FALSE(waiting.wait());
    EXPECT_TRUE(b.closed());
    // after the close every wait is false at once, under the mark too
    EXPECT_FALSE(async::spawn(b.wait()).wait());
    b.set(0);
    EXPECT_FALSE(async::spawn(b.wait()).wait());
    b.close();   // twice: nothing more
    EXPECT_TRUE(b.closed());
}

// Many rounds of a waiter against a writer taking the count down at once: no
// wake is lost between the waiter's look and its registration (a lost one
// fails the bounded wait, not hangs)
TEST(NetLimits_Tests, BacklogLosesNoWake) {
    tracked_ptr<Backlog> b_owner = make_tracked<Backlog>(8);
    Backlog& b = *b_owner;
    for (int round : range(2000)) {
        b.set(8);
        auto waiting = async::spawn(b.wait());
        std::thread writer([&] { b.set(0); });
        writer.join();
        ASSERT_TRUE(done_within(waiting)) << "round " << round;
        EXPECT_TRUE(waiting.wait());
    }
}

TEST(NetLimits_Tests, AdmissionTakesPlacesToItsLimit) {
    tracked_ptr<Admission> a_owner = make_tracked<Admission>(2);
    Admission& a = *a_owner;
    EXPECT_EQ(a.limit(), 2u);
    EXPECT_EQ(a.active(), 0u);
    EXPECT_TRUE(a.try_enter());
    EXPECT_TRUE(a.try_enter());
    EXPECT_FALSE(a.try_enter());   // full: refused, nothing taken
    EXPECT_EQ(a.active(), 2u);
    a.leave();
    EXPECT_EQ(a.active(), 1u);
    EXPECT_TRUE(a.try_enter());
    EXPECT_FALSE(a.try_enter());
    a.leave();
    a.leave();
    EXPECT_EQ(a.active(), 0u);
}

TEST(NetLimits_Tests, AdmissionWithoutALimit) {
    tracked_ptr<Admission> a_owner = make_tracked<Admission>();   // zero: none
    Admission& a = *a_owner;
    EXPECT_EQ(a.limit(), 0u);
    for (int i : range(10000)) {
        (void)i;
        EXPECT_TRUE(a.try_enter());
    }
    EXPECT_EQ(a.active(), 10000u);
    auto entered = async::spawn(a.enter());
    ASSERT_TRUE(done_within(entered));
    EXPECT_TRUE(entered.wait());
    EXPECT_EQ(a.active(), 10001u);
    for (int i : range(10001)) {
        (void)i;
        a.leave();
    }
    EXPECT_EQ(a.active(), 0u);
    a.close();
    EXPECT_FALSE(a.try_enter());   // closed: refused even without a limit
    EXPECT_FALSE(async::spawn(a.enter()).wait());
}

// A wait for a place: granted by a leave, one place a leave; the order of two
// waiters is the semaphore's (the first that came), not looked at here
TEST(NetLimits_Tests, AdmissionEnterWaitsForAPlace) {
    tracked_ptr<Admission> a_owner = make_tracked<Admission>(1);
    Admission& a = *a_owner;
    auto now = async::spawn(a.enter());   // a place free: at once
    ASSERT_TRUE(done_within(now));
    EXPECT_TRUE(now.wait());
    auto first = async::spawn(a.enter());
    auto second = async::spawn(a.enter());
    EXPECT_TRUE(still_waiting(first));
    EXPECT_TRUE(still_waiting(second));
    EXPECT_FALSE(a.try_enter());
    a.leave();
    for (int i = 0; i < 30000 && !first.done() && !second.done(); ++i) {   // 30 s a net
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(first.done() || second.done());
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(first.done() && second.done());   // one place: one of them
    EXPECT_EQ(a.active(), 1u);
    a.leave();
    ASSERT_TRUE(done_within(first));
    ASSERT_TRUE(done_within(second));
    EXPECT_TRUE(first.wait());
    EXPECT_TRUE(second.wait());
    a.leave();
    EXPECT_EQ(a.active(), 0u);
}

TEST(NetLimits_Tests, AdmissionCloseRefusesTheWaiters) {
    tracked_ptr<Admission> a_owner = make_tracked<Admission>(1);
    Admission& a = *a_owner;
    EXPECT_TRUE(a.try_enter());
    auto first = async::spawn(a.enter());
    auto second = async::spawn(a.enter());
    EXPECT_TRUE(still_waiting(first));
    a.close();
    ASSERT_TRUE(done_within(first));
    ASSERT_TRUE(done_within(second));
    EXPECT_FALSE(first.wait());
    EXPECT_FALSE(second.wait());
    EXPECT_EQ(a.active(), 1u);   // the place held stays its holder's
    EXPECT_FALSE(a.try_enter());
    a.leave();                    // given back after the close: still refused
    EXPECT_FALSE(a.try_enter());
    EXPECT_FALSE(async::spawn(a.enter()).wait());
    EXPECT_EQ(a.active(), 0u);
    a.close();                    // twice: nothing more
}
