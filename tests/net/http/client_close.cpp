//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::client::close() (DESIGN 1351): every connection of the pool closed,
// idle or in use (HTTP/1.1 and HTTP/2), the dials under way stopped, a
// request after it answered io::errc::closed, through every copy; a body
// being written, a request that asked for 100-continue, and no descriptor
// of the client's open once close() returns (DESIGN 1347, O10).
//
// The HTTP/1.1 server here is written by hand over net, so that the test
// sees each connection's end from the server's side (its read ends when the
// client closes) and can leave a request without its head or a body half
// sent. The HTTP/2 cases use the library's server with h2c. Each case waits
// on its condition (eventually: the hang net, 30 s, a net and never a
// measure). On the old code close() did not exist: the old-code run
// (DESIGN 1351's entry) calls close_idle_connections() in its place, which
// leaves a connection in use, a dial and a later request alone.
#include <sgcl/async/async.h>
#include <sgcl/async/event.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/thread.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/socket.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/http/client_state.h>           // Pool: the list of the connections in use, its spaces
#include <src/net/http/detail/h2/transport.h>   // ClientH2: the live HTTP/2 connections counted
#include <tests/common/eventually.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;
    using test_wait::eventually;

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    // What the hand-written server does with a request's head
    enum class Answer : int {
        full,        // "ok", kept alive
        hold,        // nothing: the request waits for its head
        half_body,   // a head of 10 bytes' length and 5 of them
        nothing,     // the connection accepted, nothing read (a TLS handshake left waiting)
        stall        // the head read, then nothing more until `release`: a body's write fills the socket's room and waits
    };

    struct RawState {
        std::atomic<int> accepted = {0};
        std::atomic<int> ended = {0};      // connections whose read ended (the client's close)
        std::atomic<int> requests = {0};   // heads read
        std::atomic<int> answer = {int(Answer::full)};
        async::event release;              // Answer::stall: the server reads on once set
        std::mutex lock;
        vector<net::connection> conns;     // closed by the server's end (a red run leaves them open)
    };

    async::task<> serve_raw(net::connection c, tracked_ptr<RawState> st) {
        if (Answer(st->answer.load()) == Answer::nothing) {
            auto line = co_await c.async_read_line();   // waits for the client's end (a TLS hello has no newline soon)
            while (line && *line) {
                line = co_await c.async_read_line();
            }
            st->ended.fetch_add(1);
            (void)co_await c.async_close();
            co_return;
        }
        for (;;) {
            bool head = false;
            for (;;) {
                auto line = co_await c.async_read_line();
                if (!line || !*line) {
                    break;
                }
                if ((*line)->empty()) {
                    head = true;
                    break;
                }
            }
            if (!head) {
                break;
            }
            st->requests.fetch_add(1);
            const Answer a = Answer(st->answer.load());
            if (a == Answer::full) {
                (void)co_await c.async_write(string("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"));
            } else if (a == Answer::half_body) {
                (void)co_await c.async_write(string("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhello"));
            } else if (a == Answer::stall) {
                co_await st->release;   // the body left unread, then read as lines to the client's end
            }
        }
        st->ended.fetch_add(1);
        (void)co_await c.async_close();
    }

    async::task<> accept_raw(net::listener l, tracked_ptr<RawState> st) {
        while (auto c = co_await l.async_accept()) {
            st->accepted.fetch_add(1);
            {
                std::lock_guard<std::mutex> g(st->lock);
                st->conns.push_back(*c);
            }
            async::go(serve_raw(*c, st));
        }
    }

    struct RawServer {
        tracked_ptr<RawState> st = make_tracked<RawState>();
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        async::task<> serving;
        std::string address;
        string url;

        explicit RawServer(Answer a = Answer::full) {
            st->answer.store(int(a));
            address = "127.0.0.1:" + std::to_string(l.local_endpoint().port());
            url = string("http://" + address + "/");
            serving = async::spawn(accept_raw(l, st));
        }

        RawServer(const RawServer&) = delete;
        RawServer& operator=(const RawServer&) = delete;

        ~RawServer() {
            st->release.set();
            (void)l.close();
            (void)serving.wait();
            vector<net::connection> all;
            {
                std::lock_guard<std::mutex> g(st->lock);
                all = st->conns;
            }
            for (auto& c : all) {
                (void)c.close();
            }
        }

        bool all_ended() const {
            return st->ended.load() == st->accepted.load();
        }
    };

    async::task<> hold_handler(async::event release, tracked_ptr<std::atomic<int>> entered) {
        entered->fetch_add(1);
        co_await release;
    }

    async::task<> half_handler(async::event release, tracked_ptr<std::atomic<int>> entered, http::response_writer w) {
        w.set_header("Content-Length", "10");
        w.write("hello");   // rules-lint: ok the writer's write takes the bytes into its buffer and never waits (response_writer's page); the flush below is the task form
        (void)co_await w.async_flush();
        entered->fetch_add(1);
        co_await release;
    }

    // A program's dial that waits for its token's stop
    async::task<expected<net::connection, io::error>> heeding_dial(tracked_ptr<std::atomic<int>> dialing, async::stop_token stop) {
        dialing->fetch_add(1);
        while (!stop.stop_requested()) {
            co_await async::sleep(1ms);
        }
        co_return unexpected(io::error(std::make_error_code(std::errc::operation_canceled), "dial", string("stopped")));
    }

    // A program's dial that never looks at its token: it connects once `go` is set
    async::task<expected<net::connection, io::error>> heedless_dial(tracked_ptr<std::atomic<int>> dialing, async::event go, string at) {
        dialing->fetch_add(1);
        co_await go;
        co_return co_await net::tcp::async_connect(at);
    }

    // The library's server with h2c beside HTTP/1.1; the held handlers wait
    // for `release`, set by the test's end (or by the server's close)
    struct H2Server {
        http::server srv;
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        async::task<expected<void, io::error>> serving;
        async::event release;
        tracked_ptr<std::atomic<int>> entered = make_tracked<std::atomic<int>>(0);
        string url;

        explicit H2Server(uint32_t streams = 250) {
            srv.h2c = true;
            srv.max_concurrent_streams = streams;
            srv.route("GET /", [](http::request, http::response_writer w) {
                w.write("ok");
            });
            async::event rel = release;
            tracked_ptr<std::atomic<int>> in = entered;
            srv.route("GET /hold", [rel, in](http::request, http::response_writer) {
                return hold_handler(rel, in);
            });
            srv.route("GET /half", [rel, in](http::request, http::response_writer w) {
                return half_handler(rel, in, w);
            });
            url = string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()));
            serving = async::spawn(srv.async_serve(l));
        }

        H2Server(const H2Server&) = delete;
        H2Server& operator=(const H2Server&) = delete;

        ~H2Server() {
            release.set();
            srv.close();
            (void)serving.wait();
        }
    };

    bool closed_code(const io::error& e) {
        return e.code() == io::errc::closed;
    }
}

// The idle connection closed, seen by the server; a request after it, through
// the client and its copies, answers closed with the method and the URL; a
// second close() and close_idle_connections() after it do nothing more
TEST(HttpClientClose_Tests, ClosesTheIdleConnectionOfEveryCopy) {
    RawServer server;
    http::client web;
    http::client copy = web;
    {
        auto r = web.get(server.url);
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(*r->text(), "ok");
    }
    ASSERT_EQ(server.st->accepted.load(), 1);
    EXPECT_EQ(server.st->ended.load(), 0);   // idle in the pool
    copy.close();
    EXPECT_TRUE(eventually([&] { return server.st->ended.load() == 1; })) << "the idle connection not closed";
    auto later = web.get(server.url);
    ASSERT_FALSE(later);
    EXPECT_TRUE(closed_code(later.error())) << text(later.error().message());
    EXPECT_NE(text(later.error().message()).find("GET"), std::string::npos) << text(later.error().message());
    EXPECT_NE(text(later.error().message()).find(server.address), std::string::npos) << text(later.error().message());
    http::client made_after = web;   // a copy made after the close shares the closed pool
    auto post = made_after.post(server.url, "text/plain", "x");
    ASSERT_FALSE(post);
    EXPECT_TRUE(closed_code(post.error()));
    auto task = copy.async_get(server.url).wait();
    ASSERT_FALSE(task);
    EXPECT_TRUE(closed_code(task.error()));
    auto ws = web.websocket(string("ws://" + server.address + "/"));
    ASSERT_FALSE(ws);
    EXPECT_TRUE(closed_code(ws.error())) << text(ws.error().message());
    web.close();
    web.close_idle_connections();
    EXPECT_EQ(server.st->accepted.load(), 1) << "a request after close() dialed";
}

// The pool's list of connections in use holds each weakly: a response the
// program drops unread lets its connection go at the sweep, as before, and
// its dead entry is pruned when the list passes twice what is live (64 at
// least). Rounds of 50 responses held unread, then dropped and collected:
// the list stays within 150 entries (twice the 50 live, and room for a few
// records a stale word of the stack still keeps through a collection),
// where 8 rounds without the prune leave 400. The work is counted
// (entries), not timed
TEST(HttpClientClose_Tests, TheListOfConnectionsInUseIsBoundedByWhatIsLive) {
    RawServer server(Answer::half_body);   // a body never ended: each response keeps its connection in use
    http::client web;
    constexpr int Rounds = 8;
    constexpr int PerRound = 50;
    size_t most = 0;
    for (int round = 0; round < Rounds; ++round) {
        {
            vector<http::response> held;
            for (int i = 0; i < PerRound; ++i) {
                auto r = web.get(server.url);
                ASSERT_TRUE(r) << text(r.error().message());
                held.push_back(*r);
            }
            http::detail::Pool& p = *http::detail::ClientAccess::pool(web);
            std::lock_guard<std::mutex> g(p.lock);
            most = std::max(most, p.busy.size());
        }
        collector::force_collect(true);   // the dropped responses swept: their records gone, their connections closed
    }
    std::printf("[ figures  ] the most entries in the list: %zu after %d responses dropped unread\n", most, Rounds * PerRound);
    // the bound Pool::busy states (DESIGN 1347, G6): max(64, 2 n) + 1 for n
    // in use at once, the entries of records gone pruned at the next hold
    EXPECT_LE(most, std::max<size_t>(64, 2 * PerRound) + 1) << "the list grows with the responses dropped, not with those live";
    EXPECT_EQ(server.st->accepted.load(), Rounds * PerRound);
    web.close();
    EXPECT_TRUE(eventually([&] { return server.all_ended(); })) << "a dropped response's connection still open";
}

namespace {
    // A response held unread, dropped in a frame of its own; its
    // connection's handle kept, as a word a frame is traced by keeps the
    // connection's state alive past the response (DESIGN 1669)
    SGCL_NOINLINE net::connection drop_one_keeping_its_connection(const http::client& web, const RawServer& server) {
        net::connection kept;
        off_frame([&] {
            auto r = web.get(server.url);
            ASSERT_TRUE(r) << text(r.error().message());
            http::detail::Pool& p = *http::detail::ClientAccess::pool(web);
            std::lock_guard<std::mutex> g(p.lock);
            ASSERT_EQ(p.busy.size(), 1u);
            tracked_ptr<http::detail::BusyConnection> b = p.busy[0].record.lock();
            ASSERT_TRUE(b);
            kept = b->c;
        });
        return kept;
    }

    bool written_closed(const net::connection& c) {
        const char x = 'x';
        auto w = c.write(span<const byte>(reinterpret_cast<const byte*>(&x), 1));
        return !w && closed_code(w.error());
    }
}

// The transport of a response dropped unread is closed by the pool, whatever
// keeps the connection's state alive past the response: the handle kept
// here plays the word that is no pointer, read as one in a frame traced
// conservatively (under the address sanitizer of Apple's clang, the frame of
// this file's server's read held the client's connection, and its read
// waited for that connection's end: 2 to 7 connections of 400 open past
// close() in TheListOfConnectionsInUseIsBoundedByWhatIsLive). The record
// gone, the next prune closes it (64 entries), and close() does too; on the
// old code neither reached it (the list held the record alone)
TEST(HttpClientClose_Tests, ADroppedResponsesTransportIsClosedWhateverKeepsItsState) {
    {
        RawServer server(Answer::half_body);
        http::client web;
        net::connection kept = drop_one_keeping_its_connection(web, server);
        settle_heap();   // the response and its record swept; the connection's state kept by `kept`
        {
            http::detail::Pool& p = *http::detail::ClientAccess::pool(web);
            std::lock_guard<std::mutex> g(p.lock);
            ASSERT_EQ(p.busy.size(), 1u);
            ASSERT_TRUE(p.busy[0].record.expired()) << "the record of the dropped response still alive";
        }
        EXPECT_FALSE(written_closed(kept)) << "closed before a prune";
        vector<http::response> held;
        for (int i = 0; i < 64; ++i) {   // the 64th hold finds 64 entries, the dropped one's among them, and prunes
            auto r = web.get(server.url);
            ASSERT_TRUE(r) << text(r.error().message());
            held.push_back(*r);
        }
        EXPECT_TRUE(written_closed(kept)) << "the prune left the transport of a record gone open";
        EXPECT_TRUE(eventually([&] { return server.st->ended.load() == 1; })) << "the server's end of it still open";
        web.close();
        EXPECT_TRUE(eventually([&] { return server.all_ended(); }));
    }
    {
        RawServer server(Answer::half_body);
        http::client web;
        net::connection kept = drop_one_keeping_its_connection(web, server);
        settle_heap();
        web.close();
        EXPECT_TRUE(written_closed(kept)) << "close() left the transport of a record gone open";
        EXPECT_TRUE(eventually([&] { return server.all_ended(); })) << "the server's end of it still open";
    }
}

// A protection space an exchange keeps after the client's close() (its 401
// answered after the close: the order no test of the wire can choose, so the
// pool's step is called as the exchange calls it) is not kept: the closed
// pool holds no password again. On the old code keep_space put the space
// into the list close() had emptied (fix round 1; the old code c252b9c30)
TEST(HttpClientClose_Tests, ASpaceAnExchangeKeepsAfterCloseIsNotKept) {
    http::client web;
    web.credentials = http::credentials{string("ann"), crypto::secret_text("a password")};
    const tracked_ptr<http::detail::ClientSettings> cfg = http::detail::ClientAccess::settings(web);   // as a request takes them
    web.close();
    tracked_ptr<http::detail::AuthSpace> sp = make_tracked<http::detail::AuthSpace>();
    sp->origin = "http://127.0.0.1:1";
    sp->realm = "r";
    sp->path = "/";
    EXPECT_FALSE(http::detail::keep_space(*http::detail::ClientAccess::pool(web), sp, *cfg)) << "a space kept by a closed client";
    {
        http::detail::Pool& p = *http::detail::ClientAccess::pool(web);
        std::lock_guard<std::mutex> g(p.lock);
        EXPECT_TRUE(p.auth_spaces.empty()) << "the closed pool holds a password again";
    }
    crypto::detail::close_keys(*sp);   // the exchange's own, zeroed as its caller does
    web.credentials.reset();
}

// A download after close() leaves no file
TEST(HttpClientClose_Tests, ADownloadAfterCloseLeavesNoFile) {
    RawServer server;
    http::client web;
    web.close();
    const std::string path = ::testing::TempDir() + "sgcl_client_close_download.txt";
    std::remove(path.c_str());
    auto r = web.download(server.url, string(path));
    ASSERT_FALSE(r);
    EXPECT_TRUE(closed_code(r.error())) << text(r.error().message());
    std::FILE* f = std::fopen(path.c_str(), "rb");
    EXPECT_EQ(f, nullptr);
    if (f) {
        std::fclose(f);
    }
    std::FILE* part = std::fopen((path + ".part").c_str(), "rb");
    EXPECT_EQ(part, nullptr);
    if (part) {
        std::fclose(part);
    }
    std::remove(path.c_str());
    std::remove((path + ".part").c_str());
    EXPECT_EQ(server.st->accepted.load(), 0);
}

// HTTP/1.1: a request whose head has not come ends with closed when another
// thread closes the client; its connection closed (the server's read ends)
TEST(HttpClientClose_Tests, EndsARequestWaitingForItsHead) {
    RawServer server(Answer::hold);
    http::client web;
    auto pending = async::spawn(web.async_get(server.url));
    ASSERT_TRUE(eventually([&] { return server.st->requests.load() == 1; }));
    web.close();
    ASSERT_TRUE(eventually([&] { return pending.done(); })) << "the request still waits for its head";
    auto r = pending.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(closed_code(r.error())) << text(r.error().message());
    EXPECT_TRUE(eventually([&] { return server.all_ended(); }));
    EXPECT_EQ(server.st->accepted.load(), 1) << "the request went again";
}

// HTTP/1.1: a request whose body is being written to a server that reads
// none of it (32 MiB, past the sockets' room: the write waits for the
// reader) ends with closed when another thread closes the client (DESIGN
// 1347, O10)
TEST(HttpClientClose_Tests, EndsARequestWhoseBodyIsBeingWritten) {
    RawServer server(Answer::stall);
    http::client web;
    http::request r("POST", server.url);
    r.set_body(string(std::string(size_t(32) << 20, 'b')));
    auto pending = async::spawn(web.async_send(r));
    ASSERT_TRUE(eventually([&] { return server.st->requests.load() == 1; }));
    web.close();
    ASSERT_TRUE(eventually([&] { return pending.done(); })) << "the body's write still waits";
    auto res = pending.wait();
    ASSERT_FALSE(res);
    EXPECT_TRUE(closed_code(res.error())) << text(res.error().message());
    server.st->release.set();
    EXPECT_TRUE(eventually([&] { return server.all_ended(); }));
    EXPECT_EQ(server.st->accepted.load(), 1) << "the request went again";
}

// HTTP/1.1: a request that asked for 100-continue waits for a head (the
// client sends its body with the head and waits for no 100 of its own: a
// 100 or the answer is the head it reads); a close meanwhile ends it with
// closed (DESIGN 1347, O10)
TEST(HttpClientClose_Tests, EndsARequestWaitingFor100Continue) {
    RawServer server(Answer::hold);
    http::client web;
    http::request r("POST", server.url);
    r.set_header("Expect", "100-continue");
    r.set_body(string("the body"));
    auto pending = async::spawn(web.async_send(r));
    ASSERT_TRUE(eventually([&] { return server.st->requests.load() == 1; }));
    web.close();
    ASSERT_TRUE(eventually([&] { return pending.done(); })) << "the request still waits for its 100";
    auto res = pending.wait();
    ASSERT_FALSE(res);
    EXPECT_TRUE(closed_code(res.error())) << text(res.error().message());
    EXPECT_TRUE(eventually([&] { return server.all_ended(); }));
    EXPECT_EQ(server.st->accepted.load(), 1) << "the request went again";
}

namespace {
    // The descriptors of this process connected to the port on 127.0.0.1:
    // the client's ends of its connections to a server (the server's own
    // ends have the client's port as their peer)
    size_t ends_to(uint16_t port) {
        size_t n = 0;
        const long most = std::min<long>(::sysconf(_SC_OPEN_MAX), 65536);
        for (int fd = 0; fd < most; ++fd) {
            sockaddr_storage a = {};
            socklen_t len = sizeof a;
            if (::getpeername(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0 || a.ss_family != AF_INET) {
                continue;
            }
            sockaddr_in in = {};
            std::memcpy(&in, &a, sizeof in);
            if (ntohs(in.sin_port) == port) {
                ++n;
            }
        }
        return n;
    }
}

// The process's descriptors right after close() returns, no wait between:
// none of the client's ends is open, the idle connection's nor the one in
// use (a body unended), closed by close() itself (DESIGN 1347, O10)
TEST(HttpClientClose_Tests, NoDescriptorOfTheClientIsOpenWhenCloseReturns) {
    RawServer idle_server;
    RawServer busy_server(Answer::half_body);
    const uint16_t idle_port = idle_server.l.local_endpoint().port();
    const uint16_t busy_port = busy_server.l.local_endpoint().port();
    http::client web;
    auto a = web.get(idle_server.url);
    ASSERT_TRUE(a) << text(a.error().message());
    (void)a->text();   // its connection back in the pool, idle
    auto b = web.get(busy_server.url);
    ASSERT_TRUE(b) << text(b.error().message());   // its body unended: the connection in use
    EXPECT_EQ(ends_to(idle_port), 1u);
    EXPECT_EQ(ends_to(busy_port), 1u);
    web.close();
    EXPECT_EQ(ends_to(idle_port), 0u) << "the idle connection's descriptor open after close()";
    EXPECT_EQ(ends_to(busy_port), 0u) << "the descriptor of the connection in use open after close()";
}

// HTTP/1.1: a body being read ends with closed
TEST(HttpClientClose_Tests, EndsABodyBeingRead) {
    RawServer server(Answer::half_body);
    http::client web;
    auto r = web.get(server.url);
    ASSERT_TRUE(r) << text(r.error().message());
    auto body = async::spawn(r->async_text());
    web.close();
    ASSERT_TRUE(eventually([&] { return body.done(); })) << "the body's read still waits";
    auto t = body.wait();
    ASSERT_FALSE(t);
    EXPECT_TRUE(closed_code(t.error())) << text(t.error().message());
    EXPECT_TRUE(eventually([&] { return server.all_ended(); }));
}

// HTTP/2: a stream waiting for its head is reset by the client, the request
// answering closed, never sent again
TEST(HttpClientClose_Tests, EndsAnHttp2StreamWaitingForItsHead) {
    H2Server server;
    http::client web;
    web.h2c = true;
    auto pending = async::spawn(web.async_get(server.url + "/hold"));
    ASSERT_TRUE(eventually([&] { return server.entered->load() == 1; }));
    web.close();
    ASSERT_TRUE(eventually([&] { return pending.done(); })) << "the stream still waits for its head";
    auto r = pending.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(closed_code(r.error())) << text(r.error().message());
    EXPECT_EQ(server.entered->load(), 1) << "the request went again";
}

// HTTP/2: a body being read ends with closed
TEST(HttpClientClose_Tests, EndsAnHttp2BodyBeingRead) {
    H2Server server;
    http::client web;
    web.h2c = true;
    auto r = web.get(server.url + "/half");
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->proto(), "HTTP/2.0");
    ASSERT_TRUE(eventually([&] { return server.entered->load() == 1; }));
    auto body = async::spawn(r->async_text());
    web.close();
    ASSERT_TRUE(eventually([&] { return body.done(); })) << "the body's read still waits";
    auto t = body.wait();
    ASSERT_FALSE(t);
    EXPECT_TRUE(closed_code(t.error())) << text(t.error().message());
}

// The library's dial: a TLS handshake the server never answers ends at the
// close, the request answering closed at once (not at the handshake's
// timeout, 30 s here)
TEST(HttpClientClose_Tests, StopsADialInItsHandshake) {
    RawServer server(Answer::nothing);
    http::client web;
    web.connect_timeout = std::chrono::seconds(300);
    auto pending = async::spawn(web.async_get(string("https://" + server.address + "/")));
    ASSERT_TRUE(eventually([&] { return server.st->accepted.load() == 1; }));
    web.close();
    ASSERT_TRUE(eventually([&] { return pending.done(); })) << "the handshake still waits";
    auto r = pending.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(closed_code(r.error())) << text(r.error().message());
    EXPECT_TRUE(eventually([&] { return server.all_ended(); })) << "the dial's connection left open";
}

// A program's dial that heeds its token is stopped by the close
TEST(HttpClientClose_Tests, StopsAProgramsDialThatHeedsItsToken) {
    http::client web;
    tracked_ptr<std::atomic<int>> dialing = make_tracked<std::atomic<int>>(0);
    web.dial = [dialing](const net::url&, async::stop_token stop) {
        return heeding_dial(dialing, stop);
    };
    web.connect_timeout = std::chrono::seconds(300);
    auto pending = async::spawn(web.async_get(string("http://127.0.0.1:9/")));
    ASSERT_TRUE(eventually([&] { return dialing->load() == 1; }));
    web.close();
    ASSERT_TRUE(eventually([&] { return pending.done(); })) << "the dial was not stopped";
    auto r = pending.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(closed_code(r.error())) << text(r.error().message());
}

// A program's dial that does not heed its token runs to its end: the
// connection it makes is closed as it comes, the request answering closed
TEST(HttpClientClose_Tests, AProgramsDialThatDoesNotHeedItsTokenHasItsConnectionClosed) {
    RawServer server;
    http::client web;
    tracked_ptr<std::atomic<int>> dialing = make_tracked<std::atomic<int>>(0);
    async::event go;
    const string at = string(server.address);
    web.dial = [dialing, go, at](const net::url&, async::stop_token) {
        return heedless_dial(dialing, go, at);   // the token not looked at
    };
    auto pending = async::spawn(web.async_get(server.url));
    ASSERT_TRUE(eventually([&] { return dialing->load() == 1; }));
    web.close();
    go.set();
    ASSERT_TRUE(eventually([&] { return pending.done(); }));
    auto r = pending.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(closed_code(r.error())) << text(r.error().message());
    EXPECT_TRUE(eventually([&] { return server.st->accepted.load() == 1 && server.all_ended(); })) << "the dial's connection left open";
    EXPECT_EQ(server.st->requests.load(), 0) << "the request went on the connection made after the close";
}

// RULES 7, "Concurrent algorithms": more threads than the machine has cores,
// and more than the pool keeps (max_idle_per_host 4) and the server allows a
// connection (8 streams), send through one client over HTTP/1.1 and one
// over h2c, from threads and from tasks, while each client is closed (one
// from a thread, one from a task). Every request ends: a response before
// the close, io::errc::closed after it, nothing else; nothing of either
// client's HTTP/2 connections is left after a collection
TEST(HttpClientClose_Tests, ManyThreadsAndTasksWhileItCloses) {
    H2Server server(8);
    http::client h1;
    h1.max_idle_per_host = 4;
    http::client h2;
    h2.h2c = true;
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    const unsigned threads = std::max(32u, cores + 8);
    constexpr unsigned Tasks = 8;
    std::atomic<int> ok = {0};
    std::atomic<int> closed = {0};
    std::atomic<int> other = {0};
    std::mutex first_lock;
    std::string first_other;
    auto note = [&](const io::error& e) {
        if (closed_code(e)) {
            closed.fetch_add(1);
            return true;
        }
        other.fetch_add(1);
        std::lock_guard<std::mutex> g(first_lock);
        if (first_other.empty()) {
            first_other = text(e.message());
        }
        return true;
    };
    const string url = server.url + "/";
    std::vector<sgcl::thread> pool;
    for (unsigned i = 0; i < threads; ++i) {
        pool.emplace_back([&, i] {
            const http::client c = i % 2 ? h2 : h1;
            for (;;) {
                auto r = c.get(url);
                if (!r) {
                    note(r.error());
                    return;
                }
                auto t = r->text();
                if (!t) {
                    note(t.error());
                    return;
                }
                ok.fetch_add(1);
            }
        });
    }
    tracked_ptr<std::atomic<int>> task_ok = make_tracked<std::atomic<int>>(0);
    tracked_ptr<std::atomic<int>> task_closed = make_tracked<std::atomic<int>>(0);
    tracked_ptr<std::atomic<int>> task_other = make_tracked<std::atomic<int>>(0);
    sgcl::vector<async::task<>> tasks;
    for (unsigned i = 0; i < Tasks; ++i) {
        const http::client c = i % 2 ? h2 : h1;
        tasks.push_back(async::spawn([c, url, task_ok, task_closed, task_other]() -> async::task<> {
            for (;;) {
                auto r = co_await c.async_get(url);
                if (!r) {
                    (closed_code(r.error()) ? task_closed : task_other)->fetch_add(1);
                    co_return;
                }
                auto t = co_await r->async_text();
                if (!t) {
                    (closed_code(t.error()) ? task_closed : task_other)->fetch_add(1);
                    co_return;
                }
                task_ok->fetch_add(1);
            }
        }));
    }
    ASSERT_TRUE(eventually([&] { return ok.load() + task_ok->load() >= int(threads) * 20; }));
    sgcl::thread closer([h1] { h1.close(); });
    auto closing = async::spawn([h2]() -> async::task<> {
        h2.close();
        co_return;
    });
    closer.join();
    (void)closing.wait();
    for (auto& t : pool) {
        t.join();
    }
    for (auto& t : tasks) {
        (void)t.wait();
    }
    EXPECT_EQ(other.load(), 0) << first_other;
    EXPECT_EQ(task_other->load(), 0);
    EXPECT_EQ(closed.load(), int(threads)) << "a thread ended otherwise than by closed";
    EXPECT_EQ(task_closed->load(), int(Tasks));
    std::printf("[ figures  ] %u threads, %u tasks, %d responses before the close, %d closed after it\n", threads, Tasks, ok.load() + task_ok->load(),
                closed.load() + task_closed->load());
    auto live = [](const std::type_info& type) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (!s.buffers && *s.type == type) {
                n += s.live_objects;
            }
        }
        return n;
    };
    EXPECT_TRUE(eventually([&] {
        collector::force_collect(true);
        return live(typeid(net::http::detail::h2::ClientH2)) == 0;
    })) << "an HTTP/2 connection of the clients left";
}
