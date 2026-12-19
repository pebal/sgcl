//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// load_shed: CoDel's states (RFC 8289 §5, hand-traced below) driven by
// injected queue delays on the manual clock, the priorities, and
// request::received_at stamped by the server. No wall-clock assertion: the
// decisions are counted.
#include <tests/types.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/load_shed.h>
#include <sgcl/async/timer.h>
// the library's own (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/load_shed_state.h>

#include <atomic>
#include <chrono>
#include <string>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    std::atomic<int64_t> injected{0};

    int64_t injected_delay(const http::request&) {
        return injected.load();
    }

    struct Hook {
        Hook() {
            http::detail::load_shed_test_delay.store(&injected_delay);
        }

        ~Hook() {
            http::detail::load_shed_test_delay.store(nullptr);
        }
    };

    int status_of(const http::server& s, const char* path = "/") {
        http::response_recorder rec;
        rec.serve(s, http::test_request("GET", path));
        return rec.status();
    }
}

TEST(HttpLoadShed_Tests, CoDelStatesHandTraced) {
    Hook hook;
    async::manual_clock clock;
    clock.install();
    http::load_shed ls;   // target 5 ms, interval 100 ms; its origin now (t = 0)
    http::server s;
    s.use(ls);
    s.route("/", [](http::request, http::response_writer w) {
        w.write("ok");
    });
    const time_point t0 = clock.now();
    auto request_at = [&](int ms, int delay_ms) {
        clock.advance_to(t0 + std::chrono::milliseconds(ms));
        injected.store(int64_t(delay_ms) * 1000000);
        return status_of(s);
    };
    // above target from t=0: first_above_time = 100 ms
    EXPECT_EQ(request_at(0, 10), 200);
    EXPECT_EQ(request_at(50, 10), 200);
    // above for an interval: the dropping state, count 1, drop_next = 100 + 100/1
    EXPECT_EQ(request_at(100, 10), 503);
    EXPECT_EQ(request_at(150, 10), 200);
    // drop_next reached: count 2, drop_next = 200 + 100/sqrt(2) = 270.71
    EXPECT_EQ(request_at(200, 10), 503);
    EXPECT_EQ(request_at(250, 10), 200);
    // count 3, drop_next = 270.71 + 100/sqrt(3) = 328.44
    EXPECT_EQ(request_at(271, 10), 503);
    EXPECT_EQ(request_at(320, 10), 200);
    // below target: the state left (the request served)
    EXPECT_EQ(request_at(330, 1), 200);
    // above again: first_above = 440, the state entered at 440 with the
    // count of the last cycle's rate: delta = 3 - 1 = 2 > 1 and 440 - 328.44
    // < 16 intervals, so count 2, drop_next = 440 + 70.71
    EXPECT_EQ(request_at(340, 10), 200);
    EXPECT_EQ(request_at(440, 10), 503);
    EXPECT_EQ(request_at(500, 10), 200);
    EXPECT_EQ(request_at(511, 10), 503);   // 510.71 passed: count 3, drop_next 568.45
    EXPECT_EQ(ls.shed(), 5u);
    // the 503: a problem with Retry-After
    http::response_recorder rec;
    clock.advance_to(t0 + 600ms);
    rec.serve(s, http::test_request("GET", "/"));
    EXPECT_EQ(rec.status(), 503);
    EXPECT_EQ(rec.header("Retry-After"), "1");
    EXPECT_EQ(rec.header("Content-Type"), "application/problem+json");
}

TEST(HttpLoadShed_Tests, Priorities) {
    Hook hook;
    async::manual_clock clock;
    clock.install();
    http::load_shed ls({.priority = [](const http::request& r) {
                            const auto p = r.url().path();
                            return p == "/health" ? http::priority::critical : p == "/batch" ? http::priority::low : http::priority::normal;
                        },
                        .retry_after = 7});
    http::server s;
    s.use(ls);
    s.route("/", [](http::request, http::response_writer w) {
        w.write("ok");
    });
    const time_point t0 = clock.now();
    clock.advance_to(t0 + 1ms);
    injected.store(6000000);   // 6 ms: above target, not yet for an interval
    // a low request is shed at once, a normal one is not (yet)
    EXPECT_EQ(status_of(s, "/batch"), 503);
    EXPECT_EQ(status_of(s, "/"), 200);
    injected.store(1000000);   // below: low served
    EXPECT_EQ(status_of(s, "/batch"), 200);
    // past an interval above target: normal shed, critical never
    injected.store(50000000);
    EXPECT_EQ(status_of(s, "/"), 200);
    clock.advance_to(t0 + 200ms);
    EXPECT_EQ(status_of(s, "/health"), 200);
    EXPECT_EQ(status_of(s, "/"), 503);
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(status_of(s, "/health"), 200);
    }
    http::response_recorder rec;
    rec.serve(s, http::test_request("GET", "/batch"));
    EXPECT_EQ(rec.header("Retry-After"), "7");
}

// An interval of duration::max() (DESIGN 1091): the delay never stays above
// target for an interval, so a normal request is never shed (first_above_time
// is the request's time plus the interval saturated at the end of int64_t);
// a low one still is whenever the delay is above target. Before, t +
// interval overflowed into the past: the second request above target entered
// the dropping state and was shed
TEST(HttpLoadShed_Tests, AnIntervalOfMaxShedsNoNormalRequest) {
    Hook hook;
    async::manual_clock clock;
    clock.install();
    http::load_shed ls({.interval = duration::max(), .priority = [](const http::request& r) {
                            return r.url().path() == "/batch" ? http::priority::low : http::priority::normal;
                        }});
    http::server s;
    s.use(ls);
    s.route("/", [](http::request, http::response_writer w) {
        w.write("ok");
    });
    const time_point t0 = clock.now();
    injected.store(50000000);   // 50 ms: ten times the target
    for (int i = 0; i < 10; ++i) {
        clock.advance_to(t0 + std::chrono::hours(i));
        EXPECT_EQ(status_of(s, "/"), 200) << "hour " << i;
    }
    EXPECT_EQ(ls.shed(), 0u);
    EXPECT_EQ(status_of(s, "/batch"), 503);
    EXPECT_EQ(ls.shed(), 1u);
}

TEST(HttpLoadShed_Tests, MeasuredDelaysShedNothingBelowTheTarget) {
    // the measured delays (the request's own, the scheduler's probe) on a
    // server not overloaded: with a target of 2 s — far above what a loaded
    // test machine delays a task (tens of ms), far below the delay of a
    // shedder that counted wrong (an epoch's time, a probe never ended) —
    // none of 2000 requests is shed
    http::load_shed ls({.target = std::chrono::seconds(2)});
    http::server s;
    s.use(ls);
    s.route("/", [](http::request, http::response_writer w) {
        w.write("ok");
    });
    http::test_server ts(s);
    auto c = ts.client();
    for (int i = 0; i < 2000; ++i) {
        auto r = c.get(ts.url() + "/");
        ASSERT_TRUE(r);
        EXPECT_EQ(r->status(), 200);
        (void)r->text();
    }
    EXPECT_EQ(ls.shed(), 0u);
}

TEST(HttpLoadShed_Tests, ReceivedAtIsStampedByTheServer) {
    EXPECT_EQ(http::request("GET", "http://example.com/").received_at(), time_point());
    http::server s;
    std::atomic<int64_t> lag{-1};
    s.route("/", [&](http::request r, http::response_writer w) {
        const auto now = sgcl::clock::now();
        if (r.received_at() != time_point() && r.received_at() <= now) {
            lag.store(std::chrono::duration_cast<std::chrono::nanoseconds>(now - r.received_at()).count());
        }
        w.write("ok");
    });
    http::test_server ts(s);
    auto r = ts.client().get(ts.url() + "/");
    ASSERT_TRUE(r);
    (void)r->text();
    EXPECT_GE(lag.load(), 0);
    // HTTP/2 too
    http::test_server t2(s, {.tls = true, .http2 = true});
    lag.store(-1);
    auto r2 = t2.client().get(t2.url() + "/");
    ASSERT_TRUE(r2);
    (void)r2->text();
    EXPECT_GE(lag.load(), 0);
}
