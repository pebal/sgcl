//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http: the server, spoken to in raw bytes over the loopback: the limits
// (431, 413, before the handler and while it reads), the timeouts on the
// manual clock (a head sent a byte at a time, an idle connection), the
// graceful shutdown with a request in flight and an idle connection, close
// and a request's stop, a handler that throws, the body a handler leaves
// (drained, or the connection closed), HEAD, HTTP/1.0 with and without
// keep-alive, hijack, flush and its framings, cookies, not_found.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/eventually.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/http.h>
#include <src/net/http/detail/server_state_state.h>   // server_close_test_hook
#include <sgcl/core/detail/page.h>   // Page::metadata_of: a live object's type (what_holds)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    struct Running {
        net::http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Running(net::http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        net::connection connect() const {
            return *net::tcp::connect(listener.local_endpoint());
        }
    };

    // The live objects of every type after a full cycle, by the type's
    // name ("[]" after a buffer's element type)
    std::vector<std::pair<std::string, size_t>> live_by_type() {
        std::vector<std::pair<std::string, size_t>> out;
        for (auto& st : collector::get_type_statistics()) {
            out.emplace_back(std::string(st.type->name()) + (st.buffers ? "[]" : ""), st.live_objects);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // What a failure names: the types with more live objects than in
    // `before`, the most grown first (at most 20 lines)
    std::string grown_since(const std::vector<std::pair<std::string, size_t>>& before) {
        std::vector<std::pair<size_t, std::string>> grown;
        for (auto& [name, n] : live_by_type()) {
            auto it = std::lower_bound(before.begin(), before.end(), std::pair<std::string, size_t>(name, 0));
            const size_t was = it != before.end() && it->first == name ? it->second : 0;
            if (n > was) {
                grown.emplace_back(n - was, name);
            }
        }
        std::sort(grown.rbegin(), grown.rend());
        std::string out = "\nlive since the start, by type:";
        for (size_t i = 0; i < grown.size() && i < 20; ++i) {
            out += "\n  +" + std::to_string(grown[i].first) + " " + grown[i].second;
        }
        return out + "\n";
    }

    // The chain that holds the first live object of net::http::detail's
    // type `name` (collector::explain), or that none lives
    std::string what_holds(const char* name) {
        const std::string mangled = std::to_string(std::strlen(name)) + name + "E";   // the type's name ends so
        uintptr_t found = 0;
        {
            auto [guard, objects] = collector::get_live_objects();
            for (void* o : objects) {
                auto& m = sgcl::detail::Page::metadata_of(o);
                const std::string_view n = m.type_info.name();
                if (!m.is_array && n.find("4http6detail") != std::string_view::npos && n.ends_with(mangled)) {
                    found = uintptr_t(o);
                    break;
                }
            }
        }
        if (!found) {
            return std::string("no ") + name + " lives\n";
        }
        std::ostringstream out;
        out << "a " << name << ": ";
        collector::explain(reinterpret_cast<const void*>(found), out);
        return out.str();
    }

    // Bytes sent, everything read back to the server's close
    std::string talk(const Running& r, const std::string& bytes) {
        auto c = r.connect();
        (void)c.write(sgcl::string(bytes));
        auto all = c.read_all_text();
        (void)c.close();
        return all ? text(*all) : "<" + text(all.error().message()) + ">";
    }

    // A file of `bytes`, made anew
    void s_write_file(const std::string& path, const std::string& bytes) {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
    }

    size_t count(const std::string& s, const std::string& what) {
        size_t n = 0;
        for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) {
            ++n;
        }
        return n;
    }

    void settle(async::manual_clock& clock) {
        clock.advance(0ms);
        std::this_thread::sleep_for(20ms);
        clock.advance(0ms);
    }
}

TEST(HttpServer_Tests, Limits) {
    net::http::server s;
    s.max_header_bytes = 256;
    s.max_body_bytes = 10;
    s.route("POST /quiet", [](net::http::request req, net::http::response_writer) -> async::task<> {
        (void)co_await req.async_text();   // a body too large: the handler writes nothing, the server answers
    });
    s.route("POST /loud", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto b = co_await req.async_text();
        w.write(b ? "read" : "not read: " + b.error().message());
    });
    Running r(s);
    auto big = talk(r, "GET / HTTP/1.1\r\nHost: x\r\nX: " + std::string(300, 'a') + "\r\n\r\n");
    EXPECT_EQ(big.substr(0, 45), "HTTP/1.1 431 Request Header Fields Too Large\r") << big;
    auto declared = talk(r, "POST /quiet HTTP/1.1\r\nHost: x\r\nContent-Length: 11\r\n\r\n12345678901");
    EXPECT_EQ(declared.substr(0, 31), "HTTP/1.1 413 Content Too Large\r") << declared;
    auto chunked = talk(r, "POST /quiet HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n14\r\n12345678901234567890\r\n0\r\n\r\n");
    EXPECT_EQ(chunked.substr(0, 31), "HTTP/1.1 413 Content Too Large\r") << chunked;
    EXPECT_NE(chunked.find("Connection: close"), std::string::npos);
    auto loud = talk(r, "POST /loud HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n14\r\n12345678901234567890\r\n0\r\n\r\n");
    EXPECT_EQ(loud.substr(0, 17), "HTTP/1.1 200 OK\r\n") << loud;   // the handler's answer stands
    EXPECT_NE(loud.find("not read: read body: body too large"), std::string::npos) << loud;
    auto fits = talk(r, "POST /loud HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\nConnection: close\r\n\r\n1234567890");
    EXPECT_NE(fits.find("\r\n\r\nread"), std::string::npos) << fits;
    EXPECT_EQ(talk(r, "GET / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: gzip\r\n\r\n").substr(0, 28), "HTTP/1.1 501 Not Implemented");
    EXPECT_EQ(talk(r, "GET / HTTP/2.0\r\nHost: x\r\n\r\n").substr(0, 12), "HTTP/1.1 505");
    EXPECT_EQ(talk(r, "GET / HTTP/1.1\r\nHost: x\r\nExpect: something\r\n\r\n").substr(0, 12), "HTTP/1.1 417");
}

TEST(HttpServer_Tests, TimeoutsOnTheManualClock) {
    async::manual_clock clock;
    clock.install();
    {
        net::http::server s;
        s.read_header_timeout = 10s;
        s.idle_timeout = 60s;
        s.route("/", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
        Running r(s);
        // a head that never ends: closed after read_header_timeout
        auto slow = r.connect();
        (void)slow.write(sgcl::string("GET / HTTP/1.1\r\nHost: x\r\n"));
        auto slow_end = async::spawn(slow.async_read_all_text());
        settle(clock);
        clock.advance(9s);
        settle(clock);
        EXPECT_FALSE(slow_end.done());
        (void)slow.write(sgcl::string("X-Byte: 1\r\n"));   // a byte more does not move the deadline
        settle(clock);
        clock.advance(2s);
        auto got = slow_end.wait();
        ASSERT_TRUE(got);
        EXPECT_EQ(text(*got), "");                                  // closed, nothing sent

        // a kept connection idle: closed after idle_timeout. The answer is
        // read whole before the clock moves (idle_timeout is armed with its
        // end, on the worker the advance waits for): after a sleep of 20 ms
        // alone a loaded machine could answer after the 59 s step, arm the
        // timeout from there and never close (RULES, tests under load)
        auto idle = r.connect();
        (void)idle.write(sgcl::string("GET / HTTP/1.1\r\nHost: x\r\n\r\n"));
        std::string first;
        char buf[4096];
        while (first.find("\r\n\r\nok") == std::string::npos) {
            auto n = idle.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!n || *n == 0) {
                break;
            }
            first.append(buf, *n);
        }
        auto idle_end = async::spawn(idle.async_read_all_text());
        settle(clock);
        clock.advance(59s);
        settle(clock);
        EXPECT_FALSE(idle_end.done());
        clock.advance(2s);
        auto answered = idle_end.wait();
        ASSERT_TRUE(answered);
        EXPECT_NE((first + text(*answered)).find("\r\n\r\nok"), std::string::npos);
    }
    clock.uninstall();
}

TEST(HttpServer_Tests, GracefulShutdown) {
    net::http::server s;
    tracked_ptr<async::event> go_on = make_tracked<async::event>();
    std::atomic<bool> entered{false};
    s.route("/slow", [go_on, &entered](net::http::request, net::http::response_writer w) -> async::task<> {
        entered = true;
        co_await *go_on;
        w.write("finished");
    });
    s.route("/fast", [](net::http::request, net::http::response_writer w) { w.write("fast"); });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(s.async_serve(l));
    // an idle kept connection, and one with a request in flight
    auto idle = *net::tcp::connect(l.local_endpoint());
    (void)idle.write(sgcl::string("GET /fast HTTP/1.1\r\nHost: x\r\n\r\n"));
    // the fast one answered, read whole here, and so idle: a sleep of 20 ms
    // let a loaded machine shut down before it had read the request, closed
    // then unanswered (RULES, tests under load)
    std::string fast;
    char buf[4096];
    while (fast.find("\r\n\r\nfast") == std::string::npos) {
        auto n = idle.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
        if (!n || *n == 0) {
            break;
        }
        fast.append(buf, *n);
    }
    auto idle_all = async::spawn(idle.async_read_all_text());
    auto busy = *net::tcp::connect(l.local_endpoint());
    (void)busy.write(sgcl::string("GET /slow HTTP/1.1\r\nHost: x\r\n\r\n"));
    auto busy_all = async::spawn(busy.async_read_all_text());
    while (!entered) {
        std::this_thread::sleep_for(1ms);
    }
    auto down = async::spawn(s.async_shutdown());
    auto idle_got = idle_all.wait();      // closed by the shutdown
    ASSERT_TRUE(idle_got);
    EXPECT_EQ(count(fast + text(*idle_got), "HTTP/1.1 200"), 1u);
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(down.done());         // the slow one holds it
    go_on->set();
    down.wait();
    auto busy_got = busy_all.wait();
    ASSERT_TRUE(busy_got);
    EXPECT_NE(text(*busy_got).find("Connection: close\r\n"), std::string::npos) << text(*busy_got);
    EXPECT_NE(text(*busy_got).find("finished"), std::string::npos);
    auto result = serving.wait();
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), net::errc::server_closed);
    auto again = s.serve(*net::tcp::listen("127.0.0.1:0"));
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), net::errc::server_closed);
}

TEST(HttpServer_Tests, CloseStopsTheRequests) {
    net::http::server s;
    std::atomic<bool> entered{false}, stopped{false};
    s.route("/wait", [&](net::http::request req, net::http::response_writer) -> async::task<> {
        entered = true;
        co_await req.stop().stopped();
        stopped = true;
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(s.async_serve(l));
    auto c = *net::tcp::connect(l.local_endpoint());
    (void)c.write(sgcl::string("GET /wait HTTP/1.1\r\nHost: x\r\n\r\n"));
    while (!entered) {
        std::this_thread::sleep_for(1ms);
    }
    s.close();
    EXPECT_FALSE(serving.wait());
    EXPECT_TRUE(test_wait::eventually([&] { return stopped.load(); }));   // 30 s a net, not a measure
    auto rest = c.read_all_text();
    EXPECT_TRUE(!rest || text(*rest).empty());
}

namespace {
    // AHandlerTheCloseStoppedAnswersNothing's: the test's client, read by
    // the hook on the test's own thread (close() calls it there), and what
    // came on it while close() was held
    net::connection* close_hook_client = nullptr;
    std::string close_hook_came;

    // close() held between its two steps: what comes on the client until
    // the woken handler's flush has come or the server's end. With the
    // connections closed first that is the end at once; with the stop
    // signalled first (the old order) the handler woken by it answers on a
    // connection still open, and its bytes come here (30 s at most, a net)
    void read_while_close_is_held() {
        auto& c = *close_hook_client;
        c.set_read_deadline(sgcl::clock::now() + 30s);
        tracked_ptr block = make_tracked<array<byte, 4096>>();
        while (close_hook_came.find("answered") == std::string::npos) {
            auto n = c.read(span<byte>(block->data(), block->size()));
            if (!n || !*n) {
                break;
            }
            close_hook_came.append(reinterpret_cast<const char*>(block->data()), *n);
        }
    }
}

// close() closes the connections, then signals the requests' stop: a
// handler the stop wakes finds its connection closed, and what it answers
// (here a flush, which goes at once) never reaches the client. The hook
// holds close() between the two steps, so the test does not depend on
// which thread is quicker: on the old order (the stop first) the woken
// handler's response came every time
TEST(HttpServer_Tests, AHandlerTheCloseStoppedAnswersNothing) {
    close_hook_came.clear();
    std::atomic<bool> entered{false}, ended{false};
    net::http::server s;
    s.route("/wait", [&](net::http::request req, net::http::response_writer w) -> async::task<> {
        entered = true;
        co_await req.stop().stopped();
        w.write("answered");
        (void)co_await w.async_flush();
        ended = true;
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(s.async_serve(l));
    auto c = *net::tcp::connect(l.local_endpoint());
    (void)c.write(sgcl::string("GET /wait HTTP/1.1\r\nHost: x\r\n\r\n"));
    const auto limit = sgcl::clock::now() + 30s;   // nets for a handler never entered or never ended, not measures
    while (!entered && sgcl::clock::now() < limit) {
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(entered);
    close_hook_client = &c;
    net::http::detail::server_close_test_hook.store(&read_while_close_is_held);
    s.close();
    net::http::detail::server_close_test_hook.store(nullptr);
    close_hook_client = nullptr;
    EXPECT_FALSE(serving.wait());
    while (!ended && sgcl::clock::now() < limit) {   // the handler done before the test ends (pitfall 19)
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_TRUE(ended);
    auto rest = c.read_all_text();
    EXPECT_EQ(close_hook_came + (rest ? text(*rest) : std::string()), "");
}

TEST(HttpServer_Tests, AHandlerThatThrows) {
    net::http::server s;
    std::mutex m;
    std::vector<std::string> errors;
    s.on_error = [&](const sgcl::string& e) {
        std::lock_guard g(m);
        errors.push_back(text(e));
    };
    s.route("/throw", [](net::http::request, net::http::response_writer w) {
        w.write("half");
        throw std::runtime_error("broken");
    });
    s.route("/after-flush", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.write("sent");
        (void)co_await w.async_flush();
        throw 42;
    });
    Running r(s);
    auto a = talk(r, "GET /throw HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_EQ(a.substr(0, 35), "HTTP/1.1 500 Internal Server Error\r") << a;
    EXPECT_EQ(a.find("half"), std::string::npos);
    auto b = talk(r, "GET /after-flush HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_EQ(b.substr(0, 17), "HTTP/1.1 200 OK\r\n") << b;       // the head had gone
    EXPECT_NE(b.find("sent"), std::string::npos);
    std::lock_guard g(m);
    ASSERT_EQ(errors.size(), 2u);
    EXPECT_EQ(errors[0], "a handler of GET /throw threw: broken");
    EXPECT_EQ(errors[1], "a handler of GET /after-flush threw");
}

// A handler or a middleware that throws after the head has gone (DESIGN
// 1230): the response is broken off, never framed as whole (RFC 9112 §8),
// and the connection is closed: a chunked body without its last chunk, a
// Content-Length body short of its length; what the handler wrote after its
// last flush is not sent ("rest" below would have made /sized's 11 bytes
// whole). Before, the server finished the response: the last chunk went
// and /sized's rest with it, and a client took both bodies for whole. To an
// HTTP/1.0 client the body ends with the connection, where the close is the
// end: such a peer cannot tell. The library's client fails its read of the
// body with unexpected_eof; the next request, on a new connection, is
// served; on_error hears of every throw
TEST(HttpServer_Tests, AThrowAfterTheHeadBreaksTheResponseOff) {
    net::http::server s;
    std::mutex m;
    std::vector<std::string> errors;
    s.on_error = [&](const sgcl::string& e) {
        std::lock_guard g(m);
        errors.push_back(text(e));
    };
    s.use([](net::http::request r, net::http::response_writer w, const net::http::handler& next) -> async::task<> {
        co_await next(r, w);
        if (text(r.url().path()) == "/middleware") {
            throw std::runtime_error("a middleware after the head");
        }
    });
    s.route("GET /chunked", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.write("partial");
        (void)co_await w.async_flush();
        w.write("rest");
        throw std::runtime_error("after the head");
    });
    s.route("GET /sized", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.set_header("Content-Length", "11");
        w.write("partial");
        (void)co_await w.async_flush();
        w.write("rest");
        throw std::runtime_error("after the head");
    });
    s.route("GET /middleware", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.write("partial");
        (void)co_await w.async_flush();
    });
    s.route("GET /ok", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
    Running r(s);
    auto chunked = talk(r, "GET /chunked HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_EQ(chunked.rfind("HTTP/1.1 200 OK\r\n", 0), 0u) << chunked;
    EXPECT_NE(chunked.find("Transfer-Encoding: chunked\r\n"), std::string::npos) << chunked;
    EXPECT_TRUE(chunked.ends_with("\r\n\r\n7\r\npartial\r\n")) << chunked;   // no last chunk, no rest
    auto sized = talk(r, "GET /sized HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_NE(sized.find("Content-Length: 11\r\n"), std::string::npos) << sized;
    EXPECT_TRUE(sized.ends_with("\r\n\r\npartial")) << sized;                // 7 of 11
    auto middleware = talk(r, "GET /middleware HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_TRUE(middleware.ends_with("\r\n\r\n7\r\npartial\r\n")) << middleware;
    auto old = talk(r, "GET /chunked HTTP/1.0\r\n\r\n");
    EXPECT_TRUE(old.ends_with("Connection: close\r\n\r\npartial")) << old;   // to the close: the close is the end
    net::http::client c;
    c.timeout = 30s;   // a net (RULES, tests under load), not a measure
    const std::string base = "http://127.0.0.1:" + std::to_string(r.listener.local_endpoint().port());
    for (const char* path : {"/chunked", "/sized", "/middleware"}) {
        SCOPED_TRACE(path);
        auto res = c.get(sgcl::string(base + path));
        ASSERT_TRUE(res) << text(res.error().message());
        EXPECT_EQ(res->status(), 200);
        auto body = res->text();
        ASSERT_FALSE(body) << text(*body);
        EXPECT_EQ(body.error().code(), io::errc::unexpected_eof) << text(body.error().message());
    }
    auto ok = c.get(sgcl::string(base + "/ok"));
    ASSERT_TRUE(ok) << text(ok.error().message());
    EXPECT_EQ(text(*ok->text()), "ok");
    std::lock_guard g(m);
    ASSERT_EQ(errors.size(), 7u);
    EXPECT_EQ(errors[0], "a handler of GET /chunked threw: after the head");
    EXPECT_EQ(errors[2], "a handler of GET /middleware threw: a middleware after the head");
}

// The other ends of a response the server gives up after its head (DESIGN
// 1230), each without the body's end already before that package: a file of
// the body that cannot be read after a flush (opened for writing only, its
// read fails) fails the response's last write, so no last chunk goes and the
// connection ends; a file sent whole by sendfile that shrank after
// write(file) is short of the Content-Length its head gave (1000, 10 bytes
// sent), and the connection ends after it; a body short of the
// Content-Length the handler set ends the connection after it. The client's
// read of each body fails
TEST(HttpServer_Tests, TheServersOtherEndsAfterTheHeadLackTheBodysEnd) {
    sgcl_test::TempDir dir("sgcl_http_ends");
    const std::string path = (dir.path() / "body").string();
    s_write_file(path, std::string(1000, 'f'));
    net::http::server s;
    s.on_error = [](const sgcl::string&) {};
    s.route("GET /unreadable", [path](net::http::request, net::http::response_writer w) -> async::task<> {
        w.write("partial");
        (void)co_await w.async_flush();
        auto f = io::open(sgcl::string(path), io::open_flags::write);
        if (f) {
            (void)w.write(*f);   // its read fails: the writer's first error
        }
    });
    s.route("GET /shrunk", [path](net::http::request, net::http::response_writer w) {
        auto f = io::open(sgcl::string(path));
        if (f) {
            (void)w.write(*f);   // kept for sendfile, its length taken now
            std::filesystem::resize_file(path, 10);
        }
    });
    s.route("GET /short", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.set_header("Content-Length", "100");
        w.write("partial");
        (void)co_await w.async_flush();
    });
    Running r(s);
    auto unreadable = talk(r, "GET /unreadable HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_NE(unreadable.find("Transfer-Encoding: chunked\r\n"), std::string::npos) << unreadable;
    EXPECT_TRUE(unreadable.ends_with("\r\n\r\n7\r\npartial\r\n")) << unreadable;
    auto shrunk = talk(r, "GET /shrunk HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_NE(shrunk.find("Content-Length: 1000\r\n"), std::string::npos) << shrunk;
    EXPECT_TRUE(shrunk.ends_with("\r\n\r\n" + std::string(10, 'f'))) << shrunk;
    s_write_file(path, std::string(1000, 'f'));
    auto short_body = talk(r, "GET /short HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_NE(short_body.find("Content-Length: 100\r\n"), std::string::npos) << short_body;
    EXPECT_TRUE(short_body.ends_with("\r\n\r\npartial")) << short_body;
    net::http::client c;
    c.timeout = 30s;   // a net (RULES, tests under load), not a measure
    const std::string base = "http://127.0.0.1:" + std::to_string(r.listener.local_endpoint().port());
    for (const char* at : {"/unreadable", "/shrunk", "/short"}) {
        SCOPED_TRACE(at);
        s_write_file(path, std::string(1000, 'f'));
        auto res = c.get(sgcl::string(base + at));
        ASSERT_TRUE(res) << text(res.error().message());
        auto body = res->text();
        ASSERT_FALSE(body) << text(*body);
        EXPECT_EQ(body.error().code(), io::errc::unexpected_eof) << text(body.error().message());
    }
}

TEST(HttpServer_Tests, TheBodyAHandlerLeaves) {
    net::http::server s;
    s.route("/", [](net::http::request req, net::http::response_writer w) { w.write("seen " + req.url().path()); });
    Running r(s);
    auto small = talk(r, "POST /a HTTP/1.1\r\nHost: x\r\nContent-Length: 1000\r\n\r\n" + std::string(1000, 'b') +
                                 "GET /b HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_NE(small.find("seen /a"), std::string::npos);
    EXPECT_NE(small.find("seen /b"), std::string::npos) << small;   // drained, the connection kept
    auto large = talk(r, "POST /a HTTP/1.1\r\nHost: x\r\nContent-Length: 400000\r\n\r\n" + std::string(400000, 'b') +
                                 "GET /b HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_NE(large.find("seen /a"), std::string::npos);
    EXPECT_EQ(large.find("seen /b"), std::string::npos);            // past 256 KB: closed
}

TEST(HttpServer_Tests, HeadAndHttp10) {
    net::http::server s;
    s.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("twelve bytes"); });
    s.route("GET /flush", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.write("a");
        (void)co_await w.async_flush();
        w.write("b");
    });
    s.route("GET /sized", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.set_header("Content-Length", "2");
        w.write("a");
        (void)co_await w.async_flush();
        w.write("b");
    });
    Running r(s);
    auto head = talk(r, "HEAD / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_NE(head.find("Content-Length: 12\r\n"), std::string::npos) << head;
    EXPECT_EQ(head.find("twelve"), std::string::npos);
    auto kept = talk(r, "GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\nGET / HTTP/1.0\r\n\r\n");
    EXPECT_EQ(count(kept, "twelve bytes"), 2u) << kept;
    EXPECT_NE(kept.find("Connection: keep-alive\r\n"), std::string::npos);
    auto closed = talk(r, "GET / HTTP/1.0\r\n\r\nGET / HTTP/1.0\r\n\r\n");
    EXPECT_EQ(count(closed, "twelve bytes"), 1u);
    auto chunked = talk(r, "GET /flush HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_NE(chunked.find("Transfer-Encoding: chunked\r\n"), std::string::npos) << chunked;
    EXPECT_NE(chunked.find("\r\n\r\n1\r\na\r\n1\r\nb\r\n0\r\n\r\n"), std::string::npos) << chunked;
    auto to_close = talk(r, "GET /flush HTTP/1.0\r\n\r\n");
    EXPECT_NE(to_close.find("Connection: close\r\n\r\nab"), std::string::npos) << to_close;
    auto sized = talk(r, "GET /sized HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_NE(sized.find("Content-Length: 2\r\n"), std::string::npos) << sized;
    EXPECT_NE(sized.find("\r\n\r\nab"), std::string::npos) << sized;
    EXPECT_EQ(sized.find("Transfer-Encoding"), std::string::npos);
}

TEST(HttpServer_Tests, Hijack) {
    net::http::server s;
    s.route("/raw", [](net::http::request, net::http::response_writer w) -> async::task<> {
        auto taken = w.hijack();
        if (!taken) {
            co_return;
        }
        auto [c, rest] = *taken;
        tracked_ptr block = make_tracked<array<byte, 16>>();
        slice<byte> buf(block, block->data(), 5);
        (void)co_await rest.async_read_full(buf);                            // the bytes past the head, then the connection
        (void)co_await c.async_write(sgcl::string("raw:"));
        (void)co_await c.async_write(buf);
        (void)co_await c.async_close();
    });
    Running r(s);
    auto c = r.connect();
    (void)c.write(sgcl::string("GET /raw HTTP/1.1\r\nHost: x\r\n\r\nhel"));
    std::this_thread::sleep_for(10ms);
    (void)c.write(sgcl::string("lo"));
    auto all = c.read_all_text();
    ASSERT_TRUE(all);
    EXPECT_EQ(text(*all), "raw:hello");
}

TEST(HttpServer_Tests, CookiesHeadersAndNotFound) {
    net::http::server s;
    s.route("/c", [](net::http::request req, net::http::response_writer w) {
        net::http::cookie c("session", "abc 1");
        c.path = "/";
        c.http_only = true;
        c.max_age = 3600s;
        c.same_site = "lax";
        w.add_cookie(c);
        w.set_header("X-Got", req.cookie("id") + "|" + req.cookie("none") + "|" + req.query("q"));
    });
    s.not_found([](net::http::request, net::http::response_writer w) { w.set_status(418); });
    Running r(s);
    auto a = talk(r, "GET /c?q=v HTTP/1.1\r\nHost: x\r\nCookie: a=1; id=\"42\"; b=2\r\nConnection: close\r\n\r\n");
    EXPECT_NE(a.find("Set-Cookie: session=\"abc 1\"; Path=/; Max-Age=3600; HttpOnly; SameSite=Lax\r\n"), std::string::npos) << a;
    EXPECT_NE(a.find("X-Got: 42||v\r\n"), std::string::npos) << a;
    auto b = talk(r, "GET /nowhere HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(b.substr(0, 12), "HTTP/1.1 418") << b;
}

// Fields a handler cannot send (found by the fuzzer of the fields,
// tests/net/http/fuzz/http_fields_fuzz.cpp, on the client's side): a value
// with CR or LF from a user would split the response, a NUL or a name that
// is not a token would break it. None of that head goes out: the server
// answers 500 with its own fields, on_error names the field, the
// connection ends; a flush before it gives the error back
// (std::errc::invalid_argument) and sends nothing
TEST(HttpServer_Tests, FieldsThatWouldSplitTheResponse) {
    net::http::server s;
    std::mutex m;
    std::vector<std::string> errors;
    s.on_error = [&](const sgcl::string& e) {
        std::lock_guard g(m);
        errors.push_back(text(e));
    };
    std::atomic<bool> flush_refused{false};
    s.route("/value", [](net::http::request, net::http::response_writer w) {
        w.set_header("X-Bad", "a\r\nInjected: 1");
        w.write("body");
    });
    s.route("/name", [](net::http::request, net::http::response_writer w) {
        w.add_header("Bad Name", "x");
        w.write("body");
    });
    s.route("/nul", [](net::http::request, net::http::response_writer w) {
        w.set_header("X-Nul", sgcl::string(std::string("a\0b", 3)));
        w.write("body");
    });
    s.route("/redirect", [](net::http::request, net::http::response_writer w) {
        w.redirect("/x\r\nSet-Cookie: evil=1");
    });
    s.route("/flush", [&](net::http::request, net::http::response_writer w) -> async::task<> {
        w.set_header("X-Bad", "a\nInjected: 1");
        w.write("body");
        auto f = co_await w.async_flush();
        flush_refused = !f && f.error().code() == std::errc::invalid_argument;
        auto again = co_await w.async_flush();   // the first error, kept
        flush_refused = flush_refused && !again && again.error().code() == std::errc::invalid_argument;
    });
    Running r(s);
    for (auto path : {"/value", "/name", "/nul", "/redirect", "/flush"}) {
        auto a = talk(r, std::string("GET ") + path + " HTTP/1.1\r\nHost: x\r\n\r\n");
        EXPECT_EQ(a.substr(0, 35), "HTTP/1.1 500 Internal Server Error\r") << path << ": " << a;
        EXPECT_EQ(a.find("Injected"), std::string::npos) << a;
        EXPECT_EQ(a.find("evil"), std::string::npos) << a;
        EXPECT_EQ(a.find("Bad Name"), std::string::npos) << a;
        EXPECT_EQ(a.find("body"), std::string::npos) << a;
        EXPECT_NE(a.find("Connection: close\r\n"), std::string::npos) << a;
        EXPECT_EQ(count(a, "HTTP/1.1 "), 1u) << a;
    }
    EXPECT_TRUE(flush_refused);
    std::lock_guard g(m);
    ASSERT_EQ(errors.size(), 5u);
    EXPECT_EQ(errors[0], "a handler of GET /value wrote invalid header value: X-Bad");
    EXPECT_EQ(errors[1], "a handler of GET /name wrote invalid header name: Bad Name");
    EXPECT_EQ(errors[2], "a handler of GET /nul wrote invalid header value: X-Nul");
    EXPECT_EQ(errors[3], "a handler of GET /redirect wrote invalid header value: Location");
    EXPECT_EQ(errors[4], "a handler of GET /flush wrote invalid header value: X-Bad");
}

// Requests that come a byte at a time, and in pieces of 2, 3 and 7, read the
// same: two pipelined, the first with a chunked body
TEST(HttpServer_Tests, ARequestInPieces) {
    net::http::server s;
    s.route("/", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto b = co_await req.async_text();
        w.write(req.method() + " " + req.url().path() + " [" + (b ? *b : "?") + "]\n");
    });
    Running r(s);
    const std::string bytes = "POST /a HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2;e=1\r\nde\r\n0\r\nT: v\r\n\r\n"
                              "GET /b HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    for (size_t piece : {size_t(1), size_t(2), size_t(3), size_t(7)}) {
        auto c = r.connect();
        for (size_t at = 0; at < bytes.size(); at += piece) {
            (void)c.write(sgcl::string(bytes.substr(at, piece)));
        }
        auto all = c.read_all_text();
        ASSERT_TRUE(all);
        EXPECT_NE(text(*all).find("POST /a [abcde]"), std::string::npos) << piece << text(*all);
        EXPECT_NE(text(*all).find("GET /b []"), std::string::npos) << piece;
        (void)c.close();
    }
}

// A refusal to a HEAD is the head alone (RFC 9110 §9.3.2): no body a client
// would take for the next answer; the same refusal to a GET has its body.
// Found by the fuzzer of the server's path (tests/net/http/fuzz).
TEST(HttpServer_Tests, ARefusalToAHeadHasNoBody) {
    net::http::server s;
    s.route("/", [](net::http::request, net::http::response_writer w) { w.write("x"); });
    Running r(s);
    auto head = talk(r, "HEAD /@ HTTP/1.1\r\nHost: :1\r\n\r\n");
    EXPECT_EQ(head.substr(0, 24), "HTTP/1.1 400 Bad Request") << head;
    EXPECT_EQ(head.substr(head.size() - 4), "\r\n\r\n") << head;             // nothing after the head
    EXPECT_NE(head.find("Content-Length: 16"), std::string::npos) << head;   // the body a GET would have had
    auto get = talk(r, "GET /@ HTTP/1.1\r\nHost: :1\r\n\r\n");
    EXPECT_EQ(get.substr(get.size() - 16), "400 Bad Request\n") << get;
    auto expect = talk(r, "HEAD / HTTP/1.1\r\nHost: x\r\nExpect: something\r\n\r\n");
    EXPECT_EQ(expect.substr(0, 12), "HTTP/1.1 417") << expect;
    EXPECT_EQ(expect.substr(expect.size() - 4), "\r\n\r\n") << expect;
    auto framing = talk(r, "HEAD / HTTP/1.1\r\nHost: x\r\nContent-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n");
    EXPECT_EQ(framing.substr(0, 12), "HTTP/1.1 400") << framing;
    EXPECT_EQ(framing.substr(framing.size() - 4), "\r\n\r\n") << framing;
    // each refusal says Connection: close and closes after its head (talk
    // reads to the close); the 417 comes before any body is read
    for (auto& answer : {head, expect, framing}) {
        EXPECT_NE(answer.find("Connection: close\r\n"), std::string::npos) << answer;
    }
    auto early = talk(r, "HEAD / HTTP/1.1\r\nHost: x\r\nExpect: nothing\r\nContent-Length: 5\r\n\r\n");
    EXPECT_EQ(early.substr(0, 12), "HTTP/1.1 417") << early;
    EXPECT_EQ(early.substr(early.size() - 4), "\r\n\r\n") << early;
}

// The url of a request the head routed without it (url.h:
// origin_form_path): made on the first url() or query(), the same as the
// full parse at the head gives, by whichever of two tasks asks first; the
// method, the target and the path values as before. A host the fast path
// refuses goes through the full parse at the head: one it cannot take is
// answered 400 as ever
TEST(HttpServer_Tests, TheUrlMadeWhenTheHandlerAsks) {
    net::http::server s;
    s.route("GET /items/{id}", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto a = async::spawn([](net::http::request r) -> async::task<std::string> { co_return std::string(r.url().to_string().as_string_view()); }(req));
        auto b = async::spawn([](net::http::request r) -> async::task<std::string> { co_return std::string(r.url().to_string().as_string_view()); }(req));
        std::string ha = co_await a, hb = co_await b;
        w.write(sgcl::string(req.method() + " " + req.path_value("id") + " " + req.query("sort") + " " + (ha == hb ? ha : std::string("different: " + ha + " / " + hb))));
    });
    Running r(s);
    auto plain = talk(r, "GET /items/42?sort=asc HTTP/1.1\r\nHost: example.com:8080\r\nConnection: close\r\n\r\n");
    EXPECT_NE(plain.find("\r\n\r\nGET 42 asc http://example.com:8080/items/42?sort=asc"), std::string::npos) << plain;
    auto refused = talk(r, "GET /items/7?sort=d HTTP/1.1\r\nHost: EXAMPLE.com\r\nConnection: close\r\n\r\n");   // upper case: taken by the fast path, the url lower-cased by the parse
    EXPECT_NE(refused.find("\r\n\r\nGET 7 d http://example.com/items/7?sort=d"), std::string::npos) << refused;
    auto encoded = talk(r, "GET /items/%34%32?sort=x HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n");   // '%': the full parse at the head
    EXPECT_NE(encoded.find("\r\n\r\nGET "), std::string::npos) << encoded;
    auto bad = talk(r, "GET / HTTP/1.1\r\nHost: a.0x\r\n\r\n");   // a host the parse refuses: 400, as before
    EXPECT_EQ(bad.substr(0, 12), "HTTP/1.1 400") << bad;
}

// A thousand requests from eight clients, every connection closed: then
// nothing of them is left. While the server runs: no connection's state
// and no more frame buffers than before the requests (the frames that
// served them gone). Once it is closed and the workers stopped: no request
// and no writer either. Those two are checked only then, as the other
// tests of the workers do (scheduler::stop): an idle worker clears the
// dead part of its stack only so far (SGCL_WORKER_STACK_CLEAR, 4 KB), and a
// word of a handler's deeper call chain may name the last request it
// served until the worker runs that deep again (one request or writer in
// about one run in ten of the suite; none with 64 KB cleared). Failed
// while the scheduler's rings kept the words of the slots taken: frames
// by the thousand stayed alive, and the requests they named by the
// hundred, the rings kept across the stop as well
TEST(HttpServer_Tests, NothingOfAThousandClosedRequestsStaysAlive) {
    net::http::server s;
    s.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.write("hello\n");
    });
    std::optional<Running> running(std::in_place, s);
    Running& r = *running;
    auto frames = [] {
        size_t n = 0;
        for (auto& st : collector::get_type_statistics()) {
            if (*st.type == typeid(sgcl::detail::FrameWord[])) {
                n += st.live_objects;
            }
        }
        return n;
    };
    const std::string request = "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    (void)talk(r, request);   // the server's own frames made
    std::this_thread::sleep_for(50ms);
    collector::clear_stack();
    const size_t before = frames();
    const auto at_start = live_by_type();   // what a failure names the growth against
    std::atomic<int> answered = {0};
    std::vector<std::thread> clients;
    for (int c = 0; c < 8; ++c) {
        clients.emplace_back([&] {
            for (int i = 0; i < 125; ++i) {
                answered += talk(r, request).find("\r\n\r\nhello\n") != std::string::npos;
            }
        });
    }
    for (auto& c : clients) {
        c.join();
    }
    EXPECT_EQ(answered.load(), 1000);
    // the server's ends close as the clients' did, each when its worker
    // reads the end of the stream: on a loaded machine that comes later
    // (seen: 3 connections still open after 1 s at a load of 15), so the
    // test waits for the condition; the deadline is only a net for a
    // connection that never ends
    size_t conns = 0, now = 0;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    do {
        std::this_thread::sleep_for(20ms);
        collector::clear_stack();
        conns = live_objects_named("ServerConn");
        now = frames();
    } while ((conns || now > before) && std::chrono::steady_clock::now() < deadline);
    EXPECT_EQ(conns, 0u) << grown_since(at_start) << what_holds("ServerConn");
    EXPECT_LE(now, before) << grown_since(at_start);
    running.reset();   // the server closed
    size_t requests = 0, writers = 0;
    for (int i = 0; i < 3; ++i) {
        sgcl::async::scheduler::stop();   // the workers' dead stacks gone with them
        collector::clear_stack();
        requests = live_objects_named("RequestImpl");
        writers = live_objects_named("WriterImpl");
        if (!requests && !writers) {
            break;
        }
    }
    EXPECT_EQ(requests, 0u) << grown_since(at_start) << what_holds("RequestImpl");
    EXPECT_EQ(writers, 0u) << grown_since(at_start) << what_holds("WriterImpl");
}

// DESIGN 408: the head at max_header_bytes exactly (the request line long,
// or one field long) is served, one byte more is 431; a limit of zero is
// taken as 1, so every head is past it
TEST(HttpServer_Tests, TheHeadAtItsLimit) {
    net::http::server s;
    s.max_header_bytes = 256;
    s.route("/", [](net::http::request req, net::http::response_writer w) { w.write(sgcl::string(std::to_string(req.url().path().size()))); });
    Running r(s);
    const std::string tail = " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    auto line = [&](size_t head) { return "GET /" + std::string(head - 5 - tail.size(), 'a') + tail; };
    ASSERT_EQ(line(256).size(), 256u);
    auto at = talk(r, line(256));
    EXPECT_EQ(at.substr(0, 17), "HTTP/1.1 200 OK\r\n") << at;
    EXPECT_NE(at.find("\r\n\r\n" + std::to_string(256 - 4 - tail.size())), std::string::npos) << at;
    EXPECT_EQ(talk(r, line(257)).substr(0, 12), "HTTP/1.1 431");
    const std::string start = "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\nX: ";
    auto field = [&](size_t head) { return start + std::string(head - start.size() - 4, 'v') + "\r\n\r\n"; };
    ASSERT_EQ(field(256).size(), 256u);
    EXPECT_EQ(talk(r, field(256)).substr(0, 17), "HTTP/1.1 200 OK\r\n");
    EXPECT_EQ(talk(r, field(257)).substr(0, 12), "HTTP/1.1 431");
    // empty lines before a request line count toward the limit, not the head
    EXPECT_EQ(talk(r, std::string(100, '\n') + field(256)).substr(0, 17), "HTTP/1.1 200 OK\r\n");
    EXPECT_EQ(talk(r, std::string(257, '\n')).substr(0, 12), "HTTP/1.1 431");
    net::http::server none;
    none.max_header_bytes = 0;
    none.route("/", [](net::http::request, net::http::response_writer w) { w.write("x"); });
    Running z(none);
    EXPECT_EQ(talk(z, "GET / HTTP/1.1\r\nHost: x\r\n\r\n").substr(0, 12), "HTTP/1.1 431");
}

// DESIGN 408: empty bodies on the server's side: a Content-Length of 0,
// chunked with no chunk (with and without a trailer), none at all, each
// read whole and as a stream, and the next request on the same connection
TEST(HttpServer_Tests, EmptyBodies) {
    net::http::server s;
    s.route("POST /", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto cl = req.content_length();
        auto t = co_await req.async_text();
        tracked_ptr block = make_tracked<array<byte, 8>>();
        auto n = co_await req.body().async_read(slice<byte>(block, block->data(), 8));
        w.write(sgcl::string((cl ? std::to_string(*cl) : std::string("none")) + "|" + (t ? std::string(t->as_string_view()) : "err") + "|"
                             + (n ? std::to_string(*n) : "err") + "|" + std::to_string(req.trailers().size())));
    });
    s.route("GET /", [](net::http::request, net::http::response_writer) {});   // nothing written: 200, Content-Length: 0
    Running r(s);
    auto all = talk(r, "POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n"
                       "POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"
                       "POST / HTTP/1.1\r\nHost: x\r\n\r\n"
                       "POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nT: 1\r\n\r\n"
                       "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(count(all, "HTTP/1.1 200 OK\r\n"), 5u) << all;
    EXPECT_NE(all.find("\r\n\r\n0||0|0HTTP/1.1"), std::string::npos) << all;
    EXPECT_NE(all.find("\r\n\r\nnone||0|0HTTP/1.1"), std::string::npos) << all;
    EXPECT_NE(all.find("\r\n\r\nnone||0|1HTTP/1.1"), std::string::npos) << all;   // the trailer of zero chunks
    EXPECT_NE(all.find("Content-Length: 0\r\n"), std::string::npos) << all;
    EXPECT_EQ(all.substr(all.size() - 4), "\r\n\r\n") << all;                   // the GET's: a head and no body
}

// DESIGN 408: the writer at its ends: the status's range, a redirect's,
// nothing written (whole and flushed), an empty file, a file at its end,
// a file that cannot be read, an error after a flush, a second hijack
TEST(HttpServer_Tests, TheWritersBoundaries) {
    static std::atomic<int> refused{0};
    static std::atomic<int> files{0};
    refused = 0;                                                // each --gtest_repeat iteration counts its own (pitfall 19)
    files = 0;
    auto dir = sgcl_test::temp_root() / ("sgcl_http_writer_" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    { std::ofstream(dir / "empty"); }
    { std::ofstream(dir / "three") << "abc"; }
    const std::string root = dir.string();
    net::http::server s;
    s.on_error = [](const sgcl::string&) {};
    s.route("/status", [](net::http::request, net::http::response_writer w) {
        for (int code : {199, 1000, -1, 0}) {
            try {
                w.set_status(code);
            } catch (const std::invalid_argument&) {
                ++refused;
            }
        }
        for (int code : {299, 400, 200}) {
            try {
                w.redirect("/r", code);
            } catch (const std::invalid_argument&) {
                ++refused;
            }
        }
        w.redirect("/r", 399);
        w.set_status(999);
        (void)w.write("");
        (void)w.write(span<const byte>());
    });
    s.route("/flushed", [](net::http::request, net::http::response_writer w) -> async::task<> {
        (void)co_await w.async_flush();                         // nothing written: the head alone
        w.set_status(500);                                      // after the head: ignored
        w.set_header("X-After", "1");
        w.error(404, "added");                                  // after the head: the line added
        auto h = w.hijack();
        w.write(h ? "hijacked" : "|not hijacked");
    });
    // DESIGN 648: write(file) gives the bytes it took from the file (none
    // from an empty one or one at its end), the read's error for a file
    // that cannot be read
    s.route("/empty", [root](net::http::request, net::http::response_writer w) {
        auto n = w.write(*io::open(sgcl::string(root + "/empty")));
        files += n && *n == 0;
    });
    s.route("/at-end", [root](net::http::request, net::http::response_writer w) {
        auto f = *io::open(sgcl::string(root + "/three"));
        (void)io::read_all(f);
        auto n = w.write(f);
        files += n && *n == 0;
    });
    s.route("/whole", [root](net::http::request, net::http::response_writer w) {
        auto n = w.write(*io::open(sgcl::string(root + "/three")));
        files += n && *n == 3;
    });
    s.route("/dir", [root](net::http::request, net::http::response_writer w) {
        auto f = io::open(sgcl::string(root));
        if (f) {
            auto n = w.write(*f);
            files += !n;
            if (!n) {
                // FIX 1 (DESIGN 648): the writer keeps that first error; a write
                // and an io::copy after it return it and take nothing
                auto after = w.write("x");
                files += !after && after.error().code() == n.error().code();
                auto copied = w.copy_from(io::buffer(sgcl::string("y")));   // io::copy over the handle, by the provider (an lvalue response_writer is no value)
                files += !copied && copied.error().code() == n.error().code();
            }
        } else {
            (void)w.write("not opened");
        }
    });
    s.route("/hijack", [](net::http::request, net::http::response_writer w) -> async::task<> {
        auto first = w.hijack();
        auto second = w.hijack();
        if (first && !second && second.error().code() == io::errc::closed) {
            auto [c, rest] = *first;
            (void)co_await c.async_write(sgcl::string("once"));
            (void)co_await c.async_close();
        }
    });
    Running r(s);
    auto status = talk(r, "GET /status HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(refused.load(), 7);
    EXPECT_EQ(status.substr(0, 13), "HTTP/1.1 999 ") << status;
    EXPECT_NE(status.find("Location: /r\r\n"), std::string::npos) << status;
    EXPECT_NE(status.find("Content-Length: 0\r\n"), std::string::npos) << status;
    auto flushed = talk(r, "GET /flushed HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(flushed.substr(0, 17), "HTTP/1.1 200 OK\r\n") << flushed;
    EXPECT_EQ(flushed.find("X-After"), std::string::npos) << flushed;
    EXPECT_NE(flushed.find("Transfer-Encoding: chunked\r\n"), std::string::npos) << flushed;
    EXPECT_NE(flushed.find("\r\n\r\n13\r\nadded\n|not hijacked\r\n0\r\n\r\n"), std::string::npos) << flushed;
    auto empty = talk(r, "GET /empty HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_NE(empty.find("Content-Length: 0\r\n"), std::string::npos) << empty;
    EXPECT_EQ(empty.substr(empty.size() - 4), "\r\n\r\n") << empty;
    auto at_end = talk(r, "GET /at-end HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_NE(at_end.find("Content-Length: 0\r\n"), std::string::npos) << at_end;
    auto whole = talk(r, "GET /whole HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(whole.substr(whole.size() - 7), "\r\n\r\nabc") << whole;
    auto unread = talk(r, "GET /dir HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(unread.substr(0, 12), "HTTP/1.1 500") << unread;   // the page: a read that failed, 500 when nothing was sent
    EXPECT_EQ(talk(r, "GET /hijack HTTP/1.1\r\nHost: x\r\n\r\n"), "once");
    EXPECT_EQ(files.load(), 6);
    std::filesystem::remove_all(dir);
}

// FIX 1 (DESIGN 648): a flush that failed (the peer gone) is the writer's
// first error: every later write, and an io::copy into it, returns that error
// and takes nothing (RULES §4: a writer keeps its first error)
TEST(HttpServer_Tests, AWriteAfterAFailedFlushReturnsItsError) {
    async::event gone, done;
    static std::atomic<int> attempts{0}, kept{0};
    attempts = 0;
    kept = 0;
    net::http::server s;
    s.on_error = [](const sgcl::string&) {};
    s.route("/gone", [gone, done](net::http::request, net::http::response_writer w) -> async::task<> {
        co_await gone;
        tracked_ptr block = make_tracked<array<byte, 32768>>();
        expected<void, io::error> flushed;
        // the peer has closed: a send fails once the reset comes back; within
        // 512 flushes of 32 KB (16 MB) it has, on any system
        for (int i = 0; i < 512 && flushed; ++i) {
            ++attempts;
            (void)w.write(span<const byte>(block->data(), block->size()));
            flushed = co_await w.async_flush();
        }
        if (!flushed) {
            auto after = w.write("x");
            int k = !after && after.error().code() == flushed.error().code();
            auto bytes = w.write(span<const byte>(block->data(), 10));
            k += !bytes && bytes.error().code() == flushed.error().code();
            auto copied = w.copy_from(io::buffer(sgcl::string("copied")));   // io::copy over the handle, by the provider (an lvalue response_writer is no value)
            k += !copied && copied.error().code() == flushed.error().code();
            kept = k;
        }
        done.set();
    });
    Running r(s);
    auto c = r.connect();
    (void)c.write(sgcl::string("GET /gone HTTP/1.1\r\nHost: x\r\n\r\n"));
    (void)c.close();
    gone.set();
    done.wait();
    EXPECT_GE(attempts.load(), 1);
    EXPECT_EQ(kept.load(), 3);
}

// DESIGN 648: the writer is a writer of io (io::mixin::writer): each write
// gives the bytes it took into the body, an empty one 0; io::write, io::copy
// and copy_from write into the body as the handler's own writes do
TEST(HttpServer_Tests, TheWriterIsAWriterOfIo) {
    static std::atomic<int> checked{0};
    checked = 0;
    net::http::server s;
    s.route("/io", [](net::http::request, net::http::response_writer w) {
        int ok = 0;
        auto a = w.write("ab");
        ok += a && *a == 2;
        auto e = w.write("");
        ok += e && *e == 0;
        auto z = w.write(span<const byte>());
        ok += z && *z == 0;
        auto t = w.write(sgcl::string("c"));
        ok += t && *t == 1;
        auto i = io::write(w, sgcl::string("d"));
        ok += i && *i == 1;
        auto c = w.copy_from(io::buffer(sgcl::string("ef")));   // io::copy over the handle, by the provider
        ok += c && *c == 2;
        auto f = w.copy_from(io::buffer(sgcl::string("g")));
        ok += f && *f == 1;
        const net::http::response_writer& held = w;               // a handle: a const one writes too
        auto h = held.write("h");
        ok += h && *h == 1;
        checked = ok;
    });
    Running r(s);
    auto got = talk(r, "GET /io HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(checked.load(), 8);
    EXPECT_NE(got.find("Content-Length: 8\r\n"), std::string::npos) << got;
    EXPECT_EQ(got.substr(got.size() - 12), "\r\n\r\nabcdefgh") << got;
}

// DESIGN 408: a writer kept past the end of its response (a task the
// handler started holds it): its writes go nowhere, a flush is
// io::errc::closed, and nothing of it reaches the connection, which has
// gone on to the next request
TEST(HttpServer_Tests, AWriterUsedAfterTheResponseEnded) {
    async::event go, done;
    static std::atomic<int> flushed{-1}, hijacked{-1}, status{0};
    static std::atomic<bool> sent{false};
    static std::atomic<bool> refused_late{false};
    refused_late = false;
    net::http::server s;
    s.route("/first", [go, done](net::http::request, net::http::response_writer w) {
        w.write("first");
        async::go([](net::http::response_writer w, async::event go, async::event done) -> async::task<> {
            co_await go;
            w.set_status(500);
            w.set_header("X-Late", "1");
            auto late = w.write("late");                        // DESIGN 648: the write says it took nothing
            auto late_text = w.write(sgcl::string("late"));
            refused_late = !late && late.error().code() == io::errc::closed && !late_text && late_text.error().code() == io::errc::closed;
            w.error(503, "late");
            auto f = co_await w.async_flush();
            flushed = f ? 0 : int(f.error().code() == io::errc::closed);
            hijacked = w.hijack() ? 0 : 1;
            sent = w.header_sent();
            status = w.status();
            done.set();
        }(w, go, done));
    });
    s.route("/second", [](net::http::request, net::http::response_writer w) { w.write("second"); });
    Running r(s);
    auto c = r.connect();
    (void)c.write(sgcl::string("GET /first HTTP/1.1\r\nHost: x\r\n\r\n"));
    std::string got;
    tracked_ptr block = make_tracked<array<byte, 4096>>();
    while (got.find("\r\n\r\nfirst") == std::string::npos) {
        auto n = c.read(span<byte>(block->data(), block->size()));
        ASSERT_TRUE(n && *n);
        got.append(reinterpret_cast<const char*>(block->data()), *n);
    }
    go.set();
    done.wait();
    EXPECT_EQ(flushed.load(), 1);
    EXPECT_TRUE(refused_late.load());
    EXPECT_EQ(hijacked.load(), 1);
    EXPECT_TRUE(sent.load());
    EXPECT_EQ(status.load(), 200);                              // the status that was sent
    (void)c.write(sgcl::string("GET /second HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
    auto rest = c.read_all_text();
    ASSERT_TRUE(rest);
    auto second = text(*rest);
    EXPECT_EQ(second.substr(0, 17), "HTTP/1.1 200 OK\r\n") << second;
    EXPECT_EQ(second.find("late"), std::string::npos) << second;
    EXPECT_EQ(second.substr(second.size() - 10), "\r\n\r\nsecond") << second;
}

// DESIGN 408: a server moved from is the same server: the routes shared,
// the settings kept, on_error among them; into itself the same. Closed
// before it serves, and closed or shut down twice, it says server_closed
TEST(HttpServer_Tests, AMovedFromServerIsTheSameServer) {
    static std::atomic<int> told{0};
    told = 0;                                                   // each --gtest_repeat iteration counts its own (pitfall 19)
    net::http::server s;
    s.on_error = [](const sgcl::string&) { ++told; };
    s.max_body_bytes = 5;
    s.route("/throw", [](net::http::request, net::http::response_writer) { throw std::runtime_error("boom"); });
    net::http::server to(std::move(s));
    to.route("/late", [](net::http::request, net::http::response_writer w) { w.write("late"); });
    auto& self = s;
    s = self;
    {
        Running r(s);
        EXPECT_EQ(talk(r, "GET /throw HTTP/1.1\r\nHost: x\r\n\r\n").substr(0, 12), "HTTP/1.1 500");
        EXPECT_EQ(told.load(), 1);                                  // its own on_error, kept
        EXPECT_EQ(talk(r, "POST /late HTTP/1.1\r\nHost: x\r\nContent-Length: 6\r\n\r\n123456").substr(0, 12), "HTTP/1.1 413");
        auto late = talk(r, "GET /late HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
        EXPECT_EQ(late.substr(late.size() - 4), "late") << late;   // a route added through the other copy
    }
    // closed (by Running), then served again, closed and shut down again
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto again = s.serve(l);
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), net::errc::server_closed);
    s.close();
    s.shutdown();
    net::http::server fresh;
    fresh.shutdown();                                               // never served: at once
    auto after = fresh.serve(*net::tcp::listen("127.0.0.1:0"));
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), net::errc::server_closed);
    net::http::server bad;
    auto nowhere = bad.serve("not an address");
    EXPECT_FALSE(nowhere);
}

// DESIGN 408: a received request's readers at their ends: cookies (an
// empty name, the first of two, one without '=', a bad value passed over,
// two Cookie fields), the query (an empty name, an empty value, none), a
// path value that is not the route's, the URL of the absolute form
TEST(HttpServer_Tests, TheRequestsReadersAtTheirEnds) {
    net::http::server s;
    s.route("/r/{id}", [](net::http::request req, net::http::response_writer w) {
        std::string out;
        for (const char* name : {"", "a", "b", "c", "d", "e"}) {
            out += "[" + std::string(req.cookie(name).as_string_view()) + "]";
        }
        out += "|" + std::string(req.query("").as_string_view()) + "|" + std::string(req.query("q").as_string_view()) + "|"
               + std::string(req.query("none").as_string_view()) + "|" + std::string(req.path_value("id").as_string_view()) + "|"
               + std::string(req.path_value("other").as_string_view()) + "|" + std::string(req.url().to_string().as_string_view());
        w.write(sgcl::string(out));
    });
    Running r(s);
    auto a = talk(r, "GET /r/7?=x&q= HTTP/1.1\r\nHost: h\r\n"
                     "Cookie: =z; a=1; a=2; b; c=\"x; c=ok\r\nCookie: d=\"q\"; e=v v,w\r\nConnection: close\r\n\r\n");
    EXPECT_NE(a.find("\r\n\r\n[][1][][ok][q][v v,w]|x|||7||http://h/r/7?=x&q="), std::string::npos) << a;
    auto absolute = talk(r, "GET http://other:8080/r/8 HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n");
    EXPECT_NE(absolute.find("|8||http://other:8080/r/8"), std::string::npos) << absolute;
}

namespace {
    // Bytes sent, what comes back until the server's close or the deadline
    // (a server that waits for more is a timeout, shown as "<...>" at the
    // end); 30 s where the server closes, a net (RULES, tests under
    // load), not a measure
    std::string talk_within(const Running& r, const std::string& bytes, std::chrono::milliseconds within) {
        auto c = r.connect();
        (void)c.write(sgcl::string(bytes));
        c.set_read_deadline(sgcl::clock::now() + within);
        std::string got;
        char buf[4096];
        for (;;) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!n) {
                got += "<" + text(n.error().message()) + ">";
                break;
            }
            if (*n == 0) {
                break;
            }
            got.append(buf, *n);
        }
        (void)c.close();
        return got;
    }

    std::string body_of(const std::string& response) {
        auto at = response.find("\r\n\r\n");
        return at == std::string::npos ? std::string() : response.substr(at + 4);
    }
}

// RFC 9110 §10.1.1: a request with Expect: 100-continue answered before its
// body was read (a 403 for an upload refused): no 100 Continue after the
// final response (the client would take it for the answer to its next
// request), and the connection ends with the response, its body never
// waited for (the client may or may not send it)
TEST(HttpServer_Tests, NoContinueAfterTheFinalResponse) {
    net::http::server s;
    s.route("POST /upload", [](net::http::request, net::http::response_writer w) {
        w.set_status(403);
        w.write("refused");
    });
    Running r(s);
    auto got = talk_within(r, "POST /upload HTTP/1.1\r\nHost: x\r\nExpect: 100-continue\r\nContent-Length: 5\r\n\r\n", 30000ms);
    EXPECT_EQ(got.rfind("HTTP/1.1 403", 0), 0u) << got;
    EXPECT_EQ(got.find("100 Continue"), std::string::npos) << got;
    EXPECT_NE(got.find("Connection: close\r\n"), std::string::npos) << got;
    EXPECT_EQ(body_of(got), "refused");   // and the server's close, not the deadline
}

// RFC 9112 §3.2.2: an absolute-form target's authority is the request's
// host, the Host field ignored: the routes see the same host as url()
TEST(HttpServer_Tests, AnAbsoluteFormTargetIsRoutedByItsAuthority) {
    net::http::server s;
    s.route("GET a.test/", [](net::http::request r, net::http::response_writer w) { w.write("a " + r.url().host()); });
    s.route("GET /", [](net::http::request r, net::http::response_writer w) { w.write("default " + r.url().host()); });
    Running r(s);
    EXPECT_EQ(body_of(talk(r, "GET http://b.test/ HTTP/1.1\r\nHost: a.test\r\nConnection: close\r\n\r\n")), "default b.test");
    EXPECT_EQ(body_of(talk(r, "GET http://a.test/ HTTP/1.1\r\nHost: b.test\r\nConnection: close\r\n\r\n")), "a a.test");
    EXPECT_EQ(body_of(talk(r, "GET / HTTP/1.1\r\nHost: a.test\r\nConnection: close\r\n\r\n")), "a a.test");
}

// RFC 9110 §10.1.1: Expect: 100-continue in an HTTP/1.0 request is ignored
// (such a client cannot read a 100 and sends its body at once), not 417
TEST(HttpServer_Tests, ExpectInHttp10IsIgnored) {
    net::http::server s;
    s.route("POST /echo", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto body = co_await req.async_text();
        w.write(body ? *body : sgcl::string("<no body>"));
    });
    Running r(s);
    auto got = talk_within(r, "POST /echo HTTP/1.0\r\nExpect: 100-continue\r\nContent-Length: 5\r\n\r\nhello", 30000ms);
    EXPECT_EQ(got.rfind("HTTP/1.1 200", 0), 0u) << got;
    EXPECT_EQ(got.find("100 Continue"), std::string::npos) << got;
    EXPECT_EQ(body_of(got), "hello");
}

// An absolute-form target of another scheme, or without a host, is 400
// (RFC 9110 §4.2.1): no request routed by a host the URL does not have
TEST(HttpServer_Tests, AnAbsoluteFormTargetWithoutAnHttpHostIsRefused) {
    net::http::server s;
    s.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("served"); });
    Running r(s);
    for (const char* target : {"foo:bar", "mailto:x@y", "ftp://a.test/"}) {
        SCOPED_TRACE(target);
        auto got = talk(r, std::string("GET ") + target + " HTTP/1.1\r\nHost: a.test\r\nConnection: close\r\n\r\n");
        EXPECT_EQ(got.rfind("HTTP/1.1 400", 0), 0u) << got;
    }
}

// RFC 9110 §7.2: a Host field with an empty value (RFC 9112 §3.2: "the Host
// header field MUST be sent with an empty field-value" where the target has
// no authority) is served as a request without Host, taken as for
// localhost (the request's url page); spaces around it are not the value
// (RFC 9110 §5.5). The field's value is an empty piece of the head, which
// has no owner and no place in it (DESIGN 1025): the server placed the
// request's host by that piece's address, an offset past the head, and the
// connection's task ended the program with out_of_range from as_slice
// (DESIGN 1107 F4). Two such requests pipelined on one connection, and the
// server serves on afterwards
TEST(HttpServer_Tests, AnEmptyHostIsServedAsNoHost) {
    net::http::server s;
    s.route("GET /", [](net::http::request r, net::http::response_writer w) { w.write("host " + r.url().host()); });
    Running r(s);
    for (const char* host : {"Host:", "Host: ", "Host: \t "}) {
        SCOPED_TRACE(host);
        auto got = talk(r, std::string("GET / HTTP/1.1\r\n") + host + "\r\nConnection: close\r\n\r\n");
        EXPECT_EQ(got.rfind("HTTP/1.1 200", 0), 0u) << got;
        EXPECT_EQ(body_of(got), "host localhost");
    }
    auto both = talk(r, "GET / HTTP/1.1\r\nHost:\r\n\r\nGET / HTTP/1.1\r\nHost:\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(count(both, "HTTP/1.1 200"), 2u) << both;
    EXPECT_EQ(count(both, "host localhost"), 2u) << both;
    auto after = talk(r, "GET / HTTP/1.1\r\nHost: a.test\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(body_of(after), "host a.test");
}

// RFC 9110 §10.1.1: a handler that sends its head (a flush) before it reads
// the body of an Expect: 100-continue request: no 100 Continue after that
// head (the client would take it for the answer to its next request); the
// client sends its body on the head it got, and the handler reads it
TEST(HttpServer_Tests, NoContinueAfterAFlushedHead) {
    net::http::server s;
    s.route("POST /late", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        w.write("head ");
        (void)co_await w.async_flush();
        auto body = co_await req.async_text();
        w.write(body ? *body : sgcl::string("<no body>"));
    });
    Running r(s);
    auto c = r.connect();
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    (void)c.write(sgcl::string("POST /late HTTP/1.1\r\nHost: x\r\nExpect: 100-continue\r\nContent-Length: 5\r\nConnection: close\r\n\r\n"));
    std::string got;
    char buf[4096];
    while (got.find("head ") == std::string::npos) {   // the flushed head and its first piece
        auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
        if (!n || *n == 0) {
            break;
        }
        got.append(buf, *n);
    }
    (void)c.write(sgcl::string("hello"));
    for (;;) {
        auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
        if (!n || *n == 0) {
            break;
        }
        got.append(buf, *n);
    }
    (void)c.close();
    EXPECT_EQ(got.rfind("HTTP/1.1 200", 0), 0u) << got;
    EXPECT_EQ(got.find("100 Continue"), std::string::npos) << got;
    EXPECT_NE(got.find("hello"), std::string::npos) << got;
}
