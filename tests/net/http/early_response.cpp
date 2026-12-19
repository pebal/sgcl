//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http: a response that comes while the request's body is still going out
// (DESIGN 1057). RFC 9112 §9.5 (rfc9112.txt:1491): "A client sending a
// message body SHOULD monitor the network connection for an error response
// while it is transmitting the request. If the client sees a response that
// indicates the server does not wish to receive the message body and is
// closing the connection, the client SHOULD immediately cease transmitting
// the body and close its side of the connection." RFC 9113 §8.1
// (rfc9113.txt:2433): a server "MAY request that the client abort
// transmission of a request without error by sending a RST_STREAM with an
// error code of NO_ERROR after sending a complete response"; "Clients MUST
// NOT discard responses as a result of receiving such a RST_STREAM".
//
// The servers that answer early are plain sockets on a thread (nothing of
// the library's on their side: the reactor's waits on a connection to one
// are the client's alone, and the counts take only those), or the
// library's own server through test_server where TLS and HTTP/2 are wanted. Every wait of a test is on a condition, a
// wall-clock figure only a net of 30 s.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/net/slow_relay.h>
#include <tests/net/http/proxy_server.h>
#include <tests/net/raw_http_server.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/reactor.h>
#include <src/net/http/client_state.h>
#include <src/net/http/request_state.h>
#include <src/net/connection_state.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;
using sgcl_test::HttpProxyServer;
using sgcl_test::RawServer;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    const std::string SlowDown = "<Error><Code>SlowDown</Code><Message>Please reduce your request rate.</Message></Error>";

    std::string answer(int status, const char* reason, const std::string& body, const std::string& extra = "") {
        return "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n" + extra + "\r\n" + body;
    }

    std::string response_text(const expected<http::response, io::error>& r) {
        if (!r) {
            return "<" + text(r.error().message()) + ">";
        }
        auto t = r->text();
        return std::to_string(r->status()) + " " + (t ? text(*t) : "<" + text(t.error().message()) + ">");
    }

    vector<byte> bytes_of(size_t n) {
        vector<byte> v(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = byte(uint8_t(i * 131 + 7));
        }
        return v;
    }

    uint64_t watches() {
        return http::detail::body_watches_begun.load();
    }

    uint64_t watches_ended() {
        return http::detail::body_watches_ended.load();
    }

    // The reactor's parks of each direction (the look hook: called once by
    // every wait that publishes itself) on the client's own connections:
    // the descriptors whose peer is the test's server (plain sockets, so
    // none of the server's own). The hook sees every wait of the process,
    // and what a test before this one left running (a tunnel's relay of a
    // proxy helper still copying the rest of a body: DESIGN 1107 F2) parks
    // too; those are no cost of this request
    std::atomic<int> parks[2];
    std::atomic<int> parks_peer{0};

    int peer_port_of(int fd) {
        sockaddr_in a{};
        socklen_t n = sizeof a;
        if (::getpeername(fd, reinterpret_cast<sockaddr*>(&a), &n) != 0 || a.sin_family != AF_INET) {
            return -1;
        }
        return ntohs(a.sin_port);
    }

    void count_park(async::detail::PollSlot& slot, int dir, bool after, bool) {
        if (after || (dir != 0 && dir != 1)) {
            return;
        }
        auto& reactor = async::detail::reactor_instance();
        for (int fd = 0; fd < 4096; ++fd) {   // the slot's descriptor: the reactor's table is by number
            if (reactor.find(fd) == &slot) {
                if (peer_port_of(fd) == parks_peer.load()) {
                    ++parks[dir];
                }
                return;
            }
        }
    }

    struct CountParks {
        explicit CountParks(uint16_t server_port) {
            parks[0] = 0;
            parks[1] = 0;
            parks_peer = server_port;
            async::detail::poll_look_test_hook.store(&count_park);
        }

        ~CountParks() {
            async::detail::poll_look_test_hook.store(nullptr);
        }

        CountParks(const CountParks&) = delete;
        CountParks& operator=(const CountParks&) = delete;

        int reads() const {
            return parks[io::detail::Descriptor::Read].load();
        }

        int writes() const {
            return parks[io::detail::Descriptor::Write].load();
        }

        void reset() {
            parks[0] = 0;
            parks[1] = 0;
        }
    };

    async::task<> count_interim(std::atomic<int>* calls, int code) {
        if (code == 100) {
            ++*calls;
        }
        co_return;
    }
}

// The probe of the review of package 1007 (its X1), as the client's tests:
// a raw server answers 503 SlowDown after the head and closes at once (with
// the body unread: a reset), or half-closes and drains 1 MiB first. On
// 21c8ffe3a a 4 MiB body got "Connection reset by peer" or "Broken pipe"
// from the write; the 64 KiB bodies, which the sockets took whole, got the
// 503. A reset that reaches the client before it read the answer: macOS
// hands over the bytes that arrived before it (measured on Darwin 25.5,
// DESIGN 1057), so the client reads the answer after its write failed;
// where a system drops them (TCP lets it flush its queues at a reset) the
// write's error is the result, as the client's page says.
TEST(HttpEarlyResponse_Tests, AnAnswerBeforeTheBodyIsReadIsTheResponse) {
    for (bool drains : {false, true}) {
        for (size_t size : {size_t(64) << 10, size_t(4) << 20}) {
            RawServer s([drains](RawServer& self, int fd, const std::string&, std::string&) {
                RawServer::send_all(fd, answer(503, "Service Unavailable", SlowDown, "Content-Type: application/xml\r\nConnection: close\r\n"));
                if (drains) {
                    ::shutdown(fd, SHUT_WR);
                    self.drain(fd, size_t(1) << 20);
                }
            });
            http::client c;
            c.timeout = 30s;   // a net (RULES, tests under load), not a measure
            http::request put("PUT", s.url("/bkt/k"));
            put.set_body(bytes_of(size));
            auto r = c.send(put);
#if defined(__APPLE__)
            EXPECT_EQ(response_text(r), "503 " + SlowDown) << "drains " << drains << ", " << size << " B";
#else
            // UNTESTED here: a system that drops what came before a reset
            // gives the write's error (the page's stated limit)
            if (r || drains) {
                EXPECT_EQ(response_text(r), "503 " + SlowDown) << "drains " << drains << ", " << size << " B";
            }
#endif
        }
    }
}

// Every kind of body: an answer after the head stops it, the rest is not
// sent (the server, which reads only after its answer and slowly, takes in
// what the buffers held, far from the 8 MiB), and the connection, whose
// request did not go whole, goes back to no pool: each request dials anew
TEST(HttpEarlyResponse_Tests, EveryKindOfBodyStopsAtTheAnswer) {
    const size_t size = size_t(8) << 20;
    RawServer s(
        [](RawServer& self, int fd, const std::string&, std::string&) {
            RawServer::send_all(fd, answer(413, "Content Too Large", "too large\n"));
            self.drain(fd, SIZE_MAX, true);
        },
        4096);
    http::client c;
    c.timeout = 30s;   // a net
    const std::string big(size, 'b');
    const vector<byte> owned = bytes_of(size);
    auto kinds = [&](int k) {
        http::request r("PUT", s.url("/up"));
        switch (k) {
            case 0:
                r.set_body(sgcl::string(big));
                break;
            case 1:
                r.set_body(bytes_of(size));
                break;
            case 2:
                http::detail::RequestAccess::set_body(r, slice<const byte>(owned));   // held: the slice of entry 1007
                break;
            case 3:
                r.set_body(io::reader(make_tracked<io::buffer>(string_view(big))), size);
                break;
            case 4:
                r.set_body(io::reader(make_tracked<io::buffer>(string_view(big))));   // chunked
                break;
            default:
                r = http::request("POST", s.url("/form"));
                r.set_body(http::form().add("field", sgcl::string(big)));
                break;
        }
        return r;
    };
    for (int k = 0; k < 6; ++k) {
        const uint64_t before = watches();
        auto r = c.send(kinds(k));
        EXPECT_EQ(response_text(r), "413 too large\n") << "kind " << k;
        EXPECT_EQ(watches(), before + 1) << "kind " << k;   // the first write waited: one watch
        ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == k + 1; })) << "kind " << k;   // closed by the client, never pooled
        EXPECT_LT(s.last_read.load(), size) << "kind " << k;
        EXPECT_EQ(s.conns.load(), k + 1) << "kind " << k;
    }
    EXPECT_EQ(watches_ended(), watches());
}

// A 100 Continue while the body goes out is not the answer: the body goes
// on to its end, the hook of the 1xx (the reverse proxy's) is called once,
// and the final answer after the body is the response
TEST(HttpEarlyResponse_Tests, AnInterimAnswerDuringTheBodyIsNotTheAnswer) {
    const size_t size = size_t(4) << 20;
    RawServer s(
        [](RawServer& self, int fd, const std::string& head, std::string& rest) {
            RawServer::send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n");
            if (self.read_body(fd, head, rest)) {
                RawServer::send_all(fd, answer(200, "OK", "got " + std::to_string(rest.size())));
            }
        },
        4096);
    http::client c;
    c.timeout = 30s;   // a net
    std::atomic<int> interim{0};
    http::request put("PUT", s.url("/up"));
    put.set_body(bytes_of(size));
    std::atomic<int>* p = &interim;
    http::detail::RequestAccess::impl(put)->on_informational = [p](int code, http::headers) { return count_interim(p, code); };
    EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size));
    EXPECT_EQ(interim.load(), 1);
    EXPECT_EQ(s.body_read.load(), size);
}

// An answer that comes in pieces while the body waits, and a refusal whose
// own body is larger than the client's buffer (the server writes it all
// while it reads nothing): each is the response, read whole
TEST(HttpEarlyResponse_Tests, AnAnswerInPiecesAndOneLargerThanTheBuffer) {
    const size_t size = size_t(8) << 20;
    {
        RawServer s(
            [](RawServer& self, int fd, const std::string&, std::string&) {
                RawServer::send_all(fd, answer(413, "Content Too Large", "too large\n"), 9, 5ms);
                self.drain(fd, SIZE_MAX, true);
            },
            4096);
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "413 too large\n");
        ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == 1; }));
        EXPECT_LT(s.last_read.load(), size);
    }
    {
        const std::string large(size_t(1) << 20, 'r');
        RawServer s(
            [&large](RawServer& self, int fd, const std::string&, std::string&) {
                RawServer::send_all(fd, answer(413, "Content Too Large", large));
                self.drain(fd, SIZE_MAX, true);
            },
            4096);
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        auto r = c.send(put);
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(r->status(), 413);
        auto all = r->bytes();
        ASSERT_TRUE(all);
        EXPECT_EQ(all->size(), large.size());
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(all->data()), all->size()), large);
    }
}

// A request the first write takes whole begins no watch and parks no read
// more than its answer's; a large upload to a server that reads it begins
// one watch, whose read parks a bounded number of times whatever the size
// (n against 4n), while the write parks with every buffer it fills: no
// added wait per block
TEST(HttpEarlyResponse_Tests, TheWatchCostsNothingOnACommonRequestAndNothingPerBlock) {
    RawServer s([](RawServer& self, int fd, const std::string& head, std::string& rest) {
        if (self.read_body(fd, head, rest)) {
            RawServer::send_all(fd, answer(200, "OK", "got " + std::to_string(rest.size()), "Connection: close\r\n"));
        }
    });
    http::client c;
    c.timeout = 30s;   // a net
    CountParks parks(s.port);
    for (size_t size : {size_t(16), size_t(1024), size_t(16) << 10}) {
        const uint64_t before = watches();
        parks.reset();
        http::request put("PUT", s.url("/small"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size));
        EXPECT_EQ(watches(), before) << size;
        EXPECT_LE(parks.reads(), 1) << size;   // the answer's own wait, as before
        EXPECT_EQ(parks.writes(), 0) << size;
    }
    int reads[2] = {0, 0};
    int writes[2] = {0, 0};
    const size_t sizes[2] = {size_t(4) << 20, size_t(16) << 20};
    for (int i = 0; i < 2; ++i) {
        const uint64_t before = watches();
        parks.reset();
        http::request put("PUT", s.url("/large"));
        put.set_body(bytes_of(sizes[i]));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(sizes[i]));
        reads[i] = parks.reads();
        writes[i] = parks.writes();
        EXPECT_EQ(watches(), before + 1) << sizes[i];   // past UnwatchedBodyMax (1 MiB): watched whether a write waited or not
    }
    std::printf("parks of the read side: %d at 4 MiB, %d at 16 MiB; of the write side: %d, %d\n", reads[0], reads[1], writes[0], writes[1]);
    EXPECT_LE(reads[0], 3);
    EXPECT_LE(reads[1], 3);   // bounded, not per block
    EXPECT_EQ(watches_ended(), watches());
}

// A body through a relay that reads 4 KB at a time behind a 4 KB receive
// buffer (RULES §7 "Network writes"): the write waits again and again, one
// watch reads the side, and the answer after the body is the response,
// over HTTP/1.1 and its stream body alike
TEST(HttpEarlyResponse_Tests, ForcedPartialWritesThroughASlowRelay) {
    const size_t size = size_t(4) << 20;
    http::test_server ts([](http::request req, http::response_writer w) -> async::task<> {
        auto b = co_await req.async_bytes();
        w.write("got " + to_string(b ? b->size() : 0));
    });
    sgcl_test::SlowRelay relay(ts.endpoint().port());
    http::client c;
    c.timeout = 30s;   // a net
    const sgcl::string url("http://127.0.0.1:" + std::to_string(relay.port()) + "/up");
    const std::string big(size, 's');
    for (int k = 0; k < 2; ++k) {
        const uint64_t before = watches();
        http::request put("PUT", url);
        if (k == 0) {
            put.set_body(bytes_of(size));
        } else {
            put.set_body(io::reader(make_tracked<io::buffer>(string_view(big))), size);
        }
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size)) << k;
        EXPECT_EQ(watches(), before + 1) << k;
    }
    EXPECT_GE(relay.relayed(), 2 * size);
    EXPECT_EQ(watches_ended(), watches());
}

// A stop while the watch waits, and the write deadline passing then: each
// ends the write and the watch's read (the task gone before the send
// returns), the stop's error and the timeout as before
TEST(HttpEarlyResponse_Tests, AStopAndTheDeadlineDuringTheWatch) {
    const size_t size = size_t(8) << 20;
    {
        RawServer s([](RawServer& self, int, const std::string&, std::string&) { self.hold(); }, 4096);
        http::client c;
        c.timeout = 30s;   // a net
        async::stop_source stop;
        const uint64_t before = watches();
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        put.set_stop(stop.token());
        auto t = c.async_send(put);
        auto sent = async::spawn(std::move(t));
        ASSERT_TRUE(test_wait::eventually([&] { return watches() == before + 1; }));
        stop.request_stop();
        auto r = sent.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), std::errc::operation_canceled) << text(r.error().message());
        EXPECT_EQ(watches_ended(), watches());
        s.release = true;
    }
    {
        RawServer s([](RawServer& self, int, const std::string&, std::string&) { self.hold(); }, 4096);
        http::client c;
        c.timeout = 300ms;
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        const uint64_t before = watches();
        auto r = c.send(put);
        ASSERT_FALSE(r);
        EXPECT_TRUE(r.error().is_timeout()) << text(r.error().message());
        EXPECT_EQ(watches(), before + 1);
        EXPECT_EQ(watches_ended(), watches());
        s.release = true;
    }
}

// A pooled connection the server ended while it waited: the PUT's write
// fails or its read meets the end, no answer is there, and the request goes
// once more on a new connection (it may go twice), as before
TEST(HttpEarlyResponse_Tests, AReusedConnectionTheServerEndedIsRetriedAsBefore) {
    const size_t size = size_t(4) << 20;
    RawServer s([](RawServer& self, int fd, const std::string& head, std::string& rest) {
        if (head.rfind("GET ", 0) == 0) {
            RawServer::send_all(fd, answer(200, "OK", "first"));   // kept alive by the client, ended here
            return;
        }
        if (self.read_body(fd, head, rest)) {
            RawServer::send_all(fd, answer(200, "OK", "got " + std::to_string(rest.size())));
        }
    });
    http::client c;
    c.timeout = 30s;   // a net
    EXPECT_EQ(response_text(c.get(s.url("/"))), "200 first");
    ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == 1; }));
    http::request put("PUT", s.url("/up"));
    put.set_body(bytes_of(size));
    EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size));
    EXPECT_EQ(s.conns.load(), 2);
}

// Over TLS and HTTP/2, with the library's own server: a handler that
// answers 403 without reading a body of 4 MiB. HTTP/1.1 reads the answer
// the watch found; HTTP/2 gets the response the server completed before
// its RST_STREAM NO_ERROR (RFC 9113 §8.1), which this test holds as proof
// (the stream's machine, not this package's change)
TEST(HttpEarlyResponse_Tests, OverTlsAndHttp2) {
    const size_t size = size_t(4) << 20;
    for (bool tls : {false, true}) {
        for (bool h2 : {false, true}) {
            http::test_server::options o;
            o.tls = tls;
            o.http2 = h2;
            http::test_server ts([](http::request, http::response_writer w) {
                w.set_status(403);
                w.write("SignatureDoesNotMatch\n");
            }, o);
            auto c = ts.client();
            c.timeout = 30s;   // a net
            http::request put("PUT", ts.url() + "/bkt/k");
            put.set_body(bytes_of(size));
            auto r = c.send(put);
            EXPECT_EQ(response_text(r), "403 SignatureDoesNotMatch\n") << "tls " << tls << " h2 " << h2;
            if (r) {
                EXPECT_EQ(r->proto(), h2 ? "HTTP/2.0" : "HTTP/1.1");
            }
        }
    }
}

// Through a proxy: the forward form (an HTTP proxy that passes the bytes
// on, here a relay to the raw server) and a CONNECT tunnel to an origin
// over TLS (HTTP/1.1 and HTTP/2 over it)
TEST(HttpEarlyResponse_Tests, ThroughAProxy) {
    const size_t size = size_t(4) << 20;
    {
        RawServer s(
            [](RawServer& self, int fd, const std::string& head, std::string&) {
                EXPECT_EQ(head.rfind("PUT http://", 0), 0u) << head;   // the absolute form came through
                RawServer::send_all(fd, answer(503, "Service Unavailable", SlowDown, "Connection: close\r\n"));
                self.drain(fd, SIZE_MAX, true);
            },
            4096);
        sgcl_test::SlowRelay relay(s.port);
        http::client c;
        c.timeout = 30s;   // a net
        c.proxy = http::proxy(sgcl::string("http://127.0.0.1:" + std::to_string(relay.port())));
        http::request put("PUT", sgcl::string("http://origin.test:8080/bkt/k"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "503 " + SlowDown);
        ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == 1; }));
        EXPECT_LT(s.last_read.load(), size);
    }
    for (bool h2 : {false, true}) {
        http::test_server::options o;
        o.tls = true;
        o.http2 = h2;
        http::test_server ts([](http::request, http::response_writer w) {
            w.set_status(413);
            w.write("too large\n");
        }, o);
        auto proxy = HttpProxyServer::start();
        auto c = ts.client();
        c.timeout = 30s;   // a net
        c.proxy = http::proxy(proxy->url());
        http::request put("PUT", ts.url() + "/up");
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "413 too large\n") << "h2 " << h2;
        EXPECT_EQ(proxy->connects.load(), 1) << "h2 " << h2;
        proxy->close();
    }
}

// The library's proxies: an upstream that answers 413 (the reverse proxy)
// or 503 (the forward proxy) before it reads the body. The proxy's client
// gets that answer, not a 502: the proxy's own exchange with the upstream
// reads the answer its write met (DESIGN 1057), and the proxy passes it on
TEST(HttpEarlyResponse_Tests, TheProxiesPassAnEarlyAnswerOn) {
    const size_t size = size_t(4) << 20;
    {
        RawServer up([](RawServer&, int fd, const std::string&, std::string&) {
            RawServer::send_all(fd, answer(413, "Content Too Large", "upstream: too large\n", "Connection: close\r\n"));
        });
        http::reverse_proxy rp(vector<sgcl::string>{up.url()});
        http::test_server ts(rp);
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", ts.url() + "/up");
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "413 upstream: too large\n");
    }
    {
        RawServer up([](RawServer&, int fd, const std::string&, std::string&) {
            RawServer::send_all(fd, answer(503, "Service Unavailable", SlowDown, "Connection: close\r\n"));
        });
        http::forward_proxy fp({.allow_anonymous = true});   // open: a test of early responses, not of who is served (DESIGN 1465)
        http::test_server ts(fp);
        http::client c;
        c.timeout = 30s;   // a net
        c.proxy = http::proxy(ts.url());
        http::request put("PUT", up.url("/bkt/k"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "503 " + SlowDown);
    }
}

// ---- fix round 1 (DESIGN 1057): the body stops only at a refusal ----

namespace {
    // A full-duplex server (RFC 9110 §10.1.1, rfc9110.txt:4495: a server may
    // send a final status before the content and go on reading it; Go's
    // ResponseController.EnableFullDuplex): "200 OK", chunked, at once, the
    // request's body read whole, then the chunk "got N"
    void full_duplex(RawServer& self, int fd, const std::string& head, std::string& rest) {
        RawServer::send_all(fd, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
        if (self.read_body(fd, head, rest)) {
            const std::string got = "got " + std::to_string(rest.size());
            char size_line[16];
            std::snprintf(size_line, sizeof size_line, "%zx\r\n", got.size());
            RawServer::send_all(fd, size_line + got + "\r\n0\r\n\r\n");
        }
    }

    async::task<expected<net::connection, io::error>> dial_conn(net::connection c) {
        co_return c;
    }

    // A transport whose every write fails with ENOBUFS, an error that is not
    // the peer's end, and whose reads are those of a connection in memory
    // whose other end never writes
    struct FailingWrites final : net::detail::ConnImpl {
        net::connection inner;
        std::atomic<bool> closed{false};

        explicit FailingWrites(net::connection in)
        : inner(std::move(in)) {
        }

        net::detail::ConnImpl& in() const {
            return net::detail::ConnectionAccess::impl(inner);
        }

        static io::error refused() {
            return io::error(std::make_error_code(std::errc::no_buffer_space), "write", "failing");
        }

        expected<size_t, io::error> raw_read(span<byte> b) override {
            return in().raw_read(b);
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> b) noexcept override {
            return in().awaited_raw_read(b);
        }

        expected<size_t, io::error> raw_write(span<const byte>) override {
            return unexpected(refused());
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte>) noexcept override {
            co_return unexpected(refused());
        }

        expected<void, io::error> close() noexcept override {
            closed = true;
            return inner.close();
        }

        bool is_closed() const noexcept override {
            return closed.load();
        }

        expected<void, io::error> close_write() override {
            return inner.close_write();
        }

        void set_deadline(int dir, time_point t) noexcept override {
            in().set_deadline(dir, t);
        }

        time_point deadline(int dir) const noexcept override {
            return in().deadline(dir);
        }

        string describe() const noexcept override {
            return string("failing");
        }
    };
}

// D1 of the review: a 2xx read during the body does not stop it. A server
// that answers 200 at once and reads on gets the whole body and the client
// its response, directly and through the library's two proxies. On
// 48b693cb6 the client stopped the body at the 200 and both sides waited
// for each other ("200 <read ...: Operation timed out>", the server read
// 923 402 of 4 194 304; through the proxies "Operation timed out" too);
// 21c8ffe3a, which read nothing before the body's end, passes. Oracles
// (the review's runs, Go 1.27 and curl 8.7.1, on this machine): both send
// the whole body at a 2xx, with and without Connection: close, and both
// stop it at a keep-alive 413, as this client does; no deliberate
// difference
TEST(HttpEarlyResponse_Tests, ATwoHundredDuringTheBodyLetsItGoOn) {
    const size_t size = size_t(4) << 20;
    {
        RawServer s(full_duplex);
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size));
        EXPECT_EQ(s.body_read.load(), size);
    }
    {
        RawServer up(full_duplex);
        http::forward_proxy fp({.allow_anonymous = true});   // open: a test of early responses, not of who is served (DESIGN 1465)
        http::test_server ts(fp);
        http::client c;
        c.timeout = 30s;   // a net
        c.proxy = http::proxy(ts.url());
        http::request put("PUT", up.url("/up"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size)) << "forward_proxy";
        EXPECT_EQ(up.body_read.load(), size) << "forward_proxy";
    }
    {
        RawServer up(full_duplex);
        http::reverse_proxy rp(vector<sgcl::string>{up.url()});
        http::test_server ts(rp);
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", ts.url() + "/up");
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size)) << "reverse_proxy";
        EXPECT_EQ(up.body_read.load(), size) << "reverse_proxy";
    }
    // a 200 with Connection: close at once, the body read whole after it: the body goes on
    {
        RawServer s([](RawServer& self, int fd, const std::string& head, std::string& rest) {
            RawServer::send_all(fd, answer(200, "OK", "ok", "Connection: close\r\n"));
            (void)self.read_body(fd, head, rest);
        });
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 ok");
        ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == 1; }));   // the server read to the end it got
        EXPECT_EQ(s.body_read.load(), size);
    }
}

// A 2xx the watch read, and the server ending the connection after it: the
// write fails by the peer's end and the 200 in hand is the response (on
// 21c8ffe3a "Connection reset by peer"); a full-duplex server's 200 is
// read by the watch, which ends with the exchange
TEST(HttpEarlyResponse_Tests, ATwoHundredAndThenTheServersEndIsTheResponse) {
    const size_t size = size_t(4) << 20;
    {
        RawServer s(full_duplex);
        http::client c;
        c.timeout = 30s;   // a net
        const uint64_t before = watches();
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size));
        EXPECT_EQ(watches(), before + 1);   // the answer came while the body went: the watch read it
        EXPECT_EQ(watches_ended(), watches());
    }
    {
        RawServer s([](RawServer&, int fd, const std::string&, std::string&) {
            RawServer::send_all(fd, answer(200, "OK", "ok", "Connection: close\r\n"));
        });
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        auto r = c.send(put);
#if defined(__APPLE__)
        EXPECT_EQ(response_text(r), "200 ok");
#else
        if (r) {   // UNTESTED: a system that drops what came before a reset gives the write's error
            EXPECT_EQ(response_text(r), "200 ok");
        }
#endif
    }
}

// D2 of the review: a refusal stops a body in memory also against a server
// that reads as fast as it comes after its answer (a lingering close at
// full speed): the watch begins at the first write that waits or past
// the 1 MiB a client writes unwatched (a write against such a server may
// never wait), and from then a write's call takes at most a piece and
// looks at its deadline before the next. The bytes the server gets after
// its answer are bounded by the sockets' buffers, the unwatched 1 MiB and
// two pieces (after_answer_bound): 1.0-1.2 MB here. On 48b693cb6 the held
// slice's 18 886 700 bytes came after the answer, on 21c8ffe3a every kind
// went whole (67 092 591 after it, the form 67 108 988); Go 0.17-0.27 MB
// (the review's runs). Each kind of a body held in memory, and a form (its
// stream's blocks)
TEST(HttpEarlyResponse_Tests, ARefusalStopsABodyAgainstAServerThatDrainsAtFullSpeed) {
    const size_t size = size_t(64) << 20;
    const size_t bound = sgcl_test::after_answer_bound(http::detail::WatchedWritePiece, http::detail::UnwatchedBodyMax);
    std::atomic<size_t> after{0};
    RawServer s([&after](RawServer& self, int fd, const std::string&, std::string&) {
        RawServer::send_all(fd, answer(413, "Content Too Large", "too large\n", "Connection: close\r\n"));
        const size_t at = self.last_read.load();
        self.drain_fast(fd);
        after = self.last_read.load() - at;
    });
    http::client c;
    c.timeout = 60s;   // a net
    const vector<byte> owned = bytes_of(size);
    for (int k = 0; k < 3; ++k) {
        http::request r("PUT", s.url("/up"));
        if (k == 0) {
            r.set_body(bytes_of(size));
        } else if (k == 1) {
            http::detail::RequestAccess::set_body(r, slice<const byte>(owned));   // held: the slice of entry 1007
        } else {
            r = http::request("POST", s.url("/form"));
            r.set_body(http::form().add("field", sgcl::string(std::string(size, 'f'))));
        }
        EXPECT_EQ(response_text(c.send(r)), "413 too large\n") << "kind " << k;
        ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == k + 1; })) << "kind " << k;
        std::printf("kind %d: %zu bytes after the answer (bound %zu)\n", k, after.load(), bound);
        EXPECT_LE(after.load(), bound) << "kind " << k;
    }
}

// D3 of the review: a 408 the server wrote while the pooled connection was
// idle, before it closed it, is the connection's end, not the answer: the
// request that may go twice goes once more on a new connection (Go's
// transport the same, at both sizes: the review's runs). On 48b693cb6 both
// PUTs got "408"; on 21c8ffe3a the 100 B one did (the socket took the
// body, the read met the 408). On a fresh connection a 408 is the response
// (21c8ffe3a: "Broken pipe")
TEST(HttpEarlyResponse_Tests, AStaleFourOhEightOnAPooledConnectionIsItsEnd) {
    for (size_t size : {size_t(100), size_t(4) << 20}) {
        RawServer s([](RawServer& self, int fd, const std::string& head, std::string& rest) {
            if (head.rfind("GET ", 0) == 0) {
                RawServer::send_all(fd, answer(200, "OK", "first"));
                std::this_thread::sleep_for(300ms);   // idle: the server's own timeout
                RawServer::send_all(fd, answer(408, "Request Timeout", "", "Connection: close\r\n"));
                return;
            }
            if (self.read_body(fd, head, rest)) {
                RawServer::send_all(fd, answer(200, "OK", "got " + std::to_string(rest.size()), "Connection: close\r\n"));
            }
        });
        http::client c;
        c.timeout = 30s;   // a net
        EXPECT_EQ(response_text(c.get(s.url("/"))), "200 first");
        ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == 1; }));
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size)) << size;
        EXPECT_EQ(s.conns.load(), 2) << size;
    }
    {
        RawServer s([](RawServer& self, int fd, const std::string&, std::string&) {
            self.drain(fd, size_t(64) << 10);   // a part of it, then the server's timeout
            RawServer::send_all(fd, answer(408, "Request Timeout", "slow\n", "Connection: close\r\n"));
        });
        http::client c;
        c.timeout = 30s;   // a net
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size_t(4) << 20));
        EXPECT_EQ(response_text(c.send(put)), "408 slow\n");
        EXPECT_EQ(s.conns.load(), 1);
    }
}

// D4 of the review, the limit on the client's page: a refusal that comes
// while the client waits for the body's stream is seen at the stream's next
// block (a read of the program's stream cannot be ended without losing
// what it took). The reverse proxy streams its client's body (the review's
// probe pause_up.py): the downstream sends 4 MiB of 8 and pauses, the
// upstream reads the 4 MiB, answers 413 and closes; nothing comes during
// the pause, and when the upload resumes the proxy's client sees the 413
// and passes it on (on 21c8ffe3a a 502)
TEST(HttpEarlyResponse_Tests, ARefusalWhileTheStreamWaitsIsSeenAtItsNextBlock) {
    const size_t first = size_t(4) << 20;
    RawServer up([first](RawServer& self, int fd, const std::string&, std::string& rest) {
        self.drain(fd, first - rest.size());
        RawServer::send_all(fd, answer(413, "Content Too Large", "upstream: too large\n", "Connection: close\r\n"));
    });
    http::reverse_proxy rp(vector<sgcl::string>{up.url()});
    http::test_server ts(rp);
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(fd, 0);
    const int on = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
    timeval net{10, 0};   // a net: the sender never waits past it
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &net, sizeof net);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(ts.endpoint().port());
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ASSERT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
    const std::string head = "PUT /up HTTP/1.1\r\nHost: proxy.test\r\nContent-Length: " + std::to_string(2 * first) + "\r\n\r\n";
    ASSERT_TRUE(RawServer::send_all(fd, head + std::string(first, 'u')));
    ASSERT_TRUE(test_wait::eventually([&] { return up.ended.load() == 1; }));   // the upstream answered and closed
    pollfd p{fd, POLLIN, 0};
    EXPECT_EQ(::poll(&p, 1, 300), 0);   // the limit: no answer while the stream waits
    std::thread rest([fd, first] { (void)RawServer::send_all(fd, std::string(first, 'v'), size_t(64) << 10, 1ms); });
    std::string got;
    const auto until = std::chrono::steady_clock::now() + 10s;   // a net (the review's)
    while (got.find("\r\n\r\n") == std::string::npos && std::chrono::steady_clock::now() < until) {
        pollfd q{fd, POLLIN, 0};
        if (::poll(&q, 1, 20) > 0) {
            char buf[4096];
            const ssize_t k = ::recv(fd, buf, sizeof buf, 0);
            if (k <= 0) {
                break;
            }
            got.append(buf, size_t(k));
        }
    }
    ::shutdown(fd, SHUT_RDWR);
    rest.join();
    ::close(fd);
    EXPECT_EQ(got.rfind("HTTP/1.1 413", 0), 0u) << got.substr(0, 80);
}

// D5 of the review: the peer's end is listed (EPIPE, ECONNRESET,
// ECONNABORTED, an unexpected end); a write that fails otherwise (here
// ENOBUFS) is the result at once, with no read after it. On 48b693cb6 the
// client read on after it, here until its timeout (20 s)
TEST(HttpEarlyResponse_Tests, AWriteErrorThatIsNotThePeersEndIsTheResult) {
    auto [a, b] = net::connection::in_memory();
    const tracked_ptr<net::detail::ConnImpl> failing(make_tracked<FailingWrites>(a));
    http::client c;
    c.timeout = 20s;
    c.dial = [failing](const net::url&, async::stop_token) { return dial_conn(net::detail::ConnectionAccess::make(failing)); };
    const uint64_t before = watches();
    http::request put("PUT", sgcl::string("http://failing.test/up"));
    put.set_body(bytes_of(size_t(64) << 10));
    const auto t0 = std::chrono::steady_clock::now();
    auto r = c.send(put);
    const auto took = std::chrono::steady_clock::now() - t0;
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::no_buffer_space) << text(r.error().message());
    EXPECT_LT(took, 10s);   // a net below the timeout: the defect waits all of it
    EXPECT_EQ(watches(), before + 1);
    EXPECT_EQ(watches_ended(), watches());
    (void)b.close();
}

namespace {
    // A TCP connection to the endpoint whose send buffer takes `sndbuf`
    // bytes: the first write of a request that size goes whole
    async::task<expected<net::connection, io::error>> dial_with_send_buffer(net::endpoint to, int sndbuf, async::stop_token stop) {
        auto conn = co_await net::detail::_co_dial_tcp(to, stop);
        if (conn) {
            const int fd = net::detail::ConnectionAccess::impl(*conn).socket_fd();
            if (::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof sndbuf) != 0) {   // refused above kern.ipc.maxsockbuf (8 MiB here)
                co_return unexpected(io::error(std::error_code(errno, std::generic_category()), "setsockopt", "SO_SNDBUF"));
            }
        }
        co_return conn;
    }
}

// UnwatchedBodyMax at its limit (RULES §7, a changed limit tested at it):
// a body in memory of exactly 1 MiB, to a server that reads as fast as it
// comes, over a connection whose send buffer (8 MiB, set at the dial) and
// the server's receive buffer (8 MiB) take the whole request: it goes in
// the first write and begins no watch and no write park; one byte more
// begins the watch whether a write waited or not (the first write takes
// the head and the 1 MiB, the watch begins before the last byte). By the
// library's counters, no time
TEST(HttpEarlyResponse_Tests, TheUnwatchedMiBAtItsLimit) {
    RawServer s(
        [](RawServer& self, int fd, const std::string& head, std::string& rest) {
            if (self.read_body(fd, head, rest)) {
                RawServer::send_all(fd, answer(200, "OK", "got " + std::to_string(rest.size()), "Connection: close\r\n"));
            }
        },
        8 << 20);
    http::client c;
    c.timeout = 30s;   // a net
    const net::endpoint to(net::ip_address::parse("127.0.0.1").value(), s.port);
    c.dial = [to](const net::url&, async::stop_token stop) { return dial_with_send_buffer(to, 8 << 20, stop); };
    CountParks parks(s.port);
    const size_t limit = http::detail::UnwatchedBodyMax;
    ASSERT_EQ(limit, size_t(1) << 20);
    for (size_t size : {limit, limit + 1}) {
        const uint64_t before = watches();
        parks.reset();
        http::request put("PUT", s.url("/up"));
        put.set_body(bytes_of(size));
        EXPECT_EQ(response_text(c.send(put)), "200 got " + std::to_string(size));
        if (size == limit) {
            EXPECT_EQ(parks.writes(), 0);   // the first write took it all: nothing waited
        }
        EXPECT_EQ(watches(), before + (size > limit ? 1 : 0)) << size;
    }
    EXPECT_EQ(watches_ended(), watches());
}
