//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http/2: a request made duplex (detail::RequestImpl::duplex, what gRPC's
// streaming calls use): its body sent by a task of its own beside the
// response, so that the head comes back before the body's end and the two
// sides take turns on one stream; a body whose read fails resets the
// stream; a request not duplex still sends its whole body first. A stream's
// stop_on_reset (gRPC's context): the stop requested at the reset, or at
// once when the stream was reset before.
#include <sgcl/io/buffered.h>
#include <tests/types.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/net.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/request_state.h>

#include <chrono>

namespace {
    using namespace std::chrono_literals;

    // A request's body from a channel of pieces, the channel's end its end;
    // a piece "!" is a read that fails
    struct PieceReader {
    public:
        using families = sgcl::families<io::family::reader>;

        async::channel<string> pieces;
        string pending;
        size_t at = 0;

        expected<size_t, io::error> read(span<byte> out) {
            vector<byte> held(out.size());   // the task's read keeps its buffer: a managed one, copied out after
            auto n = async_read(held.as_slice()).wait();
            if (n) {
                sgcl::detail::copy_bytes(out.data(), held.data(), *n);
            }
            return n;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            while (at == pending.size()) {
                auto p = co_await pieces.receive();
                if (!p) {
                    co_return size_t(0);
                }
                if (*p == "!") {
                    co_return unexpected(io::error(std::make_error_code(std::errc::io_error), "read", "piece"));
                }
                pending = *p;
                at = 0;
            }
            size_t n = std::min(out.size(), pending.size() - at);
            sgcl::detail::copy_bytes(out.data(), pending.data() + at, n);
            at += n;
            co_return n;
        }
    };

    // Each line of the request's body answered at once with "got <line>"
    async::task<> line_echo(net::http::request req, net::http::response_writer w) {
        w.set_status(200);
        if (!co_await w.async_flush()) {
            co_return;
        }
        io::buffered_reader in(req.body());
        while (auto line = co_await in.async_read_line()) {
            if (!*line) {
                break;
            }
            w.write("got " + string(**line) + "\n");
            if (!co_await w.async_flush()) {
                co_return;
            }
        }
    }

    struct Duplex {
        net::http::server srv;
        net::listener l;
        async::task<expected<void, io::error>> serving;
        net::http::client client;
        string url;

        Duplex() {
            srv.h2c = true;
            srv.route("POST /echo", line_echo);
            l = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(l));
            client.h2c = true;
            url = "http://" + l.local_endpoint().to_string() + "/echo";
        }

        ~Duplex() {
            srv.close();
        }
    };
}

TEST(HttpDuplex_Tests, TheSidesTakeTurnsOnOneStream) {
    Duplex d;
    tracked_ptr<PieceReader> body = make_tracked<PieceReader>();
    body->pieces = async::channel<string>(4);
    net::http::request req("POST", d.url);
    req.set_body(io::reader(body));
    net::http::detail::RequestAccess::impl(req)->duplex = true;
    async::stop_source stop;
    stop.stop_after(30s);   // a net for an exchange that never ends (RULES, tests under load), not a measure
    req.set_stop(stop.token());
    auto res = d.client.send(req);   // the head, with the body still open
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status(), 200);
    EXPECT_EQ(res->proto(), "HTTP/2.0");
    io::buffered_reader in(res->body());
    for (string word : {string("one"), string("two"), string("three")}) {
        ASSERT_TRUE(body->pieces.send(word + "\n").wait());
        auto line = in.read_line();
        ASSERT_TRUE(line);
        ASSERT_TRUE(*line);
        EXPECT_EQ(string(**line), "got " + word);
    }
    body->pieces.close();
    auto end = in.read_line();
    ASSERT_TRUE(end);
    EXPECT_FALSE(*end);
}

TEST(HttpDuplex_Tests, ABodyThatFailsResetsTheStream) {
    Duplex d;
    tracked_ptr<PieceReader> body = make_tracked<PieceReader>();
    body->pieces = async::channel<string>(4);
    net::http::request req("POST", d.url);
    req.set_body(io::reader(body));
    net::http::detail::RequestAccess::impl(req)->duplex = true;
    async::stop_source stop;
    stop.stop_after(30s);   // a net for an exchange that never ends (RULES, tests under load), not a measure
    req.set_stop(stop.token());
    auto res = d.client.send(req);
    ASSERT_TRUE(res);
    io::buffered_reader in(res->body());
    ASSERT_TRUE(body->pieces.send("a\n").wait());
    auto line = in.read_line();
    ASSERT_TRUE(line);
    ASSERT_TRUE(body->pieces.send("!").wait());
    auto broken = in.read_all();
    EXPECT_FALSE(broken);
}

TEST(HttpDuplex_Tests, NotDuplexTheWholeBodyGoesFirst) {
    Duplex d;
    tracked_ptr<PieceReader> body = make_tracked<PieceReader>();
    body->pieces = async::channel<string>(4);
    ASSERT_TRUE(body->pieces.send("x\n").wait());
    ASSERT_TRUE(body->pieces.send("y\n").wait());
    body->pieces.close();
    net::http::request req("POST", d.url);
    req.set_body(io::reader(body));
    auto res = d.client.send(req);
    ASSERT_TRUE(res);
    auto all = res->text();
    ASSERT_TRUE(all);
    EXPECT_EQ(*all, "got x\ngot y\n");
}

TEST(HttpDuplex_Tests, AStreamsResetRequestsTheStopGivenIt) {
    namespace h2 = sgcl::net::http::detail::h2;
    // given before the reset: requested at it, once
    auto st = make_tracked<h2::StreamState>(1u, tracked_ptr<h2::StreamOwner>());
    async::stop_source stop;
    st->stop_on_reset(stop);
    EXPECT_FALSE(stop.stop_requested());
    st->reset_by(h2::ErrorCode::cancel);
    EXPECT_TRUE(stop.stop_requested());
    st->reset_by(h2::ErrorCode::cancel);   // a second reset changes nothing
    EXPECT_TRUE(st->was_reset());
    // given after it: requested at once
    async::stop_source late;
    st->stop_on_reset(late);
    EXPECT_TRUE(late.stop_requested());
    // a stream that ends without a reset: never requested
    auto ended = make_tracked<h2::StreamState>(3u, tracked_ptr<h2::StreamOwner>());
    async::stop_source kept;
    ended->stop_on_reset(kept);
    ended->add(nullptr, 0, true);
    EXPECT_TRUE(ended->ended());
    EXPECT_FALSE(kept.stop_requested());
}
