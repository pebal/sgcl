//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::grpc end to end on the loopback, the module's channel against its
// server: the four kinds of call, errors and exceptions, deadlines on both
// sides, cancellation reaching the handler, metadata both ways, gzip,
// limits, checks, Trailers-Only, gRPC-Web (binary and -text), health,
// reflection, a server mounted in an HTTP server, TLS, the channel's close,
// many calls at once, and calls over the simulated network with the time
// exact.
#include <tests/types.h>
#include <sgcl/async/event.h>
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
#include <sgcl/crypto/read_secret.h>
#include <src/net/connection_state.h>
#include <src/net/grpc/detail/reflection.h>
#include <src/net/http/request_state.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/http.h>
#include <sgcl/net/net.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/hook_throw.h>
#include <tests/net/loopback_target.h>
#include <tests/net/slow_relay.h>
#include <tests/source_root.h>

#include <sys/socket.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>

namespace {
    using namespace std::chrono_literals;
    namespace grpc = sgcl::net::grpc;
    namespace gd = sgcl::net::grpc::detail;

    struct hello {
        string name;

        void describe(field_list& f) {
            f.add("name", name).number(1);
        }
    };

    struct number {
        int64_t value = 0;

        void describe(field_list& f) {
            f.add("value", value).number(1);
        }
    };

    struct blob {
        vector<byte> data;

        void describe(field_list& f) {
            f.add("data", data).number(1);
        }
    };

    // A server on the loopback and a channel to it
    struct Bench {
        grpc::server srv;
        net::listener l;
        string base;

        explicit Bench(const grpc::server::options& o = {})
        : srv(o) {
            l = *net::tcp::listen("127.0.0.1:0");
            base = "http://" + l.local_endpoint().to_string();
        }

        void start() {
            (void)async::spawn(srv.async_serve(l));
        }

        grpc::channel channel(const grpc::channel::options& o = {}) {
            return grpc::channel(base, o);
        }

        ~Bench() {
            srv.close();
        }
    };

    expected<hello, grpc::error> greet(grpc::context, hello h) {
        return hello{"hello, " + h.name};
    }

    async::task<expected<void, grpc::error>> count_to(grpc::context, number n, async::channel<number> out) {
        for (int64_t i = 1; i <= n.value; ++i) {
            if (!co_await out.send(number{i})) {
                break;
            }
        }
        co_return expected<void, grpc::error>();
    }

    async::task<expected<number, grpc::error>> sum_of(grpc::context, async::channel<number> in) {
        number total;
        while (auto n = co_await in.receive()) {
            total.value += n->value;
        }
        co_return total;
    }

    async::task<expected<void, grpc::error>> echo_each(grpc::context, async::channel<hello> in, async::channel<hello> out) {
        while (auto m = co_await in.receive()) {
            if (!co_await out.send(hello{"echo " + m->name})) {
                break;
            }
        }
        co_return expected<void, grpc::error>();
    }

    grpc::error error_of(const expected<hello, grpc::error>& r) {
        return r ? grpc::error(grpc::code::ok, "") : r.error();
    }

    // What a failed call says, for the message of a failed assertion (gtest
    // prints an sgcl::string as its first 32 characters, which left
    // "POST http://127.0.0.1:56355/demo" of the reason: fix-load-net)
    template <class T>
    std::string why(const expected<T, grpc::error>& r) {
        return r ? std::string("OK") : std::string(r.error().message().as_string_view());
    }

    // The next message of a handler, waited for at most a minute: a call
    // that never reached its handler (a refused connection, a deadline
    // passed before the request arrived) ends the test with a failure
    // instead of a wait that never ends
    string next_said(async::channel<string> said) {
        auto m = async::with_timeout([](async::channel<string> c) -> async::task<optional<string>> {
            co_return co_await c.receive();
        }(said), 60s).wait();
        return m && *m ? **m : string("nothing within a minute");
    }
}

// --- the four kinds ---------------------------------------------------------

TEST(GrpcCalls_Tests, Unary) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.srv.unary<hello, hello>("/demo.Greeter/Plain", [](grpc::context, hello h) {
        return hello{"plain " + h.name};   // the response alone, not an expected
    });
    b.srv.unary<hello, hello>("/demo.Greeter/Task", [](grpc::context, hello h) -> async::task<expected<hello, grpc::error>> {
        co_await async::yield();
        co_return hello{"task " + h.name};
    });
    b.start();
    auto ch = b.channel();
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    ASSERT_TRUE(r) << why(r);
    EXPECT_EQ(r->name, "hello, Ann");
    EXPECT_EQ((ch.call<hello, hello>("/demo.Greeter/Plain", {"B"})->name), "plain B");
    EXPECT_EQ((ch.call<hello, hello>("/demo.Greeter/Task", {"C"})->name), "task C");
    auto empty = ch.call<hello, hello>("/demo.Greeter/Hello", {});   // a message of no field: zero bytes
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->name, "hello, ");
    auto missing = ch.call<hello, hello>("/demo.Greeter/Nope", {"Ann"});
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), grpc::code::unimplemented);
    EXPECT_EQ(missing.error().description(), "unknown method /demo.Greeter/Nope");
}

TEST(GrpcCalls_Tests, UnaryFromATask) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.start();
    auto ch = b.channel();
    auto t = [](grpc::channel ch) -> async::task<string> {
        auto r = co_await ch.async_call<hello, hello>("/demo.Greeter/Hello", {"T"});
        co_return r ? r->name : r.error().message();
    };
    EXPECT_EQ(std::string(async::spawn(t(ch)).wait().as_string_view()), "hello, T");
}

// A handler's error goes to the client as it is; a handler that throws,
// both kinds, ends its call INTERNAL with a fixed text, nothing of the
// exception's sent (DESIGN 1244: before, UNKNOWN with "the handler threw: "
// and what()), on_error told once a call with the method, and the server
// going on; on_unhandled hears nothing
TEST(GrpcCalls_Tests, ErrorsAndExceptionsOfAHandler) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    grpc::server::options o;
    hook_throw::tell_into(o, log);
    Bench b(o);
    b.srv.unary<hello, hello>("/demo.Svc/Fail", [](grpc::context, hello) {
        vector<byte> details(3);
        return expected<hello, grpc::error>(unexpected(grpc::error(grpc::code::failed_precondition, "zażółć 100%", details)));
    });
    b.srv.unary<hello, hello>("/demo.Svc/Throw", [](grpc::context, hello h) -> expected<hello, grpc::error> {
        hook_throw::raise(h.name == "other" ? hook_throw::kind::other : hook_throw::kind::standard);
    });
    b.start();
    auto ch = b.channel();
    auto f = ch.call<hello, hello>("/demo.Svc/Fail", {});
    ASSERT_FALSE(f);
    ASSERT_EQ(f.error().code(), grpc::code::failed_precondition) << why(f);
    EXPECT_EQ(f.error().description(), "zażółć 100%");
    EXPECT_EQ(f.error().details().size(), 3u);
    for (size_t i = 0; i < 2; ++i) {
        auto t = ch.call<hello, hello>("/demo.Svc/Throw", {i == 0 ? "standard" : "other"});
        ASSERT_FALSE(t) << i;
        EXPECT_EQ(t.error().code(), grpc::code::internal) << why(t);
        EXPECT_EQ(t.error().description(), "internal error");
        ASSERT_TRUE(test_wait::eventually([&] { return log->size() == i + 1; })) << i;
        EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
        EXPECT_NE(log->at(i).find("a handler or a check of /demo.Svc/Throw threw"), std::string::npos) << log->at(i);
    }
    // the server goes on
    EXPECT_FALSE((ch.call<hello, hello>("/demo.Svc/Fail", {})));
    EXPECT_EQ(log->size(), 2u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

TEST(GrpcCalls_Tests, ServerStreaming) {
    Bench b;
    b.srv.server_streaming<number, number>("/demo.Math/Count", count_to);
    b.srv.server_streaming<number, number>("/demo.Math/Fail", [](grpc::context, number n, async::channel<number> out)
                                                                  -> async::task<expected<void, grpc::error>> {
        co_await out.send(number{1});
        co_return unexpected(grpc::error(grpc::code::aborted, "after one"));
    });
    b.start();
    auto ch = b.channel();
    auto call = ch.server_stream<number, number>("/demo.Math/Count", {100});
    int64_t expect = 1;
    for (auto n : call.responses()) {
        EXPECT_EQ(n.value, expect++);
    }
    EXPECT_EQ(expect, 101);
    EXPECT_TRUE(call.finish());
    EXPECT_TRUE(call.finish());   // a second finish: the same
    auto none = ch.server_stream<number, number>("/demo.Math/Count", {0});
    EXPECT_FALSE(none.responses().receive().wait());
    EXPECT_TRUE(none.finish());
    auto failing = ch.server_stream<number, number>("/demo.Math/Fail", {});
    auto first = failing.responses().receive().wait();
    ASSERT_TRUE(first);
    EXPECT_EQ(first->value, 1);
    auto end = failing.finish();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), grpc::code::aborted);
    // requests() is closed from the start
    EXPECT_TRUE(call.requests().closed());
    // finish drops what nobody read
    auto unread = ch.server_stream<number, number>("/demo.Math/Count", {10000});
    EXPECT_TRUE(unread.finish());
}

TEST(GrpcCalls_Tests, ClientStreaming) {
    Bench b;
    b.srv.client_streaming<number, number>("/demo.Math/Sum", sum_of);
    b.srv.client_streaming<number, number>("/demo.Math/First", [](grpc::context, async::channel<number> in)
                                                                   -> async::task<expected<number, grpc::error>> {
        auto n = co_await in.receive();
        in.close();   // the rest is not wanted
        co_return n ? *n : number{};
    });
    b.start();
    auto ch = b.channel();
    auto call = ch.client_stream<number, number>("/demo.Math/Sum");
    for (int i = 1; i <= 1000; ++i) {
        ASSERT_TRUE(call.requests().send(number{i}).wait());
    }
    auto r = call.response();
    ASSERT_TRUE(r);
    EXPECT_EQ(r->value, 500500);
    auto zero = ch.client_stream<number, number>("/demo.Math/Sum");
    EXPECT_EQ(zero.response()->value, 0);   // no request: the handler sees in closed at once
    auto first = ch.client_stream<number, number>("/demo.Math/First");
    for (int i : range(50)) {
        (void)first.requests().send(number{i + 7}).wait();
    }
    auto f = first.response();
    ASSERT_TRUE(f);
    EXPECT_EQ(f->value, 7);
}

TEST(GrpcCalls_Tests, BidiStreamingTakesTurns) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    b.start();
    auto ch = b.channel();
    auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    for (int i : range(20)) {
        ASSERT_TRUE(call.requests().send(hello{to_string(i)}).wait());
        auto m = call.responses().receive().wait();
        ASSERT_TRUE(m);
        EXPECT_EQ(m->name, "echo " + to_string(i));
    }
    call.requests().close();
    EXPECT_FALSE(call.responses().receive().wait());
    EXPECT_TRUE(call.finish());
}

TEST(GrpcCalls_Tests, ManyCallsAtOnceOnOneChannel) {
    Bench b;
    b.srv.unary<number, number>("/demo.Math/Double", [](grpc::context, number n) {
        return number{n.value * 2};
    });
    b.start();
    auto ch = b.channel();
    auto one = [](grpc::channel ch, int64_t v) -> async::task<int64_t> {
        auto r = co_await ch.async_call<number, number>("/demo.Math/Double", {v});
        co_return r ? r->value : -1;
    };
    vector<async::task<int64_t>> calls;
    for (int i : range(64)) {
        calls.push_back(async::spawn(one(ch, i)));
    }
    for (int i : range(64)) {
        EXPECT_EQ(calls[i].wait(), 2 * i);
    }
}

TEST(GrpcCalls_Tests, BytesAsTheyAre) {
    Bench b;
    b.srv.unary<vector<byte>, vector<byte>>("/demo.Raw/Reverse", [](grpc::context, vector<byte> v) {
        std::reverse(v.begin(), v.end());
        return v;
    });
    b.start();
    auto ch = b.channel();
    vector<byte> in = {byte(1), byte(2), byte(3)};
    auto r = ch.call<vector<byte>, vector<byte>>("/demo.Raw/Reverse", in);
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 3u);
    EXPECT_EQ(uint8_t((*r)[0]), 3);
    // a message that does not decode as the handler's type
    b.srv.unary<hello, hello>("/demo.Raw/Typed", greet);
    vector<byte> junk = {byte(0xff), byte(0xff)};
    auto bad = ch.call<vector<byte>, vector<byte>>("/demo.Raw/Typed", junk);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), grpc::code::internal);
}

// --- deadlines and cancellation ---------------------------------------------

namespace {
    // A handler that says "started", then how its call ended for it. Its own
    // wait (60 s) is past the tests' hang nets: a call its deadline did not
    // end says "timed out", never in time to pass for a stopped one
    async::task<expected<hello, grpc::error>> wait_for_stop(grpc::context ctx, hello, async::channel<string> said) {
        (void)co_await said.send(string("started"));
        bool stopped = false;
        co_await async::select(ctx.stop().on_stop([&] { stopped = true; }), async::timeout(60s, [] {}));
        bool deadline = ctx.deadline() != time_point();
        (void)co_await said.send(string(stopped ? "stopped" : "timed out") + (deadline ? " with a deadline" : ""));
        co_return hello{"late"};
    }
}

// Each channel's connection made by a first call, so that the deadline
// measures the call and not the dial: a deadline of 100 ms (50 ms) that
// also covered the connection could pass under load before the request
// reached the server, the handler never ran and the wait for what it said
// never ended (fix-load-net, 2026-10-16). One second leaves the request
// time to arrive on a loaded machine under a sanitizer; the property is the
// same (the deadline ends the call on both sides, well before the
// handler's own 60 s)
TEST(GrpcCalls_Tests, ADeadlineEndsTheCallOnBothSides) {
    Bench b;
    async::channel<string> said(4);
    b.srv.unary<hello, hello>("/demo.Slow/Wait", [said](grpc::context ctx, hello h) {
        return wait_for_stop(ctx, h, said);
    });
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.start();
    auto ch = b.channel();
    auto warm = ch.call<hello, hello>("/demo.Greeter/Hello", {});
    ASSERT_TRUE(warm) << why(warm);
    auto t0 = std::chrono::steady_clock::now();
    auto r = ch.call<hello, hello>("/demo.Slow/Wait", {}, {.timeout = 1s});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), grpc::code::deadline_exceeded) << why(r);
    // the deadline, not the handler's own wait, ended it: the handler says
    // "stopped" below; this bound is a net (RULES, tests under load),
    // not a measure
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 30s);
    EXPECT_EQ(next_said(said), "started");
    EXPECT_EQ(next_said(said), "stopped with a deadline");
    // the channel's default timeout
    auto timed = b.channel({.timeout = 1s});
    auto warm2 = timed.call<hello, hello>("/demo.Greeter/Hello", {});
    ASSERT_TRUE(warm2) << why(warm2);
    auto r2 = timed.call<hello, hello>("/demo.Slow/Wait", {});
    ASSERT_FALSE(r2);
    EXPECT_EQ(r2.error().code(), grpc::code::deadline_exceeded) << why(r2);
    EXPECT_EQ(next_said(said), "started");
    EXPECT_EQ(next_said(said), "stopped with a deadline");
}

TEST(GrpcCalls_Tests, AStopCancelsTheCallAndReachesTheHandler) {
    Bench b;
    async::channel<string> said(4);
    b.srv.unary<hello, hello>("/demo.Slow/Wait", [said](grpc::context ctx, hello h) {
        return wait_for_stop(ctx, h, said);
    });
    b.start();
    auto ch = b.channel();
    async::stop_source stop;
    auto t = async::spawn(ch.async_call<hello, hello>("/demo.Slow/Wait", {}, {.stop = stop.token()}));
    // the stop once the handler runs (a sleep of 50 ms before it let a
    // loaded machine stop the call before the request reached the server:
    // the handler never ran and the wait below never ended)
    EXPECT_EQ(next_said(said), "started");
    stop.request_stop();
    auto r = t.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), grpc::code::cancelled) << why(r);
    EXPECT_EQ(next_said(said), "stopped");   // the client's RST_STREAM stopped the handler's context
}

TEST(GrpcCalls_Tests, ACancelOfAStream) {
    Bench b;
    async::channel<string> said(4);
    b.srv.server_streaming<number, number>("/demo.Ticks/Run", [said](grpc::context ctx, number, async::channel<number> out)
                                                                  -> async::task<expected<void, grpc::error>> {
        for (int64_t i = 0;; ++i) {
            if (ctx.stop().stop_requested() || !co_await out.send(number{i})) {
                break;
            }
            co_await async::sleep(1ms);
        }
        (void)co_await said.send(string("ended"));
        co_return expected<void, grpc::error>();
    });
    b.start();
    auto ch = b.channel();
    auto call = ch.server_stream<number, number>("/demo.Ticks/Run", {});
    ASSERT_TRUE(call.responses().receive().wait());
    call.cancel();
    auto end = call.finish();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), grpc::code::cancelled);
    EXPECT_EQ(next_said(said), "ended");
}

TEST(GrpcCalls_Tests, TheChannelsCloseCancelsItsCalls) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.start();
    auto ch = b.channel();
    auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    ASSERT_TRUE(call.requests().send(hello{"x"}).wait());
    ASSERT_TRUE(call.responses().receive().wait());
    ch.close();
    auto end = call.finish();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), grpc::code::cancelled);
    auto after = ch.call<hello, hello>("/demo.Greeter/Hello", {});
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), grpc::code::cancelled);
    auto stream_after = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    EXPECT_FALSE(stream_after.finish());
    EXPECT_FALSE(stream_after.requests().send(hello{}).wait());
}

// The channel's close where the workers cannot start (DESIGN 1145): a call
// whose exchange lasts past the HTTP client's first look (CancelWatch) has
// a task that waits in a select for the call's stop, and the stop's wake of
// it must start the workers; refused (rule 5 of async), request_stop threw
// once its own walk was done, and close() stopped at the first call: the
// later calls went on past the close. Now every call is stopped and the
// first error thrown after the walk. The timers' thread is held after a
// pass (timers_test_hook), so that no watch's period ends between the
// workers' stop and the close: every watch is parked in its select then
TEST(GrpcCalls_Tests, TheChannelsCloseWhereTheWorkersCannotStartStopsEveryCall) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    b.start();
    auto ch = b.channel();
    auto one = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    auto two = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    ASSERT_TRUE(one.requests().send(hello{"x"}).wait());
    ASSERT_TRUE(two.requests().send(hello{"y"}).wait());
    ASSERT_TRUE(one.responses().receive().wait());
    ASSERT_TRUE(two.responses().receive().wait());
    std::this_thread::sleep_for(50ms);   // past CancelWatch::WatchAfter (2 ms): each call's watch task made
    static std::atomic<bool> hold{false};
    static std::atomic<bool> held{false};
    struct Release {
        ~Release() {
            hold = false;
            sgcl::async::detail::timers_test_hook.store(nullptr);
        }
    } release;
    hold = true;
    held = false;
    sgcl::async::detail::timers_test_hook.store([] {
        while (hold.load()) {
            held = true;
            std::this_thread::sleep_for(1ms);
        }
    });
    ASSERT_TRUE(test_wait::eventually([] { return held.load(); }));   // the thread held after a pass: no period ends from here
    std::this_thread::sleep_for(100ms);   // the watches that pass fired back in their selects (one step of a worker each)
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            ch.close();
        } catch (const std::system_error&) {
            ++threw;   // every call stopped all the same, the first refused wake thrown after the walk
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke no watch: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    hold = false;
    (void)async::scheduler::workers();
    auto f1 = async::spawn([](grpc::client_call<hello, hello> c) -> async::task<bool> { co_return !(co_await c.async_finish()); }(one));
    auto f2 = async::spawn([](grpc::client_call<hello, hello> c) -> async::task<bool> { co_return !(co_await c.async_finish()); }(two));
    EXPECT_TRUE(test_wait::eventually([&] { return f1.done() && f2.done(); })) << "a call the close skipped went on";
}

TEST(GrpcCalls_Tests, AServerGoneIsUnavailable) {
    grpc::channel ch;
    {
        net::listener l = *net::tcp::listen("127.0.0.1:0");
        ch = grpc::channel("http://" + l.local_endpoint().to_string());
        l.close();
    }
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), grpc::code::unavailable);
}

// --- metadata, compression, limits, checks ----------------------------------

TEST(GrpcCalls_Tests, MetadataBothWays) {
    Bench b;
    b.srv.server_streaming<hello, hello>("/demo.Meta/Echo", [](grpc::context ctx, hello h, async::channel<hello> out)
                                                                 -> async::task<expected<void, grpc::error>> {
        grpc::metadata head;
        head.add("x-from", "server");
        auto bin = ctx.metadata().binary("x-raw-bin");
        if (bin) {
            head.add_binary("x-raw-bin", *bin);
        }
        ctx.set_header(head);
        co_await out.send(hello{ctx.metadata().get("x-user").value_or("?") + "/" + ctx.method()});
        grpc::metadata tail;
        tail.add("x-count", "1");
        ctx.set_trailer(tail);
        co_return expected<void, grpc::error>();
    });
    b.start();
    grpc::channel::options co;
    co.metadata.add("x-user", "ann");
    auto ch = b.channel(co);
    grpc::call_options o;
    vector<byte> raw = {byte(0), byte(255)};
    o.metadata.add_binary("x-raw-bin", raw);
    auto call = ch.server_stream<hello, hello>("/demo.Meta/Echo", {}, o);
    auto head = call.header();
    ASSERT_TRUE(head);
    EXPECT_EQ(*head->get("x-from"), "server");
    EXPECT_EQ(head->binary("x-raw-bin")->size(), 2u);
    EXPECT_FALSE(head->contains("content-type"));
    auto m = call.responses().receive().wait();
    ASSERT_TRUE(m);
    EXPECT_EQ(m->name, "ann//demo.Meta/Echo");
    ASSERT_TRUE(call.finish());
    EXPECT_EQ(*call.trailer().get("x-count"), "1");
    EXPECT_FALSE(call.trailer().contains("grpc-status"));
}

// The head and the trailer read while the call ends on its own task: the
// head once it came (header() reads no status of a call with a head: the
// call's task writes it at the end, at any time after), the trailer empty
// until the call's done and whole after (trailer() looks at done first).
// The thread sanitizer reported both reads on 1e5aba146, the head's in
// MetadataBothWays (client_call::_header reading the status end_call
// writes) and the trailer's here (trailer_fields written by final_status
// on the call's task); the values themselves come out the same either way
TEST(GrpcCalls_Tests, TheHeadAndTheTrailerReadWhileTheCallEnds) {
    Bench b;
    b.srv.server_streaming<hello, hello>("/demo.Meta/Tail", [](grpc::context ctx, hello h, async::channel<hello> out)
                                                                 -> async::task<expected<void, grpc::error>> {
        grpc::metadata head;
        head.add("x-from", "server");
        ctx.set_header(head);
        grpc::metadata tail;
        tail.add("x-count", "1");
        ctx.set_trailer(tail);
        co_await out.send(hello{"one " + h.name});
        co_return expected<void, grpc::error>();
    });
    b.start();
    auto ch = b.channel();
    for (int round = 0; round < 20; ++round) {
        auto call = ch.server_stream<hello, hello>("/demo.Meta/Tail", {"x"});
        auto head = call.header();   // the call goes on to its end meanwhile: one message, room for it in the channel
        ASSERT_TRUE(head) << why(head);
        EXPECT_EQ(*head->get("x-from"), "server");
        auto net_end = std::chrono::steady_clock::now() + 30s;   // a net, never the measure
        size_t seen = 0;
        while (seen == 0 && std::chrono::steady_clock::now() < net_end) {
            grpc::metadata t = call.trailer();   // empty until the call's end, then the whole trailer
            seen = t.size();
            if (seen != 0) {
                EXPECT_EQ(*t.get("x-count"), "1");
            }
        }
        EXPECT_NE(seen, 0u) << "round " << round << ": no trailer within 30 s";
        auto m = call.responses().receive().wait();   // the message the call put in the channel before its end
        ASSERT_TRUE(m);
        EXPECT_EQ(m->name, "one x");
        ASSERT_TRUE(call.finish());
        EXPECT_EQ(*call.trailer().get("x-count"), "1");
    }
}

TEST(GrpcCalls_Tests, CredentialsBeforeEveryCall) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Who/Ami", [](grpc::context ctx, hello) {
        return hello{ctx.metadata().get("authorization").value_or("none")};
    });
    b.start();
    std::atomic<int> asked{0};
    grpc::channel::options o;
    o.credentials_over_plaintext = true;   // the bench's channel is http://
    o.credentials = [&asked]() -> async::task<expected<crypto::secret_text, grpc::error>> {
        int n = ++asked;
        if (n == 3) {
            co_return unexpected(grpc::error(grpc::code::unauthenticated, "token expired"));
        }
        if (n == 4) {
            co_return crypto::secret_text();   // none this time: no authorization field
        }
        const std::string value = "Bearer " + std::to_string(n);
        co_return crypto::secret_text(std::string_view(value));
    };
    auto ch = b.channel(o);
    EXPECT_EQ((ch.call<hello, hello>("/demo.Who/Ami", {})->name), "Bearer 1");
    EXPECT_EQ((ch.call<hello, hello>("/demo.Who/Ami", {})->name), "Bearer 2");
    auto third = ch.call<hello, hello>("/demo.Who/Ami", {});
    ASSERT_FALSE(third);
    EXPECT_EQ(third.error().code(), grpc::code::unauthenticated);
    EXPECT_EQ((ch.call<hello, hello>("/demo.Who/Ami", {})->name), "none");
    // a streaming call asks the same hook
    auto stream = ch.server_stream<hello, hello>("/demo.Who/Ami", {});
    auto got = stream.responses().receive().wait();
    ASSERT_TRUE(got);
    EXPECT_EQ(got->name, "Bearer 5");
    ASSERT_TRUE(stream.finish());
}

// Credentials on an http:// target (h2c, no TLS) are neither asked for nor
// sent unless the options allow it: the call fails unauthenticated and
// reaches no handler (net-msg 16); the channel's metadata, which the program
// sends knowingly, still goes
TEST(GrpcCalls_Tests, CredentialsNotSentWithoutTls) {
    std::atomic<int> asked{0};
    std::atomic<int> served{0};
    Bench b;
    b.srv.unary<hello, hello>("/demo.Who/Ami", [&served](grpc::context ctx, hello) {
        ++served;
        return hello{ctx.metadata().get("authorization").value_or("none") + " " + ctx.metadata().get("api-key").value_or("none")};
    });
    b.start();
    EXPECT_FALSE(grpc::channel::options().credentials_over_plaintext);
    grpc::channel::options o;
    o.credentials = [&asked]() -> async::task<expected<crypto::secret_text, grpc::error>> {
        ++asked;
        co_return crypto::secret_text("Bearer secret");
    };
    auto ch = b.channel(o);
    auto r = ch.call<hello, hello>("/demo.Who/Ami", {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), grpc::code::unauthenticated);
    auto stream = ch.server_stream<hello, hello>("/demo.Who/Ami", {});
    auto end = stream.finish();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), grpc::code::unauthenticated);
    EXPECT_EQ(asked.load(), 0);
    EXPECT_EQ(served.load(), 0);
    grpc::channel::options key;
    key.metadata.set("api-key", "k-1");
    auto plain = b.channel(key).call<hello, hello>("/demo.Who/Ami", {});
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->name, "none k-1");
    // allowed: asked and sent
    o.credentials_over_plaintext = true;
    auto allowed = b.channel(o).call<hello, hello>("/demo.Who/Ami", {});
    ASSERT_TRUE(allowed);
    EXPECT_EQ(allowed->name, "Bearer secret none");
    EXPECT_EQ(asked.load(), 1);
}

TEST(GrpcCalls_Tests, GzipBothWays) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Zip/Echo", [](grpc::context ctx, hello h) {
        ctx.set_compress(true);
        return hello{h.name + h.name};
    });
    b.start();
    auto ch = b.channel();
    string big(100000, 'q');
    auto r = ch.call<hello, hello>("/demo.Zip/Echo", {big}, {.compress = true});
    ASSERT_TRUE(r);
    EXPECT_EQ(r->name.size(), 200000u);
    // on the wire: the response's message marked compressed, grpc-encoding gzip
    net::http::client web;
    web.h2c = true;
    net::http::request req("POST", b.base + "/demo.Zip/Echo");
    req.set_header("content-type", "application/grpc");
    req.set_header("grpc-accept-encoding", "gzip");
    req.set_header("te", "trailers");
    req.set_body(gd::frame(encoding::protobuf::encode(hello{big}), false));
    auto res = web.send(req);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->header("grpc-encoding"), "gzip");
    auto body = res->bytes();
    ASSERT_TRUE(body);
    ASSERT_GE(body->size(), 5u);
    EXPECT_EQ(uint8_t((*body)[0]), 1);
    EXPECT_LT(body->size(), 2000u);
    EXPECT_EQ(res->trailers().get("grpc-status"), "0");
}

TEST(GrpcCalls_Tests, AnUnknownCodingIsRefused) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.start();
    net::http::client web;
    web.h2c = true;
    net::http::request req("POST", b.base + "/demo.Greeter/Hello");
    req.set_header("content-type", "application/grpc");
    req.set_header("grpc-encoding", "snappy");
    req.set_body(gd::frame(encoding::protobuf::encode(hello{"x"}), false));
    auto res = web.send(req);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->header("grpc-status"), "12");   // Trailers-Only: the status in the head
    EXPECT_EQ(res->status(), 200);
}

TEST(GrpcCalls_Tests, TheLimitsOfMessages) {
    Bench b({.max_receive = 1000, .max_send = 2000});
    b.srv.unary<blob, blob>("/demo.Blob/Echo", [](grpc::context, blob v) {
        return v;
    });
    b.srv.unary<number, blob>("/demo.Blob/Make", [](grpc::context, number n) {
        return blob{vector<byte>(size_t(n.value))};
    });
    b.start();
    auto ch = b.channel();
    EXPECT_TRUE((ch.call<blob, blob>("/demo.Blob/Echo", {vector<byte>(500)})));
    auto too_big_in = ch.call<blob, blob>("/demo.Blob/Echo", {vector<byte>(5000)});
    ASSERT_FALSE(too_big_in);
    EXPECT_EQ(too_big_in.error().code(), grpc::code::resource_exhausted);
    auto too_big_out = ch.call<number, blob>("/demo.Blob/Make", {3000});
    ASSERT_FALSE(too_big_out);
    EXPECT_EQ(too_big_out.error().code(), grpc::code::resource_exhausted);
    auto small = b.channel({.max_receive = 100, .max_send = 50});
    auto client_in = small.call<number, blob>("/demo.Blob/Make", {500});
    ASSERT_FALSE(client_in);
    EXPECT_EQ(client_in.error().code(), grpc::code::resource_exhausted);
    auto client_out = small.call<blob, blob>("/demo.Blob/Echo", {vector<byte>(60)});
    ASSERT_FALSE(client_out);
    EXPECT_EQ(client_out.error().code(), grpc::code::resource_exhausted);
}

namespace {
    // The sum of a client stream, `ended` set when its requests end (a
    // free coroutine: its arguments live in its frame, not in a closure)
    async::task<expected<number, grpc::error>> sum_marking(async::channel<number> in, std::atomic<bool>* ended) {
        number total;
        while (auto n = co_await in.receive()) {
            total.value += n->value;
        }
        ended->store(true);
        co_return total;
    }
}

// A message begun whose bytes stop: past message_idle_timeout the HTTP/2
// stream is reset and the call ends, its buffer and its stream no longer
// held for as long as the client likes (net-msg 10). The body here is a
// pipe that gives the message's prefix and nothing more, left open
TEST(GrpcCalls_Tests, AStalledMessageIsResetPastItsIdleTimeout) {
    std::atomic<bool> ended{false};
    grpc::server::options so;
    so.message_idle_timeout = 300ms;
    Bench b(so);
    b.srv.client_streaming<number, number>("/demo.Math/Sum", [&ended](grpc::context, async::channel<number> in) {
        return sum_marking(in, &ended);
    });
    b.start();
    auto ends = io::pipe().value();
    net::http::client web;
    web.h2c = true;
    net::http::request req("POST", b.base + "/demo.Math/Sum");
    req.set_header("content-type", "application/grpc");
    req.set_header("te", "trailers");
    req.set_body(io::reader(ends.read));
    auto sent = async::spawn(web.async_send(req));
    const vector<byte> prefix = {byte(0), byte(0), byte(0x40), byte(0), byte(0)};   // a message of 4 MB begun
    ASSERT_TRUE(ends.write.write(prefix));
    // ended by the idle timeout: the body stays open until after this wait,
    // so on the code before nothing ends the call (the wait is a net,
    // RULES, tests under load, not a measure)
    EXPECT_TRUE(test_wait::eventually([&] { return ended.load(); }));
    (void)ends.write.close();   // the body's end, so that the old code's call ends too
    (void)sent.wait();
    EXPECT_EQ(grpc::server::options().message_idle_timeout, std::chrono::seconds(60));
}

// Between messages nothing is timed: a bidi stream quiet past the timeout
// several times goes on (only a message begun and stalled is)
TEST(GrpcCalls_Tests, AQuietStreamBetweenMessagesIsNotTimed) {
    grpc::server::options so;
    so.message_idle_timeout = 200ms;
    Bench b(so);
    b.srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    b.start();
    auto ch = b.channel();
    auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(call.requests().send(hello{to_string(i)}).wait());
        auto m = call.responses().receive().wait();
        ASSERT_TRUE(m);
        EXPECT_EQ(m->name, "echo " + to_string(i));
        std::this_thread::sleep_for(600ms);
    }
    call.requests().close();
    EXPECT_FALSE(call.responses().receive().wait());
    EXPECT_TRUE(call.finish());
    // zero: no timeout at all, the stream as before
    grpc::server::options none;
    none.message_idle_timeout = duration::zero();
    Bench z(none);
    z.srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    z.start();
    auto zc = z.channel().bidi_stream<hello, hello>("/demo.Echo/Chat");
    ASSERT_TRUE(zc.requests().send(hello{"z"}).wait());
    EXPECT_EQ(zc.responses().receive().wait()->name, "echo z");
    zc.requests().close();
    EXPECT_TRUE(zc.finish());
}

namespace {
    // The messages of a client stream counted, the first taken at once and
    // the rest after a pause in which the handler's channel fills
    async::task<expected<number, grpc::error>> count_slowly(async::channel<blob> in) {
        number n;
        if (co_await in.receive()) {
            ++n.value;
        }
        co_await async::sleep_until(sgcl::clock::now() + 1500ms);
        while (co_await in.receive()) {
            ++n.value;
        }
        co_return n;
    }
}

// A message finished by a read begun inside it, then a handler slow to take
// the messages (its channel full: no read waits) is no stall: the call goes
// on past message_idle_timeout and every message comes
TEST(GrpcCalls_Tests, ASlowHandlerIsNoStall) {
    grpc::server::options so;
    so.message_idle_timeout = 300ms;
    Bench b(so);
    b.srv.client_streaming<blob, number>("/demo.Blob/Count", [](grpc::context, async::channel<blob> in) {
        return count_slowly(in);
    });
    b.start();
    auto ch = b.channel();
    auto call = ch.client_stream<blob, number>("/demo.Blob/Count");
    for (int i = 0; i < 12; ++i) {
        ASSERT_TRUE(call.requests().send(blob{vector<byte>(100 * 1024)}).wait());   // more than one read each
    }
    auto r = call.response();
    ASSERT_TRUE(r);
    EXPECT_EQ(r->value, 12);
}

TEST(GrpcCalls_Tests, ChecksBeforeEveryHandler) {
    Bench b;
    std::atomic<int> handled{0};
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", [&handled](grpc::context, hello h) {
        ++handled;
        return hello{h.name};
    });
    b.srv.use([](grpc::context ctx) -> async::task<expected<void, grpc::error>> {
        if (!ctx.metadata().contains("token")) {
            co_return unexpected(grpc::error(grpc::code::unauthenticated, "no token"));
        }
        co_return expected<void, grpc::error>();
    });
    b.srv.use([](grpc::context ctx) -> async::task<expected<void, grpc::error>> {
        if (ctx.metadata().get("token") == optional<string>("boom")) {
            throw std::runtime_error("check broke");
        }
        co_return expected<void, grpc::error>();
    });
    b.start();
    auto ch = b.channel();
    auto none = ch.call<hello, hello>("/demo.Greeter/Hello", {});
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), grpc::code::unauthenticated);
    grpc::call_options o;
    o.metadata.add("token", "ok");
    EXPECT_TRUE((ch.call<hello, hello>("/demo.Greeter/Hello", {}, o)));
    grpc::call_options boom;
    boom.metadata.add("token", "boom");
    auto broke = ch.call<hello, hello>("/demo.Greeter/Hello", {}, boom);
    ASSERT_FALSE(broke);
    EXPECT_EQ(broke.error().code(), grpc::code::internal);   // a check that throws: as a handler (DESIGN 1244)
    EXPECT_EQ(broke.error().description(), "internal error");
    EXPECT_EQ(handled.load(), 1);
    EXPECT_TRUE((ch.call<hello, hello>("/demo.Greeter/Hello", {}, o)));   // the server goes on
    EXPECT_EQ(handled.load(), 2);
}

TEST(GrpcCalls_Tests, TrailersOnlyAndHttpRefusals) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Svc/Fail", [](grpc::context, hello) {
        return expected<hello, grpc::error>(unexpected(grpc::error(grpc::code::not_found, "nope")));
    });
    b.start();
    net::http::client web;
    web.h2c = true;
    net::http::request req("POST", b.base + "/demo.Svc/Fail");
    req.set_header("content-type", "application/grpc");
    req.set_body(gd::frame(vector<byte>(), false));
    auto res = web.send(req);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->header("grpc-status"), "5");
    EXPECT_EQ(res->header("grpc-message"), "nope");
    EXPECT_EQ(res->header("content-type"), "application/grpc");
    EXPECT_EQ(res->bytes()->size(), 0u);
    auto get = web.get(b.base + "/demo.Svc/Fail");
    ASSERT_TRUE(get);
    EXPECT_EQ(get->status(), 405);
    net::http::request json("POST", b.base + "/demo.Svc/Fail");
    json.set_header("content-type", "application/json");
    auto wrong = web.send(json);
    ASSERT_TRUE(wrong);
    EXPECT_EQ(wrong->status(), 415);
    // a request of no message, and one of two, to a unary method
    net::http::request two("POST", b.base + "/demo.Svc/Fail");
    two.set_header("content-type", "application/grpc");
    vector<byte> body = gd::frame(vector<byte>(), false);
    auto more = gd::frame(vector<byte>(), false);
    for (auto x : more) {
        body.push_back(x);
    }
    two.set_body(body);
    auto r2 = web.send(two);
    ASSERT_TRUE(r2);
    EXPECT_EQ(r2->header("grpc-status"), "13");
}

// --- gRPC-Web -----------------------------------------------------------------

TEST(GrpcCalls_Tests, WebCalls) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.srv.server_streaming<number, number>("/demo.Math/Count", count_to);
    b.srv.client_streaming<number, number>("/demo.Math/Sum", sum_of);
    b.start();
    auto ch = b.channel({.web = true});
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {"web"});
    ASSERT_TRUE(r);
    EXPECT_EQ(r->name, "hello, web");
    auto call = ch.server_stream<number, number>("/demo.Math/Count", {5});
    int n = 0;
    for (auto m : call.responses()) {
        n += int(m.value);
    }
    EXPECT_EQ(n, 15);
    EXPECT_TRUE(call.finish());
    auto refused = ch.client_stream<number, number>("/demo.Math/Sum");
    auto end = refused.response();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), grpc::code::unimplemented);
    auto missing = ch.call<hello, hello>("/demo.Greeter/Nope", {});
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), grpc::code::unimplemented);
}

TEST(GrpcCalls_Tests, WebTextAsABrowserSendsIt) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.start();
    net::http::client web;   // HTTP/1.1, as fetch() over plain HTTP
    net::http::request req("POST", b.base + "/demo.Greeter/Hello");
    req.set_header("content-type", "application/grpc-web-text");
    req.set_header("x-grpc-web", "1");
    auto framed = gd::frame(encoding::protobuf::encode(hello{"text"}), false);
    auto text = gd::web_text(framed);
    req.set_body(text);
    auto res = web.send(req);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->proto(), "HTTP/1.1");
    EXPECT_EQ(res->header("content-type"), "application/grpc-web-text+proto");
    auto body = res->bytes();
    ASSERT_TRUE(body);
    gd::TextDecoder td;
    vector<byte> raw;
    ASSERT_TRUE(td.feed(*body, raw));
    gd::Deframer d;
    d.feed(raw);
    auto m = d.next();
    ASSERT_TRUE(m);
    ASSERT_TRUE(*m);
    EXPECT_EQ(encoding::protobuf::decode<hello>((*m)->payload)->name, "hello, text");
    auto t = d.next();
    ASSERT_TRUE(t);
    ASSERT_TRUE(*t);
    EXPECT_EQ(int((*t)->flags), 0x80);
    EXPECT_EQ(gd::parse_web_trailer((*t)->payload)->get("grpc-status"), "0");
}

TEST(GrpcCalls_Tests, WebRefusedWhenOff) {
    Bench b({.web = false});
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.start();
    auto ch = b.channel({.web = true});
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), grpc::code::unknown);   // HTTP 415: no status of gRPC's
}

// --- health and reflection ---------------------------------------------------

TEST(GrpcCalls_Tests, HealthCheckAndWatch) {
    Bench b({.health = true});
    b.start();
    auto ch = b.channel();
    auto all = grpc::check_health(ch);
    ASSERT_TRUE(all);
    EXPECT_EQ(*all, grpc::health_status::serving);
    auto unknown = grpc::check_health(ch, "db");
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code(), grpc::code::not_found);
    async::stop_source stop;
    auto watch = grpc::watch_health(ch, "db", {.stop = stop.token()});
    EXPECT_EQ(*watch.receive().wait(), grpc::health_status::service_unknown);
    b.srv.set_serving_status("db", grpc::health_status::serving);
    EXPECT_EQ(*watch.receive().wait(), grpc::health_status::serving);
    b.srv.set_serving_status("other", grpc::health_status::not_serving);   // another service: no message
    b.srv.set_serving_status("db", grpc::health_status::not_serving);
    EXPECT_EQ(*watch.receive().wait(), grpc::health_status::not_serving);
    stop.request_stop();
    EXPECT_FALSE(watch.receive().wait());
    EXPECT_EQ(*grpc::check_health(ch, "db"), grpc::health_status::not_serving);
    Bench without;
    without.start();
    auto off = grpc::check_health(without.channel());
    ASSERT_FALSE(off);
    EXPECT_EQ(off.error().code(), grpc::code::unimplemented);
}

TEST(GrpcCalls_Tests, Reflection) {
    Bench b({.reflection = true});
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    gd::DescFile f;
    f.name = "demo.proto";
    f.package = "demo";
    gd::DescMessage m;
    m.name = "Hello";
    f.message_type.push_back(m);
    gd::DescService s;
    s.name = "Greeter";
    gd::DescName method;
    method.name = "Hello";
    s.method.push_back(method);
    f.service.push_back(s);
    f.dependency.push_back("common.proto");
    gd::DescFile common;
    common.name = "common.proto";
    b.srv.add_descriptor("demo.proto", encoding::protobuf::encode(f));
    b.srv.add_descriptor("common.proto", encoding::protobuf::encode(common));
    b.srv.add_descriptor("demo.proto", encoding::protobuf::encode(common));   // twice: kept once, the first
    b.start();
    auto ch = b.channel();
    for (const char* path : {gd::ReflectionV1, gd::ReflectionV1Alpha}) {
        auto call = ch.bidi_stream<gd::ReflectionRequest, gd::ReflectionResponse>(path);
        gd::ReflectionRequest list;
        list.list_services = string("*");
        ASSERT_TRUE(call.requests().send(list).wait());
        auto services = call.responses().receive().wait();
        ASSERT_TRUE(services);
        ASSERT_TRUE(services->list_services_response);
        vector<string> names;
        for (auto& one : services->list_services_response->service) {
            names.push_back(one.name);
        }
        ASSERT_EQ(names.size(), 3u);
        EXPECT_EQ(names[0], "demo.Greeter");
        EXPECT_EQ(names[1], "grpc.reflection.v1.ServerReflection");
        EXPECT_EQ(names[2], "grpc.reflection.v1alpha.ServerReflection");
        gd::ReflectionRequest symbol;
        symbol.file_containing_symbol = string("demo.Greeter.Hello");
        ASSERT_TRUE(call.requests().send(symbol).wait());
        auto file = call.responses().receive().wait();
        ASSERT_TRUE(file);
        ASSERT_TRUE(file->file_descriptor_response);
        EXPECT_EQ(file->file_descriptor_response->file_descriptor_proto.size(), 2u);   // the file and its import
        gd::ReflectionRequest by_name;
        by_name.file_by_filename = string("common.proto");
        ASSERT_TRUE(call.requests().send(by_name).wait());
        auto named = call.responses().receive().wait();
        ASSERT_TRUE(named && named->file_descriptor_response);
        EXPECT_EQ(named->file_descriptor_response->file_descriptor_proto.size(), 1u);
        gd::ReflectionRequest unknown;
        unknown.file_containing_symbol = string("demo.Nope");
        ASSERT_TRUE(call.requests().send(unknown).wait());
        auto err = call.responses().receive().wait();
        ASSERT_TRUE(err && err->error_response);
        EXPECT_EQ(err->error_response->error_code, int32_t(grpc::code::not_found));
        ASSERT_TRUE(err->original_request);
        EXPECT_EQ(*err->original_request->file_containing_symbol, "demo.Nope");
        call.requests().close();
        EXPECT_TRUE(call.finish());
    }
}

TEST(GrpcCalls_Tests, DeclaresFindsNestedSymbols) {
    gd::DescFile f;
    f.package = "a.b";
    gd::DescMessage outer;
    outer.name = "Outer";
    tracked_ptr<gd::DescMessage> inner = make_tracked<gd::DescMessage>();
    inner->name = "Inner";
    gd::DescName e;
    e.name = "Kind";
    inner->enum_type.push_back(e);
    outer.nested_type.push_back(inner);
    f.message_type.push_back(outer);
    auto back = encoding::protobuf::decode<gd::DescFile>(encoding::protobuf::encode(f));
    ASSERT_TRUE(back);
    EXPECT_TRUE(gd::declares(*back, "a.b.Outer"));
    EXPECT_TRUE(gd::declares(*back, "a.b.Outer.Inner"));
    EXPECT_TRUE(gd::declares(*back, "a.b.Outer.Inner.Kind"));
    EXPECT_FALSE(gd::declares(*back, "a.b.Inner"));
    EXPECT_FALSE(gd::declares(*back, "b.Outer"));
}

// --- where it serves -----------------------------------------------------------

TEST(GrpcCalls_Tests, MountedBesideRest) {
    grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    net::http::server web;
    web.h2c = true;
    web.route("GET /status", [](net::http::request, net::http::response_writer w) {
        w.write("ok");
    });
    web.not_found(srv.handler());
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(web.async_serve(l));
    string base = "http://" + l.local_endpoint().to_string();
    grpc::channel ch(base);
    EXPECT_EQ((ch.call<hello, hello>("/demo.Greeter/Hello", {"m"})->name), "hello, m");
    net::http::client rest;
    EXPECT_EQ(*rest.get(base + "/status")->text(), "ok");
    web.close();
}

namespace {
    // The target of a TLS test's channel: the address its server listens
    // on, not "localhost". That name leads to ::1 first here, and a listener
    // of another test or program on [::1] at the same port (the port is
    // free on 127.0.0.1 alone) wins the dial's race of RFC 8305 and holds
    // the handshake to its bound: 10 001 ms, as GrpcCalls_Tests.OverTls's
    // first call took once in a whole run (DESIGN 1479; the shared helper of
    // tests/net/loopback_target.h, DESIGN 1482). The test certificate names
    // 127.0.0.1 too
    string tls_target(const net::listener& l) {
        return sgcl_test::url_of("https", l);
    }
}

TEST(GrpcCalls_Tests, OverTls) {
    net::tls::config tls;
    tls.identities = {net::tls::identity(io::read_text(string(source_root_text()) + "/tests/net/tls_testdata/ecdsa.pem").value(),
                                         sgcl::span<const sgcl::byte>(crypto::read_secret(string(source_root_text()) + "/tests/net/tls_testdata/ecdsa.key").value()))};
    tls.alpn = {string("h2")};
    grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    net::listener l = *net::tls::listen("127.0.0.1:0", tls);
    auto serving = async::spawn(srv.async_serve(l));
    grpc::channel::options o;
    o.tls.roots = crypto::x509::certificate_pool::from_pem(io::read_text(string(source_root_text()) + "/tests/net/tls_testdata/ca.pem").value());
    grpc::channel ch(tls_target(l), o);
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {"tls"});
    ASSERT_TRUE(r) << r.error().message().c_str();
    EXPECT_EQ(r->name, "hello, tls");
    grpc::channel untrusted(tls_target(l));
    auto refused = untrusted.call<hello, hello>("/demo.Greeter/Hello", {});
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), grpc::code::unavailable);
    srv.close();
}

// OverTls's call with a listener on [::1] at the server's port that takes
// connections and says nothing, as another test's or program's may be in a
// whole run: the call reaches the server at once. With the target
// "localhost" it went to that listener and failed at the handshake's bound
// (DESIGN 1479: 10 001 ms, "Operation timed out"; here the bound is 3 s, so
// that such a target fails within the check)
TEST(GrpcCalls_Tests, OverTlsBesideASilentListenerOnTheOtherLoopback) {
    net::tls::config tls;
    tls.identities = {net::tls::identity(io::read_text(string(source_root_text()) + "/tests/net/tls_testdata/ecdsa.pem").value(),
                                         sgcl::span<const sgcl::byte>(crypto::read_secret(string(source_root_text()) + "/tests/net/tls_testdata/ecdsa.key").value()))};
    tls.alpn = {string("h2")};
    grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    net::listener l = *net::tls::listen("127.0.0.1:0", tls);
    auto serving = async::spawn(srv.async_serve(l));
    auto silent = sgcl_test::silent_listener_on_other_loopback(l.local_endpoint().port());
    if (!silent) {
        srv.close();
        (void)serving.wait();
        GTEST_SKIP() << "no listener on [::1] at the server's port: " << silent.error().message().c_str();
    }
    grpc::channel::options o;
    o.tls.roots = crypto::x509::certificate_pool::from_pem(io::read_text(string(source_root_text()) + "/tests/net/tls_testdata/ca.pem").value());
    o.tls.handshake_timeout = 3s;
    grpc::channel ch(tls_target(l), o);
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {"beside"});
    ASSERT_TRUE(r) << r.error().message().c_str();
    EXPECT_EQ(r->name, "hello, beside");
    ch.close();
    (void)silent->close();
    srv.close();
    (void)serving.wait();
}

TEST(GrpcCalls_Tests, ServeAndShutdown) {
    grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    grpc::channel ch("http://" + l.local_endpoint().to_string());
    EXPECT_TRUE((ch.call<hello, hello>("/demo.Greeter/Hello", {})));
    srv.shutdown();
    auto end = serving.wait();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), net::errc::server_closed);
    EXPECT_FALSE((ch.call<hello, hello>("/demo.Greeter/Hello", {})));
}

TEST(GrpcCalls_Tests, HandlesAndTargets) {
    grpc::channel none;
    EXPECT_FALSE(static_cast<bool>(none));
    grpc::channel a("http://localhost:1");
    grpc::channel copy = a;
    EXPECT_TRUE(a == copy);
    EXPECT_FALSE(a == grpc::channel("http://localhost:1"));
    EXPECT_THROW(grpc::channel("localhost:1"), std::invalid_argument);
    EXPECT_THROW(grpc::channel("grpc://localhost:1"), std::invalid_argument);
    EXPECT_THROW(grpc::channel("http://localhost:1/prefix"), std::invalid_argument);
    EXPECT_NO_THROW(grpc::channel("https://localhost:1/"));
    grpc::server s;
    EXPECT_THROW((s.unary<hello, hello>("no/slash", greet)), std::invalid_argument);
    grpc::server s2 = s;
    EXPECT_TRUE(s == s2);
    grpc::context c;
    EXPECT_FALSE(static_cast<bool>(c));
    grpc::client_call<hello, hello> cc;
    EXPECT_FALSE(static_cast<bool>(cc));
}

// --- over the simulated network ------------------------------------------------

TEST(GrpcCalls_Tests, OverTheSimulatedNetworkTheTimeIsExact) {
    async::manual_clock clock;
    clock.install();
    net::simulated_network sim;
    sim.install();
    auto api = sim.add_host("api");
    sim.set_link(sim.main_host(), api, {.latency = 20ms});
    grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    async::channel<string> said(4);
    srv.unary<hello, hello>("/demo.Slow/Wait", [said](grpc::context ctx, hello h) {
        return wait_for_stop(ctx, h, said);
    });
    auto l = api.run(net::tcp::async_listen(":50051")).wait();
    ASSERT_TRUE(l);
    auto serving = async::spawn(api.run(srv.async_serve(*l)));
    grpc::channel ch("http://api:50051");
    auto t0 = clock.now();
    auto r = clock.run(ch.async_call<hello, hello>("/demo.Greeter/Hello", {"sim"}));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->name, "hello, sim");
    EXPECT_GE(duration(clock.now() - t0), duration(80ms));   // the connect's round trip, then the call's
    // a call across a partition ends at its deadline, to the nanosecond
    sim.partition(sim.main_host(), api);
    auto t1 = clock.now();
    auto cut = clock.run(ch.async_call<hello, hello>("/demo.Greeter/Hello", {}, {.timeout = 5s}));
    ASSERT_FALSE(cut);
    EXPECT_EQ(cut.error().code(), grpc::code::deadline_exceeded);
    EXPECT_EQ(duration(clock.now() - t1), duration(5s));
    sim.heal();
    srv.close();
}

// One server served on two listeners at once, each serve answering the
// calls: the HTTP server's not_found, which carries the calls, is set once
// when the server is made, never by a serve, since a registration after a
// serve began throws (DESIGN 1144; set by each serve, the second serve's
// would have thrown std::logic_error at its call)
TEST(GrpcCalls_Tests, OneServerServedTwiceAnswersOnBoth) {
    Bench b;
    b.srv.unary<hello, hello>("/demo.Greeter/Hello", greet);
    b.start();
    auto l2 = *net::tcp::listen("127.0.0.1:0");
    auto second = async::spawn(b.srv.async_serve(l2));
    auto r = b.channel().call<hello, hello>("/demo.Greeter/Hello", {"one"});
    ASSERT_TRUE(r) << why(r);
    EXPECT_EQ(r->name, "hello, one");
    auto ch2 = grpc::channel("http://" + l2.local_endpoint().to_string());
    auto r2 = ch2.call<hello, hello>("/demo.Greeter/Hello", {"two"});
    ASSERT_TRUE(r2) << why(r2);
    EXPECT_EQ(r2->name, "hello, two");
    b.srv.close();
    (void)second.wait();
}

namespace {
    // The handler waits for the message: the large one the server's reader
    // refuses by its prefix (max_receive), which ends the requests, so the
    // client has framed it and sent its first bytes before the call ends;
    // the control's one byte it takes. Then it refuses the call
    async::task<expected<void, grpc::error>> refuse_on_message(grpc::context, async::channel<hello> in, async::channel<hello>) {
        (void)co_await in.receive();
        co_return unexpected(grpc::error(grpc::code::unavailable, "refused"));
    }

    // The message sent and the requests' side left open, as a client that
    // streams on: the call ends by the server's status and its stream's
    // reset (NO_ERROR after the status, or the refusal's), never by the
    // client's end. Before the grpc server's fix of this package the
    // control hung here whenever the server had read its one message
    // before the handler returned (3 of 8 runs under load; GrpcCallEnd_Tests)
    async::task<bool> send_one(async::channel<hello> out, hello m) {
        co_return co_await out.send(m);
    }

    async::task<expected<void, grpc::error>> finish_of(grpc::client_call<hello, hello> call) {
        co_return co_await call.async_finish();
    }

    // One call: the message sent (its send may be cut short by the call's
    // end), then the call's status, the server's refusal. Each step under a
    // net of 30 s, never a measure: a step that does not end fails the call
    // by its name instead of holding the test
    async::task<std::string> ended_with_pending(grpc::channel ch, hello m) {
        auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Refuse");
        auto sent = co_await async::with_timeout(send_one(call.requests(), m), 30s);
        if (!sent) {
            co_return "the message's send did not end";
        }
        auto r = co_await async::with_timeout(finish_of(call), 30s);
        if (!r) {
            co_return "the call's status did not come";
        }
        co_return *r ? "the call did not fail" : "";
    }
}

// A call ended with a message pending (DESIGN 1412): a bidirectional call
// sends one message of 1.25 MiB to a server whose max_receive is 64 KiB,
// then waits for the call's end. The server refuses the message by its
// prefix, its first bytes (GrpcWire_Tests.TheLimitIsCheckedOnThePrefix),
// and ends the call without reading on: its HTTP/2 stream reset (§8.1). The
// message is framed into the call's request stream (RequestStream, counted
// plain memory, DESIGN 1402); the stream's window, the server's 1 MiB, takes
// a part of it, and at least the last 256 KiB wait there when the exchange
// ends. The HTTP client closes the request's body at the end of its
// exchange, and the stream gives the message back then; before the package
// it waited for the sweep, counted (the figures this test printed on the
// old code are in the package's report: it fails there). The handler waits
// for the message (refuse_on_message): one that refused the call at once
// would, since the grpc server's fix of this package, end it before the
// client framed anything (a handler's return ends the call:
// GrpcCallEnd_Tests), and the test would not reach the member; the client's
// sender then drops a request it takes after the call's end, never framing
// it (RequestStream::_read_into). Each call makes its message's encoding in
// managed memory, 1.25 MiB, and with the message left to the sweep a cycle
// came every call (60 in four runs of 16), which swept what the calls
// before had left. The collector's wake rule weighs what a cycle may take
// against what the last cycle left in use (a quarter of it and 64 pages,
// memory_counters.h), so the test holds 128 MiB of managed bytes of its own
// across the loop, and four calls a run then bring no cycle. The control: a
// message of one byte, which the server takes and its handler refuses. The
// client keeps its requests' side open (send_one): the call ends by the
// server alone, the form that reaches the member whether or not the client
// ends its side (the client's end of its side comes after the message, which
// waits for window). The message comes back a moment after the status: the
// trailers that carry the status come before the stream's reset, and the
// client's sender of the body, waiting for window, sees the reset and closes
// the body then; measured at once, a quarter of the runs under load read the
// last call's message as left to the sweep (a probe printed the count 1.3 MB
// higher at the loop's end and back 5 ms later, no collection between). So
// each call waits for the count to come back within a quarter of the message
// (the count is shared: other threads' steps of 64 KB), under the hang net,
// the wait itself a check: with the release taken out it never comes back.
// The bound: what a call leaves to the sweep beyond the control, counted and
// not, 4 096 B (tests/net/dropped_plain.h).
//
// Four calls make the window small: 16 KB the whole process frees between
// the two readings of the heap fails it. Beside a load it did, 3 of 160 runs
// of the loop in Release and 5 of 60 in the assertions build (package 1412,
// round 2), and the heap's blocks at both readings (heap(1), malloc_history)
// named what moved, none of it a call's: the Security framework's keychain
// objects and autorelease pools, freed by its own timer (19 KB); the live
// connection's counted block, 20 480 B, taken back to 10 240 B (the
// channel's connection serves every call and lives on); the zone's
// statistic itself, which fell 9 504 B while the blocks it lists rose
// 11 232 B; and in Release, whose program has no symbols, blocks of 336 and
// 624 KB the probe could not name (the counted figure unchanged). A call
// that left its message reads 1.3 MB in every window (the release taken out:
// 1 326 568 B a call). So the loop runs twice and the smaller window counts,
// as a figure that is the call's own shows in both
TEST(GrpcDroppedPlain, ACallEndedInsideAMessageGivesItBack) {
    grpc::server::options o;
    o.max_receive = size_t(64) << 10;
    Bench b(o);
    b.srv.bidi_streaming<hello, hello>("/demo.Echo/Refuse", refuse_on_message);
    auto serving = async::spawn(b.srv.async_serve(b.l));
    auto ch = b.channel();
    const hello large{string((size_t(5) << 20) / 4, 'a')};
    const hello one{string(1, 'a')};
    const vector<byte> ballast(size_t(128) << 20);   // live across the loop: the rule's base (above)
    const size_t slack = large.name.size() / 4;
    bool given_back = true;   // one wait past the net is enough to fail: the rest are not waited for
    auto call = [&](bool input) {
        const size_t before = counted_plain_bytes();
        EXPECT_EQ(async::spawn(ended_with_pending(ch, input ? large : one)).wait(), "") << (input ? "the large message" : "the control");
        if (given_back && !test_wait::eventually([&] { return counted_plain_bytes() <= before + slack; })) {
            given_back = false;
            ADD_FAILURE() << "the call's message was not given back at its exchange's end";
        }
    };
    const auto d1 = sgcl_test::dropped_plain("grpc call ended with a message pending", 4, call, 2);
    const auto d2 = sgcl_test::dropped_plain("grpc call ended with a message pending, again", 4, call, 0);
    const auto& d = d1.heap_per_connection() <= d2.heap_per_connection() ? d1 : d2;
    EXPECT_EQ(ballast.size(), size_t(128) << 20);
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "the smaller window: control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n
                                               << " calls, counted or not";
    // the server's and the channel's work ended before the next test, whose
    // figures the count of plain memory shares: the serve waited for, then
    // what its connections left swept
    ch.close();
    b.srv.close();
    (void)serving.wait();
    collector::force_collect(true);
    collector::force_collect(true);
}

// --- a handler's return ends the call ----------------------------------------
//
// A streaming handler (bidi or client streaming) that returns while its
// client's requests are still open ends the call: the status goes out and
// the server ends the request's side it no longer reads (DESIGN 1412, the
// grpc server's part). Before the fix the server's reader of the requests
// waited for the client's next message or its end before the status, so a
// client that kept its side open while it waited for the status waited
// for ever (the old code's figures are in the package's report). Each wait
// below is a net of 20 s, never a measure (RULES 7, under load)

namespace {
    // The handler's two shapes: one message taken, then the refusal; and the
    // refusal without a read, after the message has come (the server's reader
    // took it into the handler's channel and waits for the next)
    async::task<expected<void, grpc::error>> bidi_take_one(grpc::context, async::channel<hello> in, async::channel<hello>) {
        (void)co_await in.receive();
        co_return unexpected(grpc::error(grpc::code::unavailable, "taken one"));
    }

    async::task<expected<void, grpc::error>> bidi_unread(grpc::context, async::channel<hello>, async::channel<hello>) {
        co_await async::sleep(100ms);
        co_return unexpected(grpc::error(grpc::code::unavailable, "read none"));
    }

    async::task<expected<hello, grpc::error>> client_take_one(grpc::context, async::channel<hello> in) {
        (void)co_await in.receive();
        co_return unexpected(grpc::error(grpc::code::unavailable, "taken one"));
    }

    async::task<expected<hello, grpc::error>> client_unread(grpc::context, async::channel<hello>) {
        co_await async::sleep(100ms);
        co_return unexpected(grpc::error(grpc::code::unavailable, "read none"));
    }

    // One message sent, the requests' side left open, the status awaited
    // under the net: the status's text, or what did not come
    async::task<std::string> status_while_open(grpc::client_call<hello, hello> call) {
        if (!co_await call.requests().send(hello{"one"})) {
            co_return "the message's send failed";
        }
        auto r = co_await async::with_timeout(finish_of(call), 20s);
        if (!r) {
            co_return "the status did not come within the net";
        }
        if (*r) {
            co_return "OK";
        }
        co_return std::to_string(int(r->error().code())) + " " + std::string(r->error().description().as_string_view());
    }

    std::string bidi_status_while_open(grpc::channel ch, const char* path) {
        return async::spawn(status_while_open(ch.bidi_stream<hello, hello>(path))).wait();
    }

    std::string client_status_while_open(grpc::channel ch, const char* path) {
        return async::spawn(status_while_open(ch.client_stream<hello, hello>(path))).wait();
    }

    void serve_the_shapes(grpc::server& s) {
        s.bidi_streaming<hello, hello>("/demo.End/BidiTakeOne", bidi_take_one);
        s.bidi_streaming<hello, hello>("/demo.End/BidiUnread", bidi_unread);
        s.client_streaming<hello, hello>("/demo.End/ClientTakeOne", client_take_one);
        s.client_streaming<hello, hello>("/demo.End/ClientUnread", client_unread);
    }

    void expect_the_shapes(grpc::channel ch) {
        EXPECT_EQ(bidi_status_while_open(ch, "/demo.End/BidiTakeOne"), "14 taken one");
        EXPECT_EQ(bidi_status_while_open(ch, "/demo.End/BidiUnread"), "14 read none");
        EXPECT_EQ(client_status_while_open(ch, "/demo.End/ClientTakeOne"), "14 taken one");
        EXPECT_EQ(client_status_while_open(ch, "/demo.End/ClientUnread"), "14 read none");
    }
}

TEST(GrpcCallEnd_Tests, AHandlersReturnEndsTheCallOverH2c) {
    Bench b;
    serve_the_shapes(b.srv);
    b.start();
    expect_the_shapes(b.channel());
}

TEST(GrpcCallEnd_Tests, AHandlersReturnEndsTheCallOverTls) {
    net::tls::config tls;
    tls.identities = {net::tls::identity(io::read_text(string(source_root_text()) + "/tests/net/tls_testdata/ecdsa.pem").value(),
                                         sgcl::span<const sgcl::byte>(crypto::read_secret(string(source_root_text()) + "/tests/net/tls_testdata/ecdsa.key").value()))};
    tls.alpn = {string("h2")};
    grpc::server srv;
    serve_the_shapes(srv);
    net::listener l = *net::tls::listen("127.0.0.1:0", tls);
    auto serving = async::spawn(srv.async_serve(l));
    grpc::channel::options o;
    o.tls.roots = crypto::x509::certificate_pool::from_pem(io::read_text(string(source_root_text()) + "/tests/net/tls_testdata/ca.pem").value());
    grpc::channel ch(tls_target(l), o);
    expect_the_shapes(ch);
    ch.close();
    srv.close();
    (void)serving.wait();
}

namespace {
    async::task<expected<void, grpc::error>> answer_then_return(grpc::context, async::channel<hello>, async::channel<hello> out) {
        (void)co_await out.send(hello{"answered"});
        co_return expected<void, grpc::error>();
    }

    // Three messages sent, the side left open; the answer, then the status
    async::task<std::string> answered_while_open(grpc::client_call<hello, hello> call) {
        for (int i = 0; i < 3; ++i) {
            if (!co_await call.requests().send(hello{"m"})) {
                break;   // the call may have ended first: the rest is not wanted
            }
        }
        auto m = co_await async::with_timeout([](async::channel<hello> c) -> async::task<optional<hello>> {
            co_return co_await c.receive();
        }(call.responses()), 20s);
        std::string got = m && *m ? std::string((*m)->name.as_string_view()) : std::string("no answer");
        auto r = co_await async::with_timeout(finish_of(call), 20s);
        if (!r) {
            co_return got + ", the status did not come within the net";
        }
        co_return got + (*r ? ", OK" : ", " + std::string(r->error().description().as_string_view()));
    }
}

// The handler answers and returns OK without reading what came: the status
// is OK, the requests unread are dropped with the stream's request side
TEST(GrpcCallEnd_Tests, AHandlerReturningOkWithRequestsUnread) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.End/Answer", answer_then_return);
    b.start();
    auto ch = b.channel();
    EXPECT_EQ(async::spawn(answered_while_open(ch.bidi_stream<hello, hello>("/demo.End/Answer"))).wait(), "answered, OK");
}

namespace {
    async::task<expected<void, grpc::error>> take_to_the_end(grpc::context, async::channel<hello> in, async::channel<hello>) {
        while (co_await in.receive()) {
        }
        co_return unexpected(grpc::error(grpc::code::unavailable, "to the end"));
    }

    // The message, then the side ended either before the status is awaited
    // (`close_first`) or once it came
    async::task<std::string> half_close(grpc::client_call<hello, hello> call, bool close_first) {
        if (!co_await call.requests().send(hello{"one"})) {
            co_return "the message's send failed";
        }
        if (close_first) {
            call.requests().close();
        }
        auto r = co_await async::with_timeout(finish_of(call), 20s);
        if (!close_first) {
            call.requests().close();
        }
        if (!r) {
            co_return "the status did not come within the net";
        }
        co_return *r ? std::string("OK") : std::string(r->error().description().as_string_view());
    }
}

// The client ends its side at the moment the handler returns, in both
// orders and racing: the status is the handler's each time, the call ends
TEST(GrpcCallEnd_Tests, AHalfCloseAtTheSameMoment) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.End/BidiTakeOne", bidi_take_one);
    b.srv.bidi_streaming<hello, hello>("/demo.End/ToTheEnd", take_to_the_end);
    b.start();
    auto ch = b.channel();
    // the end first: the handler reads to it, then returns (the old path)
    EXPECT_EQ(async::spawn(half_close(ch.bidi_stream<hello, hello>("/demo.End/ToTheEnd"), true)).wait(), "to the end");
    // the handler's return first, the end after the status
    EXPECT_EQ(async::spawn(half_close(ch.bidi_stream<hello, hello>("/demo.End/BidiTakeOne"), false)).wait(), "taken one");
    // racing: the end sent right after the message, the handler returning
    // as the message comes
    for (int i = 0; i < 50; ++i) {
        EXPECT_EQ(async::spawn(half_close(ch.bidi_stream<hello, hello>("/demo.End/BidiTakeOne"), true)).wait(), "taken one") << "round " << i;
    }
}

namespace {
    async::task<expected<void, grpc::error>> refuse_unread(grpc::context, async::channel<hello>, async::channel<hello>) {
        co_return unexpected(grpc::error(grpc::code::unavailable, "refused"));
    }

    async::task<expected<number, grpc::error>> count_bytes(grpc::context, async::channel<blob> in) {
        int64_t total = 0;
        while (auto m = co_await in.receive()) {
            total += int64_t(m->data.size());
        }
        co_return number{total};
    }

    // Messages pushed after the call's end may have been refused: the sends
    // go on until one fails, then the status is awaited
    async::task<std::string> push_after_the_end(grpc::client_call<hello, hello> call, string big, int count) {
        int sent = 0;
        for (int i = 0; i < count; ++i) {
            if (!co_await call.requests().send(hello{big})) {
                break;
            }
            ++sent;
        }
        auto r = co_await async::with_timeout(finish_of(call), 20s);
        if (!r) {
            co_return "the status did not come within the net";
        }
        co_return *r ? std::string("OK") : std::string(r->error().description().as_string_view());
    }

    async::task<optional<int64_t>> count_on(grpc::client_call<blob, number> call, int n, size_t size) {
        for (int i = 0; i < n; ++i) {
            if (!co_await call.requests().send(blob{vector<byte>(size, byte(7))})) {
                co_return nullopt;
            }
        }
        auto r = co_await async::with_timeout([](grpc::client_call<blob, number> c) -> async::task<expected<number, grpc::error>> {
            co_return co_await c.async_response();
        }(call), 20s);
        if (!r || !*r) {
            co_return nullopt;
        }
        co_return (*r)->value;
    }
}

// What the client sends on a stream the server ended: the DATA that comes
// after the server's RST_STREAM(NO_ERROR) is dropped with its bytes given
// back to the connection's window (RFC 9113 §5.1, §6.9), and the
// connection's other streams go on. A call pushes 8 messages of 512 KiB at a
// handler that refused without reading, while another call on the same
// connection sends 8 MiB: the second needs the windows the first's dropped
// bytes took (the connection's is 1 MiB), so it ends only if those were
// given back
TEST(GrpcCallEnd_Tests, FramesAfterTheEndLeaveTheConnectionsWindowAndOtherStreams) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.End/Refuse", refuse_unread);
    b.srv.client_streaming<blob, number>("/demo.End/Count", count_bytes);
    b.start();
    auto ch = b.channel();
    const string big((size_t(512) << 10), 'b');
    auto pushing = async::spawn(push_after_the_end(ch.bidi_stream<hello, hello>("/demo.End/Refuse"), big, 8));
    auto counted = async::spawn(count_on(ch.client_stream<blob, number>("/demo.End/Count"), 16, size_t(512) << 10));
    EXPECT_EQ(pushing.wait(), "refused");
    auto n = counted.wait();
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(*n, int64_t(16) * (int64_t(512) << 10));
    // and again after it: the connection's window whole
    auto again = async::spawn(count_on(ch.client_stream<blob, number>("/demo.End/Count"), 16, size_t(512) << 10)).wait();
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(*again, int64_t(16) * (int64_t(512) << 10));
}

namespace {
    async::task<expected<void, grpc::error>> answer_much_then_refuse(grpc::context, async::channel<hello>, async::channel<hello> out) {
        const string part(size_t(256) << 10, 'r');
        for (int i = 0; i < 8; ++i) {
            if (!co_await out.send(hello{part})) {
                break;
            }
        }
        co_return unexpected(grpc::error(grpc::code::unavailable, "answered much"));
    }

    // The requests' side left open; the answers read slowly, 5 ms apart, so
    // that the server's writes wait for the stream's window between them;
    // then the status
    async::task<std::string> read_slowly_while_open(grpc::client_call<hello, hello> call) {
        if (!co_await call.requests().send(hello{"one"})) {
            co_return "the message's send failed";
        }
        size_t bytes = 0;
        int answers = 0;
        for (;;) {
            auto m = co_await async::with_timeout([](async::channel<hello> c) -> async::task<optional<hello>> {
                co_return co_await c.receive();
            }(call.responses()), 20s);
            if (!m) {
                co_return "an answer did not come within the net";
            }
            if (!*m) {
                break;
            }
            bytes += (*m)->name.size();
            ++answers;
            co_await async::sleep(5ms);
        }
        auto r = co_await async::with_timeout(finish_of(call), 20s);
        if (!r) {
            co_return "the status did not come within the net";
        }
        co_return std::to_string(answers) + " answers, " + std::to_string(bytes) + " B, " + (*r ? std::string("OK") : std::string(r->error().description().as_string_view()));
    }
}

// The handler sends 2 MiB of answers and returns while the client, its
// requests' side open, reads them slowly: the server's writes of the
// answers and then of the status wait on the stream's window (the forced
// partial writes of an HTTP/2 stream), and the status comes after the last
// answer, none lost to the request side's end (RST_STREAM NO_ERROR follows
// the whole response, RFC 9113 §8.1)
TEST(GrpcCallEnd_Tests, AnswersWaitingForWindowComeWholeBeforeTheStatus) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.End/Much", answer_much_then_refuse);
    b.start();
    auto ch = b.channel();
    EXPECT_EQ(async::spawn(read_slowly_while_open(ch.bidi_stream<hello, hello>("/demo.End/Much"))).wait(), "8 answers, 2097152 B, answered much");
}

namespace {
    struct CallSeen {
        weak_ptr<net::http::detail::RequestImpl> request;
        std::atomic<int> seen{0};
    };

    async::task<expected<void, grpc::error>> note_then_refuse(tracked_ptr<CallSeen> seen, grpc::context ctx, async::channel<hello> in) {
        seen->request = weak_ptr<net::http::detail::RequestImpl>(net::http::detail::RequestAccess::impl(ctx.request()));
        seen->seen.fetch_add(1);
        (void)co_await in.receive();
        co_return unexpected(grpc::error(grpc::code::unavailable, "noted"));
    }
}

// The client never sends again and keeps its side open: once the status
// came, nothing of the call stays (its request, held by the call and its
// reader of the requests, is collected), and the server's graceful
// shutdown, which waits for the calls in flight, ends
TEST(GrpcCallEnd_Tests, NothingOfTheCallStaysWhenTheClientNeverSendsAgain) {
    Bench b;
    tracked_ptr<CallSeen> held = make_tracked<CallSeen>();
    b.srv.bidi_streaming<hello, hello>("/demo.End/Note", [held](grpc::context ctx, async::channel<hello> in, async::channel<hello>) {
        return note_then_refuse(held, ctx, in);
    });
    auto serving = async::spawn(b.srv.async_serve(b.l));
    auto ch = b.channel();
    auto call = ch.bidi_stream<hello, hello>("/demo.End/Note");
    EXPECT_EQ(async::spawn(status_while_open(call)).wait(), "14 noted");
    EXPECT_EQ(held->seen.load(), 1);
    EXPECT_TRUE(test_wait::eventually([&] {
        collector::force_collect(true);
        return held->request.expired();
    })) << "the call's request is still held";
    auto down = async::spawn(async::with_timeout(b.srv.async_shutdown(), 20s)).wait();
    EXPECT_TRUE(down.has_value()) << "the graceful shutdown did not end within the net";
    (void)serving.wait();
    call.requests().close();
}

namespace {
    // gRPC-Web's frame of a message
    vector<byte> web_frame(const hello& m) {
        return gd::frame(encoding::protobuf::encode(m), false);
    }

    // A gRPC-Web call over HTTP/1.1 written by hand: the head, one chunk of
    // one message, and the body left open; what the server sends read to
    // its close (it closes the connection, the body not drained), under a
    // net of 20 s. The status's fields of the trailer frame, when they came
    std::string web_status_over_http1(const Bench& b, const char* path) {
        auto c = net::tcp::connect(b.l.local_endpoint().to_string());
        if (!c) {
            return "no connection";
        }
        c->set_read_deadline(sgcl::clock::now() + 20s);   // a net, not a measure
        const vector<byte> one = web_frame(hello{"one"});
        char size[32];
        std::snprintf(size, sizeof size, "%zx\r\n", one.size());
        std::string bytes = std::string("POST ") + path + " HTTP/1.1\r\nHost: grpc.test\r\n"
                            "Content-Type: application/grpc-web+proto\r\nX-Grpc-Web: 1\r\n"
                            "Transfer-Encoding: chunked\r\n\r\n" + size;
        bytes.append(reinterpret_cast<const char*>(one.data()), one.size());
        bytes += "\r\n";
        if (!c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()))) {
            return "the request's write failed";
        }
        std::string got;
        std::byte buf[4096];
        for (;;) {
            auto n = c->read(buf);
            if (!n || *n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf), *n);
        }
        (void)c->close();
        const size_t at = got.find("grpc-status:");
        if (at == std::string::npos) {
            return got.empty() ? "no response within the net" : "a response without the status";
        }
        // a field's value, its spaces after the colon left out (RFC 9110 §5.5)
        auto value = [&got](size_t from) {
            const size_t end = got.find("\r\n", from);
            const size_t first = got.find_first_not_of(' ', from);
            return first < end ? got.substr(first, end - first) : std::string();
        };
        const size_t m = got.find("grpc-message:", at);
        return value(at + 12) + " " + (m == std::string::npos ? std::string() : value(m + 13));
    }

    // A gRPC-Web call of a raw HTTP/2 client (h2c) whose request body is a
    // pipe left open after one message: the status in the response's
    // trailer frame
    std::string web_status_while_open(const string& url, bool h2c) {
        auto ends = io::pipe().value();
        net::http::client web;
        web.h2c = h2c;
        net::http::request req("POST", url);
        req.set_header("content-type", "application/grpc-web+proto");
        req.set_header("x-grpc-web", "1");
        req.set_body(io::reader(ends.read));
        net::http::detail::RequestAccess::set_duplex(req);   // the response read while the body is sent, as gRPC's channel does
        auto sending = async::spawn(web.async_send(req));
        const vector<byte> one = web_frame(hello{"one"});
        if (!ends.write.write(one)) {
            return "the message's write failed";
        }
        auto got = async::spawn([](async::task<expected<net::http::response, io::error>> s) -> async::task<std::string> {
            auto res = co_await async::with_timeout(std::move(s), 20s);
            if (!res) {
                co_return "the response did not come within the net";
            }
            if (!*res) {
                co_return "the send failed: " + std::string((*res).error().message().as_string_view());
            }
            auto body = co_await async::with_timeout((**res).async_bytes(), 20s);
            if (!body || !*body) {
                co_return "the body did not end within the net";
            }
            gd::Deframer d;
            d.feed(**body);
            for (;;) {
                auto f = d.next();
                if (!f || !*f) {
                    co_return "no trailer frame";
                }
                if ((*f)->flags & 0x80) {
                    auto t = gd::parse_web_trailer((*f)->payload);
                    co_return t ? std::string(t->get("grpc-status").as_string_view()) + " " + std::string(t->get("grpc-message").as_string_view()) : std::string("a trailer that does not parse");
                }
            }
        }(std::move(sending))).wait();
        (void)ends.write.close();
        web.close_idle_connections();
        return got;
    }
}

// gRPC-Web over HTTP/1.1 and over h2c: the status in the response's trailer
// frame reaches the client while its request body is still open; over
// HTTP/1.1 the server then closes the connection (the body unread, as for
// any handler that returns with a body it cannot drain)
TEST(GrpcCallEnd_Tests, AHandlersReturnEndsTheCallOverGrpcWeb) {
    Bench b;
    serve_the_shapes(b.srv);
    b.start();
    EXPECT_EQ(web_status_over_http1(b, "/demo.End/BidiTakeOne"), "14 taken one");
    EXPECT_EQ(web_status_over_http1(b, "/demo.End/ClientUnread"), "14 read none");
    EXPECT_EQ(web_status_while_open(b.base + "/demo.End/BidiTakeOne", true), "14 taken one");
    EXPECT_EQ(web_status_while_open(b.base + "/demo.End/ClientUnread", true), "14 read none");
}

namespace {
    // The handler outlives the deadline: it sees the stop, then waits for
    // the test's release, so it has not ended when the server writes the
    // status. Each wait under a net of 60 s
    async::task<expected<void, grpc::error>> wait_past_the_deadline(async::event released, grpc::context ctx) {
        co_await async::select(ctx.stop().on_stop([] {}), async::timeout(60s, [] {}));
        co_await async::select(released.on_set([] {}), async::timeout(60s, [] {}));
        co_return expected<void, grpc::error>();
    }

    // The handler returns at the stop, as the context's page tells a
    // handler to wait (the stop token): it wakes with the server's own
    // watcher of the deadline
    async::task<expected<void, grpc::error>> return_at_the_stop(grpc::context ctx, async::channel<hello>, async::channel<hello>) {
        co_await async::select(ctx.stop().on_stop([] {}), async::timeout(60s, [] {}));
        co_return expected<void, grpc::error>();
    }

    // One call of `path` with the server's deadline `timeout` (grpc-timeout)
    // and a client that keeps no deadline of its own, holds its side open
    // and sends nothing: the call's grpc-status, or what failed
    std::string quiet_call_status(Bench& b, const char* path, const char* timeout) {
        auto ends = io::pipe().value();
        net::http::client raw;
        raw.h2c = true;
        net::http::request req("POST", b.base + path);
        req.set_header("content-type", "application/grpc");
        req.set_header("te", "trailers");
        req.set_header("grpc-timeout", timeout);
        req.set_body(io::reader(ends.read));
        net::http::detail::RequestAccess::set_duplex(req);   // the response read while the body is sent, as gRPC's channel does
        auto res = async::spawn(async::with_timeout(raw.async_send(req), 20s)).wait();
        std::string got;
        if (!res.has_value()) {
            got = "the response did not come within the net";
        } else if (!*res) {
            got = "the request failed";
        } else {
            auto body = async::spawn(async::with_timeout((**res).async_bytes(), 20s)).wait();
            // Trailers-Only (nothing sent before the status): the status in the head
            const string head = (**res).header("grpc-status");
            got = !body.has_value() ? std::string("the response did not end within the net")
                                    : std::string((head.empty() ? (**res).trailers().get("grpc-status") : head).as_string_view());
        }
        (void)ends.write.close();
        raw.close_idle_connections();
        return got;
    }
}

// The server's own deadline (grpc-timeout) passes while the client, which
// keeps no deadline of its own, holds its side open and sends nothing: the
// status DEADLINE_EXCEEDED reaches it, the read of the requests ended by the
// server as at a handler's return. The handler is still running when the
// status goes out
TEST(GrpcCallEnd_Tests, TheServersDeadlineEndsAQuietRequestSide) {
    Bench b;
    async::event released;
    b.srv.bidi_streaming<hello, hello>("/demo.End/Wait", [released](grpc::context ctx, async::channel<hello>, async::channel<hello>) {
        return wait_past_the_deadline(released, ctx);
    });
    b.start();
    EXPECT_EQ(quiet_call_status(b, "/demo.End/Wait", "300m"), "4");
    released.set();
}

// The same with a handler that returns at the stop (OK): the call its
// deadline stopped ends with DEADLINE_EXCEEDED whatever the handler returned
// after that stop, so the status never depends on whether the handler or the
// server's watcher of the deadline writes first (package 1412, round 3:
// before it the handler won 1 of 60 runs under load and status 0 went out;
// a probe holding the watcher back 50 ms on 15099d660 made it win all 32
// calls, status 0, and none with the rule). 32 calls, the deadline 20 ms
TEST(GrpcCallEnd_Tests, TheServersDeadlineWinsOverAHandlerReturningAtTheStop) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.End/Return", return_at_the_stop);
    b.start();
    for (int i = 0; i < 32; ++i) {
        EXPECT_EQ(quiet_call_status(b, "/demo.End/Return", "20m"), "4") << "call " << i;
    }
}

// --- the status through forced partial writes --------------------------------
//
// RULES 7 "Network writes": the path that writes a streaming call's answers,
// its trailers when the handler returns and the stream's reset after them,
// with the server's send buffer at 4 KB and a client that reads slowly
// through a receive buffer of 4 KB, so that every write of the server meets
// a full buffer again and again. The trailers carry a field of 6 000 bytes,
// past both buffers, so that their own write is cut too. The status comes
// whole, after every answer, and the connection's other stream goes on

namespace {
    // The server's side of the call's connection given a send buffer of 4 KB
    void shrink_send(const grpc::context& ctx) {
        const int fd = net::detail::ConnectionAccess::impl(net::http::detail::RequestAccess::impl(ctx.request())->conn).socket_fd();
        const int bytes = 4096;
        if (fd >= 0) {
            ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof bytes);
        }
    }

    // Four answers of 64 KiB, a trailer field of 6 000 bytes, then the
    // refusal, the client's requests still open
    async::task<expected<void, grpc::error>> answer_then_trail(grpc::context ctx, async::channel<hello>, async::channel<hello> out) {
        shrink_send(ctx);
        const string part(size_t(64) << 10, 'r');
        for (int i = 0; i < 4; ++i) {
            if (!co_await out.send(hello{part})) {
                break;
            }
        }
        grpc::metadata t;
        t.add("x-tail", string(6000, 'z'));
        ctx.set_trailer(t);
        co_return unexpected(grpc::error(grpc::code::unavailable, "trailed"));
    }

    // One message sent and the requests' side left open; the answers read,
    // then the status and the trailer's long field
    async::task<std::string> trailed_while_open(grpc::client_call<hello, hello> call) {
        if (!co_await call.requests().send(hello{"one"})) {
            co_return "the message's send failed";
        }
        size_t bytes = 0;
        int answers = 0;
        for (;;) {
            auto m = co_await async::with_timeout([](async::channel<hello> c) -> async::task<optional<hello>> {
                co_return co_await c.receive();
            }(call.responses()), 20s);
            if (!m) {
                co_return "an answer did not come within the net";
            }
            if (!*m) {
                break;
            }
            bytes += (*m)->name.size();
            ++answers;
        }
        auto r = co_await async::with_timeout(finish_of(call), 20s);
        if (!r) {
            co_return "the status did not come within the net";
        }
        if (*r) {
            co_return "OK";
        }
        const auto tail = call.trailer().get("x-tail");
        co_return std::to_string(answers) + " answers, " + std::to_string(bytes) + " B, " + std::to_string(int(r->error().code())) + " "
                  + std::string(r->error().description().as_string_view()) + ", tail " + std::to_string(tail ? tail->size() : 0);
    }

    // n messages from `from` on, each echoed, under the net
    async::task<std::string> echo_n(grpc::client_call<hello, hello> call, int from, int n) {
        for (int i = from; i < from + n; ++i) {
            if (!co_await call.requests().send(hello{to_string(i)})) {
                co_return "the send of " + std::to_string(i) + " failed";
            }
            auto m = co_await async::with_timeout([](async::channel<hello> c) -> async::task<optional<hello>> {
                co_return co_await c.receive();
            }(call.responses()), 20s);
            if (!m || !*m || (*m)->name != "echo " + to_string(i)) {
                co_return "the echo of " + std::to_string(i) + " did not come";
            }
        }
        co_return std::to_string(n) + " echoed";
    }

    // gRPC-Web's body taken apart: the data frames' bytes and the trailer
    // frame's status, message and long field, as trailed_while_open gives them
    std::string web_trailed(span<const byte> body) {
        gd::Deframer d;
        d.feed(body);
        size_t bytes = 0;
        int answers = 0;
        for (;;) {
            auto f = d.next();
            if (!f || !*f) {
                return "no trailer frame after " + std::to_string(answers) + " answers";
            }
            if ((*f)->flags & 0x80) {
                auto t = gd::parse_web_trailer((*f)->payload);
                if (!t) {
                    return "a trailer that does not parse";
                }
                return std::to_string(answers) + " answers, " + std::to_string(bytes) + " B, " + std::string(t->get("grpc-status").as_string_view()) + " "
                       + std::string(t->get("grpc-message").as_string_view()) + ", tail " + std::to_string(t->get("x-tail").size());
            }
            auto m = encoding::protobuf::decode<hello>((*f)->payload);
            if (!m) {
                return "an answer that does not decode";
            }
            bytes += m->name.size();
            ++answers;
        }
    }

    // gRPC-Web over HTTP/1.1 written by hand, its receive buffer 4 KB and
    // its reads 4 KB at most with a pause of 1 ms after each: the response
    // read to the server's close, its chunked body put together
    std::string web_trailed_over_http1(const Bench& b, const char* path) {
        auto c = net::tcp::connect(b.l.local_endpoint().to_string());
        if (!c) {
            return "no connection";
        }
        const int fd = net::detail::ConnectionAccess::impl(*c).socket_fd();
        const int small = 4096;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &small, sizeof small);
        c->set_read_deadline(sgcl::clock::now() + 20s);   // a net, not a measure
        const vector<byte> one = web_frame(hello{"one"});
        char size[32];
        std::snprintf(size, sizeof size, "%zx\r\n", one.size());
        std::string bytes = std::string("POST ") + path + " HTTP/1.1\r\nHost: grpc.test\r\n"
                            "Content-Type: application/grpc-web+proto\r\nX-Grpc-Web: 1\r\n"
                            "Transfer-Encoding: chunked\r\n\r\n" + size;
        bytes.append(reinterpret_cast<const char*>(one.data()), one.size());
        bytes += "\r\n";
        if (!c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()))) {
            return "the request's write failed";
        }
        std::string got;
        std::byte buf[4096];
        bool closed = false;   // the server's close seen, not the net's deadline
        for (;;) {
            auto n = c->read(buf);
            if (!n || *n == 0) {
                closed = n.has_value();
                break;
            }
            got.append(reinterpret_cast<const char*>(buf), *n);
            std::this_thread::sleep_for(1ms);
        }
        (void)c->close();
        if (!closed) {
            return "the server did not close the connection within the net";
        }
        const size_t head_end = got.find("\r\n\r\n");
        if (head_end == std::string::npos) {
            return got.empty() ? "no response within the net" : "a response without its head's end";
        }
        std::string head = got.substr(0, head_end);
        for (char& ch : head) {
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        }
        std::string body;
        size_t at = head_end + 4;
        if (head.find("transfer-encoding: chunked") == std::string::npos) {
            body = got.substr(at);
        } else {
            for (;;) {   // RFC 9112 §7.1: a size in hex, its line, the chunk and its CRLF, to the chunk of size 0
                const size_t line = got.find("\r\n", at);
                if (line == std::string::npos) {
                    return "a chunked body cut short";
                }
                const size_t n = std::strtoul(got.substr(at, line - at).c_str(), nullptr, 16);
                if (n == 0) {
                    break;
                }
                if (line + 2 + n > got.size()) {
                    return "a chunk cut short";
                }
                body.append(got, line + 2, n);
                at = line + 2 + n + 2;
            }
        }
        return web_trailed(span<const byte>(reinterpret_cast<const byte*>(body.data()), body.size()));
    }

    // gRPC-Web over h2c, its request body a pipe left open after one
    // message, the response read whole
    std::string web_trailed_over_h2c(const string& url) {
        auto ends = io::pipe().value();
        net::http::client web;
        web.h2c = true;
        net::http::request req("POST", url);
        req.set_header("content-type", "application/grpc-web+proto");
        req.set_header("x-grpc-web", "1");
        req.set_body(io::reader(ends.read));
        net::http::detail::RequestAccess::set_duplex(req);   // the response read while the body is sent, as gRPC's channel does
        auto sending = async::spawn(web.async_send(req));
        const vector<byte> one = web_frame(hello{"one"});
        if (!ends.write.write(one)) {
            return "the message's write failed";
        }
        auto got = async::spawn([](async::task<expected<net::http::response, io::error>> s) -> async::task<std::string> {
            auto res = co_await async::with_timeout(std::move(s), 20s);
            if (!res) {
                co_return "the response did not come within the net";
            }
            if (!*res) {
                co_return "the send failed: " + std::string((*res).error().message().as_string_view());
            }
            auto body = co_await async::with_timeout((**res).async_bytes(), 20s);
            if (!body || !*body) {
                co_return "the body did not end within the net";
            }
            co_return web_trailed(span<const byte>((**body).data(), (**body).size()));
        }(std::move(sending))).wait();
        (void)ends.write.close();
        web.close_idle_connections();
        return got;
    }
}

// HTTP/2 (h2c) through a relay that reads the server's bytes slowly through
// a receive buffer of 4 KB, the server's send buffer 4 KB: the answers and
// the trailers wait on full buffers, and the stream's reset follows them.
// Another stream of the same connection (an echo) is open across the call's
// end and goes on after it
TEST(GrpcCallEnd_Tests, TheStatusComesWholeThroughForcedPartialWritesOverH2c) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.End/Trail", answer_then_trail);
    b.srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    b.start();
    sgcl_test::SlowRelay relay(b.l.local_endpoint().port(), true);
    auto ch = grpc::channel("http://127.0.0.1:" + std::to_string(relay.port()));
    auto chat = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    EXPECT_EQ(async::spawn(echo_n(chat, 0, 2)).wait(), "2 echoed");
    auto trailed = async::spawn(trailed_while_open(ch.bidi_stream<hello, hello>("/demo.End/Trail")));
    EXPECT_EQ(async::spawn(echo_n(chat, 2, 3)).wait(), "3 echoed");   // beside the answers and the trailers
    EXPECT_EQ(trailed.wait(), "4 answers, 262144 B, 14 trailed, tail 6000");
    EXPECT_EQ(async::spawn(echo_n(chat, 5, 3)).wait(), "3 echoed");   // after the reset
    chat.requests().close();
    auto end = async::spawn(async::with_timeout(finish_of(chat), 20s)).wait();
    ASSERT_TRUE(end.has_value()) << "the echo's status did not come within the net";
    EXPECT_TRUE(*end) << why(*end);
    ch.close();
}

// gRPC-Web: over HTTP/1.1 a client of its own reading slowly through a
// receive buffer of 4 KB, and over h2c through the slow relay; the server's
// send buffer 4 KB. The trailer frame comes whole after the answers, and over
// HTTP/1.1 the server then closes the connection, the body not drained. The
// handler never reads its requests, so the server's reader of them ends when
// the handler's channel closes under the message it holds, before the body
// ends; before round 1 of the package the rest of the body was then drained
// by the HTTP server from a client that keeps its side open, and the
// connection stayed until the client's net (20 s) ended it
TEST(GrpcCallEnd_Tests, TheStatusComesWholeThroughForcedPartialWritesOverGrpcWeb) {
    Bench b;
    b.srv.bidi_streaming<hello, hello>("/demo.End/Trail", answer_then_trail);
    b.start();
    EXPECT_EQ(web_trailed_over_http1(b, "/demo.End/Trail"), "4 answers, 262144 B, 14 trailed, tail 6000");
    sgcl_test::SlowRelay relay(b.l.local_endpoint().port(), true);
    EXPECT_EQ(web_trailed_over_h2c(string("http://127.0.0.1:" + std::to_string(relay.port()) + "/demo.End/Trail")), "4 answers, 262144 B, 14 trailed, tail 6000");
}
