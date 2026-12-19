//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http where a thread of the library cannot start (DESIGN 1500, the review
// of package 1495): a response's whole-body read whose give-up has to wake
// the connection's writer while the workers cannot start (a read that fails
// on bytes already there, a read stopped by a close() of another thread),
// on an executor's thread; a connection given back to the client's pool
// while the timers' thread cannot start, its idle expiry kept for the
// thread's next start; a server serving across scheduler::stop().
#include <tests/types.h>
#include <sgcl/net/http/http.h>
#include <sgcl/async/executor.h>
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/thread.h>
#include <src/async/timer_state.h>   // the timers' thread stopped alone
#include <src/net/http/client_state.h>   // the client's pool, its idle connections counted
#include <src/net/http/response_state.h>   // the response's body
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <system_error>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    net::http::client direct() {
        net::http::client c;
        c.proxy = net::http::proxy();
        return c;
    }

    // What the server saw: the streams of /forever the client's going ended
    // (a reset over HTTP/2), the requests of /ping
    struct Seen {
        std::atomic<int> forever_ended{0};
        std::atomic<int> pings{0};
    };

    struct Server {
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<Seen> seen = make_tracked<Seen>();

        explicit Server(bool h2c = false) {
            srv.h2c = h2c;
            tracked_ptr<Seen> s = seen;
            // an event every 10 ms until the client has gone
            srv.route("GET /forever", [s](net::http::request, net::http::response_writer w) -> async::task<> {
                net::http::event_stream events(w);
                for (int i = 0;; ++i) {
                    if (!co_await events.async_send(to_string(i))) {
                        ++s->forever_ended;
                        co_return;
                    }
                    co_await async::sleep(10 * millisecond);
                }
            });
            // 18 bytes, the length declared, written with the head
            srv.route("GET /two", [](net::http::request, net::http::response_writer w) {
                w.write("data: a\n\ndata: b\n\n");
            });
            srv.route("GET /ping", [s](net::http::request, net::http::response_writer w) {
                ++s->pings;
                w.write("pong");
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Server() {
            srv.close();
            (void)serving.wait();
        }

        sgcl::string url(const std::string& path) const {
            return sgcl::string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + path);
        }
    };

    const tracked_ptr<net::http::detail::Body>& body_of(const net::http::response& r) {
        return net::http::detail::ResponseAccess::impl(r)->body;
    }

    // The idle connections of the client's pool, every origin
    size_t pooled(const net::http::client& c) {
        auto& pool = *net::http::detail::ClientAccess::pool(c);
        std::lock_guard g(pool.lock);
        size_t n = 0;
        for (auto& kv : pool.idle) {
            n += kv.second.size();
        }
        return n;
    }

    bool refuse_timers_start() noexcept {
        sgcl_test::refused_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    // The timers' hook cleared on every way out of a test
    struct ClearedTimersHook {
        ClearedTimersHook() = default;
        ClearedTimersHook(const ClearedTimersHook&) = delete;

        ~ClearedTimersHook() {
            async::detail::timers_start_test_hook.store(nullptr);
        }
    };
}

// --- a whole-body read where the workers cannot start ----------------------

// A text() of an HTTP/2 body past the client's limit on bytes already there,
// on an executor's thread while the workers cannot start: the read fails on
// the limit and gives the body up (abandon: the bytes dropped, the stream
// reset), which wakes the connection's writer. The read returns its error;
// the writer is queued for the workers' next start, which sends the reset.
// Before, the wake's refused start came out of the read as std::system_error
// (text.md: "Exceptions: None"), the body's user still counted
TEST(HttpReadRefusedStart_Tests, AReadPastItsLimitWhereTheWorkersCannotStartReturnsItsError) {
    Server server(true);
    for (bool as_bytes : {false, true}) {
        net::http::client c = direct();
        c.h2c = true;
        c.max_response_body_bytes = 4;   // the first event, "data: 0\n\n", passes it
        auto res = c.get(server.url("/forever"));
        ASSERT_TRUE(res) << text(res.error().message());
        ASSERT_EQ(text(res->proto()), "HTTP/2.0");
        const int ended_before = server.seen->forever_ended.load();
        ASSERT_TRUE(test_wait::eventually([&] { return body_of(*res)->h2_stream()->buffered() > 4; })) << "the first event never came";
        bool threw = false;
        bool failed_on_limit = false;
        {
            sgcl_test::RefusedStart no_workers;   // the workers joined, the connection's tasks suspended
            async::executor here;
            try {
                if (as_bytes) {
                    auto r = here.run(res->async_bytes());
                    failed_on_limit = !r && r.error().code() == net::errc::body_too_large;
                } else {
                    auto r = here.run(res->async_text());
                    failed_on_limit = !r && r.error().code() == net::errc::body_too_large;
                }
            } catch (const std::system_error& e) {   // the old library
                threw = true;
                ADD_FAILURE() << (as_bytes ? "bytes" : "text") << " threw: " << e.what();
            }
            EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the give-up woke nothing: the case was not reached";
        }
        EXPECT_FALSE(threw);
        EXPECT_TRUE(failed_on_limit);
        EXPECT_GE(async::scheduler::workers(), 1u);   // the next start: the queued writer sends the reset
        EXPECT_TRUE(test_wait::eventually([&] { return server.seen->forever_ended.load() > ended_before; })) << "the stream's reset never reached the server";
        res->close();
        auto after = res->text();
        ASSERT_FALSE(after);
        EXPECT_EQ(after.error().code(), io::errc::closed);
    }
}

// A text() of an HTTP/2 body waiting on an executor's thread, stopped by a
// close() of another thread while the workers cannot start: the read ends
// with closed and gives the body up as it leaves, which resets the stream
// and wakes the connection's writer. The read returns closed, the writer
// queued for the workers' next start. Before, the read threw
// std::system_error out of its executor's run, the body's user still counted
TEST(HttpReadRefusedStart_Tests, AReadStoppedByACloseWhereTheWorkersCannotStartReturnsClosed) {
    Server server(true);
    net::http::client c = direct();
    c.h2c = true;
    auto res = c.get(server.url("/forever"));
    ASSERT_TRUE(res) << text(res.error().message());
    ASSERT_EQ(text(res->proto()), "HTTP/2.0");
    const net::http::response read_one = *res;
    std::atomic<bool> started = {false};
    std::atomic<bool> threw = {false};
    std::atomic<bool> closed = {false};
    std::atomic<bool> done = {false};
    sgcl::thread reader([read_one, &started, &threw, &closed, &done] {
        async::executor ex;
        started = true;
        try {
            auto r = ex.run(read_one.async_text());   // waits for the next event, on this thread
            closed = !r && r.error().code() == io::errc::closed;
        } catch (const std::system_error& e) {   // the old library
            threw = true;
            std::fprintf(stderr, "text threw: %s\n", e.what());
        }
        done = true;
    });
    ASSERT_TRUE(test_wait::eventually([&] { return started.load(); }));
    {
        sgcl_test::RefusedStart no_workers;   // the connection's reader suspended: no more bytes come
        const auto& stream = body_of(*res)->h2_stream();
        ASSERT_TRUE(test_wait::eventually([&] { return stream->buffered() == 0 && stream->read_waiting_since() != 0; })) << "the read never waited";
        res->close();   // the read stopped; it gives the body up as it leaves, on its thread
        EXPECT_TRUE(test_wait::eventually([&] { return done.load(); })) << "the read never ended";
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the give-up woke nothing: the case was not reached";
    }
    reader.join();
    EXPECT_FALSE(threw.load());
    EXPECT_TRUE(closed.load());
    EXPECT_GE(async::scheduler::workers(), 1u);   // the next start: the queued writer sends the reset
    EXPECT_TRUE(test_wait::eventually([&] { return server.seen->forever_ended.load() > 0; })) << "the stream's reset never reached the server";
}

// --- the client's pool where the timers' thread cannot start --------------

// An HTTP/1.1 connection given back to the pool (a close() of a response
// whose whole body is in the buffer) while the timers' thread cannot start:
// its idle expiry is kept for the thread's next start, which a later timer
// makes, and the connection is closed at its time. Before, the refused
// start was caught by close() and the connection stayed pooled with no
// expiry, its descriptor held until the client's next request to the
// origin or close_idle_connections()
TEST(HttpPoolRefusedStart_Tests, AConnectionGivenBackWhereTheTimersCannotStartExpiresAtTheirNextStart) {
    ClearedTimersHook cleared;
    Server server;
    net::http::client c = direct();
    c.idle_timeout = 200ms;
    auto res = c.get(server.url("/two"));
    ASSERT_TRUE(res) << text(res.error().message());
    ASSERT_EQ(pooled(c), 0u);
    // the timers' thread joined alone: the workers and the reactor keep
    // serving (scheduler::stop() would end the server's accepts as well)
    async::detail::timers_instance().stop();
    sgcl_test::refused_starts = 0;
    async::detail::timers_start_test_hook.store(&refuse_timers_start);
    res->close();   // the rest dropped, the connection given back with its expiry
    async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "no timer armed: the case was not reached";
    EXPECT_EQ(pooled(c), 1u);
    async::sleep(1ms).wait();   // a timer: the thread starts again
    EXPECT_TRUE(test_wait::eventually([&] { return pooled(c) == 0; })) << "the connection stayed pooled with no expiry";
}

// --- a server across scheduler::stop() -------------------------------------

// scheduler::stop() ends every wait still registered with the reactor, the
// server's accept among them: its serve ends with the accept's error,
// operation_canceled, told to on_error, the listener left open (the serve
// page's Return value). A serve of the same listener after the stop serves
// it. Behaviour of the base, held and said (DESIGN 1500, the review's L5)
TEST(HttpServerSchedulerStop_Tests, AServeEndsAtTheSchedulersStopAndServesAgainAfterIt) {
    net::http::server srv;
    std::atomic<int> pings = {0};
    srv.route("GET /ping", [&pings](net::http::request, net::http::response_writer w) {
        ++pings;
        w.write("pong");
    });
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    const sgcl::string url("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/ping");
    auto serving = async::spawn(srv.async_serve(l));
    net::http::client c = direct();
    {
        auto r = c.get(url);
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(text(*r->text()), "pong");
    }
    async::scheduler::stop();
    EXPECT_TRUE(test_wait::eventually([&] { return serving.done(); })) << "the serve went on after the stop";
    if (serving.done()) {
        auto ended = serving.wait();
        ASSERT_FALSE(ended);
        // the system's ECANCELED (system category), compared as the condition the page names
        EXPECT_TRUE(ended.error().code() == std::errc::operation_canceled) << text(ended.error().message());
    }
    c.close_idle_connections();   // a new connection: the accept's
    auto again = async::spawn(srv.async_serve(l));
    auto waited = async::spawn(async::with_timeout(c.async_get(url), 20s)).wait();   // a net, never the assertion
    ASSERT_TRUE(waited.has_value()) << "the request after the stop was not served within the net";
    ASSERT_TRUE(*waited) << text(waited->error().message());
    EXPECT_EQ(text(*(*waited)->text()), "pong");
    EXPECT_EQ(pings.load(), 2);
    srv.close();
    (void)again.wait();
}
