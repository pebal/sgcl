//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::jsonrpc's limits (the audit's net-msg 1 and 12): a batch answered in
// time linear in its size, by methods that answer at once and by ones that
// wait (its answers gathered and made into one array, not an array copied
// whole at each answer), methods::options' max_batch and batch_concurrency,
// and peer::options' max_in_flight with its "Server busy" answers.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/linearity.h>
#include <tests/net/hook_throw.h>
#include <sgcl/net/http.h>
#include <sgcl/net/jsonrpc.h>

#include <atomic>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
    namespace rpc = sgcl::net::jsonrpc;
    using encoding::json;
    using namespace std::chrono_literals;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // "[1,1,…,1]": n elements, none a request, each answered Invalid Request
    std::string ones(size_t n) {
        std::string s = "[";
        for (size_t i = 0; i < n; ++i) {
            s += i ? ",1" : "1";
        }
        s += "]";
        return s;
    }

    // A batch of n calls of a method, ids 0 … n-1, params [id]
    std::string calls(const char* method, size_t n) {
        std::string s = "[";
        for (size_t i = 0; i < n; ++i) {
            s += i ? "," : "";
            s += R"({"jsonrpc":"2.0","method":")" + std::string(method) + R"(","params":[)" + std::to_string(i) + R"(],"id":)" + std::to_string(i) + "}";
        }
        s += "]";
        return s;
    }

    // Two connections of one TCP connection over the loopback
    std::pair<net::connection, net::connection> socket_pair() {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto accepted = async::spawn([](net::listener l) -> async::task<expected<net::connection, io::error>> { co_return co_await l.async_accept(); }(l));
        auto a = net::tcp::connect(l.local_endpoint().to_string()).value();
        auto b = accepted.wait().value();
        (void)l.close();
        return {a, b};
    }

    // The methods' tasks, free coroutines: their arguments live in their
    // frames, not in a closure the table may copy
    async::task<expected<json, rpc::error>> echo_later(json p) {
        co_await async::yield();
        co_return p;
    }

    // Held until `want` of them run at once (the overlap the width allows: a
    // wait on that state, not on the luck of a pause, RULES pitfall 20;
    // past the net nobody waits), then 20 ms more, so that a width not kept
    // shows as more at once
    async::task<expected<json, rpc::error>> slow(json p, std::atomic<int>* now, std::atomic<int>* most, int want, sgcl::time_point until) {
        const int n = ++*now;
        int seen = most->load();
        while (n > seen && !most->compare_exchange_weak(seen, n)) {
        }
        while (most->load() < want && sgcl::clock::now() < until) {
            co_await async::sleep_until(sgcl::clock::now() + 1ms);
        }
        co_await async::sleep_until(sgcl::clock::now() + 20ms);
        --*now;
        co_return p;
    }

    async::task<expected<json, rpc::error>> hold(async::event gate, std::atomic<int>* running, json p) {
        ++*running;
        co_await gate;
        --*running;
        co_return p;
    }

    // A call of "hold": 1 served, 0 answered busy (counted), -1 anything else
    async::task<int> call_hold(rpc::peer p, int i, std::atomic<int>* busy) {
        auto r = co_await p.async_call(sgcl::string("hold"), json::array({json(i)}));
        if (r) {
            co_return r->is_array() && (*r)[0].as_int(-1) == i ? 1 : -1;
        }
        auto e = rpc::error_of(r.error());
        if (e && e->code == -32000 && str(e->message) == "Server busy") {
            ++*busy;
            co_return 0;
        }
        co_return -1;
    }

    // The ids of a batch's answers, in their order, and whether each is a result
    std::string ids_of(const sgcl::string& answer) {
        auto a = json::parse(answer).value();
        std::string out;
        for (auto& e : a.elements()) {
            out += std::to_string(e["id"].as_int(-1)) + (e.contains(sgcl::string("result")) ? "r " : "e ");
        }
        return out;
    }
}

// [1,1,…] used to cost n²/2 element copies (an array grown by json::push_back
// is copied whole at each element): 200 000 elements took minutes. Now
// linear, by the methods that answer at once (no task) and by the batch's
// path through tasks (one method in it that waits)
TEST(JsonRpcLimits, ABatchIsAnsweredInLinearTime) {
    rpc::methods::options o;
    o.max_batch = 0;   // no limit: the time alone is looked at
    rpc::methods m(o);
    m.add_task("later", [](json p, async::stop_token) { return echo_later(p); });
    EXPECT_LINEAR([](size_t n) { return sgcl::string(ones(n)); },
                  [&m](const sgcl::string& text) { return m.handle(text); },
                  linearity::Options{.n = 1000, .max_n = size_t(1) << 20});
    EXPECT_LINEAR(
        [](size_t n) {
            std::string s = ones(n);
            s.back() = ',';
            s += R"({"jsonrpc":"2.0","method":"later","params":[1],"id":1}])";
            return sgcl::string(s);
        },
        [&m](const sgcl::string& text) { return m.handle(text); }, linearity::Options{.n = 1000, .max_n = size_t(1) << 20});
    if (HasFailure()) {
        return;   // quadratic: 200 000 would take minutes
    }
    // the time is checked by the growth above, not against the clock
    // (RULES, tests under load: the audit's bound of 1 s dropped)
    auto r = m.handle(sgcl::string(ones(200000)));
    ASSERT_TRUE(r);
    auto all = json::parse(*r);
    ASSERT_TRUE(all);
    EXPECT_EQ(all->size(), 200000u);
    EXPECT_EQ((*all)[199999]["error"]["code"].as_int(0), -32600);
}

// max_batch (1000 by default): a batch of more requests is answered by one
// Invalid Request, none of its elements run, by both paths
TEST(JsonRpcLimits, MaxBatch) {
    EXPECT_EQ(rpc::methods::options().max_batch, 1000u);
    EXPECT_EQ(rpc::methods::options().batch_concurrency, 32u);
    std::atomic<int> ran{0};
    rpc::methods m;
    m.add("one", [&ran](const json& p) -> expected<json, rpc::error> {
        ++ran;
        return p;
    });
    m.add_task("later", [](json p, async::stop_token) { return echo_later(p); });
    auto full = m.handle(sgcl::string(calls("one", 1000)));
    ASSERT_TRUE(full);
    EXPECT_EQ(value_of(json::parse(*full)).size(), 1000u);
    EXPECT_EQ(ran.load(), 1000);
    const std::string too_many = R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"Invalid Request: a batch of more than 1000 requests"}})";
    auto over = m.handle(sgcl::string(calls("one", 1001)));
    ASSERT_TRUE(over);
    EXPECT_EQ(str(*over), too_many);
    EXPECT_EQ(ran.load(), 1000);   // none of the 1001 ran
    auto over_tasks = m.handle(sgcl::string(calls("later", 1001)));
    ASSERT_TRUE(over_tasks);
    EXPECT_EQ(str(*over_tasks), too_many);
    auto over_async = m.async_handle(sgcl::string(calls("later", 1001))).wait();
    ASSERT_TRUE(over_async);
    EXPECT_EQ(str(*over_async), too_many);
    // a limit of its own, at its boundary
    rpc::methods::options o;
    o.max_batch = 2;
    rpc::methods two(o);
    two.add("one", [](const json& p) -> expected<json, rpc::error> { return p; });
    EXPECT_EQ(ids_of(value_of(two.handle(sgcl::string(calls("one", 2))))), "0r 1r ");
    EXPECT_EQ(str(value_of(two.handle(sgcl::string(calls("one", 3))))),
              R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"Invalid Request: a batch of more than 2 requests"}})");
    EXPECT_EQ(str(value_of(two.handle(sgcl::string("[]")))), R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"Invalid Request"}})");
    // a single request is no batch: no limit applies
    EXPECT_EQ(str(value_of(two.handle(sgcl::string(R"({"jsonrpc":"2.0","method":"one","params":[7],"id":7})")))), R"({"jsonrpc":"2.0","id":7,"result":[7]})");
}

// batch_concurrency: a batch's calls of methods that wait run at most that
// many at once (the oldest awaited before one more starts), their answers in
// the order of the requests; zero runs them one at a time
TEST(JsonRpcLimits, BatchConcurrency) {
    for (size_t width : {size_t(4), size_t(0), size_t(32)}) {
        std::atomic<int> now{0};
        std::atomic<int> most{0};
        rpc::methods::options o;
        o.batch_concurrency = width;
        rpc::methods m(o);
        const int want = std::min(width ? int(width) : 1, 2);
        const sgcl::time_point until = sgcl::clock::now() + test_wait::hang_net();
        m.add_task("slow", [&now, &most, want, until](json p, async::stop_token) { return slow(p, &now, &most, want, until); });
        m.add("fast", [](const json& p) -> expected<json, rpc::error> { return p; });
        std::string batch = calls("slow", 40);
        batch.back() = ',';
        batch += R"({"jsonrpc":"2.0","method":"fast","params":[40],"id":40},1])";
        auto r = m.handle(sgcl::string(batch));
        ASSERT_TRUE(r);
        std::string expect;
        for (int i = 0; i <= 40; ++i) {
            expect += std::to_string(i) + "r ";
        }
        expect += "-1e ";   // the 1: Invalid Request, id null
        EXPECT_EQ(ids_of(*r), expect);
        const int cap = width ? int(width) : 1;
        EXPECT_LE(most.load(), cap) << width;
        EXPECT_GE(most.load(), std::min(cap, 2)) << width;
        EXPECT_EQ(now.load(), 0);
    }
}

// max_in_flight: the other side's requests to methods that wait, served at
// once; past it each is answered -32000 "Server busy" at once and not
// served. The reader never waits for a place (a method that calls the other
// side back must not deadlock it), so the busy answers come while the 8
// served ones still wait
TEST(JsonRpcLimits, PeerServerBusyPastMaxInFlight) {
    EXPECT_EQ(rpc::peer::options().max_in_flight, 64u);
    auto [a, b] = socket_pair();
    async::event gate;
    std::atomic<int> running{0};
    rpc::methods m;
    m.add_task("hold", [gate, &running](json p, async::stop_token) { return hold(gate, &running, p); });
    m.add("now", [](const json& p) -> expected<json, rpc::error> { return p; });
    rpc::peer::options so;
    so.methods = m;
    so.max_in_flight = 8;
    auto server = rpc::peer::connect(b, so);
    auto client = rpc::peer::connect(a);
    std::atomic<int> busy{0};
    vector<async::task<int>> all;
    for (int i = 0; i < 100; ++i) {
        all.push_back(async::spawn(call_hold(client, i, &busy)));
    }
    EXPECT_TRUE(test_wait::eventually([&] { return busy.load() >= 92 && running.load() >= 8; }));
    EXPECT_EQ(busy.load(), 92);
    EXPECT_EQ(running.load(), 8);
    // a method that answers at once takes no place: served while all are taken
    EXPECT_EQ(client.call("now", json::array({json(5)})).value()[0].as_int(0), 5);
    gate.set();
    int served = 0, refused = 0, other = 0;
    for (auto& t : all) {
        const int r = t.wait();
        served += r == 1;
        refused += r == 0;
        other += r == -1;
    }
    EXPECT_EQ(served, 8);
    EXPECT_EQ(refused, 92);
    EXPECT_EQ(other, 0);
    // the places given back: served again
    EXPECT_EQ(client.call("hold", json::array({json(7)})).value()[0].as_int(0), 7);
    client.close();
    server.close();
}

// A batch the other side refuses whole (past its max_batch: one error object
// without an id, §6) ends the calls of the batch with that error at once, over
// a peer (the one batch awaited) and over HTTP; it used to leave a peer's
// calls to their timeout and an HTTP client with "a response that is no array"
TEST(JsonRpcLimits, ABatchRefusedWholeEndsItsCalls) {
    auto [a, b] = socket_pair();
    rpc::methods::options mo;
    mo.max_batch = 2;
    rpc::methods m(mo);
    m.add("one", [](const json& p) -> expected<json, rpc::error> { return p; });
    rpc::peer::options so;
    so.methods = m;
    auto server = rpc::peer::connect(b, so);
    auto client = rpc::peer::connect(a);
    const auto start = std::chrono::steady_clock::now();
    // the calls' timeout past the net below: the errors checked are the
    // refusal's, which a timeout would not give
    auto r = client.batch({{"one", json::array({json(1)}), false}, {"one", json::array({json(2)}), true}, {"one", json::array({json(3)}), false},
                           {"one", json::array({json(4)}), false}},
                          {std::chrono::seconds(60), {}});
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 3u);
    for (auto& one : *r) {
        ASSERT_FALSE(one);
        auto e = rpc::error_of(one.error());
        ASSERT_TRUE(e);
        EXPECT_EQ(e->code, -32600);
        EXPECT_EQ(str(e->message), "Invalid Request: a batch of more than 2 requests");
    }
    // a net (RULES, tests under load), not a measure
    EXPECT_LT(std::chrono::steady_clock::now() - start, 30s);
    auto fits = client.batch({{"one", json::array({json(1)}), false}, {"one", json::array({json(2)}), false}}).value();
    ASSERT_EQ(fits.size(), 2u);
    EXPECT_EQ(fits[1]->to_string(), "[2]");
    client.close();
    server.close();
    // over HTTP
    net::http::server srv;
    srv.route("/rpc", [m](net::http::request req, net::http::response_writer w) { return m.async_serve(req, w); });
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(srv.async_serve(l));
    struct Stop {   // the server closed however the test ends
        net::http::server& srv;
        async::task<expected<void, io::error>>& serving;
        ~Stop() {
            srv.close();
            serving.wait();
        }
    } stop{srv, serving};
    rpc::client c(sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/rpc"));
    auto h = c.batch({{"one", json(), false}, {"one", json(), false}, {"one", json(), false}});
    ASSERT_FALSE(h);
    auto he = rpc::error_of(h.error());
    ASSERT_TRUE(he);
    EXPECT_EQ(he->code, -32600);
}

// A batch that comes while every place is taken: each of its calls answered
// "Server busy", its notifications nothing; with a place free, served
TEST(JsonRpcLimits, ABatchPastMaxInFlightIsBusy) {
    auto [a, b] = socket_pair();
    async::event gate;
    std::atomic<int> running{0};
    rpc::methods m;
    m.add_task("hold", [gate, &running](json p, async::stop_token) { return hold(gate, &running, p); });
    m.add("now", [](const json& p) -> expected<json, rpc::error> { return p; });
    rpc::peer::options so;
    so.methods = m;
    so.max_in_flight = 1;
    auto server = rpc::peer::connect(b, so);
    auto client = rpc::peer::connect(a);
    std::atomic<int> busy{0};
    auto first = async::spawn(call_hold(client, 1, &busy));   // takes the one place
    EXPECT_TRUE(test_wait::eventually([&] { return running.load() >= 1; }));
    ASSERT_EQ(running.load(), 1);
    // a net (RULES, tests under load), not a measure: the busy answers come at once
    auto r = client.batch({{"now", json::array({json(1)}), false}, {"now", json::array({json(2)}), true}, {"hold", json::array({json(3)}), false}},
                          {std::chrono::seconds(30), {}});
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 2u);
    for (auto& one : *r) {
        ASSERT_FALSE(one);
        auto e = rpc::error_of(one.error());
        ASSERT_TRUE(e);
        EXPECT_EQ(e->code, -32000);
        EXPECT_EQ(str(e->message), "Server busy");
    }
    gate.set();
    EXPECT_EQ(first.wait(), 1);
    auto served = client.batch({{"now", json::array({json(1)}), false}, {"hold", json::array({json(3)}), false}}).value();
    ASSERT_EQ(served.size(), 2u);
    EXPECT_EQ(served[1]->to_string(), "[3]");
    client.close();
    server.close();
}

// --- a method of the program's that throws (DESIGN 1144, 1244) -----------------------

namespace {
    using hook_throw::kind;

    // params [0] throw a std::exception, [1] an int, anything else is echoed
    void throw_by(const json& p) {
        if (p.is_array() && p.size() == 1 && p[0].as_int(-1) == 0) {
            hook_throw::raise(kind::standard);
        }
        if (p.is_array() && p.size() == 1 && p[0].as_int(-1) == 1) {
            hook_throw::raise(kind::other);
        }
    }

    async::task<expected<json, rpc::error>> throw_later(json p) {
        co_await async::yield();
        throw_by(p);
        co_return p;
    }

    // A peer serving "boom" (a method that waits, throwing), "boom_now" (one
    // that answers at once, throwing), "boom_note" (a notification's handler,
    // throwing) and "now", with max_in_flight 1, on_error told into a log
    struct Throwing {
        tracked_ptr<hook_throw::Log> log = make_tracked<hook_throw::Log>();
        rpc::peer server;
        rpc::peer client;

        Throwing() {
            auto [a, b] = socket_pair();
            rpc::methods m;
            m.add_task("boom", [](json p, async::stop_token) { return throw_later(p); });
            m.add("boom_now", [](const json& p) -> expected<json, rpc::error> {
                throw_by(p);
                return p;
            });
            m.add("now", [](const json& p) -> expected<json, rpc::error> { return p; });
            m.add_notification("boom_note", [](const json& p) { throw_by(p); });
            rpc::peer::options so;
            so.methods = m;
            so.max_in_flight = 1;
            hook_throw::tell_into(so, log);
            server = rpc::peer::connect(b, so);
            client = rpc::peer::connect(a);
        }

        ~Throwing() {
            client.close();
            server.close();
        }
    };

    // The answer the other side's call gets: -32603 "Internal error" (JSON-RPC
    // 2.0 §5.1), with nothing of the exception's text
    void internal_error(const io::error& e) {
        auto r = rpc::error_of(e);
        ASSERT_TRUE(r) << str(e.message());
        EXPECT_EQ(r->code, -32603);
        EXPECT_EQ(str(r->message), "Internal error");
        EXPECT_EQ(str(e.message()).find(hook_throw::what_text), std::string::npos) << str(e.message());
    }

    // After the throws: on_error told `n` times, the method named, the peer
    // serving on (a call of "now" answered), on_unhandled hearing nothing
    void the_peer_went_on(Throwing& t, size_t n, const char* who) {
        EXPECT_TRUE(test_wait::eventually([&] { return t.log->size() == n; }));
        EXPECT_EQ(t.log->size(), n);
        for (size_t i = 0; i < n; ++i) {
            EXPECT_TRUE(hook_throw::told(t.log->at(i), hook_throw::kinds[i % 2])) << t.log->at(i);
            EXPECT_NE(t.log->at(i).find(who), std::string::npos) << t.log->at(i);
        }
        auto again = t.client.call(sgcl::string("now"), json::array({json(5)}));
        ASSERT_TRUE(again) << str(again.error().message());
        EXPECT_EQ((*again)[0].as_int(0), 5);
        EXPECT_EQ(hook_throw::unhandled.load(), 0);
    }
}

// A method run in a task of its own (add_task) that throws, both kinds: the
// call answered -32603, on_error told once a call, the place of
// max_in_flight (1) given back (the second throw is served, not "Server
// busy"), the peer going on. Before, the peer ended and the exception went
// on to on_unhandled (DESIGN 1144), whose default handler ends the process
// (DESIGN 1244)
TEST(JsonRpcLimits, AThrowingTaskMethodAnswersInternalError) {
    hook_throw::CountUnhandled unhandled;
    Throwing t;
    for (int i = 0; i < 2; ++i) {
        auto r = t.client.call(sgcl::string("boom"), json::array({json(i)}));
        ASSERT_FALSE(r) << i;
        internal_error(r.error());
    }
    the_peer_went_on(t, 2, "the method \"boom\" threw");
}

// A method the reader runs at once (add) that throws: the same answer, the
// reader going on
TEST(JsonRpcLimits, AThrowingPlainMethodAnswersInternalError) {
    hook_throw::CountUnhandled unhandled;
    Throwing t;
    for (int i = 0; i < 2; ++i) {
        auto r = t.client.call(sgcl::string("boom_now"), json::array({json(i)}));
        ASSERT_FALSE(r) << i;
        internal_error(r.error());
    }
    the_peer_went_on(t, 2, "the method \"boom_now\" threw");
}

// A batch with one member that throws (the other answers at once): each of
// its requests answered -32603, its place given back, on_error told once a
// batch
TEST(JsonRpcLimits, ABatchWithAThrowingMemberAnswersInternalError) {
    hook_throw::CountUnhandled unhandled;
    Throwing t;
    for (int i = 0; i < 2; ++i) {
        auto r = t.client.batch({{"now", json::array({json(7)}), false}, {"boom", json::array({json(i)}), false}});
        ASSERT_TRUE(r) << str(r.error().message());
        ASSERT_EQ(r->size(), 2u);
        for (auto& one : *r) {
            ASSERT_FALSE(one);
            internal_error(one.error());
        }
    }
    the_peer_went_on(t, 2, "a method of a batch threw");
}

// A notification's handler (add_notification) that throws: no answer (a
// notification has none), on_error told, the reader going on
TEST(JsonRpcLimits, AThrowingNotificationIsToldAlone) {
    hook_throw::CountUnhandled unhandled;
    Throwing t;
    ASSERT_TRUE(t.client.notify(sgcl::string("boom_note"), json::array({json(0)})));
    ASSERT_TRUE(t.client.notify(sgcl::string("boom_note"), json::array({json(1)})));
    the_peer_went_on(t, 2, "the method \"boom_note\" threw");
}

// A notification's throw inside a batch: the batch's request answered -32603
TEST(JsonRpcLimits, ABatchWithAThrowingNotificationAnswersInternalError) {
    hook_throw::CountUnhandled unhandled;
    Throwing t;
    for (int i = 0; i < 2; ++i) {
        auto r = t.client.batch({{"now", json::array({json(7)}), false}, {"boom_note", json::array({json(i)}), true}});
        ASSERT_TRUE(r) << str(r.error().message());
        ASSERT_EQ(r->size(), 1u);
        ASSERT_FALSE((*r)[0]);
        internal_error((*r)[0].error());
    }
    the_peer_went_on(t, 2, "a method of a batch threw");
}
