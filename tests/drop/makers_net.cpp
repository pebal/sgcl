//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's makers of net's transports and of http (tests/drop/
// row.h): a listener with a task accepting, a connection of a pair with a
// task reading, a socket with a task receiving; a server with one client
// in the middle of a request (a plain socket of the harness's, peer(),
// left open until the verdict), a client with an idle connection, a
// response whose body is not read.
#include <tests/drop/makers.h>
#include <tests/source_root.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/io/functions.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/csrf.h>
#include <sgcl/net/http/events.h>
#include <sgcl/net/http/forward_proxy.h>
#include <sgcl/net/http/live_reload.h>
#include <sgcl/net/http/multipart.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/event.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>

#include <string>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace sgcl;

namespace drop_makers {
    int peer(drop::ctx& c, int port, std::string_view bytes) {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            ADD_FAILURE() << "the peer's socket";
            return -1;
        }
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(uint16_t(port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
            ADD_FAILURE() << "the peer's connect to " << port;
        } else if (!bytes.empty()) {
            (void)::write(fd, bytes.data(), bytes.size());
        }
        c.fix().partner_fds += 1;
        c.fix().teardown.push_back([fd] { ::close(fd); });
        return fd;
    }

    std::string testdata(const char* name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    net::tls::identity test_identity() {
        return net::tls::identity(io::read_text(string(testdata("ecdsa.pem"))).value(),
                                  crypto::read_secret(string(testdata("ecdsa.key"))).value());
    }

    net::tls::config client_tls() {
        net::tls::config cfg;
        cfg.roots = crypto::x509::certificate_pool::from_pem(io::read_text(string(testdata("ca.pem"))).value());
        cfg.server_name = "localhost";
        return cfg;
    }
}

namespace {
    using back_ptr = tracked_ptr<void>;
    using drop_makers::peer;

    async::task<> read_lines(net::connection c) {
        while (true) {
            auto line = co_await c.async_read_line();
            if (!line || !*line) {
                break;
            }
        }
    }

    // The fixture's side of a connection pair: accepts each connection and
    // reads it to its end, then closes it
    async::task<> serve_lines(net::listener l) {
        while (auto c = co_await l.async_accept()) {
            async::go(read_lines(*c));
        }
    }

    async::task<> echo_websocket(net::http::request req, net::http::response_writer w) {
        auto ws = co_await net::http::websocket::async_accept(req, w);
        if (!ws) {
            co_return;
        }
        while (auto m = co_await ws->async_receive()) {
        }
        // the server's side closed once its client is gone: a side let go
        // of unclosed keeps its keep-alive's frame, and the weak pointer's
        // cell it holds, until the next ping (30 s by default, the net:
        // the websocket row's garbage case left detail::WeakCell +6)
        (void)co_await ws->async_close();
    }

    async::task<> slow_feed(net::http::request, net::http::response_writer w) {
        net::http::event_stream events(w);
        net::http::event e;
        e.data = "first";
        co_await events.async_send(e);
        // the stream stays open until its client goes: a comment every
        // 50 ms, the first failed send its end
        while (co_await events.async_comment("beat")) {
            co_await async::sleep(std::chrono::milliseconds(50));
        }
    }

    // A handler that hands its writer out and waits, as a long poll's does
    async::task<> hand_out_writer(async::channel<net::http::response_writer> got, async::event never,
                                  net::http::response_writer w, back_ptr keep) {
        (void)co_await got.send(w);
        co_await never;
        (void)keep;
    }

    // A server of the fixture's, its routes for the clients' rows
    void http_fixture(drop::fixture& f) {
        net::http::server srv;
        srv.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("ok\n"); });
        srv.route("GET /big", [](net::http::request, net::http::response_writer w) {
            w.write(string(std::string(1 << 20, 'b')));
        });
        srv.route("GET /ws", [](net::http::request r, net::http::response_writer w) { return echo_websocket(r, w); });
        srv.route("GET /feed", [](net::http::request r, net::http::response_writer w) { return slow_feed(r, w); });
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.port = l.local_endpoint().port();
        f.address = "http://127.0.0.1:" + std::to_string(f.port);
        f.hold(srv);
        f.hold(l);
        f.at_end(async::spawn(srv.async_serve(l)), [srv](auto& serving) mutable {
            srv.close();
            (void)serving.wait();
        });
    }
}

namespace drop_makers {
    // A listener bound to a loopback port (a task of the maker's waiting
    // to accept would wait for good on the reactor, by the maker's design)
    void net_listener(drop::ctx& c) {
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        c.keep(l);
    }

    // A connection to the fixture's listener (its side reads to the end)
    void net_connection_setup(drop::fixture& f) {
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.port = l.local_endpoint().port();
        f.hold(l);
        f.at_end(async::spawn(serve_lines(l)), [l](auto& serving) mutable {
            (void)l.close();
            (void)serving.wait();
        });
    }

    void net_connection(drop::ctx& c) {
        auto conn = net::tcp::connect("127.0.0.1:" + std::to_string(c.fix().port));
        ASSERT_TRUE(conn);
        (void)conn->write(string("a line begun"));
        c.keep(*conn);
    }

    void net_udp_socket(drop::ctx& c) {
        auto s = net::udp::bind("127.0.0.1:0");
        ASSERT_TRUE(s);
        c.keep(*s);
    }

    void net_dtls_listener(drop::ctx& c) {
        net::tls::config cfg;
        cfg.identities = {test_identity()};
        auto l = net::dtls::listen("127.0.0.1:0", cfg);
        ASSERT_TRUE(l) << l.error().message();
        c.keep(*l);
    }

    void net_dtls_connection_setup(drop::fixture& f) {
        net::tls::config cfg;
        cfg.identities = {test_identity()};
        auto l = net::dtls::listen("127.0.0.1:0", cfg).value();
        f.address = l.local_endpoint().to_string().as_string_view();
        // the fixture's side accepts each connection and receives until it ends
        async::go([l]() -> async::task<> {
            for (;;) {
                auto c = co_await l.async_accept();
                if (!c) {
                    co_return;
                }
                tracked_ptr room = make_tracked<array<byte, 2048>>();
                while (auto n = co_await c->async_receive(slice<byte>(room, room->data(), room->size()))) {
                }
            }
        });
        f.hold(l);
        f.teardown.push_back([l] { (void)l.close(); });
    }

    void net_dtls_connection(drop::ctx& c) {
        auto conn = net::dtls::connect(string(c.fix().address), client_tls());
        ASSERT_TRUE(conn) << conn.error().message();
        c.keep(*conn);
    }

    // A server, its handler holding the program's object in the cycle case,
    // serving, with a client in the middle of a request
    void net_http_server(drop::ctx& c) {
        net::http::server srv;
        // the unfinished head waits under read_header_timeout: its default
        // 10 s closed the client within the net, so that a count taken late
        // lacked what one taken early had (DESIGN 1516); an hour keeps it
        // past the net, the same at every count
        srv.read_header_timeout = std::chrono::hours(1);
        srv.route("GET /", [back = c.back()](net::http::request, net::http::response_writer w) {
            (void)back;
            w.write("ok\n");
        });
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        peer(c, l.local_endpoint().port(), "GET / HTTP/1.1\r\nHost: x\r\n");
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    // One request answered and read before the counts: what the process
    // makes once for its first response (its Date's time-zone table) then
    // stands in the count before. The case's request is whole (below), and
    // whether the warm-up's was answered before its server went is the
    // scheduler's: without this the case's answer made the table, once in
    // the process, as a leak of the case (DESIGN 1516)
    void net_http_test_server_setup(drop::fixture&) {
        net::http::test_server ts([](net::http::request, net::http::response_writer w) {
            w.write("ok\n");
        });
        const int port = int(net::url::parse(ts.url()).value().effective_port());
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        ASSERT_GE(fd, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(uint16_t(port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const bool connected = ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0;
        const std::string_view request = "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
        char got[256];
        const bool answered = connected && ::write(fd, request.data(), request.size()) == ssize_t(request.size())
                              && ::read(fd, got, sizeof(got)) > 0;   // the answer's first bytes: it was made
        ::close(fd);
        ts.close();
        ASSERT_TRUE(answered) << "the setup's request to a test_server got no answer";
    }

    void net_http_test_server(drop::ctx& c) {
        net::http::test_server ts([back = c.back()](net::http::request, net::http::response_writer w) {
            (void)back;
            w.write("ok\n");
        });
        const int port = int(net::url::parse(ts.url()).value().effective_port());
        // a whole request, answered, its connection kept under idle_timeout
        // (120 s, past the plain build's net, inside the thread sanitizer's:
        // a limit the page names, as no field of test_server sets it): a
        // head cut short waits under the server's read_header_timeout, 10 s,
        // ending within the net, which no field of test_server sets either
        // (DESIGN 1516)
        peer(c, port, "GET / HTTP/1.1\r\nHost: x\r\n\r\n");
        c.keep(std::move(ts));
    }

    // A client with an idle connection to the fixture's server
    // An idle connection's timer holds a small record (http::detail::
    // PoolExpiry: the pool, weakly) until idle_timeout, the pool and its
    // connections gone at the collection before: the row's idle_timeout is
    // short, so that what is left after it is what counts. A won dial
    // leaves its deadline's timer armed in the heap (a select's timeout
    // case ended before its time closes its channel, which the timer keeps
    // until it fires) for connect_timeout, 30 s by default, as long as the
    // harness's net: the row's is 1 s, so that a case does not pass by the
    // milliseconds between the dial and the net's end
    //
    // In the cycle case the client's dial captures the program's object
    // (ctx::back()), so that the client held by that object reaches back
    // to it (RULES 11.10, DESIGN 1351)
    void net_http_client(drop::ctx& c) {
        net::http::client web;
        web.idle_timeout = std::chrono::milliseconds(300);
        web.connect_timeout = std::chrono::seconds(1);
        const string at = string("127.0.0.1:" + std::to_string(c.fix().port));
        web.dial = [back = c.back(), at](const net::url&, async::stop_token stop) {
            (void)back;
            return net::tcp::async_connect(at, stop);
        };
        auto r = web.get(string(c.fix().address + "/"));
        ASSERT_TRUE(r);
        (void)r->text();   // read to its end: the connection back to the pool, idle
        c.keep(web);
    }

    // A response whose body (1 MiB) is not read, its client beside it
    void net_http_response(drop::ctx& c) {
        net::http::client web;
        web.connect_timeout = std::chrono::seconds(1);   // net_http_client's note
        auto r = web.get(string(c.fix().address + "/big"));
        ASSERT_TRUE(r);
        c.keep(web);
        c.keep(*r);
    }

    void net_http_websocket(drop::ctx& c) {
        net::http::websocket::options o;
        // the dial's and handshake's deadline stays armed until its time
        // (net_http_client's note): 2 s, the handshake's exchange in it; and
        // what the dropped client leaves comes back only at its next ping
        // (28.5 s of the net's 30 with the default interval): 1 s
        o.handshake_timeout = std::chrono::seconds(2);
        o.ping_interval = std::chrono::seconds(1);
        auto ws = net::http::websocket::connect(string("ws://127.0.0.1:" + std::to_string(c.fix().port) + "/ws"), o);
        ASSERT_TRUE(ws) << ws.error().message();
        c.keep(*ws);
    }

    void net_http_event_source(drop::ctx& c) {
        net::http::event_source feed(string(c.fix().address + "/feed"));
        auto first = feed.next();   // the stream open, its first event read
        ASSERT_TRUE(first) << first.error().message();
        c.keep(feed);
    }

    // A forward proxy with an idle connection to an origin (the fixture's
    // server), served by a test server of its own
    void net_http_forward_proxy(drop::ctx& c) {
        net::http::forward_proxy::options o;
        o.allow_anonymous = true;   // open: a test of a proxy dropped unclosed, not of who is served (DESIGN 1465)
        o.client.idle_timeout = std::chrono::milliseconds(300);   // as net_http_client's
        o.client.connect_timeout = std::chrono::seconds(1);
        net::http::forward_proxy fp(o);
        net::http::test_server proxy{fp};
        net::http::client web;
        web.idle_timeout = std::chrono::milliseconds(300);
        web.connect_timeout = std::chrono::seconds(1);
        web.proxy = net::http::proxy(proxy.url());
        auto r = web.get(string(c.fix().address + "/"));
        ASSERT_TRUE(r) << r.error().message();
        (void)r->text();
        c.keep(fp);
        c.keep(std::move(proxy));
        c.keep(web);
    }

    // A reverse proxy with an idle connection to its backend (the fixture's
    // server), served by a test server of its own
    void net_http_reverse_proxy(drop::ctx& c) {
        net::http::reverse_proxy::options o;
        o.client.idle_timeout = std::chrono::milliseconds(300);   // as net_http_client's
        o.client.connect_timeout = std::chrono::seconds(1);
        net::http::reverse_proxy rp(string(c.fix().address), o);
        net::http::test_server front{rp};
        // a client of the row's (test_server's own client keeps an idle
        // connection's record for 90 s: net_http_client's note)
        net::http::client web;
        web.idle_timeout = std::chrono::milliseconds(300);
        web.connect_timeout = std::chrono::seconds(1);
        auto r = web.get(front.url() + "/");
        ASSERT_TRUE(r) << r.error().message();
        (void)r->text();
        c.keep(rp);
        c.keep(std::move(front));
    }

    // A live reload watching the row's directory
    void net_http_live_reload(drop::ctx& c) {
        net::http::live_reload lr({.watch = {string(c.fix().dir)}});
        c.keep(lr);
    }

    void net_http_csrf(drop::ctx& c) {
        net::http::csrf guard;
        c.keep(guard);
    }

    // A response writer the program took out of its handler, the handler
    // waiting, the server serving, its client (the harness's socket) waiting.
    // The server reads its requests under no deadline: a read that waits
    // under one arms its connection's timer (sgcl/io/detail/descriptor.h,
    // _arm), which stays in its heap until its point, weak on the
    // connection the row keeps, after the head has cleared the deadline;
    // whether the first read waits is the order of the peer's write and the
    // server's accept and first read, which load decides (with the defaults,
    // idle_timeout's 120 s timer counted past the net, the case failing:
    // DESIGN 1323). Without the deadlines no order arms a timer
    void net_http_response_writer(drop::ctx& c) {
        net::http::server srv;
        srv.idle_timeout = duration::zero();
        srv.read_header_timeout = duration::zero();
        async::channel<net::http::response_writer> got(1);
        async::event never;
        srv.route("GET /", [got, never, back = c.back()](net::http::request, net::http::response_writer w) {
            return hand_out_writer(got, never, w, back);
        });
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        peer(c, l.local_endpoint().port(), "GET / HTTP/1.1\r\nHost: x\r\n\r\n");
        auto w = got.receive().wait();
        ASSERT_TRUE(w);
        c.keep(*w);
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    // A multipart reader over a file of the row's, its first part begun
    void net_http_multipart_reader(drop::ctx& c) {
        const std::string path = c.fix().dir + "/form.bin";
        const std::string body = "--b\r\nContent-Disposition: form-data; name=\"a\"\r\n\r\nvalue\r\n--b--\r\n";
        ASSERT_TRUE(io::write_file(string(path), string(body)));
        auto f = io::open(string(path));
        ASSERT_TRUE(f);
        net::http::multipart_reader r(io::reader(*f), "b");
        (void)r.next();
        c.keep(*f);
        c.keep(std::move(r));
    }

    void net_http_fixture(drop::fixture& f) {
        http_fixture(f);
    }
}
