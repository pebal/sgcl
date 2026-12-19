//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::server's write_idle_timeout over the simulated network inside a run
// of sgcl::sim (DESIGN 1276): the bound runs on the run's time, a client
// that reads the head of its response and then nothing is cut a bound after
// the server's write last took room, on_error told once and the place
// given back; every run of a seed gives the same trace (check_determinism),
// the bound's waits and its timer's fires among its steps. Before: the
// simulated network ignored the bound, and the place stayed held
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/net.h>
#include <sgcl/net/http/http.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>

#include <cerrno>
#include <chrono>
#include <string>
#include <string_view>

namespace {
    using namespace std::chrono_literals;
    using sim_test::with_dir;
    namespace http = sgcl::net::http;

    // What the run saw (its one thread alone)
    struct State {
        bool failed = false;
        int code = 0;
        time_point cut_at;
        int cuts = 0;    // on_error's lines naming the bound
        int lines = 0;   // on_error's lines
    };

    http::server server_of(const tracked_ptr<State>& st) {
        http::server s;
        s.max_connections = 1;
        s.on_error = [st](const string& e) {
            ++st->lines;
            st->cuts += e.as_string_view().find("cut by write_idle_timeout") != std::string_view::npos;
        };
        s.route("GET /ok", [](http::request, http::response_writer w) { w.write("ok"); });
        s.route("GET /stream", [st](http::request, http::response_writer w) -> async::task<> {
            const string chunk(std::string(64 * 1024, 'x'));
            for (;;) {
                (void)w.write(chunk);
                if (auto f = co_await w.async_flush(); !f) {
                    st->failed = true;
                    st->code = f.error().code().value();
                    st->cut_at = sgcl::clock::now();
                    co_return;
                }
            }
        });
        return s;
    }

    async::task<> serve(http::server s, net::listener l) {
        (void)co_await s.async_serve(l);
    }

    // GET /ok's whole answer, "" for a connection closed with nothing
    async::task<string> ask_ok(string address) {
        auto c = co_await net::tcp::async_connect(address);
        if (!c) {
            co_return string();
        }
        (void)co_await c->async_write(string("GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
        auto all = co_await c->async_read_all_text();
        (void)c->close();
        co_return all ? *all : string();
    }

    async::task<> cut_at_the_bound(sim::world w) {
        tracked_ptr<State> st = make_tracked<State>();
        http::server s = server_of(st);
        w.check(s.write_idle_timeout == duration(60s), "the default bound");
        auto web = w.add_machine("web");
        auto l = co_await web.run(net::tcp::async_listen(":80"));
        w.check(bool(l), "listening");
        async::go(web.run(serve(s, *l)));
        auto c = co_await net::tcp::async_connect(string("web:80"));
        w.check(bool(c), "connected");
        (void)co_await c->async_write(string("GET /stream HTTP/1.1\r\nHost: x\r\n\r\n"));
        std::string head;
        vector<byte> one(1);
        while (head.find("\r\n\r\n") == std::string::npos) {   // a byte at a time: nothing of the body taken
            auto n = co_await c->async_read(one.as_slice());
            if (!n || *n == 0) {
                w.check(false, "the head did not come");
                co_return;
            }
            head.push_back(char(one[0]));
        }
        w.check(head.rfind("HTTP/1.1 200", 0) == 0, "the head");
        const time_point stop = sgcl::clock::now();
        co_await async::sleep(59s);
        w.check(!st->failed, "held within the bound");
        w.check((co_await ask_ok(string("web:80"))).empty(), "its place held: one past max_connections closed at once");
        co_await async::sleep(2s);
        w.check(st->failed && st->code == ETIMEDOUT, "the write cut by the bound");
        // the server's write took its last room as the head's last byte was
        // read (the link's latency and jitter, a millisecond each, apart)
        w.check(st->cut_at >= stop + 59s && st->cut_at <= stop + 61s, "cut a bound after the last room");
        w.check(st->cuts == 1 && st->lines == 1, "on_error told once, of the cut");
        const string again = co_await ask_ok(string("web:80"));
        w.check(again.as_string_view().find("\r\n\r\nok") != std::string_view::npos, "the place given back");
        (void)c->close();
        s.close();
    }
}

TEST(SimWriteIdle_Tests, AClientThatTakesNothingIsCutAtTheBoundTheSameInEveryRun) {
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        auto r = sim::run(seed, cut_at_the_bound, with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
        EXPECT_TRUE(r) << "seed " << seed << ": " << r.error().message();
    }
}
