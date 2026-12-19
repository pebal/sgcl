//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ssh::server's penalty per address (DESIGN 1485; OpenSSH's
// PerSourcePenalties, sshd_config(5)): a connection that ends after failed
// authentications, or past login_grace_time, adds to its address's penalty;
// from the threshold on, the address is refused at the accept (closed before
// the version line) until the penalty has run down. What adds nothing: a
// login that succeeded, a hook that threw, an exempt address, the option
// off. The table itself at n and 4n addresses: its comparisons a call, its
// bytes a row, its bound. The live tests use durations of seconds (the
// penalty's own unit), wait on the server's signal that a connection's end
// was decided (server_end_test_hook), and never on a clock; the decay is
// tested through the table, whose time is given. A test waits for the end of
// every connection it admitted, its probes' too: close() ends connections
// without waiting for their ends, so an end not waited for would come into
// the next test's count (with assertions TheGracePassingCounts once took a
// late end as its connection's and found the address admitted; ExemptAndOff's
// probe was seen ending after its test had counted).
#include <tests/net/ssh/helpers.h>
#include <tests/common/plain_bytes.h>
#include <sgcl/core/collector.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/net/ip_set.h>
#include <src/net/ssh/server_state.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace d = sgcl::net::ssh::detail;

namespace {
    net::ip_address ip(const char* text) {
        return *net::ip_address::parse(sgcl::string(text));
    }

    std::atomic<int> ends{0};

    void on_end() {
        ++ends;
    }

    // The connections' ends counted while the object lives
    struct Ends {
        Ends() {
            ends = 0;
            d::server_end_test_hook.store(&on_end);
        }

        ~Ends() {
            d::server_end_test_hook.store(nullptr);
        }

        // Until n ends were decided (30 s a net, not a measure)
        bool wait(int n) const {
            const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            while (ends.load() < n && std::chrono::steady_clock::now() < net) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return ends.load() >= n;
        }
    };

    // A raw connection: true when the server's version line comes, false
    // when it is closed first (the end of the stream or a reset). The 30 s
    // deadline is a net: a refusal closes at once
    bool admitted(uint16_t port) {
        auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
        if (!c) {
            return false;
        }
        c->set_read_deadline(sgcl::clock::now() + 30 * second);
        vector<byte> buf(256);
        auto n = c->read(buf.as_slice());
        (void)c->close();
        return n && *n > 0;
    }

    // A server that refuses every password (or, with `good`, takes "secret").
    // A failure adds 30 s, the threshold 45 s: two failures in a row refuse
    // the address, one does not. The penalty runs down as time passes, so
    // two failures reach the threshold only within 15 s of each other: a
    // margin for a loaded machine, never a measure (RULES §7 "Under load")
    net::ssh::server password_server(bool good = false) {
        net::ssh::server srv = echo_server();
        srv.check_public_key = {};
        srv.check_password = [good](const sgcl::string&, sgcl::string_view pw) { return good && pw == "secret"; };
        srv.penalties = net::ssh::penalties{.auth_failure = 30 * second, .threshold = 45 * second, .max = 600 * second};
        return srv;
    }

    // A login with a wrong password, which the server refuses
    void fail_login(uint16_t port) {
        auto o = client_options();
        o.keys = {};
        o.password = crypto::secret_text("wrong");
        auto c = net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), o);
        EXPECT_FALSE(c.has_value());
    }
}

// Two failed logins in a row reach the threshold (30 s each, 45 s): the next
// connection is closed at its accept, before the version line, and a client
// fails; the first one alone does not
TEST(SshServerPenalty, FailedLoginsRefuseTheAddress) {
    Ends e;
    LocalServer s(password_server());
    fail_login(s.port);
    ASSERT_TRUE(e.wait(1));
    EXPECT_TRUE(admitted(s.port));   // 30 s: below the threshold
    ASSERT_TRUE(e.wait(2));          // the probe's own end (nothing tried before the key exchange: not counted)
    fail_login(s.port);
    ASSERT_TRUE(e.wait(3));
    EXPECT_FALSE(admitted(s.port));
    auto o = client_options();
    o.keys = {};
    o.password = crypto::secret_text("wrong");
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(c.has_value());
    EXPECT_NE(c.error().code(), net::errc::ssh_auth_failed) << text(c.error().message());   // refused before any authentication
}

// A login that succeeds after a failure in the same connection adds nothing:
// three such connections (three failures, 90 s, over the threshold if
// counted) leave the address admitted. The key is refused, the password taken
TEST(SshServerPenalty, ASuccessAfterFailuresAddsNothing) {
    Ends e;
    net::ssh::server srv = password_server(true);
    srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return false; };
    LocalServer s(srv);
    for (int i = 0; i < 3; ++i) {
        auto o = client_options();
        o.password = crypto::secret_text("secret");
        auto c = net::ssh::client::connect(s.address(), o);
        ASSERT_TRUE(c.has_value()) << text(c.error().message());
        EXPECT_TRUE(c->close());
    }
    ASSERT_TRUE(e.wait(3));
    EXPECT_TRUE(admitted(s.port));
    // the control: two such connections with the password wrong refuse the address
    for (int i = 0; i < 2; ++i) {
        fail_login(s.port);
    }
    ASSERT_TRUE(e.wait(6));   // three logins, the probe, two failures
    EXPECT_FALSE(admitted(s.port));
}

// A hook of the program's that throws ends its connection (DESIGN 1244):
// the server's fault, not the peer's, so no penalty
TEST(SshServerPenalty, AThrowingHookAddsNothing) {
    Ends e;
    net::ssh::server srv = password_server();
    srv.check_password = [](const sgcl::string&, sgcl::string_view) -> bool { throw std::runtime_error("the store is down"); };
    srv.on_error = [](const sgcl::string&) {};
    LocalServer s(srv);
    for (int i = 0; i < 3; ++i) {
        fail_login(s.port);
    }
    ASSERT_TRUE(e.wait(3));
    EXPECT_TRUE(admitted(s.port));
    ASSERT_TRUE(e.wait(4));   // the probe's own end, before the next test's count starts
}

// An exempt address, and the option off, are never refused
TEST(SshServerPenalty, ExemptAndOff) {
    for (int form = 0; form < 2; ++form) {
        Ends e;
        net::ssh::server srv = password_server();
        if (form == 0) {
            srv.penalties->exempt = net::ip_set("127.0.0.1/32");
        } else {
            srv.penalties = nullopt;
        }
        LocalServer s(srv);
        for (int i = 0; i < 4; ++i) {
            fail_login(s.port);
        }
        ASSERT_TRUE(e.wait(4)) << form;
        EXPECT_TRUE(admitted(s.port)) << form;
        ASSERT_TRUE(e.wait(5)) << form;   // the probe's own end, before the next server's count starts
    }
}

// login_grace_time passing counts (grace_exceeded): a raw connection that
// reads the version line and sends nothing is ended at the grace, which adds
// 60 s, over the threshold of 45
TEST(SshServerPenalty, TheGracePassingCounts) {
    Ends e;
    net::ssh::server srv = password_server();
    srv.login_grace_time = 200 * millisecond;
    srv.penalties->grace_exceeded = 60 * second;
    LocalServer s(srv);
    auto c = net::tcp::connect(s.address());
    ASSERT_TRUE(c.has_value());
    c->set_read_deadline(sgcl::clock::now() + 30 * second);
    vector<byte> buf(256);
    auto n = c->read(buf.as_slice());
    ASSERT_TRUE(n && *n > 0);   // the version line, then silence
    ASSERT_TRUE(e.wait(1));
    (void)c->close();
    EXPECT_FALSE(admitted(s.port));
}

// The options a program got wrong, refused at serve()'s call: a prefix out
// of its range (0, 33; 0, 129), max_addresses zero, a negative duration;
// the edges of the ranges taken (1, 32, 64, 128)
TEST(SshServerPenalty, OptionsOutOfRangeAreRefusedAtTheCall) {
    auto with = [](auto set) {
        net::ssh::penalties p;
        set(p);
        return p;
    };
    const std::vector<net::ssh::penalties> bad = {
        with([](auto& p) { p.ipv4_prefix = 0; }),
        with([](auto& p) { p.ipv4_prefix = 33; }),
        with([](auto& p) { p.ipv6_prefix = 0; }),
        with([](auto& p) { p.ipv6_prefix = 129; }),
        with([](auto& p) { p.max_addresses = 0; }),
        with([](auto& p) { p.auth_failure = -1 * second; }),
        with([](auto& p) { p.max = -1 * second; }),
    };
    for (size_t i = 0; i < bad.size(); ++i) {
        EXPECT_THROW(d::check_penalties(bad[i]), std::invalid_argument) << i;
    }
    for (auto p : {with([](auto& p) { p.ipv4_prefix = 1; p.ipv6_prefix = 1; }), with([](auto& p) { p.ipv4_prefix = 32; p.ipv6_prefix = 128; }),
                   with([](auto& p) { p.ipv6_prefix = 64; }), net::ssh::penalties{}}) {
        EXPECT_NO_THROW(d::check_penalties(p));
    }
    // through serve(): at the call, before a task
    net::ssh::server srv = echo_server();
    srv.penalties->ipv4_prefix = 33;
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    EXPECT_THROW((void)srv.async_serve(*l), std::invalid_argument);
    (void)l->close();
}

// The key a penalty is held by: the address masked to its prefix, an
// IPv4-mapped one under ipv4_prefix (the server unmaps before it asks);
// exempt asked of the address itself
TEST(SshServerPenalty, PrefixesAndExempt) {
    tracked_ptr cfg = make_tracked<d::ServerSettings>();
    cfg->penalty = net::ssh::penalties{.auth_failure = 30 * second, .threshold = 10 * second, .max_addresses = 100, .ipv4_prefix = 24, .ipv6_prefix = 64,
                                       .exempt = net::ip_set("10.0.0.5/32")};
    cfg->penalties.threshold = std::chrono::nanoseconds(cfg->penalty->threshold).count();
    cfg->penalties.max = std::chrono::nanoseconds(cfg->penalty->max).count();
    cfg->penalties.cap = cfg->penalty->max_addresses;
    EXPECT_EQ(cfg->penalty_key(ip("10.0.0.200")), ip("10.0.0.0"));
    EXPECT_EQ(cfg->penalty_key(ip("::ffff:10.0.0.7").unmap()), ip("10.0.0.0"));
    EXPECT_EQ(cfg->penalty_key(ip("2001:db8::1:2:3:4")), ip("2001:db8::"));
    cfg->penalise(ip("10.0.0.1"), 30 * second);
    EXPECT_TRUE(cfg->penalty_refuses(ip("10.0.0.200")));
    EXPECT_TRUE(cfg->penalty_refuses(ip("::ffff:10.0.0.7").unmap()));
    EXPECT_FALSE(cfg->penalty_refuses(ip("10.0.0.5")));    // exempt, its prefix penalised
    EXPECT_FALSE(cfg->penalty_refuses(ip("10.0.1.1")));    // another /24
    cfg->penalise(ip("10.0.0.5"), 30 * second);           // exempt: nothing added
    EXPECT_EQ(cfg->penalties.size(), 1u);
    cfg->penalise(ip("2001:db8::1"), 30 * second);
    EXPECT_TRUE(cfg->penalty_refuses(ip("2001:db8::ffff:1")));       // the same /64
    EXPECT_FALSE(cfg->penalty_refuses(ip("2001:db8:0:1::1")));       // another /64
    // the default prefixes: each address alone
    cfg->penalty->ipv4_prefix = 32;
    cfg->penalty->ipv6_prefix = 128;
    EXPECT_EQ(cfg->penalty_key(ip("10.0.0.200")), ip("10.0.0.200"));
    EXPECT_EQ(cfg->penalty_key(ip("2001:db8::1:2:3:4")), ip("2001:db8::1:2:3:4"));
    cfg->clear_penalties();
    EXPECT_EQ(cfg->penalties.size(), 0u);
}

// The serve's end empties the table and no row is taken after it: a
// connection still running when the accept loop ended (the program closed its
// listener, with no close() or shutdown()) and ending after it adds nothing
// (the live form: tests/net/ssh/server_penalty_end.cpp). On 0d87652a3 the
// penalty after the end added its row, held until the collector took the
// settings
TEST(SshServerPenalty, TheTableTakesNoRowOnceTheServeHasEnded) {
    tracked_ptr cfg = make_tracked<d::ServerSettings>();
    cfg->penalty = net::ssh::penalties{.auth_failure = 30 * second, .threshold = 10 * second};
    cfg->penalties.threshold = std::chrono::nanoseconds(cfg->penalty->threshold).count();
    cfg->penalties.max = std::chrono::nanoseconds(cfg->penalty->max).count();
    cfg->penalties.cap = cfg->penalty->max_addresses;
    cfg->penalise(ip("192.0.2.1"), 30 * second);
    EXPECT_EQ(cfg->penalties.size(), 1u);
    cfg->clear_penalties();   // the serve's end
    EXPECT_EQ(cfg->penalties.size(), 0u);
    cfg->penalise(ip("192.0.2.1"), 30 * second);
    cfg->penalise(ip("192.0.2.2"), 30 * second);
    EXPECT_EQ(cfg->penalties.size(), 0u);
    EXPECT_FALSE(cfg->penalty_refuses(ip("192.0.2.1")));
}

// The table's rules with its time given: the growth and its bound by max,
// the threshold and the enforcing flag kept until the penalty passes, the
// rows removed as they pass, the earliest dropped when full
TEST(SshServerPenalty, TheTableGrowsAndRunsDown) {
    constexpr int64_t S = 1000000000;   // a second, in the table's nanoseconds
    d::PenaltyTable<> t;
    t.threshold = 15 * S;
    t.max = 600 * S;
    t.cap = 3;
    const net::ip_address a = ip("192.0.2.1"), b = ip("192.0.2.2"), c = ip("192.0.2.3"), x = ip("192.0.2.4");
    int64_t now = 1000 * S;
    t.add(a, 5 * S, now);
    t.add(a, 5 * S, now);
    EXPECT_FALSE(t.refused(a, now));          // 10 s: below 15
    t.add(a, 5 * S, now);
    EXPECT_TRUE(t.refused(a, now));           // 15 s: enforced
    EXPECT_TRUE(t.refused(a, now + 10 * S));  // 5 s left: still enforced (the flag holds until the end)
    EXPECT_FALSE(t.refused(a, now + 15 * S)); // passed: the row removed
    EXPECT_EQ(t.size(), 0u);
    // the growth from what is left, bounded by max
    for (int i = 0; i < 200; ++i) {
        t.add(b, 5 * S, now);
    }
    EXPECT_TRUE(t.refused(b, now + 599 * S));
    EXPECT_FALSE(t.refused(b, now + 600 * S));
    // a penalty added later starts from what is left then
    t.add(c, 10 * S, now);
    t.add(c, 10 * S, now + 8 * S);   // 2 s left + 10: 12, below 15
    EXPECT_FALSE(t.refused(c, now + 8 * S));
    t.add(c, 10 * S, now + 8 * S);   // 22
    EXPECT_TRUE(t.refused(c, now + 29 * S));
    EXPECT_FALSE(t.refused(c, now + 30 * S));
    // full: the row whose penalty ends first goes
    t.clear();
    t.add(a, 30 * S, now);
    t.add(b, 20 * S, now);
    t.add(c, 40 * S, now);
    t.add(x, 50 * S, now);
    EXPECT_EQ(t.size(), 3u);
    EXPECT_FALSE(t.refused(b, now));   // dropped
    EXPECT_TRUE(t.refused(a, now));
    EXPECT_TRUE(t.refused(x, now));
    // zero and the edges of time: nothing added for a zero penalty; a
    // penalty near the end of the clock's range saturates
    t.clear();
    t.add(a, 0, now);
    EXPECT_EQ(t.size(), 0u);
    t.max = INT64_MAX;
    t.add(a, INT64_MAX, INT64_MAX - S);
    EXPECT_TRUE(t.refused(a, INT64_MAX - 1));
    // threshold zero: the first penalty refuses
    t.clear();
    t.max = 600 * S;
    t.threshold = 0;
    t.add(a, 1, now);
    EXPECT_TRUE(t.refused(a, now));
}

namespace {
    // A comparator that counts its calls
    struct Counting {
        static inline size_t calls = 0;
        using is_transparent = void;

        template<class A, class B>
        bool operator()(const A& a, const B& b) const {
            ++calls;
            return a < b;
        }
    };

    net::ip_address nth(size_t i) {   // distinct IPv6 addresses, out of order
        const size_t k = (i * 2654435761u) & 0xffffffffu;
        char b[64];
        std::snprintf(b, sizeof b, "2001:db8:%x:%x::1", unsigned(k >> 16), unsigned(k & 0xffff));
        return ip(b);
    }
}

// The work of one operation at n and 4n rows: a refused() lookup and an
// add() of a row there is, counted in comparisons: O(log rows), never
// O(rows): the 4n figure stays under twice the n one (a linear scan would be
// 4 times; the run prints 34.1 and 47.4)
TEST(SshServerPenalty, TheTablesWorkAtNAndFourN) {
    constexpr int64_t S = 1000000000;
    double per[2] = {};
    for (int k = 0; k < 2; ++k) {
        const size_t n = k == 0 ? 4096 : 16384;
        d::PenaltyTable<Counting> t;
        t.threshold = 15 * S;
        t.max = 600 * S;
        t.cap = n;
        for (size_t i = 0; i < n; ++i) {
            t.add(nth(i), 20 * S, 1000 * S + int64_t(i));
        }
        ASSERT_EQ(t.size(), n);
        Counting::calls = 0;
        for (size_t i = 0; i < 1000; ++i) {
            EXPECT_TRUE(t.refused(nth(i * 7 % n), 1000 * S + int64_t(n)));
            t.add(nth(i * 13 % n), 1 * S, 1000 * S + int64_t(n));
        }
        per[k] = double(Counting::calls) / 2000.0;
        std::printf("penalty table: n=%zu comparisons_per_operation=%.1f\n", n, per[k]);
    }
    EXPECT_LT(per[1], per[0] * 2.0);
    EXPECT_LT(per[1], 8.0 * 14);   // a bound of the tree's depth, every operation a few walks
}

namespace {
    // The bytes a table's trees take, counted exactly on this thread (the
    // library's count is shared by every thread, each one's last 64 KB not
    // yet in it: a figure to bound, not to read a row by)
    ptrdiff_t tally = 0;

    template<class T>
    struct Tally {
        using value_type = T;

        Tally() noexcept = default;

        template<class U>
        Tally(const Tally<U>&) noexcept {
        }

        T* allocate(size_t n) {
            tally += ptrdiff_t(n * sizeof(T));
            return static_cast<T*>(::operator new(n * sizeof(T)));
        }

        void deallocate(T* p, size_t n) noexcept {
            tally -= ptrdiff_t(n * sizeof(T));
            ::operator delete(p);
        }

        friend bool operator==(const Tally&, const Tally&) noexcept {
            return true;
        }
    };
}

namespace {
    constexpr int64_t Sec = 1000000000;
    constexpr size_t WindowRows = 400;   // 400 × 152 B = 60 800 B: inside one 64 KB step of the thread's word

    // A table the server holds (the counted allocator) with `rows` rows and
    // room for the window's
    void fill(d::PenaltyTable<>& t, size_t rows) {
        t.threshold = 15 * Sec;
        t.max = 600 * Sec;
        t.cap = rows + WindowRows;
        for (size_t i = 0; i < rows; ++i) {
            t.add(nth(i), 20 * Sec, 1000 * Sec + int64_t(i));
        }
    }

    // The counted bytes of WindowRows new rows, read from the calling
    // thread's own word (counted_memory.h: a thread counts in a word of its
    // own and brings it to the shared count at a step of 64 KB either way),
    // brought to zero first, so that the window crosses no step: what this
    // thread took, which no other thread's frees, no collection and no
    // other test's garbage can move (a sweep frees on the collector's
    // threads, into their words). `wake` is what the collector is asked in
    // the window's middle: 0 nothing, 1 a wake, 2 a cycle waited for
    ptrdiff_t window(d::PenaltyTable<>& t, int wake = 0) {
        sgcl::detail::counted_flush();
        const ptrdiff_t start = sgcl::detail::counted_line.word;
        for (size_t i = 0; i < WindowRows; ++i) {
            if (i == WindowRows / 2 && wake) {
                collector::force_collect(wake == 2);
            }
            t.add(nth(10000000 + i), 20 * Sec, 1000 * Sec);   // before every filled row ends: none passes, none removed
        }
        return sgcl::detail::counted_line.word - start;
    }

    // Counted garbage, as a dropped server's state leaves: `tables`
    // settings with `rows` rows each, let go of, their rows freed by a later
    // sweep on the collector's thread
    SGCL_NOINLINE void drop_settings(size_t tables, size_t rows) {
        for (size_t g = 0; g < tables; ++g) {
            tracked_ptr cfg = make_tracked<d::ServerSettings>();
            fill(cfg->penalties, 0);
            cfg->penalties.cap = rows;
            for (size_t i = 0; i < rows; ++i) {
                cfg->penalties.add(nth(20000000 + 1000000 * g + i), 20 * Sec, 1000 * Sec);
            }
        }
    }
}

// The bound and the bytes a row: 4 × max_addresses distinct addresses leave
// max_addresses rows; a row costs two tree nodes (the address's and the
// order's), the same bytes at n and 4n rows, all given back by clear(). The
// bytes are counted by an allocator of the test's, exactly. The table the
// server holds takes them from the counted allocator: 400 rows more on a
// table of n and of 4n rows move the calling thread's own counted word by
// the same bytes a row, and clear() gives them back to the byte. The shared
// count is not read: a collection that ends in the window brings the frees
// of other garbage into it (review of round 1, R1-D4). The heap a row takes
// is the malloc size class of each node (printed)
TEST(SshServerPenalty, TheTablesBoundAndBytesARow) {
    constexpr int64_t S = Sec;
    double per_row[2] = {};
    for (int k = 0; k < 2; ++k) {
        const size_t n = k == 0 ? 4096 : 16384;
        std::vector<net::ip_address> keys;
        keys.reserve(4 * n);
        for (size_t i = 0; i < 4 * n; ++i) {
            keys.push_back(nth(i));
        }
        {
            d::PenaltyTable<std::less<>, Tally> t;
            t.threshold = 15 * S;
            t.max = 600 * S;
            t.cap = n;
            tally = 0;
            for (size_t i = 0; i < 4 * n; ++i) {
                t.add(keys[i], 20 * S, 1000 * S + int64_t(i));
            }
            EXPECT_EQ(t.size(), n);
            per_row[k] = double(tally) / double(n);
            std::printf("penalty table: n=%zu rows=%zu bytes=%td per_row=%.1f\n", n, t.size(), tally, per_row[k]);
            t.clear();
            EXPECT_EQ(tally, 0);
        }
        tracked_ptr cfg = make_tracked<d::ServerSettings>();
        d::PenaltyTable<>& t = cfg->penalties;
        fill(t, n);
        const ptrdiff_t counted = window(t);
        std::printf("penalty table: n=%zu counted_bytes_of_%zu_rows=%td\n", n, WindowRows, counted);
        EXPECT_EQ(double(counted), per_row[k] * double(WindowRows));
        t.clear();
    }
    {
        tracked_ptr cfg = make_tracked<d::ServerSettings>();
        d::PenaltyTable<>& t = cfg->penalties;
        fill(t, 0);
        sgcl::detail::counted_flush();
        const ptrdiff_t start = sgcl::detail::counted_line.word;
        EXPECT_EQ(double(window(t)), per_row[0] * double(WindowRows));
        t.clear();
        EXPECT_EQ(sgcl::detail::counted_line.word, start);   // every byte given back
    }
    // two nodes: three links and the colour (32 bytes) with the address and
    // its row, and with the time and the address
    const double nodes = double(2 * 32 + sizeof(std::pair<const net::ip_address, d::PenaltyTable<>::Row>) + sizeof(d::PenaltyTable<>::Order));
    using MapNode = std::pair<const net::ip_address, d::PenaltyTable<>::Row>;
    const double heap = counted_block(32 + sizeof(MapNode)) + counted_block(32 + sizeof(d::PenaltyTable<>::Order));
    std::printf("penalty table: two nodes=%.0f heap_per_row=%.0f heap_at_65536=%.0f\n", nodes, heap, heap * 65536);
    EXPECT_EQ(per_row[0], per_row[1]);
    EXPECT_LE(per_row[0], nodes + 16);
}

// The bytes a row whatever the collector does (the review's probe of round 1,
// R1-D4): before each trial four settings of 4096 rows are let go of
// (counted garbage, as dropped servers leave), the table then grows to
// 16 384 rows (2.4 MB counted: enough to start a cycle), and in the window's
// middle the collector is left alone, woken, or run to its end. Every trial
// counts the bytes a row of the test's allocator exactly. Round 1's form, the
// shared count read across the same window, fell outside its bound of a 64 KB
// step in two of three trials left alone and in every trial with a cycle
// forced (the review's probe of round 1)
TEST(SshServerPenalty, TheCountedRowsHoldWhateverTheCollectorDoes) {
    ptrdiff_t asked = 0;
    {
        d::PenaltyTable<std::less<>, Tally> t;
        t.threshold = 15 * Sec;
        t.max = 600 * Sec;
        t.cap = WindowRows;
        tally = 0;
        for (size_t i = 0; i < WindowRows; ++i) {
            t.add(nth(10000000 + i), 20 * Sec, 1000 * Sec);   // before every filled row ends: none passes, none removed
        }
        asked = tally;
        t.clear();
    }
    for (int wake : {0, 1, 2}) {
        for (int trial = 0; trial < 3; ++trial) {
            drop_settings(4, 4096);
            tracked_ptr cfg = make_tracked<d::ServerSettings>();
            d::PenaltyTable<>& t = cfg->penalties;
            fill(t, 16384);
            const ptrdiff_t counted = window(t, wake);
            EXPECT_EQ(counted, asked) << "wake " << wake << " trial " << trial;
            t.clear();
        }
    }
}
