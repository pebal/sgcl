//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::server's write_idle_timeout (DESIGN 1246): a client that reads the
// head of its response and then nothing holds the connection, the
// handler that writes it and the connection's places for at most the
// bound, over every way the server writes (a streamed body, a body written
// whole, send_file, server-sent events, TLS); a slow reader that keeps
// taking bytes is not cut; zero is none. Before, write_timeout was none by
// default and bounded the whole response where set, so such a client held
// them for good. The time is the module's clock, a manual one, moved by
// the test; a wall-clock wait is only a net (RULES §7, tests under load).
// The waits counted are the reactor's parks of a write (the look hook), so
// the clock moves only once the server's write waits for the peer
#include <tests/types.h>
#include <tests/net/loopback_target.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <sgcl/async/reactor.h>
#include <sgcl/net/http/http.h>
#include <src/net/connection_state.h>
#include <src/net/http/request_state.h>
#include <src/async/timer_state.h>   // Timers::counts

#include <sys/socket.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;
    namespace hd = sgcl::net::http::detail;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    void put(const net::connection& c, const std::string& s) {
        ASSERT_TRUE(c.write(sgcl::string(std::string_view(s))));
    }

    // The parks of a write on the reactor, the process's (only the
    // server's writes of these tests wait: the requests are small)
    std::atomic<int> write_parks{0};

    void count_park(async::detail::PollSlot&, int dir, bool after, bool) {
        if (dir == 1 && !after) {
            write_parks.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // The server's write waits as they arm the idle bound (the arming's
    // hook): how many, and the point of the last. A test moves the clock
    // from the last wait, not the first: once the server's write first
    // waits, the client's system still takes what its window allows, a
    // wait for each step (3 to 15 counted, windows of 72 to 122 KB filled
    // through the server's 8 KB), and under load some come after the
    // test's first move of the clock; each starts the bound again, as the
    // rule says (DESIGN 1246, round 3)
    std::atomic<int> arms{0};
    std::atomic<int64_t> last_point{0};   // the clock's nanoseconds

    void count_arm(time_point by) {
        last_point.store(by.time_since_epoch().count());
        arms.fetch_add(1);   // after the point (both seq_cst): a test that sees the count sees its point
    }

    struct ParkCounter {
        ParkCounter() {
            async::detail::poll_look_test_hook.store(&count_park, std::memory_order_relaxed);
            net::detail::idle_arm_test_hook.store(&count_arm, std::memory_order_relaxed);
        }

        ~ParkCounter() {
            net::detail::idle_arm_test_hook.store(nullptr, std::memory_order_relaxed);
            async::detail::poll_look_test_hook.store(nullptr, std::memory_order_relaxed);
        }
    };

    // The socket's buffer of a direction (SO_SNDBUF, SO_RCVBUF) made
    // small (RULES §7, network writes); a connection without a socket of
    // its own (TLS) left as it is
    void shrink(const net::connection& c, int option, int bytes) {
        const int fd = net::detail::ConnectionAccess::impl(c).socket_fd();
        if (fd >= 0) {
            EXPECT_EQ(::setsockopt(fd, SOL_SOCKET, option, &bytes, sizeof bytes), 0);
        }
    }

    void shrink_server(const http::request& r) {
        shrink(hd::RequestAccess::impl(r)->conn, SO_SNDBUF, 8 * 1024);
    }

    // What a handler saw: its end, the error of its failed write; and what
    // the server's on_error was told
    struct Seen {
        std::atomic<bool> done{false};
        std::atomic<bool> failed{false};
        std::atomic<uint64_t> sent{0};
        std::mutex lock;
        int code = 0;
        bool timeout = false;
        std::string message;
        weak_ptr<int> frame;   // a local of the handler's frame
        std::vector<std::string> errors;   // on_error's lines, under lock

        void fail(const io::error& e) {
            {
                std::lock_guard g(lock);
                code = e.code().value();
                timeout = e.is_timeout();
                message = text(e.message());
            }
            failed.store(true);
            done.store(true);
        }

        std::vector<std::string> told() {
            std::lock_guard g(lock);
            return errors;
        }

        // the lines naming the bound (write_idle_timeout)
        size_t cuts() {
            size_t n = 0;
            for (const std::string& e : told()) {
                n += e.find("cut by write_idle_timeout") != std::string::npos;
            }
            return n;
        }
    };

    // on_error's lines kept in `seen` (none to stderr)
    void tell(http::server& s, const tracked_ptr<Seen>& seen) {
        s.on_error = [seen](const sgcl::string& e) {
            std::lock_guard g(seen->lock);
            seen->errors.push_back(text(e));
        };
    }

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    net::tls::config server_tls() {
        net::tls::config c;
        c.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        c.alpn = {sgcl::string("http/1.1")};
        return c;
    }

    struct Running {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Running(http::server s, bool secure = false)
        : server(s) {
            listener = secure ? *net::tls::listen("127.0.0.1:0", server_tls()) : *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        net::connection connect() const {
            return *net::tcp::connect(listener.local_endpoint());
        }

        std::string url(const std::string& path) const {
            return std::string(sgcl_test::url_of("https", listener, path).as_string_view());
        }
    };

    // A request's answer read to its end in a task, waited for in real
    // time (30 s a net: eventually.h), the connection closed after: "" for
    // a connection closed with nothing (one past max_connections)
    std::string answer(const Running& run) {
        auto c = run.connect();
        put(c, "GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
        auto t = async::spawn(c.async_read_all_text());
        const bool done = test_wait::eventually([&] { return t.done(); });
        (void)c.close();
        auto r = t.wait();
        EXPECT_TRUE(done) << "no answer and no close within the net";
        return r ? text(*r) : std::string();
    }

    bool served(const Running& run) {
        return answer(run).find("\r\n\r\nok") != std::string::npos;
    }

    // A raw client that reads the head of its response and then nothing,
    // its receive buffer small
    net::connection stalled(const Running& run, const std::string& target) {
        auto c = run.connect();
        shrink(c, SO_RCVBUF, 4 * 1024);
        put(c, "GET " + target + " HTTP/1.1\r\nHost: x\r\n\r\n");
        std::string got;
        char buf[1024];
        while (got.find("\r\n\r\n") == std::string::npos) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
            if (!n || *n == 0) {
                ADD_FAILURE() << "the head did not come";
                break;
            }
            got.append(buf, *n);
        }
        EXPECT_EQ(got.substr(0, 12), "HTTP/1.1 200") << got;
        return c;
    }

    void settle(async::manual_clock& clock) {
        clock.advance(0ms);
        std::this_thread::sleep_for(20ms);
        clock.advance(0ms);
    }

    // Until the server's writes have parked `n` times more than `before`
    // (real time, 30 s a net), then the reactor settled
    bool parked(async::manual_clock& clock, int before, int n = 1) {
        const bool ok = test_wait::eventually([&] { return write_parks.load() >= before + n; });
        settle(clock);
        return ok;
    }

    // The clock moved to `offset` from the point of the bound the server's
    // last wait armed (before it when negative), again from a later wait's
    // when one armed meanwhile: false when the waits did not stop (64 moves)
    bool to_bound_end(async::manual_clock& clock, duration offset) {
        for (int i = 0; i < 64; ++i) {
            const int a = arms.load();
            const time_point end = time_point(time_point::duration(last_point.load()));
            const duration d = end + offset - sgcl::clock::now();
            clock.advance(d > duration::zero() ? d : duration::zero());
            settle(clock);
            if (arms.load() == a) {
                return true;
            }
        }
        return false;
    }

    // A stalled write held 1 s before the point of its last wait's bound
    // (`held`: the test's checks there) and the clock then moved 1 s past
    // it, with no wait armed before the point: the bound ended. Again from
    // a later wait when one armed before it (the bound started again); a
    // wait armed at the point or after, its own point the bound past it at
    // least, is a write after the cut, not a restart (over TLS one such
    // wait arms as the connection ends, counted: its point the end + 61 s;
    // none over the plain socket)
    template<class F>
    void past_the_bound(async::manual_clock& clock, F&& held, duration bound = 60s) {
        for (int round = 0;; ++round) {
            ASSERT_LT(round, 16) << "the server's waits do not stop";
            ASSERT_TRUE(to_bound_end(clock, -1s)) << "the server's waits do not stop";
            const int a = arms.load();
            const time_point end = time_point(time_point::duration(last_point.load()));
            held();
            clock.advance(2s);
            settle(clock);
            if (arms.load() == a || time_point(time_point::duration(last_point.load())) >= end + bound) {
                return;
            }
        }
    }

    constexpr size_t Chunk = 64 * 1024;
    constexpr uint64_t Most = uint64_t(1) << 30;   // what a handler writes at most: far past every buffer

    // The handlers: a body streamed by flushes, a body written whole, a
    // file by send_file, server-sent events; each records its end
    http::server writer_server(const tracked_ptr<Seen>& seen, const std::string& file = {}) {
        http::server s;
        s.max_connections = 1;
        tell(s, seen);
        s.route("GET /ok", [](http::request, http::response_writer w) { w.write("ok"); });
        s.route("GET /stream", [seen](http::request r, http::response_writer w) -> async::task<> {
            shrink_server(r);
            tracked_ptr<int> mark = make_tracked<int>(1);
            seen->frame = weak_ptr<int>(mark);
            const sgcl::string chunk(std::string(Chunk, 'x'));
            for (uint64_t at = 0; at < Most; at += Chunk) {
                if (auto n = w.write(chunk); !n) {
                    seen->fail(n.error());
                    co_return;
                }
                if (auto f = co_await w.async_flush(); !f) {
                    seen->fail(f.error());
                    co_return;
                }
                seen->sent.fetch_add(Chunk);
            }
            seen->done.store(true);
        });
        s.route("GET /whole", [seen](http::request r, http::response_writer w) {
            shrink_server(r);
            w.write(sgcl::string(std::string(size_t(32) << 20, 'w')));   // sent after the handler returns
            seen->done.store(true);
        });
        s.route("GET /file", [seen, file](http::request r, http::response_writer w) {
            shrink_server(r);
            auto f = io::open(sgcl::string(file));
            ASSERT_TRUE(f);
            (void)w.write(*f);   // by sendfile after the head, when the handler has returned: the writer holds the file
            seen->done.store(true);
        });
        s.route("GET /events", [seen](http::request r, http::response_writer w) -> async::task<> {
            shrink_server(r);
            http::event_stream events(w);
            const sgcl::string data(std::string(Chunk, 'e'));
            for (uint64_t at = 0; at < Most; at += Chunk) {
                if (auto sent = co_await events.async_send(data); !sent) {
                    seen->fail(sent.error());
                    co_return;
                }
                seen->sent.fetch_add(Chunk);
            }
            seen->done.store(true);
        });
        return s;
    }

    // A client of `path` that stops reading: the connection's place held
    // up to the bound (60 s from the server's last wait) and given back
    // past it; the handler's failed
    // write, when it writes after returning, none. The request's target is
    // `target` (the path by default), on_error's line shows it as `shown`
    void cut_after_the_bound(const std::string& path, const std::string& file = {}, std::string target = {}, std::string shown = {}) {
        SCOPED_TRACE(path);
        if (target.empty()) {
            target = path;
        }
        if (shown.empty()) {
            shown = target;
        }
        async::manual_clock clock;
        clock.install();
        {
            ParkCounter parks;
            tracked_ptr seen = make_tracked<Seen>();
            http::server s = writer_server(seen, file);
            EXPECT_TRUE(s.write_idle_timeout == duration(60s));
            Running run(s);
            const int before = write_parks.load();
            auto c = stalled(run, target);
            ASSERT_TRUE(parked(clock, before));   // the server's write waits for the peer
            EXPECT_EQ(answer(run), "");           // its place held: one past max_connections closed at once
            past_the_bound(clock, [&] {
                EXPECT_FALSE(seen->failed.load());
                EXPECT_EQ(answer(run), "");       // held still within the bound
            });
            // the write failed past the bound: the connection ended, its
            // place given back (tried again for a while: the server sees
            // the end in its own time; 30 s a net, not a measure)
            EXPECT_TRUE(test_wait::eventually([&] { return served(run); }));
            // on_error told of the cut once, with the request and the
            // bound's error (DESIGN 1246; before: nothing)
            ASSERT_TRUE(test_wait::eventually([&] { return seen->cuts() >= 1; }));
            {
                const std::vector<std::string> told = seen->told();
                ASSERT_EQ(told.size(), 1u);
                EXPECT_EQ(told[0].rfind("a response to GET " + shown + " cut by write_idle_timeout: ", 0), 0u) << told[0];
                EXPECT_NE(told[0].find("timed out"), std::string::npos) << told[0];
            }
            if (path == "/stream" || path == "/events") {
                ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load(); }));
                ASSERT_TRUE(seen->failed.load());
                std::lock_guard g(seen->lock);
                EXPECT_EQ(seen->code, ETIMEDOUT) << seen->message;
                EXPECT_TRUE(seen->timeout);
                EXPECT_NE(seen->message.find("timed out"), std::string::npos) << seen->message;
            }
            // what the client has: the head and part of the body, then the
            // connection's end (a short body, never framed as whole)
            auto rest = async::spawn(c.async_read_all_text());
            EXPECT_TRUE(test_wait::eventually([&] { return rest.done(); }));
            (void)c.close();
            (void)rest.wait();
            if (path == "/stream") {
                collector::force_collect(true);
                EXPECT_TRUE(seen->frame.expired());   // the handler's frame gone with its locals
            }
            settle(clock);
            EXPECT_EQ(seen->told().size(), 1u);   // once for the connection, not again at its end
        }
        clock.uninstall();
    }
}

// A streamed body (write and flush): the handler's flush fails with
// ETIMEDOUT 60 s after the peer stopped taking bytes, the connection ends,
// its place in max_connections is given back, the handler's frame goes
// (before: held for good, the handler waiting in its flush)
TEST(HttpWriteIdle_Tests, AStreamedBodyToAClientThatStopsReading) {
    cut_after_the_bound("/stream");
}

// A body written whole, sent by the server after the handler returned
TEST(HttpWriteIdle_Tests, ABodyWrittenWholeToAClientThatStopsReading) {
    cut_after_the_bound("/whole");
}

// A file by sendfile after the head
TEST(HttpWriteIdle_Tests, AFileToAClientThatStopsReading) {
    sgcl_test::TempDir dir("write_idle");
    const std::string file = (dir.path() / "big").string();
    {
        std::ofstream out(file, std::ios::binary);
        const std::string block(1 << 20, 'f');
        for (int i = 0; i < 32; ++i) {
            out.write(block.data(), std::streamsize(block.size()));
        }
    }
    cut_after_the_bound("/file", file);
}

// Server-sent events: the stream's send fails with the bound's error
TEST(HttpWriteIdle_Tests, ServerSentEventsToAClientThatStopsReading) {
    cut_after_the_bound("/events");
}

// Over TLS: the bound is the socket's under the records; the library's
// client takes the head and reads nothing of the body
TEST(HttpWriteIdle_Tests, OverTlsToAClientThatStopsReading) {
    async::manual_clock clock;
    clock.install();
    {
        ParkCounter parks;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s = writer_server(seen);
        Running run(s, true);
        http::client web;
        web.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        const int before = write_parks.load();
        auto res = web.get(sgcl::string(run.url("/stream")));
        ASSERT_TRUE(res) << text(res.error().message());
        EXPECT_EQ(res->status(), 200);
        ASSERT_TRUE(parked(clock, before));
        past_the_bound(clock, [&] { EXPECT_FALSE(seen->failed.load()); });
        ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load(); }));
        ASSERT_TRUE(seen->failed.load());
        {
            std::lock_guard g(seen->lock);
            EXPECT_EQ(seen->code, ETIMEDOUT) << seen->message;
            EXPECT_TRUE(seen->timeout);
        }
        // on_error told once: TLS asks the socket under it whether the bound cut
        ASSERT_TRUE(test_wait::eventually([&] { return seen->cuts() >= 1; }));
        EXPECT_EQ(seen->told().size(), 1u);
        EXPECT_EQ(seen->told()[0].rfind("a response to GET /stream cut by write_idle_timeout: ", 0), 0u) << seen->told()[0];
        // the body as far as it came, then its end short: an error
        auto body = res->async_bytes();
        auto got = body.wait();
        EXPECT_FALSE(got);
    }
    clock.uninstall();
}

// A slow reader that keeps taking bytes is not cut: 40 s of the clock
// between its reads, over 60 s in all, and the body comes whole; the bound
// is a write's idle time, not the response's
TEST(HttpWriteIdle_Tests, ASlowReaderThatKeepsTakingBytesIsNotCut) {
    async::manual_clock clock;
    clock.install();
    {
        ParkCounter parks;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s;
        tell(s, seen);
        constexpr uint64_t Total = 2 << 20;
        s.route("GET /slow", [seen](http::request r, http::response_writer w) -> async::task<> {
            shrink_server(r);
            const sgcl::string chunk(std::string(Chunk, 's'));
            for (uint64_t at = 0; at < Total; at += Chunk) {
                (void)w.write(chunk);
                if (auto f = co_await w.async_flush(); !f) {
                    seen->fail(f.error());
                    co_return;
                }
            }
            seen->done.store(true);
        });
        Running run(s);
        const int before = write_parks.load();
        auto c = run.connect();
        shrink(c, SO_RCVBUF, 4 * 1024);
        put(c, "GET /slow HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
        ASSERT_TRUE(parked(clock, before));
        uint64_t got = 0;
        int steps = 0;
        char buf[16 * 1024];
        while (!seen->done.load() && steps < 10000) {
            const int p = write_parks.load();
            clock.advance(40s);   // under the bound: the write waits, the clock moves
            settle(clock);
            EXPECT_FALSE(seen->failed.load()) << "step " << steps;
            if (seen->failed.load()) {
                break;
            }
            uint64_t taken = 0;
            while (taken < 256 * 1024) {
                auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
                if (!n || *n == 0) {
                    break;
                }
                taken += *n;
            }
            got += taken;
            // the server's write went on and waits again, or the handler is done
            ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load() || write_parks.load() > p; }));
            settle(clock);
            ++steps;
        }
        EXPECT_TRUE(seen->done.load());
        EXPECT_FALSE(seen->failed.load());
        EXPECT_GT(steps * 40, 60);   // more of the clock than the bound in all
        auto rest = c.read_all_text();
        ASSERT_TRUE(rest);
        got += rest->size();
        EXPECT_GT(got, Total);   // the head and the whole body
        EXPECT_TRUE(seen->told().empty());   // nothing cut, nothing told
    }
    clock.uninstall();
}

// Zero is none: the stalled write waits past ten minutes of the clock. So
// does the far end of the type, duration::max(): now plus the bound
// saturates (sgcl::duration's arithmetic), never wraps into the past
TEST(HttpWriteIdle_Tests, ZeroIsNone) {
    for (const duration bound : {duration::zero(), duration::max()}) {
        SCOPED_TRACE(bound == duration::zero() ? "zero" : "duration::max()");
        async::manual_clock clock;
        clock.install();
        {
            ParkCounter parks;
            tracked_ptr seen = make_tracked<Seen>();
            http::server s = writer_server(seen);
            s.write_idle_timeout = bound;
            Running run(s);
            const int before = write_parks.load();
            auto c = stalled(run, "/stream");
            ASSERT_TRUE(parked(clock, before));
            clock.advance(600s);
            settle(clock);
            EXPECT_FALSE(seen->done.load());
            EXPECT_EQ(answer(run), "");   // the place held
            (void)c.close();              // the peer's end ends the write
            ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load(); }));
            EXPECT_EQ(seen->cuts(), 0u);
            std::lock_guard g(seen->lock);
            EXPECT_NE(seen->code, ETIMEDOUT) << seen->message;
        }
        clock.uninstall();
    }
}

// write_timeout keeps its meaning beside the bound: the whole response by
// its deadline, earlier than the idle time here
TEST(HttpWriteIdle_Tests, WriteTimeoutStillBoundsTheWhole) {
    async::manual_clock clock;
    clock.install();
    {
        ParkCounter parks;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s = writer_server(seen);
        s.write_timeout = 30s;
        Running run(s);
        const int before = write_parks.load();
        auto c = stalled(run, "/stream");
        ASSERT_TRUE(parked(clock, before));
        clock.advance(29s);
        settle(clock);
        EXPECT_FALSE(seen->failed.load());
        clock.advance(2s);
        settle(clock);
        ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load(); }));
        EXPECT_TRUE(seen->failed.load());
        {
            std::lock_guard g(seen->lock);
            EXPECT_EQ(seen->code, ETIMEDOUT) << seen->message;
        }
        settle(clock);
        EXPECT_EQ(seen->cuts(), 0u);   // write_timeout's end is not the idle bound's: not told as one
        (void)c.close();
    }
    clock.uninstall();
}

// One address's stalled connections hold its places for the bound at most
// (the share per address is none by default, max_connections_per_address
// 0: one address may hold every place of max_connections, here 3): with
// the three held, a fourth is closed at once; 1 s of the clock past the
// last one's bound the three are gone and the places served again
// (before: held for good)
TEST(HttpWriteIdle_Tests, OneAddressHoldsStalledPlacesForTheBoundAtMost) {
    async::manual_clock clock;
    clock.install();
    {
        ParkCounter parks;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s = writer_server(seen);
        s.max_connections = 3;
        EXPECT_EQ(s.max_connections_per_address, 0u);
        Running run(s);
        // one at a time, each write parked before the next connection
        sgcl::vector<net::connection> held;   // handles: a managed vector (RULES 3.1)
        for (int i = 0; i < 3; ++i) {
            const int before = write_parks.load();
            held.push_back(stalled(run, "/stream"));
            ASSERT_TRUE(parked(clock, before));
        }
        EXPECT_EQ(answer(run), "");   // every place held by the one address
        ASSERT_TRUE(to_bound_end(clock, 1s));   // 1 s past the last of the three bounds
        // each of the three ended by the server (its read to the end), and
        // the places served again
        for (auto& c : held) {
            auto rest = async::spawn(c.async_read_all_text());
            EXPECT_TRUE(test_wait::eventually([&] { return rest.done(); }));
            (void)c.close();
            (void)rest.wait();
        }
        EXPECT_TRUE(test_wait::eventually([&] { return served(run); }));
        // on_error told once per connection cut: three
        EXPECT_TRUE(test_wait::eventually([&] { return seen->cuts() >= 3; }));
        settle(clock);
        EXPECT_EQ(seen->cuts(), 3u);
        EXPECT_EQ(seen->told().size(), 3u);
    }
    clock.uninstall();
}

// HTTP/2 (h2c by prior knowledge): a client whose windows are the largest
// and that reads nothing past the server's SETTINGS stalls the
// connection's socket writes, not a stream's window (window_timeout stays
// apart); the bound cuts the connection, every stream on it ends, and
// on_error is told once with the peer's address (no single request owns
// the connection's writes). Frames by hand (RFC 9113 §3.4, §4.1, §6.5,
// §6.9; the request's fields by RFC 7541's static table, Appendix A:
// 2 :method GET, 6 :scheme http, 4 :path, 1 :authority)
TEST(HttpWriteIdle_Tests, AnHttp2ConnectionThatStopsReading) {
    async::manual_clock clock;
    clock.install();
    {
        ParkCounter parks;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s;
        s.h2c = true;
        tell(s, seen);
        s.route("GET /h2", [seen](http::request, http::response_writer w) -> async::task<> {
            const sgcl::string chunk(std::string(Chunk, 'h'));
            for (uint64_t at = 0; at < Most; at += Chunk) {
                (void)w.write(chunk);
                if (auto f = co_await w.async_flush(); !f) {
                    seen->fail(f.error());
                    co_return;
                }
            }
            seen->done.store(true);
        });
        Running run(s);
        auto frame = [](uint8_t type, uint8_t flags, uint32_t stream, const std::string& payload) {
            std::string f;
            f += char(payload.size() >> 16);
            f += char(payload.size() >> 8);
            f += char(payload.size());
            f += char(type);
            f += char(flags);
            f += char(stream >> 24);
            f += char(stream >> 16);
            f += char(stream >> 8);
            f += char(stream);
            return f + payload;
        };
        auto u32 = [](uint32_t v) { return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; };
        const int before = write_parks.load();
        auto c = run.connect();
        shrink(c, SO_RCVBUF, 4 * 1024);
        const std::string fields = std::string("\x82\x86", 2) + "\x44\x03/h2" + "\x41\x01x";
        put(c, std::string("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n") +
                   frame(0x4, 0, 0, std::string("\x00\x04", 2) + u32(0x7fffffff)) +   // SETTINGS: INITIAL_WINDOW_SIZE the largest
                   frame(0x8, 0, 0, u32(0x7fffffff - 65535)) +                          // WINDOW_UPDATE: the connection's the largest
                   frame(0x1, 0x5, 1, fields));                                          // HEADERS, END_STREAM | END_HEADERS
        // the server's SETTINGS read and acknowledged (its settings_timeout
        // would end the connection otherwise), then nothing more read
        std::string got;
        char buf[256];
        while (got.size() < 9 || got.size() < 9 + ((size_t(uint8_t(got[0])) << 16) | (size_t(uint8_t(got[1])) << 8) | uint8_t(got[2]))) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
            ASSERT_TRUE(n && *n > 0) << "the server's SETTINGS did not come";
            got.append(buf, *n);
        }
        ASSERT_EQ(uint8_t(got[3]), 0x4);   // SETTINGS
        put(c, frame(0x4, 0x1, 0, ""));
        ASSERT_TRUE(parked(clock, before));   // the server's socket write waits for the peer
        past_the_bound(clock, [&] { EXPECT_EQ(seen->cuts(), 0u); });
        ASSERT_TRUE(test_wait::eventually([&] { return seen->cuts() >= 1; }));
        ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load(); }));   // the stream's flush failed with its connection
        EXPECT_TRUE(seen->failed.load());
        // with the bound's error (flush.md): the writer's failed write's,
        // passed on to the streams; on 20de15398 io::errc::closed, the
        // writer's own close of the connection taken for the server's, and
        // on aa06cfd8b the stream's reset (DESIGN 1620)
        {
            std::lock_guard g(seen->lock);
            EXPECT_TRUE(seen->timeout) << seen->message;
        }
        auto rest = async::spawn(c.async_read_all_text());
        EXPECT_TRUE(test_wait::eventually([&] { return rest.done(); }));   // the connection ended
        (void)c.close();
        (void)rest.wait();
        settle(clock);
        const std::vector<std::string> told = seen->told();
        ASSERT_EQ(told.size(), 1u);
        EXPECT_EQ(told[0].rfind("a connection of 127.0.0.1:", 0), 0u) << told[0];
        EXPECT_NE(told[0].find("cut by write_idle_timeout: "), std::string::npos) << told[0];
        EXPECT_NE(told[0].find("timed out"), std::string::npos) << told[0];
    }
    clock.uninstall();
}

// The write path's cost under the bound (RULES §8, counted): a response of
// 1 MB to a fast reader over one kept connection waits for the peer many
// times, small buffers on both sides; the bound arms the direction's timer
// at the connection's first wait and keeps it while each wait moves the
// deadline later (Descriptor::move_deadline, the timer's lazy rest), so the
// twenty responses after the first add no timer and make no allocation of
// the bound's; on a write that does not wait the bound costs a load. The
// real clock: the timer armed 60 s on never fires within the test. The
// read direction's deadlines are off (idle_timeout, read_header_timeout
// zero): the server's wait for the next request arms the read direction's
// own timer once, before or after the count's start as the threads run
// (an assertion build's server comes to that wait later), and the count is
// of the bound's timers alone
TEST(HttpWriteIdle_Tests, AWaitingWriteAddsNoTimerPerWait) {
    ParkCounter parks;
    http::server s;
    s.idle_timeout = duration::zero();
    s.read_header_timeout = duration::zero();
    constexpr size_t Body = 1 << 20;
    s.route("GET /big", [](http::request r, http::response_writer w) {
        shrink_server(r);
        w.write(sgcl::string(std::string(Body, 'b')));
    });
    Running run(s);
    auto c = run.connect();
    shrink(c, SO_RCVBUF, 16 * 1024);
    std::string buf;
    auto get = [&]() {
        put(c, "GET /big HTTP/1.1\r\nHost: x\r\n\r\n");
        char b[64 * 1024];
        size_t head = std::string::npos;
        while (head == std::string::npos || buf.size() < head + 4 + Body) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(b), sizeof(b)));
            if (!n || *n == 0) {
                ADD_FAILURE() << "the response ended short";
                return;
            }
            buf.append(b, *n);
            head = buf.find("\r\n\r\n");
        }
        EXPECT_EQ(buf.substr(0, 12), "HTTP/1.1 200");
        buf.erase(0, head + 4 + Body);
    };
    get();   // the first: the connection's first wait arms the timer
    const auto added = async::detail::timers_instance().counts().added;
    const int waited = write_parks.load();
    for (int i = 0; i < 20; ++i) {
        get();
    }
    EXPECT_GT(write_parks.load() - waited, 20);   // the writes waited for the reader, more than once a response
    EXPECT_EQ(async::detail::timers_instance().counts().added - added, 0u);
    (void)c.close();
}

// A request target of the absolute form with user information reaches
// on_error's line only through url_in_message (RULES 4 "Errors"): the
// user information left out, the rest as the URL writes it (the helper's
// rule: "https://u:p@example.com/?to=a@b.c" shown as
// "https://example.com/?to=a@b.c"). Before: the target as it came, the
// password in the line (DESIGN 1246, round 3)
TEST(HttpWriteIdle_Tests, ATargetsUserInformationStaysOutOfTheLine) {
    cut_after_the_bound("/stream", {}, "http://user:pw@h/stream?token=s3cret", "http://h/stream?token=s3cret");
}

namespace {
    // A connection's two ends over loopback, `mine` the accepted one with
    // its send buffer small (8 KB) unless asked otherwise, `peer` the client
    // with its receive buffer small (4 KB), which reads nothing
    struct Ends {
        net::listener listener = *net::tcp::listen("127.0.0.1:0");
        net::connection peer = *net::tcp::connect(listener.local_endpoint());
        net::connection mine = *listener.accept();

        explicit Ends(bool small_send = true) {
            if (small_send) {
                shrink(mine, SO_SNDBUF, 8 * 1024);
            }
            shrink(peer, SO_RCVBUF, 4 * 1024);
        }

        ~Ends() {
            (void)peer.close();
            (void)mine.close();
            (void)listener.close();
        }

        net::detail::ConnImpl& impl() const {
            return net::detail::ConnectionAccess::impl(mine);
        }
    };

}

namespace {
    // The peer's reads of the tests below: n bytes at most, what its
    // system holds (a read that would wait is not made: the test knows
    // the buffers hold more)
    uint64_t take(const net::connection& c, size_t n) {
        std::vector<char> buf(n);
        auto got = c.read(span<byte>(reinterpret_cast<byte*>(buf.data()), n));
        return got ? *got : 0;
    }
}

// The rule's boundary (DESIGN 1246, round 3): the bound starts again only
// when the socket can take more of the write (the reactor's write edge).
// A client that takes bytes too few for its system to pass on (one byte at
// 20 s and one at 40 s here, the server's send buffer the system's own)
// gives the server's write no wake: it is cut at the end of the first
// bound, not later.
// ASlowReaderThatKeepsTakingBytesIsNotCut is the other side: a reader
// taking a step (256 KB) within the bound is never cut
TEST(HttpWriteIdle_Tests, AReaderTakingLessThanTheSystemsStepIsCutAfterOneBound) {
    async::manual_clock clock;
    clock.install();
    {
        ParkCounter parks;
        Ends e(false);   // the server's send buffer the system's: one byte read moves nothing of it
        e.impl().set_write_idle(60s);
        const int before = write_parks.load();
        const sgcl::string data(std::string(size_t(8) << 20, 'd'));
        auto w = async::spawn(e.mine.async_write(data));
        ASSERT_TRUE(parked(clock, before));
        // the times from the stall's last wait (the peer's system filling
        // its window takes several, some late under load)
        ASSERT_TRUE(to_bound_end(clock, -40s));   // 20 s
        const int a = arms.load();
        uint64_t got = take(e.peer, 1);
        clock.advance(20s);   // 40 s
        settle(clock);
        got += take(e.peer, 1);
        EXPECT_EQ(got, 2u);
        clock.advance(19s);   // 59 s
        settle(clock);
        EXPECT_FALSE(w.done());
        EXPECT_EQ(arms.load(), a) << "a read of one byte woke the write";
        clock.advance(2s);    // 61 s: the first bound's end; a wake between would have moved it to 80 s at least
        ASSERT_TRUE(test_wait::eventually([&] { return w.done(); }));
        auto r = w.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code().value(), ETIMEDOUT);
        EXPECT_TRUE(e.impl().take_write_idle_cut());
    }
    clock.uninstall();
}

// What the rule does not catch, the review's case scaled to the bound: a
// reader taking 64 KB each 20 s of the clock (0.5 s against a bound of
// 1.5 s), its receive buffer asked for 4 KB, the server's send buffer the
// system's default. Its system passes the reads on to the server only in
// steps of several of them (measured: a whole send buffer at once, after
// four reads or more), so a bound passes with no wake and the write is cut
// while the client reads, 128 KB taken within it. Asserted as the limit it
// is
TEST(HttpWriteIdle_Tests, AReaderSlowerThanTheSystemsStepIsCutWhileItReads) {
    async::manual_clock clock;
    clock.install();
    {
        ParkCounter parks;
        Ends e(false);
        e.impl().set_write_idle(60s);
        const int before = write_parks.load();
        const sgcl::string data(std::string(size_t(64) << 20, 'd'));
        auto w = async::spawn(e.mine.async_write(data));
        ASSERT_TRUE(parked(clock, before));
        uint64_t got = 0;
        int steps = 0;
        while (!w.done() && steps < 30) {
            clock.advance(20s);
            settle(clock);
            if (w.done()) {
                break;
            }
            got += take(e.peer, 64 * 1024);
            ++steps;
        }
        ASSERT_TRUE(test_wait::eventually([&] { return w.done(); })) << "not cut in " << steps << " steps, " << got << " bytes";
        EXPECT_GE(steps, 2);                    // cut though the client read twice within the bound
        EXPECT_GE(got, uint64_t(2) * 64 * 1024);
        auto r = w.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code().value(), ETIMEDOUT);
        EXPECT_TRUE(e.impl().take_write_idle_cut());   // the bound's, while the client read
    }
    clock.uninstall();
}

namespace {
    // The hook placed inside the bound's arming: the write deadline set to
    // now there, once, as another thread's set_deadline may fall between
    // the arming's read of the deadline and its store. The connection is
    // the test's, held on its stack for the whole write
    std::atomic<net::detail::ConnImpl*> arming{nullptr};
    std::atomic<net::detail::ConnImpl*> probing{nullptr};
    std::atomic<int> probe{0};   // 0 none, 1 the wait parked under the deadline set, 2 under another

    void deadline_now_while_armed(time_point) {
        if (net::detail::ConnImpl* c = arming.exchange(nullptr)) {
            c->set_deadline(io::detail::Descriptor::Write, sgcl::clock::now());
            probing.store(c);
        }
    }

    // The wait that follows, as it parks: what deadline the descriptor has
    // then, by a write of one byte that looks at it first (ETIMEDOUT when
    // it is the deadline set, past; else the socket, full, takes nothing)
    void probe_the_park(async::detail::PollSlot&, int dir, bool after, bool) {
        if (dir != 1 || after) {
            return;
        }
        if (net::detail::ConnImpl* c = probing.exchange(nullptr)) {
            const byte one[1] = {byte('p')};
            auto r = c->try_raw_write(span<const byte>(one, 1));
            probe.store(!r && r.error().code().value() == ETIMEDOUT ? 1 : 2);
        }
    }
}

// A write deadline set while a wait arms its bound holds: the deadline,
// now, ends the write at once (ETIMEDOUT, not the bound's cut). Before:
// the arming stored the earlier of the deadline it had read (none) and the
// bound over the new one, and the write waited the bound, 60 s (DESIGN
// 1246, round 3; the review's D5)
TEST(HttpWriteIdle_Tests, AWriteDeadlineSetAsTheBoundIsArmedHolds) {
    async::manual_clock clock;
    clock.install();
    {
        Ends e;
        e.impl().set_write_idle(60s);
        // the socket filled first and left to settle, so that the write's
        // first wait is the one the hook is in, and nothing wakes it (a
        // wait that ends ready puts the deadline back by itself)
        const sgcl::string block(std::string(64 * 1024, 'f'));
        for (int round = 0; round < 3; ++round) {
            for (int i = 0; i < 1000; ++i) {
                auto n = e.impl().try_raw_write(block.as_span());
                if (!n || *n == 0) {
                    break;
                }
            }
            std::this_thread::sleep_for(50ms);
        }
        arming.store(&e.impl());
        probe.store(0);
        async::detail::poll_look_test_hook.store(&probe_the_park, std::memory_order_relaxed);
        net::detail::idle_arm_test_hook.store(&deadline_now_while_armed, std::memory_order_relaxed);
        const sgcl::string data(std::string(size_t(8) << 20, 'd'));
        auto w = async::spawn(e.mine.async_write(data));
        const bool ended = test_wait::eventually([&] {
            clock.advance(0ms);   // a timer due now runs
            return w.done();
        });
        net::detail::idle_arm_test_hook.store(nullptr, std::memory_order_relaxed);
        async::detail::poll_look_test_hook.store(nullptr, std::memory_order_relaxed);
        probing.store(nullptr);
        // the wait parked, if it did, under the deadline set (it may also
        // end at its start, the deadline past); before: under the bound's
        // 60 s, until a wake of the socket put the deadline back
        EXPECT_NE(probe.load(), 2) << "the wait parked under the bound, the deadline set as it was armed lost";
        EXPECT_TRUE(ended) << "the write deadline set as the bound was armed was lost";
        if (!ended) {
            clock.advance(61s);
            ASSERT_TRUE(test_wait::eventually([&] { return w.done(); }));
        }
        EXPECT_EQ(arming.load(), nullptr);   // the hook ran
        auto r = w.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code().value(), ETIMEDOUT);
        EXPECT_FALSE(e.impl().take_write_idle_cut());   // the deadline's end, not the bound's
    }
    clock.uninstall();
}
