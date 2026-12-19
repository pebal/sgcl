//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: the race of RFC 8305 (happy eyeballs) with the dial of one address
// replaced by a script and the time by the manual clock, so that every
// step of it is seen: the families in turns (§4), the next attempt 250 ms
// after the last or at once when it fails (§5), the first connection the
// winner and a later one closed, the error of the first attempt, the
// deadline, the stop. Then the real thing over the loopback, and dns: a
// name, a number without the pool, a name that does not exist (RFC 6761
// .invalid), a wait stopped by its token or its deadline, the numbers of
// inet_aton that the strict parser refuses refused by the resolver too, and
// a dial's rule on the addresses it reaches.
#include <tests/types.h>
#include <src/net/detail/system_resolver.h>
#include <sgcl/net/net.h>
#include <tests/net/loopback_target.h>

using namespace sgcl::net;
using namespace sgcl::async;

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    enum class Script {
        black_hole,   // never answers: waits for the stop
        at_once,      // connects at once
        after_10ms,   // connects after 10 ms of the clock
        after_300ms,
        refused,      // fails at once
        unreachable
    };

    // What the fake dial saw and made, in a managed object the dial holds
    struct Dialer {
        std::mutex m;
        std::vector<net::endpoint> started;                   // in the order the race started them
        std::vector<net::endpoint> stopped;                   // ended by the race's stop
        std::map<ip_address, Script> scripts;
        vector<net::connection> made;                               // every connection it returned

        std::vector<net::endpoint> starts() {
            std::lock_guard lock(m);
            return started;
        }
    };

    net::endpoint ep(const char* address) {
        return net::endpoint(*ip_address::parse(address), 443);
    }

    net::detail::DialOne fake(tracked_ptr<Dialer> d) {
        return [d](net::endpoint to, stop_token stop) -> task<expected<net::connection, io::error>> {
            Script s;
            {
                std::lock_guard lock(d->m);
                d->started.push_back(to);
                s = d->scripts.at(to.address());
            }
            if (s == Script::refused || s == Script::unreachable) {
                co_return io::detail::fail(io::error(std::make_error_code(s == Script::refused ? std::errc::connection_refused : std::errc::host_unreachable), "dial tcp", to.to_string()));
            }
            if (s == Script::black_hole) {
                co_await stop.stopped();
                std::lock_guard lock(d->m);
                d->stopped.push_back(to);
                co_return io::detail::fail(io::error(std::make_error_code(std::errc::operation_canceled), "dial tcp", to.to_string()));
            }
            if (s == Script::after_10ms) {
                co_await sgcl::async::sleep(10ms);
            } else if (s == Script::after_300ms) {
                co_await sgcl::async::sleep(300ms);
            }
            auto pair = net::connection::in_memory();
            {
                std::lock_guard lock(d->m);
                d->made.push_back(pair.first);
            }
            co_return pair.first;
        };
    }

    task<expected<net::connection, io::error>> race(vector<net::endpoint> targets, tracked_ptr<Dialer> d, stop_token stop = {}, time_point deadline = {}) {
        co_return co_await net::detail::dial_race(std::move(targets), std::move(stop), deadline, net::detail::AttemptDelay, fake(d), "test");
    }

    vector<net::endpoint> targets_of(std::initializer_list<const char*> addresses) {
        vector<net::endpoint> out;
        for (auto a : addresses) {
            out.push_back(ep(a));
        }
        return out;
    }

    // The workers idle and the timers settled: what a step of the clock waits for
    void settle(sgcl::async::manual_clock& clock) {
        clock.advance(0ms);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        clock.advance(0ms);
    }
}

TEST(NetDial_Tests, FamiliesInTurns) {
    vector<ip_address> found;
    for (auto a : {"2001:db8::1", "2001:db8::2", "192.0.2.1", "2001:db8::3", "192.0.2.2", "192.0.2.3"}) {
        found.push_back(*ip_address::parse(a));
    }
    auto order = net::detail::interleave(found, 80);
    std::vector<std::string> got;
    for (auto& e : order) {
        got.push_back(std::string(e.to_string().data(), e.to_string().size()));
    }
    std::vector<std::string> expected = {"[2001:db8::1]:80", "192.0.2.1:80", "[2001:db8::2]:80", "192.0.2.2:80", "[2001:db8::3]:80", "192.0.2.3:80"};
    EXPECT_EQ(got, expected);   // the first family the first address's, then in turns, each in its order
    vector<ip_address> one_family;
    one_family.push_back(ip_address::loopback_v4());
    one_family.push_back(ip_address::v4(10, 0, 0, 1));
    auto same = net::detail::interleave(one_family, 1);
    ASSERT_EQ(same.size(), 2u);
    EXPECT_EQ(same[1].address(), ip_address::v4(10, 0, 0, 1));
}

TEST(NetDial_Tests, TheNextAttemptAfterTheDelay) {
    sgcl::async::manual_clock clock;
    clock.install();
    tracked_ptr<Dialer> d = make_tracked<Dialer>();
    d->scripts[ep("2001:db8::1").address()] = Script::black_hole;
    d->scripts[ep("192.0.2.1").address()] = Script::at_once;
    d->scripts[ep("2001:db8::2").address()] = Script::black_hole;
    auto t = spawn(race(targets_of({"2001:db8::1", "192.0.2.1", "2001:db8::2"}), d));
    settle(clock);
    EXPECT_EQ(d->starts().size(), 1u);          // the first alone
    clock.advance(249ms);
    settle(clock);
    EXPECT_EQ(d->starts().size(), 1u);          // not before 250 ms
    clock.advance(1ms);
    auto r = t.wait();
    ASSERT_TRUE(r) << r.error().message();
    auto starts = d->starts();
    ASSERT_EQ(starts.size(), 2u);               // the third never started: the second won
    EXPECT_EQ(starts[1], ep("192.0.2.1"));
    EXPECT_EQ(*r, d->made[0]);
    settle(clock);
    std::lock_guard lock(d->m);
    ASSERT_EQ(d->stopped.size(), 1u);           // the loser stopped
    EXPECT_EQ(d->stopped[0], ep("2001:db8::1"));
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

TEST(NetDial_Tests, AFailureStartsTheNextAtOnce) {
    sgcl::async::manual_clock clock;
    clock.install();
    tracked_ptr<Dialer> d = make_tracked<Dialer>();
    d->scripts[ep("192.0.2.1").address()] = Script::refused;
    d->scripts[ep("2001:db8::1").address()] = Script::refused;
    d->scripts[ep("192.0.2.2").address()] = Script::at_once;
    auto r = spawn(race(targets_of({"192.0.2.1", "2001:db8::1", "192.0.2.2"}), d)).wait();   // no time passes
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(d->starts().size(), 3u);
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

TEST(NetDial_Tests, EveryAttemptFailsTheFirstErrorReported) {
    tracked_ptr<Dialer> d = make_tracked<Dialer>();
    d->scripts[ep("192.0.2.1").address()] = Script::refused;
    d->scripts[ep("2001:db8::1").address()] = Script::unreachable;
    auto r = spawn(race(targets_of({"192.0.2.1", "2001:db8::1"}), d)).wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::connection_refused);   // the earliest attempt's, as Go
    // every attempt in the text, in the order they were made: two failed
    // addresses told from one
    const std::string text(r.error().message().as_string_view());
    EXPECT_NE(text.find("every address failed"), std::string::npos) << text;
    const size_t v4 = text.find("192.0.2.1"), v6 = text.find("2001:db8::1");
    EXPECT_NE(v4, std::string::npos) << text;
    EXPECT_NE(v6, std::string::npos) << text;
    EXPECT_LT(v4, v6) << text;
    auto only = spawn(race(targets_of({"2001:db8::1"}), d)).wait();   // one address, nothing to race
    ASSERT_FALSE(only);
    EXPECT_EQ(only.error().code(), std::errc::host_unreachable);
    const std::string one(only.error().message().as_string_view());
    EXPECT_NE(one.find("its only address"), std::string::npos) << one;
    EXPECT_NE(one.find("2001:db8::1"), std::string::npos) << one;
    auto none = spawn(race(vector<net::endpoint>(), d)).wait();
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), net::errc::no_suitable_address);
}

TEST(NetDial_Tests, ALaterConnectionIsClosed) {
    sgcl::async::manual_clock clock;
    clock.install();
    tracked_ptr<Dialer> d = make_tracked<Dialer>();
    d->scripts[ep("192.0.2.1").address()] = Script::after_300ms;   // started at 0, done at 300
    d->scripts[ep("2001:db8::1").address()] = Script::after_10ms;  // started at 250, done at 260: the winner
    auto t = spawn(race(targets_of({"192.0.2.1", "2001:db8::1"}), d));
    settle(clock);
    clock.advance(250ms);
    settle(clock);
    clock.advance(10ms);
    auto r = t.wait();
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(d->starts().size(), 2u);
    clock.advance(40ms);   // the first attempt connects now, after the race is over
    settle(clock);
    {
        std::lock_guard lock(d->m);
        ASSERT_EQ(d->made.size(), 2u);
        EXPECT_EQ(d->made[0], *r);
        EXPECT_FALSE(d->made[0].is_closed());
        EXPECT_TRUE(d->made[1].is_closed());   // the late one closed by the race
    }
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

TEST(NetDial_Tests, DeadlineAndStop) {
    sgcl::async::manual_clock clock;
    clock.install();
    tracked_ptr<Dialer> d = make_tracked<Dialer>();
    d->scripts[ep("2001:db8::1").address()] = Script::black_hole;
    d->scripts[ep("192.0.2.1").address()] = Script::black_hole;
    auto t = spawn(race(targets_of({"2001:db8::1", "192.0.2.1"}), d, stop_token(), clock.now() + 1s));
    settle(clock);
    clock.advance(999ms);
    settle(clock);
    EXPECT_FALSE(t.done());
    clock.advance(1ms);
    auto r = t.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
    settle(clock);
    {
        std::lock_guard lock(d->m);
        EXPECT_EQ(d->stopped.size(), 2u);     // every attempt stopped
    }
    stop_source src;
    auto u = spawn(race(targets_of({"2001:db8::1", "192.0.2.1"}), d, src.token()));
    settle(clock);
    src.request_stop();
    auto s = u.wait();
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().code(), std::errc::operation_canceled);
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

// A deadline passed before the race starts is ETIMEDOUT and no attempt,
// as a stop that came first is ECANCELED: an attempt that connects at once
// won the select against the timer before, on some runs, and a connect
// with a timeout of zero (or less) connected
TEST(NetDial_Tests, ADeadlinePassedBeforeTheStart) {
    tracked_ptr<Dialer> d = make_tracked<Dialer>();
    d->scripts[ep("192.0.2.1").address()] = Script::at_once;
    d->scripts[ep("2001:db8::1").address()] = Script::at_once;
    for (int i : range(200)) {
        (void)i;
        auto past = sgcl::clock::now() - 1s;
        auto one = spawn(race(targets_of({"192.0.2.1"}), d, stop_token(), past)).wait();
        ASSERT_FALSE(one);
        EXPECT_TRUE(one.error().is_timeout()) << one.error().message();
        auto two = spawn(race(targets_of({"2001:db8::1", "192.0.2.1"}), d, stop_token(), sgcl::clock::now())).wait();
        ASSERT_FALSE(two);
        EXPECT_TRUE(two.error().is_timeout()) << two.error().message();
    }
    EXPECT_TRUE(d->starts().empty());
    stop_source src;
    src.request_stop();
    auto both = spawn(race(targets_of({"192.0.2.1"}), d, src.token(), sgcl::clock::now() - 1s)).wait();
    ASSERT_FALSE(both);
    EXPECT_EQ(both.error().code(), std::errc::operation_canceled);   // the stop first, as everywhere
    sgcl::async::scheduler::stop();
}

// The refused path of the race over real sockets: a refused attempt starts
// the next at once (RFC 8305 §5), as AFailureStartsTheNextAtOnce shows with
// a script. The first target is 127.0.0.1 at a port a listener of the test
// had a moment ago (nothing bound there: refused at once), the second a
// listener of the test. The race's delay is 5 s here, so the second attempt
// starts at the first's refusal or after 5 s: the real dial of one address
// records its start and its end, and the second's start under 2 s after
// the first's, following the first's refusal, is the refusal's doing (the
// margin is the delay halved in whole seconds: load stalls the loopback far less, and the
// defect, the next attempt only on the delay, shows as 5 s). Another
// program that takes the closed port in between is seen, never waited for
// past the delay: one that answers wins the race (its peer is not the
// test's listener); one that holds the port silent leaves the first attempt
// open, the second starts after the delay and wins, and the race stops the
// first. Either way the try is made again on another port, at most 8 times
TEST(NetDial_Tests, ARefusedAttemptOverTheLoopbackStartsTheNextAtOnce) {
    struct Attempts {
        std::mutex m;
        std::vector<std::string> events;
        std::vector<std::chrono::steady_clock::time_point> starts;
    };
    constexpr auto delay = std::chrono::seconds(5);
    bool seen = false;
    std::string last;
    for (int i = 0; i < 8 && !seen; ++i) {
        auto l = tcp::listen(sgcl::string("127.0.0.1:0"));
        ASSERT_TRUE(l) << l.error().message();
        auto gone = tcp::listen(sgcl::string("127.0.0.1:0"));
        ASSERT_TRUE(gone) << gone.error().message();
        const net::endpoint refused = gone->local_endpoint();
        (void)gone->close();   // nothing bound at the port now: a connection there is refused
        const net::endpoint ours = l->local_endpoint();
        tracked_ptr<Attempts> at = make_tracked<Attempts>();
        net::detail::DialOne real = [at](net::endpoint to, stop_token stop) -> task<expected<net::connection, io::error>> {
            const std::string where(to.to_string().as_string_view());
            {
                std::lock_guard lock(at->m);
                at->events.push_back("start " + where);
                at->starts.push_back(std::chrono::steady_clock::now());
            }
            auto c = co_await tcp::async_connect(to.to_string(), stop);
            {
                std::lock_guard lock(at->m);
                at->events.push_back((c ? "connected " : c.error().code() == std::errc::connection_refused ? "refused " : "failed ") + where);
            }
            co_return c;
        };
        vector<net::endpoint> targets;
        targets.push_back(refused);
        targets.push_back(ours);
        auto r = spawn(net::detail::dial_race(std::move(targets), stop_token(), time_point(), delay, real, "test")).wait();
        std::vector<std::string> events;
        std::vector<std::chrono::steady_clock::time_point> starts;
        {
            std::lock_guard lock(at->m);
            events = at->events;
            starts = at->starts;
        }
        const std::string q(refused.to_string().as_string_view()), p(ours.to_string().as_string_view());
        last.clear();
        for (auto& e : events) {
            last += e + "; ";
        }
        seen = r && r->remote_endpoint() == ours &&
               events == std::vector<std::string>{"start " + q, "refused " + q, "start " + p, "connected " + p} &&
               starts.size() == 2 && starts[1] - starts[0] < delay / 2;
        if (starts.size() == 2) {
            last += std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(starts[1] - starts[0]).count()) + " ms between the starts";
        }
        if (r) {
            (void)r->close();
        }
        (void)l->close();
    }
    EXPECT_TRUE(seen) << "no try saw the refusal start the next attempt; the last: " << last;
    sgcl::async::scheduler::stop();
}

// A name dialed over the loopback. localhost has both families on macOS,
// ::1 first: the listener is on 127.0.0.1 alone and the test holds [::1] at
// its port bound and not listening (OtherLoopbackHeld), so that no other
// test's or program's listener can take it (DESIGN 1482). On macOS a SYN to
// the held port is dropped, so the attempt of ::1 is never answered and the
// race starts 127.0.0.1 after its delay, 250 ms (three dials by name: about
// 750 ms in all); on Linux the held port refuses and the race goes on at
// once. The refused path over real sockets is the test above. A host
// without an IPv6 loopback has nothing to hold: a dial of ::1 fails there
// at once. A resolver that gives one family (seen on 2026-09-28: ::1 alone,
// every run refused, the system's state and not the code) has nothing to
// fall from: the listener is then on the address it gave, the dial by name
// is checked all the same, and the fall is skipped, the addresses said.
// Every failure says what the resolver gave
TEST(NetDial_Tests, OverTheLoopback) {
    auto found = dns::lookup("localhost");
    ASSERT_TRUE(found) << found.error().message();
    std::string names;
    bool v4 = false, v6 = false;
    for (auto& a : *found) {
        names += (names.empty() ? "" : ", ") + std::string(a.to_string().as_string_view());
        (a.unmap().is_v4() ? v4 : v6) = true;
    }
    const bool both = v4 && v6;
    const ip_address at = v4 ? ip_address::loopback_v4() : found->front();
    auto l = tcp::listen(at.is_v4() ? sgcl::string("127.0.0.1:0") : sgcl::string("[" + std::string(at.to_string().as_string_view()) + "]:0"));
    ASSERT_TRUE(l) << l.error().message();
#if !defined(_WIN32)
    std::optional<sgcl_test::OtherLoopbackHeld> held_v6;   // [::1] at the port, held so that no other listener takes it
    bool no_v6 = false;
    for (int i = 0; both && i < 16; ++i) {
        held_v6.emplace(l->local_endpoint().port());
        if (held_v6->held()) {
            break;
        }
        no_v6 = held_v6->absent();   // no IPv6 loopback: nothing to hold, a dial of ::1 fails at once
        held_v6.reset();
        if (no_v6) {
            break;
        }
        (void)l->close();
        l = tcp::listen(sgcl::string("127.0.0.1:0"));
        ASSERT_TRUE(l) << l.error().message();
    }
    ASSERT_TRUE(!both || no_v6 || held_v6.has_value()) << "no port of 127.0.0.1 free on [::1] to hold";
#endif
    auto port = sgcl::to_string(l->local_endpoint().port());
    auto accepting = spawn([](net::listener l) -> task<size_t> {
        size_t n = 0;
        for (int i = 0; i < 3; ++i) {
            auto c = co_await l.async_accept();
            n += (bool)c;
            if (c) {
                (void)c->close();
            }
        }
        co_return n;
    }(*l));
    // lint-rules-grep: ok the fall from ::1 to 127.0.0.1 is the point; ::1 at the port held, no other listener there (DESIGN 1482)
    auto a = tcp::connect(sgcl::string("localhost:") + port);
    ASSERT_TRUE(a) << a.error().message() << " (localhost is " << names << ")";
    EXPECT_EQ(a->remote_endpoint().address(), at) << "localhost is " << names;
    // lint-rules-grep: ok the fall from ::1 to 127.0.0.1 is the point; ::1 at the port held, no other listener there (DESIGN 1482)
    auto b = tcp::connect(sgcl::string("localhost:") + port, 5s);
    ASSERT_TRUE(b) << b.error().message() << " (localhost is " << names << ")";
    // lint-rules-grep: ok the fall from ::1 to 127.0.0.1 is the point; ::1 at the port held, no other listener there (DESIGN 1482)
    auto c = spawn(tcp::async_connect(sgcl::string("localhost:") + port, stop_token())).wait();
    ASSERT_TRUE(c) << c.error().message() << " (localhost is " << names << ")";
    EXPECT_EQ(accepting.wait(), 3u);
    stop_source stopped;
    stopped.request_stop();
    // lint-rules-grep: ok the fall from ::1 to 127.0.0.1 is the point; ::1 at the port held, no other listener there (DESIGN 1482)
    auto cancelled = tcp::connect(sgcl::string("localhost:") + port, stopped.token());
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().code(), std::errc::operation_canceled);
    a->close();
    b->close();
    c->close();
    l->close();
    if (!both) {
        GTEST_SKIP() << "localhost is " << names << ": one family, so the fall from ::1 to 127.0.0.1 is not tried (the dial by name was)";
    }
}

TEST(NetDns_Tests, Names) {
    auto local = dns::lookup("localhost");
    ASSERT_TRUE(local) << local.error().message();
    bool loopback = false;
    for (auto& a : *local) {
        loopback |= a.is_loopback();
    }
    EXPECT_TRUE(loopback);
    auto async_local = spawn(dns::async_lookup("localhost")).wait();
    ASSERT_TRUE(async_local);
    EXPECT_EQ(async_local->size(), local->size());
    for (auto name : {"nothing.invalid", "a.b.c.invalid", ""}) {   // RFC 6761: .invalid never resolves
        auto r = dns::lookup(name);
        ASSERT_FALSE(r) << name;
        EXPECT_EQ(r.error().code(), net::errc::host_not_found) << name;
        EXPECT_EQ(r.error().op(), "lookup");
        auto ar = spawn(dns::async_lookup(name)).wait();
        ASSERT_FALSE(ar) << name;
        EXPECT_EQ(ar.error().code(), net::errc::host_not_found) << name;
    }
    auto cut = dns::lookup(sgcl::string(std::string_view("localhost\0.example", 18)));   // not "localhost": the name is not cut at the NUL
    ASSERT_FALSE(cut);
    EXPECT_EQ(cut.error().code(), net::errc::host_not_found);
    auto names = dns::reverse_lookup(ip_address::loopback_v4());
    ASSERT_TRUE(names) << names.error().message();
    ASSERT_FALSE(names->empty());
    EXPECT_FALSE((*names)[0].empty());
    auto async_names = spawn(dns::async_reverse_lookup(ip_address::loopback_v4())).wait();
    ASSERT_TRUE(async_names);
    EXPECT_EQ((*async_names)[0], (*names)[0]);
    io::error e(error_code(EAI_AGAIN, net::lookup_category()), "lookup", "x");
    EXPECT_EQ(std::string_view(e.message()), std::string("lookup x: ") + ::gai_strerror(EAI_AGAIN));
}

// net-conn 2: what ip_address::parse refuses as a number ("127.1",
// "0x7f.1", "010.0.0.1", "2130706433") is not handed to getaddrinfo as a
// name, which reads it as an address (macOS: 010.0.0.1 is 10.0.0.1, glibc:
// 8.0.0.1): invalid_address, and a dial to it reaches nothing (it reached
// 127.0.0.1)
TEST(NetDns_Tests, NumbersTheParserRefusesAreNoNames) {
    auto l = tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l) << l.error().message();
    const std::string port = std::to_string(l->local_endpoint().port());
    for (const char* host : {"010.0.0.1", "0177.0.0.1"}) {   // the libraries disagree on these: never dialed here
        auto r = dns::lookup(host);
        ASSERT_FALSE(r) << host;
        EXPECT_EQ(r.error().code(), net::errc::invalid_address) << host;
    }
    for (const char* host : {"127.1", "0x7f.1", "0x7f000001", "2130706433", "127.0.1"}) {   // 127.0.0.1 to the C library
        auto r = dns::lookup(host);
        ASSERT_FALSE(r) << host;
        EXPECT_EQ(r.error().code(), net::errc::invalid_address) << host;
        auto ar = spawn(dns::async_lookup(host)).wait();
        ASSERT_FALSE(ar) << host;
        EXPECT_EQ(ar.error().code(), net::errc::invalid_address) << host;
        auto c = tcp::connect(sgcl::string(std::string(host) + ":" + port));
        ASSERT_FALSE(c) << host << " reached " << c->remote_endpoint().to_string().as_string_view();
        EXPECT_EQ(c.error().code(), net::errc::invalid_address) << host;
        auto ac = spawn(tcp::async_connect(sgcl::string(std::string(host) + ":" + port), 5s)).wait();
        ASSERT_FALSE(ac) << host;
        EXPECT_EQ(ac.error().code(), net::errc::invalid_address) << host;
    }
    // the canonical number and a name are still themselves
    auto good = tcp::connect(sgcl::string("127.0.0.1:" + port));
    ASSERT_TRUE(good) << good.error().message();
    (void)good->close();
    EXPECT_TRUE(dns::lookup("localhost"));
    (void)l->close();
}

// The rule of a proxy's dial (net::detail::dial with allow_address): asked
// of each address a name leads to, before an attempt; every address
// refused is EACCES with nothing attempted, some refused leave the others
TEST(NetDial_Tests, TheRuleOnTheAddressesReached) {
    auto l = tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l) << l.error().message();
    const std::string port = std::to_string(l->local_endpoint().port());
    std::vector<std::string> asked;
    std::mutex m;
    net::detail::AddressRule none = [&](const endpoint& e) {
        std::lock_guard g(m);
        asked.push_back(std::string(e.to_string().as_string_view()));
        return false;
    };
    // lint-rules-grep: ok the rule over the name's addresses is the point; ::1 refused by it before any attempt (DESIGN 1482)
    auto refused = spawn(net::detail::dial(sgcl::string("localhost:" + port), stop_token(), sgcl::time_point(), none)).wait();
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::permission_denied);
    {
        std::lock_guard g(m);
        EXPECT_FALSE(asked.empty());
        for (auto& a : asked) {
            EXPECT_TRUE(a.ends_with(":" + port)) << a;
        }
    }
    net::detail::AddressRule v4_only = [](const endpoint& e) { return e.address().unmap().is_v4(); };
    // lint-rules-grep: ok the rule over the name's addresses is the point; ::1 refused by it before any attempt (DESIGN 1482)
    auto c = spawn(net::detail::dial(sgcl::string("localhost:" + port), stop_token(), sgcl::time_point(), v4_only)).wait();
    ASSERT_TRUE(c) << c.error().message();
    EXPECT_EQ(c->remote_endpoint().address(), ip_address::loopback_v4());
    (void)c->close();
    auto numeric = spawn(net::detail::dial(sgcl::string("127.0.0.1:" + port), stop_token(), sgcl::time_point(), none)).wait();
    ASSERT_FALSE(numeric);
    EXPECT_EQ(numeric.error().code(), std::errc::permission_denied);
    (void)l->close();
}

TEST(NetDns_Tests, NumbersWithoutThePool) {
    sgcl::async::blocking_pool::stop();
    ASSERT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);
    auto v4 = dns::lookup("192.0.2.7");
    ASSERT_TRUE(v4);
    ASSERT_EQ(v4->size(), 1u);
    EXPECT_EQ((*v4)[0], ip_address::v4(192, 0, 2, 7));
    auto v6 = spawn(dns::async_lookup("fe80::1%lo0")).wait();
    ASSERT_TRUE(v6);
    EXPECT_EQ((*v6)[0].to_string(), "fe80::1%lo0");
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);   // no thread was started for them
}

// The task forms start nothing at the call: the pool's job begins when the
// task first runs, so a task made and never awaited costs no thread, and
// the call itself cannot throw
TEST(NetDns_Tests, TheTaskFormsStartLazily) {
    const sgcl::string host("localhost");
    const ip_address loopback = ip_address::loopback_v4();
    static_assert(noexcept(dns::async_lookup(host)));
    static_assert(noexcept(dns::async_reverse_lookup(loopback)));
    sgcl::async::blocking_pool::stop();
    ASSERT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);
    {
        auto forward = dns::async_lookup(host);
        auto reverse = dns::async_reverse_lookup(loopback);
        EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);
    }
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);
    auto names = spawn(dns::async_reverse_lookup(ip_address::loopback_v4())).wait();
    ASSERT_TRUE(names) << names.error().message();
    EXPECT_FALSE(names->empty());
}

TEST(NetDns_Tests, AWaitEndedByItsTokenOrItsDeadline) {
    std::mutex gate;
    gate.lock();   // the job blocks until the test lets it go, as a slow resolver would
    auto slow = [&] {
        return sgcl::async::spawn_blocking([&gate]() -> expected<vector<ip_address>, io::error> {
            std::lock_guard lock(gate);
            return vector<ip_address>();
        });
    };
    stop_source src;
    auto t = spawn(net::detail::await_job(slow(), src.token(), time_point(), "slow"));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_FALSE(t.done());
    src.request_stop();
    auto r = t.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::operation_canceled);
    sgcl::async::manual_clock clock;
    clock.install();
    auto u = spawn(net::detail::await_job(slow(), stop_token(), clock.now() + 3s, "slow"));
    settle(clock);
    clock.advance(3s);
    auto timed = u.wait();
    ASSERT_FALSE(timed);
    EXPECT_TRUE(timed.error().is_timeout());
    gate.unlock();   // the jobs finish on their own; nobody reads them
    sgcl::async::blocking_pool::wait_idle();
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

// A lookup given up (the stop, or the deadline) before a thread of the pool
// takes it never reaches getaddrinfo: a name under .local costs the resolver
// seconds, a job that looks first costs nothing
// (the errors tell it: a lookup that reached getaddrinfo ends with the
// resolver's error, host_not_found for this name, never ECANCELED, and its
// ETIMEDOUT would not be the generic one; the time it took is no measure)
TEST(NetDns_Tests, AGivenUpLookupDoesNotReachTheResolver) {
    stop_source src;
    src.request_stop();
    auto stopped = net::detail::resolve_unless_given_up("sgcl-nothing-here.local", src.token(), time_point());
    ASSERT_FALSE(stopped);
    EXPECT_EQ(stopped.error().code(), std::errc::operation_canceled);
    auto late = net::detail::resolve_unless_given_up("sgcl-nothing-here.local", stop_token(), sgcl::clock::now() - 1s);
    ASSERT_FALSE(late);
    EXPECT_TRUE(late.error().is_timeout());
    EXPECT_EQ(late.error().code(), std::errc::timed_out);   // the check's own ETIMEDOUT, not a resolver's error
    sgcl::async::blocking_pool::stop();
    auto past = spawn(net::detail::lookup_until("sgcl-nothing-here.local", stop_token(), sgcl::clock::now() - 1s)).wait();
    ASSERT_FALSE(past);
    EXPECT_TRUE(past.error().is_timeout());
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);   // not even queued
    auto far = spawn(net::detail::lookup_until("localhost", stop_token(), sgcl::clock::now() + duration::max())).wait();
    ASSERT_TRUE(far) << far.error().message();   // a deadline at the clock's end is none
}
