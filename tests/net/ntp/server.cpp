//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ntp::server: the answer's bytes for a request (RFC 4330 §5, RFC
// 5905 §7.3) on their own; the module's client against the server (its
// clock given, the stratum, the reference, the root delay and dispersion,
// unsynchronized); what is not a client's request left unanswered; many
// clients at once; close() and the serve's end; an SNTP client of
// Python's (python/client.py) against the server.
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/source_root.h>
#include <tests/common/eventually.h>
#include <tests/net/hook_throw.h>
#include <sgcl/net/net.h>
#include <sgcl/net/ntp.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <sstream>
#include <string>
#include <thread>

namespace {
    namespace nd = sgcl::net::ntp::detail;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    uint64_t get64(const uint8_t* p) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v = v << 8 | p[i];
        }
        return v;
    }

    uint32_t get32(const uint8_t* p) {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }

    // A query whose answer comes: its wait a net (RULES, tests under
    // load), not a measure
    net::ntp::options patient() {
        net::ntp::options o;
        o.timeout = std::chrono::seconds(30);
        return o;
    }

    // NTP's own bound (RFC 5905 §8): with the server's clock exactly `want_ms`
    // ahead of this one, the offset found is off by at most half the delay,
    // however the two ways shared it (a loaded machine's late task moves the
    // offset, never past this); 1 ms for the timestamps' rounding. It was
    // 50 ms around the offset, which an uneven 100 ms on a loaded machine passed
    void expect_offset(const net::ntp::response& r, int64_t want_ms) {
        const int64_t off = r.offset.nanoseconds() - want_ms * 1000000;
        EXPECT_LE(off < 0 ? -off : off, r.delay.nanoseconds() / 2 + 1000000) << "offset " << r.offset.nanoseconds() << " ns, delay " << r.delay.nanoseconds() << " ns";
    }

    // A server on a socket of 127.0.0.1, serving until the object goes
    struct Served {
        net::ntp::server srv;
        net::udp::socket sock;
        async::task<expected<void, io::error>> serving;

        explicit Served(net::ntp::server s)
        : srv(s) {
            sock = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
            serving = async::spawn(srv.async_serve(sock));
        }

        ~Served() {
            srv.close();
            (void)serving.wait();
        }

        sgcl::string address() const {
            return sock.local_endpoint().to_string();
        }
    };

    // A request of the version and mode given, its transmit timestamp 1..8
    std::vector<uint8_t> request(int version = 4, int mode = 3, size_t size = 48) {
        std::vector<uint8_t> r(size, 0);
        if (size > 0) {
            r[0] = uint8_t(version << 3 | mode);
        }
        if (size > 2) {
            r[2] = 6;
        }
        for (size_t i = 40; i < 48 && i < size; ++i) {
            r[i] = uint8_t(i - 39);
        }
        return r;
    }

    // What a socket of the test gets back for a datagram: the bytes, empty
    // when nothing comes within the wait
    std::vector<uint8_t> exchange(const sgcl::string& address, const std::vector<uint8_t>& out, int wait_ms = 300) {
        auto u = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
        auto to = net::endpoint::parse(address).value();
        EXPECT_TRUE(u.send_to(span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()), to));
        u.set_read_deadline(sgcl::clock::now() + wait_ms * millisecond);
        std::vector<uint8_t> in(512);
        auto d = u.receive_from(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        (void)u.close();
        if (!d) {
            EXPECT_TRUE(d.error().is_timeout()) << str(d.error().message());
            return {};
        }
        in.resize(d->size);
        return in;
    }
}

// The answer's bytes: leap, the version echoed, mode 4, the stratum, the
// poll echoed, the precision, the root delay and dispersion in 16.16, the
// reference, the reference time (the second of T2), originate the
// request's transmit, receive T2, transmit T3
TEST(NtpServer, AnswerBytes) {
    nd::NtpServerSettings s;
    s.stratum = 2;
    s.reference_id = sgcl::string("192.0.2.9");
    s.root_delay = 1500 * millisecond;
    s.root_dispersion = std::chrono::microseconds(15625);   // 1024 / 65536 s
    auto in = request(3);
    uint8_t out[48];
    const int64_t t2 = int64_t(1700000000) * 1000000000 + 250000000;
    const int64_t t3 = t2 + 1000;
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(out[0], (0 << 6) | (3 << 3) | 4);
    EXPECT_EQ(out[1], 2);
    EXPECT_EQ(out[2], 6);
    EXPECT_EQ(int8_t(out[3]), -20);
    EXPECT_EQ(get32(out + 4), 0x00018000u);
    EXPECT_EQ(get32(out + 8), 0x00000400u);
    EXPECT_EQ(get32(out + 12), 0xC0000209u);
    EXPECT_EQ(get64(out + 16), uint64_t(1700000000 + 2208988800) << 32);
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(out[24 + i], i + 1);
    }
    EXPECT_EQ(get64(out + 32), nd::ntp_from_unix_nanos(t2));
    EXPECT_EQ(get64(out + 32) & 0xFFFFFFFF, uint64_t(1) << 30);   // a quarter of a second
    EXPECT_EQ(get64(out + 40), nd::ntp_from_unix_nanos(t3));
    // stratum 1: the code, at most 4 characters; a code above stratum 1
    s.stratum = 1;
    s.reference_id = sgcl::string("GPS");
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(get32(out + 12), 0x47505300u);
    s.reference_id = sgcl::string("192.0.2.9");   // an address at stratum 1 is a code too
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(get32(out + 12), 0x3139322Eu);   // "192."
    s.stratum = 5;
    s.reference_id = sgcl::string("LOCALCLOCK");
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(get32(out + 12), 0x4C4F4341u);   // "LOCA"
    s.reference_id = sgcl::string("2001:db8::1");   // IPv6: not an IPv4 address, written as a code
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(get32(out + 12), 0x32303031u);
    s.reference_id = sgcl::string();
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(get32(out + 12), 0u);
    // the stratum held to 1..15
    s.stratum = 0;
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(out[1], 1);
    s.stratum = 99;
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(out[1], 15);
    // unsynchronized: leap 3, stratum 16
    s.unsynchronized = true;
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(out[0] >> 6, 3);
    EXPECT_EQ(out[1], 16);
    s.unsynchronized = false;
    // the short format saturated, nothing negative
    s.root_delay = 100000 * second;
    s.root_dispersion = -1 * second;
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, t2, t3), 48u);
    EXPECT_EQ(get32(out + 4), 0xFFFFFFFFu);
    EXPECT_EQ(get32(out + 8), 0u);
    // after 2036's rollover: the seconds of the next era
    const int64_t after = (int64_t(4294967296) - 2208988800 + 10) * 1000000000;
    ASSERT_EQ(nd::ntp_answer(in.data(), in.size(), out, s, after, after), 48u);
    EXPECT_EQ(get64(out + 40) >> 32, 10u);
    // longer than 48 (extension fields, a MAC): answered with 48
    auto longer = request(4, 3, 68);
    EXPECT_EQ(nd::ntp_answer(longer.data(), longer.size(), out, s, t2, t3), 48u);
    // not a client's request: no answer
    for (int v : {0, 5, 6, 7}) {
        auto r = request(v);
        EXPECT_EQ(nd::ntp_answer(r.data(), r.size(), out, s, t2, t3), 0u) << v;
    }
    for (int m : {0, 1, 2, 4, 5, 6, 7}) {
        auto r = request(4, m);
        EXPECT_EQ(nd::ntp_answer(r.data(), r.size(), out, s, t2, t3), 0u) << m;
    }
    for (size_t n : {size_t(0), size_t(1), size_t(47)}) {
        auto r = request(4, 3, n);
        EXPECT_EQ(nd::ntp_answer(r.data(), n, out, s, t2, t3), 0u) << n;
    }
    // every version 1..4 answered with its own
    for (int v = 1; v <= 4; ++v) {
        auto r = request(v);
        ASSERT_EQ(nd::ntp_answer(r.data(), r.size(), out, s, t2, t3), 48u);
        EXPECT_EQ((out[0] >> 3) & 7, v);
    }
}

// The module's client against the server: the server's clock 3 s ahead,
// its stratum, reference and root values as set
TEST(NtpServer, QueryOurServer) {
    net::ntp::server srv;
    srv.stratum = 2;
    srv.reference_id = sgcl::string("192.0.2.7");
    srv.root_delay = std::chrono::microseconds(3906250 / 1000);   // rounded down to the short format below
    srv.root_dispersion = 7812500 * nanosecond;                   // 0x200 / 65536 s
    srv.clock = [] { return time::detail::now_nanos() + int64_t(3000) * 1000000; };
    Served s(srv);
    const int64_t before = time::now().unix_nano();
    auto r = net::ntp::query(s.address(), patient());
    const int64_t after = time::now().unix_nano();
    ASSERT_TRUE(r) << str(r.error().message());
    expect_offset(*r, 3000);
    // the delay is part of the query's own time on this clock (it was under
    // 1 s, a latency a loaded machine could pass)
    EXPECT_GE(r->delay.nanoseconds(), 0);
    EXPECT_LE(r->delay.nanoseconds(), after - before + 1000000);
    EXPECT_EQ(r->stratum, 2);
    EXPECT_EQ(r->version, 4);
    EXPECT_EQ(r->leap, 0);
    EXPECT_EQ(str(r->reference_id), "192.0.2.7");
    EXPECT_EQ(r->root_dispersion.nanoseconds(), 7812500);
    EXPECT_NEAR(double(r->root_delay.nanoseconds()), 3906000.0, 20000.0);
    EXPECT_NEAR(r->precision, 1.0 / (1 << 20), 1e-9);
    // the server's clock when it answered: within the query on this clock,
    // 3 s ahead (it was read against a later now, ±1.5 s)
    EXPECT_GE(r->time.unix_nano(), before + int64_t(3000) * 1000000 - 1000000);
    EXPECT_LE(r->time.unix_nano(), after + int64_t(3000) * 1000000 + 1000000);
    EXPECT_LE(r->reference_time.unix_seconds(), r->time.unix_seconds());
    // the serve counts once its send has returned, which the client's
    // receive may come before: waited for, never assumed (a read at once
    // found 0 in the full tests without optimisation, DESIGN 1664)
    EXPECT_TRUE(test_wait::eventually([&] { return s.srv.answered() == 1u; })) << s.srv.answered();
    // a copy is the same server
    net::ntp::server copy = s.srv;
    EXPECT_EQ(copy.answered(), 1u);
}

// The defaults: stratum 10, "LOCL", the system's clock; unsynchronized
// refused by the client
TEST(NtpServer, DefaultsAndUnsynchronized) {
    {
        Served s{net::ntp::server()};
        EXPECT_EQ(s.srv.stratum, 10);
        EXPECT_EQ(str(s.srv.reference_id), "LOCL");
        auto r = net::ntp::query(s.address(), patient());
        ASSERT_TRUE(r) << str(r.error().message());
        EXPECT_EQ(r->stratum, 10);
        EXPECT_EQ(str(r->reference_id), "76.79.67.76");   // "LOCL"'s bytes: above stratum 1 the client reads an IPv4 address
        expect_offset(*r, 0);
        EXPECT_EQ(r->root_delay.nanoseconds(), 0);
    }
    net::ntp::server u;
    u.unsynchronized = true;
    Served s(u);
    auto r = net::ntp::query(s.address(), patient());
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::ntp::errc::unsynchronized);
    // the fields are read when serve() is called: a change later is not seen
    s.srv.unsynchronized = false;
    EXPECT_EQ(net::ntp::query(s.address(), patient()).error().code(), net::ntp::errc::unsynchronized);
}

// What is not a client's request gets nothing; the server goes on and
// answers the next one; a request of 68 bytes and one of version 3
TEST(NtpServer, NotRequestsLeftUnanswered) {
    Served s{net::ntp::server()};
    EXPECT_TRUE(exchange(s.address(), request(4, 4)).empty());
    EXPECT_TRUE(exchange(s.address(), request(5, 3)).empty());
    EXPECT_TRUE(exchange(s.address(), request(4, 3, 47)).empty());
    EXPECT_TRUE(exchange(s.address(), std::vector<uint8_t>(1, 0x23)).empty());
    EXPECT_EQ(s.srv.answered(), 0u);
    auto a = exchange(s.address(), request(3, 3, 68), 30000);   // an answer that comes: a net (RULES, tests under load)
    ASSERT_EQ(a.size(), 48u);
    EXPECT_EQ(a[0], (3 << 3) | 4);
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(a[24 + i], i + 1);
    }
    // longer than the server's buffer (2048 bytes since NTS: a request with eight cookies is about a
    // kilobyte, RFC 8915 §5.7): cut, dropped; one of 600 bytes (extension fields that are not NTS's) answered
    EXPECT_TRUE(exchange(s.address(), request(4, 3, 2100)).empty());
    EXPECT_EQ(exchange(s.address(), request(4, 3, 600), 30000).size(), 48u);
    EXPECT_TRUE(test_wait::eventually([&] { return s.srv.answered() == 2u; })) << s.srv.answered();   // counted after the send: waited for
}

// Many clients at once, from tasks and threads
TEST(NtpServer, ManyClients) {
    Served s{net::ntp::server()};
    std::atomic<int> ok{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 10; ++i) {
                if (net::ntp::query(s.address(), patient())) {
                    ok.fetch_add(1);
                }
            }
        });
    }
    vector<async::task<expected<net::ntp::response, io::error>>> tasks;
    for (int i = 0; i < 20; ++i) {
        tasks.push_back(async::spawn(net::ntp::async_query(s.address(), patient())));
    }
    for (auto& t : tasks) {
        if (t.wait()) {
            ok.fetch_add(1);
        }
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(ok.load(), 60);
    EXPECT_TRUE(test_wait::eventually([&] { return s.srv.answered() == 60u; })) << s.srv.answered();   // counted after the send: waited for
}

// close(): every serve ends with server_closed, whether by an address or a
// socket of the program's; close() before serve() ends it at once; a bad
// address is reported
TEST(NtpServer, CloseAndErrors) {
    net::ntp::server srv;
    auto by_address = async::spawn(srv.async_serve(sgcl::string("127.0.0.1:0")));
    auto sock = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    auto by_socket = async::spawn(srv.async_serve(sock));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    srv.close();
    auto a = by_address.wait();
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().code(), net::errc::server_closed);
    auto b = by_socket.wait();
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().code(), net::errc::server_closed);
    EXPECT_TRUE(sock.is_closed());
    // closed already: serve returns at once
    auto late = srv.serve(net::udp::bind(sgcl::string("127.0.0.1:0")).value());
    ASSERT_FALSE(late);
    EXPECT_EQ(late.error().code(), net::errc::server_closed);
    srv.close();   // twice: nothing more
    // an address that cannot be bound
    net::ntp::server other;
    auto bad = other.serve(sgcl::string("not an address"));
    EXPECT_FALSE(bad);
    // a socket closed by the program: its own error
    auto mine = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    auto t = async::spawn(other.async_serve(mine));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    (void)mine.close();
    auto r = t.wait();
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().code(), net::errc::server_closed);
}

// An SNTP client of Python's against the server: the fields it reads, its
// own offset computed from the server's clock 2 s behind
TEST(NtpServer, PythonClient) {
    if (!test_helpers::have_tool("python3")) {
        GTEST_SKIP() << "no python3";
    }
    net::ntp::server srv;
    srv.stratum = 1;
    srv.reference_id = sgcl::string("PPS");
    srv.root_dispersion = 7812500 * nanosecond;
    srv.clock = [] { return time::detail::now_nanos() - int64_t(2000) * 1000000; };
    Served s(srv);
    for (int version : {4, 3}) {
        SCOPED_TRACE(version);
        std::string script = (source_root() / "tests/net/ntp/python/client.py").string();
        // the client under the query's cap (tests/net/capped_starts.h): a run the cap ended fails the test
        int status = -1;
        std::istringstream out(test_helpers::output_and_status("python3 " + script + " " + std::to_string(s.sock.local_endpoint().port()) + " " + std::to_string(version),
                                                               test_helpers::QueryCap, &status));
        std::map<std::string, std::string> f;
        std::string l;
        while (std::getline(out, l)) {
            auto sp = l.find(' ');
            if (sp != std::string::npos) {
                f[l.substr(0, sp)] = l.substr(sp + 1);
            }
        }
        EXPECT_EQ(status, 0);
        EXPECT_EQ(f["size"], "48");
        EXPECT_EQ(f["leap"], "0");
        EXPECT_EQ(f["version"], std::to_string(version));
        EXPECT_EQ(f["mode"], "4");
        EXPECT_EQ(f["stratum"], "1");
        EXPECT_EQ(f["poll"], "7");
        EXPECT_EQ(f["precision"], "-20");
        EXPECT_EQ(f["root_delay"], "0");
        EXPECT_EQ(f["root_dispersion"], "512");
        EXPECT_EQ(f["reference"], "50505300");
        EXPECT_EQ(f["originate_matches"], "1");
        // NTP's bound (RFC 5905 §8): off by at most half the delay, whatever
        // the two ways took (it was 50 ms, which a loaded machine's uneven
        // ways passed); 1 ms for the rounding of what the script prints
        ASSERT_FALSE(f["delay_ms"].empty());
        EXPECT_LE(std::abs(std::atof(f["offset_ms"].c_str()) + 2000.0), std::atof(f["delay_ms"].c_str()) / 2 + 1.0) << f["offset_ms"] << " " << f["delay_ms"];
        EXPECT_EQ(f["reference_before_receive"], "1");
        EXPECT_EQ(f["transmit_not_before_receive"], "1");
    }
}

namespace {
    std::atomic<int> clock_calls = {0};
}

// The program's clock that throws while the server serves a socket, both
// kinds: that request goes unanswered (its query stopped by the client),
// on_error is told once a request, and the serve goes on: the next query is
// answered; on_unhandled hears nothing. Before, the serve ended with the
// exception, its socket closed (DESIGN 1144), and a program serving with
// async::go heard it in on_unhandled, whose default handler ends the
// process (DESIGN 1244)
TEST(NtpServer, AThrowingClockDropsThatRequestAlone) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    clock_calls.store(0);
    net::ntp::server srv;
    // the first call throws a std::exception, the second an int (each the
    // first call of a request: T2), the later ones read the system's clock
    srv.clock = []() -> int64_t {
        const int n = clock_calls.fetch_add(1);
        if (n < 2) {
            hook_throw::raise(hook_throw::kinds[n]);
        }
        return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    };
    hook_throw::tell_into(srv, log);
    auto sock = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    auto serving = async::spawn(srv.async_serve(sock));
    const sgcl::string at("127.0.0.1:" + std::to_string(sock.local_endpoint().port()));
    for (size_t i = 0; i < 2; ++i) {
        async::stop_source stop;
        net::ntp::options o;
        o.timeout = 30 * second;   // a net (RULES, tests under load): the query is stopped once on_error is told
        o.stop = stop.token();
        auto q = async::spawn(net::ntp::async_query(at, o));
        ASSERT_TRUE(test_wait::eventually([&] { return log->size() == i + 1; })) << i;
        EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
        EXPECT_NE(log->at(i).find("the clock, for a request of 127.0.0.1:"), std::string::npos) << log->at(i);
        stop.request_stop();
        EXPECT_FALSE(q.wait()) << i;   // never answered
        EXPECT_FALSE(sock.is_closed()) << i;
    }
    net::ntp::options o;
    o.timeout = 30 * second;
    auto r = net::ntp::query(at, o);
    ASSERT_TRUE(r) << r.error().message().as_string_view();
    // the serve counts once its send has returned, which the client's
    // receive may come before (0 here in the full tests' random order
    // without optimisation, DESIGN 1664): waited for, never assumed
    EXPECT_TRUE(test_wait::eventually([&] { return srv.answered() == 1u; })) << srv.answered();
    srv.close();
    (void)serving.wait();
    EXPECT_EQ(log->size(), 2u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}
