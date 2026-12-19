//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::server::access_log (DESIGN 283): a record per exchange with the
// method, path, protocol, status, the body's bytes, the time, the remote
// address, the user agent and the request id; info, error for a 5xx; over
// HTTP/1.1 and HTTP/2 (h2c); nothing managed per request.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/net/hook_throw.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/ssh/server_state.h>
#include <tests/managed_pages.h>
#include <sgcl/net/http/http.h>
#include <sgcl/slog/slog.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>

#include <string>
#include <string_view>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    struct Serving {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Serving(http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Serving() {
            server.close();
            (void)serving.wait();
        }

        string url(const std::string& path) const {
            return string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + path);
        }
    };

    http::server routes() {
        http::server s;
        s.route("GET /hello", [](http::request, http::response_writer w) {
            w.write("hello");
        });
        s.route("GET /fail", [](http::request, http::response_writer w) {
            w.error(503);
        });
        s.route("GET /flushed", [](http::request, http::response_writer w) -> async::task<> {
            w.write("abc");
            (void)co_await w.async_flush();
            w.write("defg");
        });
        return s;
    }

    // The attributes of a kept record, by key
    std::string text_of(const slog::record& r, std::string_view key) {
        for (auto a : r) {
            if (std::string_view(a.key().data(), a.key().size()) == key) {
                auto t = a.value().text();
                return std::string(t.data(), t.size());
            }
        }
        return "<none>";
    }

    // Waits for the handler's record: the log is written after the
    // response is sent, which the client may see first
    // (30 s a net: eventually.h, RULES, tests under load)
    void wait_for(const slog::memory& kept, size_t n) {
        (void)test_wait::eventually([&] { return kept.size() >= n; });
    }
}

TEST(HttpAccessLog_Tests, ARecordPerExchange) {
    slog::memory kept;
    auto s = routes();
    s.access_log(slog::logger(kept));
    Serving r(s);
    http::client c;
    http::request req("GET", r.url("/hello"));
    req.headers().set("User-Agent", "sgcl-test/1");
    req.headers().set("X-Request-ID", "abc-123");
    auto res = c.send(req);
    ASSERT_TRUE(res);
    EXPECT_EQ(*res->text(), "hello");
    wait_for(kept, 1);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 1u);
    const auto& rec = records[0];
    EXPECT_EQ(rec.level(), slog::level::info);
    EXPECT_EQ(std::string_view(rec.message().data(), rec.message().size()), "request");
    EXPECT_EQ(text_of(rec, "method"), "GET");
    EXPECT_EQ(text_of(rec, "path"), "/hello");
    EXPECT_EQ(text_of(rec, "proto"), "HTTP/1.1");
    EXPECT_EQ(text_of(rec, "status"), "200");
    EXPECT_EQ(text_of(rec, "bytes"), "5");
    EXPECT_EQ(text_of(rec, "user_agent"), "sgcl-test/1");
    EXPECT_EQ(text_of(rec, "request_id"), "abc-123");
    EXPECT_EQ(text_of(rec, "remote").rfind("127.0.0.1:", 0), 0u);
    EXPECT_NE(text_of(rec, "duration"), "<none>");
}

TEST(HttpAccessLog_Tests, AFiveHundredIsAnErrorAndNoIdNoField) {
    slog::memory kept;
    auto s = routes();
    s.access_log(slog::logger(kept));
    Serving r(s);
    http::client c;
    auto res = c.get(r.url("/fail"));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status(), 503);
    wait_for(kept, 1);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].level(), slog::level::error);
    EXPECT_EQ(text_of(records[0], "status"), "503");
    EXPECT_EQ(text_of(records[0], "request_id"), "<none>");
}

TEST(HttpAccessLog_Tests, TheBytesOfTheBody) {
    slog::memory kept;
    auto s = routes();
    s.access_log(slog::logger(kept));
    Serving r(s);
    http::client c;
    ASSERT_TRUE(c.get(r.url("/flushed")));
    ASSERT_TRUE(c.head(r.url("/hello")));
    auto missing = c.get(r.url("/none"));
    ASSERT_TRUE(missing);
    wait_for(kept, 3);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 3u);
    EXPECT_EQ(text_of(records[0], "bytes"), "7");   // 3 flushed, 4 after
    EXPECT_EQ(text_of(records[1], "bytes"), "0");   // HEAD
    EXPECT_EQ(text_of(records[2], "status"), "404");
}

TEST(HttpAccessLog_Tests, HttpTwo) {
    slog::memory kept;
    auto s = routes();
    s.h2c = true;
    s.access_log(slog::logger(kept));
    Serving r(s);
    http::client c;
    c.h2c = true;
    auto res = c.get(r.url("/hello"));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->proto(), "HTTP/2.0");
    wait_for(kept, 1);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(text_of(records[0], "proto"), "HTTP/2.0");
    EXPECT_EQ(text_of(records[0], "path"), "/hello");
    EXPECT_EQ(text_of(records[0], "bytes"), "5");
}

// A response broken off after its head counts the bytes that went (DESIGN
// 1230), in the access log and in an after_end hook (request_log). Over
// HTTP/2 a body short of its Content-Length (100) is reset at the finish and
// the rest buffered after the flush ("more") is dropped unsent: 7 bytes, not
// 11 (fix round 1: the count was taken before the finish dropped it). Over
// HTTP/1.1 that rest goes before the connection ends: 11. A throw after the
// flush drops the rest under both: 7
TEST(HttpAccessLog_Tests, AResponseBrokenOffCountsTheBytesThatWent) {
    for (bool h2 : {false, true}) {
        SCOPED_TRACE(h2 ? "h2c" : "HTTP/1.1");
        slog::memory kept;
        slog::memory hooked;
        http::server s;
        s.h2c = h2;
        s.on_error = [](const sgcl::string&) {};   // the throw is the test's
        s.access_log(slog::logger(kept));
        s.use(http::request_log(slog::logger(hooked)));
        s.route("GET /short", [](http::request, http::response_writer w) -> async::task<> {
            w.set_header("Content-Length", "100");
            w.write("partial");
            (void)co_await w.async_flush();
            w.write("more");
        });
        s.route("GET /threw", [](http::request, http::response_writer w) -> async::task<> {
            w.write("partial");
            (void)co_await w.async_flush();
            w.write("more");
            throw std::runtime_error("after the head");
        });
        Serving r(s);
        http::client c;
        c.h2c = h2;
        for (const char* path : {"/short", "/threw"}) {
            auto res = c.get(r.url(path));
            ASSERT_TRUE(res) << res.error().message();
            EXPECT_FALSE(res->text());   // broken off
        }
        wait_for(kept, 2);
        wait_for(hooked, 2);
        for (const slog::memory* log : {&kept, &hooked}) {
            auto records = log->records();
            ASSERT_EQ(records.size(), 2u);
            std::sort(records.begin(), records.end(), [](const slog::record& a, const slog::record& b) { return text_of(a, "path") < text_of(b, "path"); });
            EXPECT_EQ(text_of(records[0], "path"), "/short");
            EXPECT_EQ(text_of(records[0], "bytes"), h2 ? "7" : "11");
            EXPECT_EQ(text_of(records[1], "path"), "/threw");
            EXPECT_EQ(text_of(records[1], "bytes"), "7");
        }
    }
}

TEST(HttpAccessLog_Tests, TextLinesToAWriter) {
    // the line is written on a worker after the response has gone, while
    // this thread waits for it: a writer that takes it under a lock (an
    // io::buffer is one thread's at a time)
    struct Locked {
    public:
        using families = sgcl::families<io::family::writer>;

        std::mutex lock;
        std::string text;

        expected<size_t, io::error> write(span<const byte> d) {
            std::lock_guard<std::mutex> g(lock);
            text.append(reinterpret_cast<const char*>(d.data()), d.size());
            return d.size();
        }

        std::string get() {
            std::lock_guard<std::mutex> g(lock);
            return text;
        }
    };
    tracked_ptr<Locked> out = make_tracked<Locked>();   // a value binds no lvalue of a plain object (DESIGN 763)
    auto s = routes();
    s.access_log(slog::logger(slog::options{.out = out, .utc = true}));
    Serving r(s);
    http::client c;
    ASSERT_TRUE(c.get(r.url("/hello")));
    (void)test_wait::eventually([&] { return !out->get().empty(); });   // 30 s a net, not a measure
    std::string line = out->get();
    EXPECT_NE(line.find(" level=INFO msg=request method=GET path=/hello proto=HTTP/1.1 status=200 bytes=5 duration="), std::string::npos) << line;
    EXPECT_NE(line.find(" remote=127.0.0.1:"), std::string::npos) << line;
}

// Many clients at once, over HTTP/1.1 and h2c, through a buffered text
// log and a handler that keeps the records: a record for every request
// (under TSan as well)
TEST(HttpAccessLog_Tests, ManyClientsAtOnce) {
    slog::memory kept;
    auto s = routes();
    s.h2c = true;
    s.access_log(slog::logger(kept));
    auto t = routes();
    t.h2c = true;
    t.access_log(slog::logger(slog::options{.out = io::discard, .buffered = true}));
    Serving a(s);
    Serving b(t);
    constexpr int Threads = 6;
    constexpr int Each = 50;
    std::vector<std::thread> threads;
    std::atomic<int> ok{0};
    for (int i = 0; i < Threads; ++i) {
        threads.emplace_back([&, i] {
            http::client c;
            c.h2c = i % 2 == 1;
            const string ua = a.url("/hello");
            const string ub = b.url("/hello");
            for (int k = 0; k < Each; ++k) {
                auto ra = c.get(ua);
                auto rb = c.get(ub);
                if (ra && ra->text() && rb && rb->text()) {
                    ++ok;
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(ok.load(), Threads * Each);
    wait_for(kept, size_t(Threads * Each));
    EXPECT_EQ(kept.size(), size_t(Threads * Each));
}

// What the log adds to a request on the managed heap: nothing. The
// record itself, as the server makes it (detail::log_access over a
// request and a writer as a finished exchange leaves them), twenty
// thousand times with the collector parked: at most a page, where one
// managed byte a record would be one. A whole exchange cannot show it: a
// request over loopback takes some 20 KB of managed memory of its own
// (the request, the writer, the client's response), and 5000 of them vary
// by eight pages from run to run (measured: 1583 to 1594 without the log,
// 1583 to 1596 with it).
//
// The pages are the calling thread's own (heap_count::pages_of, DESIGN
// 1146): what the tests before this one leave running (their connections'
// last tasks, a timer) takes its pages on other threads, which are not
// counted. Each case is still counted three times and the least kept, the
// form of the count over the whole process, where such a page showed in one
// round (under TSan after the whole suite: 2 pages in one round of 20 000
// records, 0 in a round of 60 000; 0 alone): a cost of the record is in
// every round, so the least of three still shows it
namespace {
    template<class F>
    size_t least_pages(size_t n, F&& f) {
        size_t least = SIZE_MAX;
        for (int i = 0; i < 3; ++i) {
            least = std::min(least, heap_count::pages_of(n, f));
        }
        return least;
    }
}

TEST(HttpAccessLog_Tests, NothingManagedPerRecord) {
    namespace hd = sgcl::net::http::detail;
    sgcl::async::detail::wait_for_idle_workers();
    tracked_ptr<hd::RequestImpl> req = make_tracked<hd::RequestImpl>();
    req->method = "GET";
    req->fields.add("User-Agent", "sgcl-test/1");
    req->fields.add("X-Request-ID", "abc-123");
    req->remote = net::endpoint(net::ip_address::v6({0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}), 52811);
    tracked_ptr<hd::WriterImpl> w = make_tracked<hd::WriterImpl>();
    w->status = 200;
    tracked_ptr<hd::ServerSettings> cfg = make_tracked<hd::ServerSettings>();
    const auto start = sgcl::clock::now();
    cfg->access_log.emplace(slog::logger(slog::options{.out = io::discard, .json = true}));
    size_t pages = least_pages(20000, [&] {
        hd::log_access(*cfg, *req, *w, 1234, "/users/42", "HTTP/1.1", start);
    });
    EXPECT_LE(pages, 1u) << "json";
    cfg->access_log.emplace(slog::logger(slog::options{.out = io::discard, .buffered = true}));
    pages = least_pages(20000, [&] {
        hd::log_access(*cfg, *req, *w, 1234, "/users/42", "HTTP/1.1", start);
    });
    cfg->access_log->flush();
    EXPECT_LE(pages, 1u) << "text, buffered";
    // the probe's control: a handler that keeps a copy of each record
    slog::memory kept;
    cfg->access_log.emplace(slog::logger(kept));
    pages = least_pages(20000, [&] {
        hd::log_access(*cfg, *req, *w, 1234, "/users/42", "HTTP/1.1", start);
    });
    EXPECT_GT(pages, 1u) << "the control";
}

// --- a log of the program's that throws (DESIGN 1244) --------------------------------

namespace {
    std::atomic<int> records_seen = {0};

    // A logger whose handler throws at its first two records, a
    // std::exception and an int, and takes the later ones
    slog::logger throwing_log() {
        records_seen.store(0);
        return slog::logger(slog::handler([](const slog::record&) {
            const int n = records_seen.fetch_add(1);
            if (n < 2) {
                hook_throw::raise(hook_throw::kinds[n]);
            }
        }));
    }

    // Three GETs of /hello on one client: each answered, on_error told at
    // the first two (`who` of GET /hello), the third's record taken
    void three_answered(const Serving& r, bool h2, const tracked_ptr<hook_throw::Log>& log, const std::string& who) {
        http::client c;
        c.h2c = h2;
        for (int i = 0; i < 3; ++i) {
            auto res = c.get(r.url("/hello"));
            ASSERT_TRUE(res) << i;
            EXPECT_EQ(*res->text(), "hello") << i;
        }
        ASSERT_TRUE(test_wait::eventually([&] { return records_seen.load() == 3; }));
        ASSERT_EQ(log->size(), 2u);
        for (size_t i = 0; i < 2; ++i) {
            EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
            EXPECT_EQ(log->at(i).find(who + " of GET /hello threw"), 0u) << log->at(i);
        }
    }
}

// The access log's handler throwing, both kinds, over HTTP/1.1 and HTTP/2:
// each answer goes out whole, on_error is told once a record, and the
// connection and the server go on (the next request answered, its record
// taken); on_unhandled hears nothing. Before, the exception left the
// connection's loop (DESIGN 1244)
TEST(HttpAccessLog_Tests, AThrowingLogEndsNeitherTheAnswerNorTheServer) {
    for (bool h2 : {false, true}) {
        hook_throw::CountUnhandled unhandled;
        tracked_ptr log = make_tracked<hook_throw::Log>();
        auto s = routes();
        s.h2c = h2;
        s.access_log(throwing_log());
        s.on_error = hook_throw::sink(log);
        Serving r(s);
        three_answered(r, h2, log, "the access log");
        EXPECT_EQ(hook_throw::unhandled.load(), 0) << h2;
    }
}

// request_log's handler throwing (an after_end hook of the response), the
// same: told as a hook after the response
TEST(HttpAccessLog_Tests, AThrowingRequestLogEndsNeitherTheAnswerNorTheServer) {
    for (bool h2 : {false, true}) {
        hook_throw::CountUnhandled unhandled;
        tracked_ptr log = make_tracked<hook_throw::Log>();
        auto s = routes();
        s.h2c = h2;
        s.use(http::request_log(throwing_log()));
        s.on_error = hook_throw::sink(log);
        Serving r(s);
        three_answered(r, h2, log, "a hook after the response");
        EXPECT_EQ(hook_throw::unhandled.load(), 0) << h2;
    }
}
