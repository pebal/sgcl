//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The middlewares and the shape they share: server::use (around the
// routing, the first the outermost; a filter, an around of the program's, a
// middleware of the library), wrap() of one route, handler; cors by the
// Fetch standard; recovery (a plain and a task handler's exception, the
// program's answer, a response broken off after its head); request_log (none for a hijacked exchange);
// body_limit (a Content-Length and a chunked body past it); sessions in a
// sealed cookie and in memory (values, renew, destroy, expiry, a key
// rotated, a cookie tampered with, the head of a flushed response); csrf
// (the origin check held against Go's http.CrossOriginProtection case by
// case, synchronizer and double-submit tokens in a field and in a form).
// Through a server on the loopback (HTTP/1.1 and h2c) and through a
// response recorder.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/common/eventually.h>
#include <tests/net/helper_process.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <sgcl/net/http/http.h>
#include <sgcl/slog.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/request_state.h>
#include <src/net/http/session_state.h>
#include <src/net/http/detail/server_state.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    struct Running {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        std::string base;

        explicit Running(http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            base = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port());
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        sgcl::string url(const std::string& path) const {
            return sgcl::string(base + path);
        }

        std::string host() const {
            return "127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        }
    };

    using Fields = std::initializer_list<std::pair<const char*, std::string>>;

    expected<http::response, io::error> send(const http::client& c, const char* method, const sgcl::string& url, Fields fields = {},
                                             const char* body = nullptr) {
        http::request req(method, url);
        for (auto& f : fields) {
            req.headers().add(f.first, sgcl::string(f.second));
        }
        if (body) {
            req.set_body(sgcl::string(body));
        }
        return c.send(req);
    }

    // A request served by the server through a recorder: the fields given
    struct Recorded {
        int status = 0;
        http::headers fields;
        std::string body;
    };

    Recorded record(const http::server& s, const char* method, const char* target, Fields fields = {}, const char* body = nullptr) {
        auto req = http::test_request(method, target, body ? sgcl::string(body) : sgcl::string());
        for (auto& f : fields) {
            req.headers().add(f.first, sgcl::string(f.second));
        }
        http::response_recorder rec;
        rec.serve(s, req);
        return Recorded{rec.status(), rec.headers(), text(rec.body())};
    }

    std::string text_of(const slog::record& r, std::string_view key) {
        for (auto a : r) {
            if (std::string_view(a.key().data(), a.key().size()) == key) {
                auto t = a.value().text();
                return std::string(t.data(), t.size());
            }
        }
        return "<none>";
    }

    // (30 s a net: eventually.h, RULES, tests under load)
    void wait_for(const slog::memory& kept, size_t n) {
        (void)test_wait::eventually([&] { return kept.size() >= n; });
    }

    // The value of a Set-Cookie of the name, "" when none; its attributes in `attrs`
    std::string set_cookie(const http::headers& h, const std::string& name, std::string* attrs = nullptr) {
        for (auto v : h.get_all("Set-Cookie")) {
            std::string s = text(v);
            if (s.rfind(name + "=", 0) == 0) {
                auto semi = s.find(';');
                if (attrs) {
                    *attrs = semi == std::string::npos ? "" : s.substr(semi);
                }
                return s.substr(name.size() + 1, semi == std::string::npos ? std::string::npos : semi - name.size() - 1);
            }
        }
        return "";
    }
}

// --- the shape -------------------------------------------------------------------------------

TEST(HttpMiddleware_Tests, UseRunsAroundTheRoutingInOrder) {
    tracked_ptr trace = make_tracked<std::vector<std::string>>();
    tracked_ptr lock = make_tracked<std::mutex>();
    auto note = [trace, lock](const std::string& s) {
        std::lock_guard<std::mutex> g(*lock);
        trace->push_back(s);
    };
    http::server s;
    s.use([note](http::request r, http::response_writer w, const http::handler& next) -> async::task<> {
        note("outer in");
        w.add_header("X-Seen", "outer");
        co_await next(r, w);
        note("outer out " + std::to_string(w.status()));
    });
    s.use([note](http::request& r, http::response_writer& w) {
        note("filter " + text(r.url().path()));
        if (r.header("X-Stop") == "1") {
            w.error(http::status::unauthorized);
            return false;
        }
        return true;
    });
    s.route("GET /plain", [note](http::request, http::response_writer w) {
        note("plain");
        w.write("plain");
    });
    s.route("POST /task", [note](http::request r, http::response_writer w) -> async::task<> {
        auto body = co_await r.async_text();
        note("task");
        w.write("got " + *body);
    });
    Running run(s);
    http::client c;
    auto plain = c.get(run.url("/plain"));
    ASSERT_TRUE(plain);
    EXPECT_EQ(*plain->text(), "plain");
    EXPECT_EQ(plain->header("X-Seen"), "outer");
    auto task = send(c, "POST", run.url("/task"), {}, "body");
    ASSERT_TRUE(task);
    EXPECT_EQ(*task->text(), "got body");
    // a request of no route goes through them: 404 and 405 carry the outer's field
    auto missing = c.get(run.url("/none"));
    ASSERT_TRUE(missing);
    EXPECT_EQ(missing->status(), 404);
    EXPECT_EQ(missing->header("X-Seen"), "outer");
    (void)missing->text();
    auto wrong = send(c, "DELETE", run.url("/plain"));
    ASSERT_TRUE(wrong);
    EXPECT_EQ(wrong->status(), 405);
    EXPECT_EQ(wrong->header("X-Seen"), "outer");
    (void)wrong->text();
    // a filter that stops: the handler never runs
    auto stopped = send(c, "GET", run.url("/plain"), {{"X-Stop", "1"}});
    ASSERT_TRUE(stopped);
    EXPECT_EQ(stopped->status(), 401);
    (void)stopped->text();
    std::lock_guard<std::mutex> g(*lock);
    const std::vector<std::string> expected = {"outer in", "filter /plain", "plain", "outer out 200", "outer in", "filter /task", "task",
                                               "outer out 200", "outer in", "filter /none", "outer out 404", "outer in", "filter /plain",
                                               "outer out 405", "outer in", "filter /plain", "outer out 401"};
    EXPECT_EQ(*trace, expected);
}

TEST(HttpMiddleware_Tests, WrapOneRouteAndTheHandlerType) {
    http::server s;
    http::handler hello = [](http::request, http::response_writer w) { w.write("hello"); };
    http::handler later = [](http::request r, http::response_writer w) -> async::task<> {
        auto t = co_await r.async_text();
        w.write("later " + *t);
    };
    auto mark = http::cors({.origins = {sgcl::string("https://a.example")}});
    s.route("GET /wrapped", mark.wrap(hello));
    s.route("POST /wrapped-task", mark.wrap(later));
    s.route("GET /bare", hello);
    s.route("GET /empty", http::handler());
    Running run(s);
    http::client c;
    auto wrapped = send(c, "GET", run.url("/wrapped"), {{"Origin", "https://a.example"}});
    ASSERT_TRUE(wrapped);
    EXPECT_EQ(*wrapped->text(), "hello");
    EXPECT_EQ(wrapped->header("Access-Control-Allow-Origin"), "https://a.example");
    auto task = send(c, "POST", run.url("/wrapped-task"), {{"Origin", "https://a.example"}}, "x");
    ASSERT_TRUE(task);
    EXPECT_EQ(*task->text(), "later x");
    EXPECT_EQ(task->header("Access-Control-Allow-Origin"), "https://a.example");
    auto bare = send(c, "GET", run.url("/bare"), {{"Origin", "https://a.example"}});
    ASSERT_TRUE(bare);
    EXPECT_EQ(*bare->text(), "hello");
    EXPECT_TRUE(bare->header("Access-Control-Allow-Origin").empty());   // the middleware is the other route's
    auto empty = c.get(run.url("/empty"));
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->status(), 404);   // a default handler
    (void)empty->text();
    // a handler called as a task, a copy the same function
    http::handler copy = hello;
    http::response_recorder rec;
    copy.task(http::test_request("GET", "/"), rec.writer()).wait();
    EXPECT_EQ(text(rec.body()), "hello");
    http::response_recorder none;
    http::handler().task(http::test_request("GET", "/"), none.writer()).wait();
    EXPECT_EQ(none.status(), 404);
}

TEST(HttpMiddleware_Tests, OverH2cAndThroughARecorder) {
    http::server s;
    s.h2c = true;
    s.use([](http::request&, http::response_writer& w) {
        w.set_header("X-Mw", "yes");
        return true;
    });
    s.route("GET /a", [](http::request r, http::response_writer w) { w.write(r.proto()); });
    Running run(s);
    http::client c;
    c.h2c = true;
    auto res = c.get(run.url("/a"));
    ASSERT_TRUE(res) << text(res.error().message());
    EXPECT_EQ(*res->text(), "HTTP/2.0");
    EXPECT_EQ(res->header("X-Mw"), "yes");
    auto rec = record(s, "GET", "/a");
    EXPECT_EQ(rec.body, "HTTP/1.1");
    EXPECT_EQ(text(rec.fields.get("X-Mw")), "yes");
}

// --- a rewrite: set_url in a middleware of use() reroutes --------------------------------------

TEST(HttpMiddleware_Tests, ARewriteReroutes) {
    http::server s;
    s.use([](http::request& r, http::response_writer&) {
        const std::string path = text(r.url().path());
        if (path.rfind("/old/", 0) == 0) {
            r.set_url(r.url().with_path(sgcl::string("/new/" + path.substr(5)))->to_string());
        }
        return true;
    });
    s.route("GET /old/{name}", [](http::request r, http::response_writer w) { w.write("old " + r.path_value("name")); });
    s.route("GET /new/{name}", [](http::request r, http::response_writer w) { w.write("new " + r.path_value("name")); });
    Running run(s);
    http::client c;
    auto res = c.get(run.url("/old/x"));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status(), 200);
    EXPECT_EQ(*res->text(), "new x");
}

namespace {
    // A server whose first use() rewrites the paths of a table, the second
    // counts the requests; request_log outermost, into `kept`
    http::server rewriting(const slog::memory& kept, tracked_ptr<std::atomic<int>> runs) {
        http::server s;
        s.use(http::request_log(slog::logger(kept)));
        s.use([runs](http::request& r, http::response_writer&) {
            runs->fetch_add(1);
            const std::string path = text(r.url().path());
            static const std::pair<const char*, const char*> table[] = {
                {"/to-missing", "/missing"}, {"/to-post", "/post-only"}, {"/same", "/same"}, {"/to-dir", "/dir"},
            };
            if (path.rfind("/old/", 0) == 0) {
                r.set_url(r.url().with_path(sgcl::string("/new/" + path.substr(5)))->to_string());
            } else if (path == "/to-host") {
                r.set_url("http://a.example/hosted");
            } else if (path == "/bad") {
                r.set_url("not a url");
            } else {
                for (auto& [from, to] : table) {
                    if (path == from) {
                        r.set_url(r.url().with_path(to)->to_string());
                    }
                }
            }
            return true;
        });
        s.route("GET /old/{name}", [](http::request r, http::response_writer w) { w.write("old " + r.path_value("name")); });
        s.route("GET /new/{name}", [](http::request r, http::response_writer w) {
            w.write("new " + r.path_value("name") + " " + r.url().request_target());
        });
        s.route("GET /to-missing", [](http::request, http::response_writer w) { w.write("not rerouted"); });
        s.route("POST /post-only", [](http::request, http::response_writer w) { w.write("posted"); });
        s.route("GET /same", [](http::request r, http::response_writer w) { w.write("same " + r.url().path()); });
        s.route("GET /dir/", [](http::request, http::response_writer w) { w.write("dir"); });
        s.route("GET a.example/hosted", [](http::request r, http::response_writer w) { w.write("hosted " + r.url().host()); });
        s.route("GET /plain", [](http::request, http::response_writer w) { w.write("plain"); });
        return s;
    }
}

TEST(HttpMiddleware_Tests, ARewriteReroutesOverHttp1H2AndARecorder) {
    for (bool h2 : {false, true}) {
        SCOPED_TRACE(h2 ? "h2c" : "HTTP/1.1");
        slog::memory kept;
        tracked_ptr runs = make_tracked<std::atomic<int>>(0);
        http::server s = rewriting(kept, runs);
        s.h2c = h2;
        Running run(s);
        http::client c;
        c.h2c = h2;
        // the new route's handler, its path values and the query kept
        auto moved = c.get(run.url("/old/x?q=1"));
        ASSERT_TRUE(moved);
        EXPECT_EQ(moved->proto(), h2 ? "HTTP/2.0" : "HTTP/1.1");
        EXPECT_EQ(*moved->text(), "new x /new/x?q=1");
        // HEAD falls back to the new path's GET route
        auto head = send(c, "HEAD", run.url("/old/y"));
        ASSERT_TRUE(head);
        EXPECT_EQ(head->status(), 200);
        EXPECT_EQ(*head->text(), "");
        // 404 and 405 of the rewritten path, not of the one sent
        auto missing = c.get(run.url("/to-missing"));
        ASSERT_TRUE(missing);
        EXPECT_EQ(missing->status(), 404);
        (void)missing->text();
        auto wrong = c.get(run.url("/to-post"));
        ASSERT_TRUE(wrong);
        EXPECT_EQ(wrong->status(), 405);
        EXPECT_EQ(wrong->header("Allow"), "POST");
        (void)wrong->text();
        auto posted = send(c, "POST", run.url("/to-post"), {}, "b");
        ASSERT_TRUE(posted);
        EXPECT_EQ(*posted->text(), "posted");
        // the router's redirect of the rewritten path, the query kept
        http::client once;
        once.h2c = h2;
        once.follow_redirects = false;
        auto dir = once.get(run.url("/to-dir?q=2"));
        ASSERT_TRUE(dir);
        EXPECT_EQ(dir->status(), 307);
        EXPECT_EQ(dir->header("Location"), "/dir/?q=2");
        (void)dir->text();
        // a rewrite to itself: routed once, the middlewares run once
        const int before = runs->load();
        auto same = c.get(run.url("/same"));
        ASSERT_TRUE(same);
        EXPECT_EQ(*same->text(), "same /same");
        EXPECT_EQ(runs->load(), before + 1);
        // a rewrite to another host: the host's routes
        auto hosted = c.get(run.url("/to-host"));
        ASSERT_TRUE(hosted);
        EXPECT_EQ(*hosted->text(), "hosted a.example");
        // a URL that does not parse: 500, never another route
        auto bad = c.get(run.url("/bad"));
        ASSERT_TRUE(bad);
        EXPECT_EQ(bad->status(), 500);
        (void)bad->text();
        // no rewrite: the head's route as before
        auto plain = c.get(run.url("/plain"));
        ASSERT_TRUE(plain);
        EXPECT_EQ(*plain->text(), "plain");
        // request_log records the path the client sent
        wait_for(kept, 10);
        auto records = kept.records();
        ASSERT_EQ(records.size(), 10u);
        auto status_of = [&](const std::string& path) {
            for (auto& r : records) {
                if (text_of(r, "path") == path) {
                    return text_of(r, "status");
                }
            }
            return std::string("<no record>");
        };
        EXPECT_EQ(status_of("/old/x"), "200");
        EXPECT_EQ(status_of("/to-missing"), "404");
        EXPECT_EQ(status_of("/bad"), "500");
        EXPECT_EQ(status_of("/new/x"), "<no record>");
    }
    // the recorder runs the chain as the server does
    slog::memory kept;
    http::server s = rewriting(kept, make_tracked<std::atomic<int>>(0));
    auto moved = record(s, "GET", "/old/z?q=3");
    EXPECT_EQ(moved.status, 200);
    EXPECT_EQ(moved.body, "new z /new/z?q=3");
    EXPECT_EQ(record(s, "GET", "/to-missing").status, 404);
    EXPECT_EQ(record(s, "GET", "/to-post").status, 405);
    EXPECT_EQ(record(s, "GET", "/bad").status, 500);
    EXPECT_EQ(record(s, "GET", "/plain").body, "plain");
}

TEST(HttpMiddleware_Tests, ARewriteAfterTheRoutingDoesNotReroute) {
    // in a route's handler the route is chosen already: what it calls sees the new URL
    http::server s;
    http::handler inner = [](http::request r, http::response_writer w) { w.write("w " + r.url().path()); };
    s.route("GET /w", [inner](http::request r, http::response_writer w) -> async::task<> {
        r.set_url(r.url().with_path("/elsewhere")->to_string());
        co_await inner(r, w);
    });
    s.route("GET /elsewhere", [](http::request, http::response_writer w) { w.write("elsewhere"); });
    EXPECT_EQ(record(s, "GET", "/w").body, "w /elsewhere");
}

TEST(HttpMiddleware_Tests, ARewriteBeforeAFileServerAndAProxy) {
    const auto root = sgcl_test::temp_root() / ("sgcl_rewrite_" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "v2");
    std::FILE* f = std::fopen((root / "v2/a.txt").string().c_str(), "wb");
    ASSERT_NE(f, nullptr);
    std::fputs("version two\n", f);
    std::fclose(f);

    http::server backend;
    backend.route("/", [](http::request r, http::response_writer w) { w.write("backend " + r.url().request_target()); });
    Running back(backend);

    http::server s;
    s.use([](http::request& r, http::response_writer&) {
        const std::string path = text(r.url().path());
        if (path.rfind("/static/", 0) == 0) {
            r.set_url(r.url().with_path(sgcl::string("/files/v2/" + path.substr(8)))->to_string());
        } else if (path.rfind("/api/v1/", 0) == 0) {
            r.set_url(r.url().with_path(sgcl::string("/proxy/v2/" + path.substr(8)))->to_string());
        }
        return true;
    });
    s.route("GET /files/{path...}", http::file_server(sgcl::string(root.string())));
    s.route("/proxy/", http::reverse_proxy(back.url("")));
    Running run(s);
    http::client c;
    auto file = c.get(run.url("/static/a.txt"));
    ASSERT_TRUE(file);
    EXPECT_EQ(file->status(), 200);
    EXPECT_EQ(*file->text(), "version two\n");
    auto none = c.get(run.url("/static/b.txt"));
    ASSERT_TRUE(none);
    EXPECT_EQ(none->status(), 404);
    (void)none->text();
    // the proxy forwards the rewritten path and the query
    auto proxied = c.get(run.url("/api/v1/items?q=1"));
    ASSERT_TRUE(proxied);
    EXPECT_EQ(*proxied->text(), "backend /proxy/v2/items?q=1");
    auto direct = c.get(run.url("/proxy/x"));
    ASSERT_TRUE(direct);
    EXPECT_EQ(*direct->text(), "backend /proxy/x");
    std::filesystem::remove_all(root);
}

// --- cors ------------------------------------------------------------------------------------

TEST(HttpCors_Tests, ActualRequests) {
    http::server s;
    s.use(http::cors({.origins = {sgcl::string("https://a.example"), sgcl::string("null")},
                      .exposed_headers = {sgcl::string("X-Total"), sgcl::string("X-Page")},
                      .credentials = true}));
    s.route("/r", [](http::request, http::response_writer w) { w.write("r"); });
    auto allowed = record(s, "GET", "/r", {{"Origin", "https://a.example"}});
    EXPECT_EQ(allowed.body, "r");
    EXPECT_EQ(text(allowed.fields.get("Access-Control-Allow-Origin")), "https://a.example");
    EXPECT_EQ(text(allowed.fields.get("Access-Control-Allow-Credentials")), "true");
    EXPECT_EQ(text(allowed.fields.get("Access-Control-Expose-Headers")), "X-Total, X-Page");
    EXPECT_EQ(text(allowed.fields.get("Vary")), "Origin");
    auto other = record(s, "GET", "/r", {{"Origin", "https://evil.example"}});
    EXPECT_EQ(other.body, "r");   // served: the browser keeps it from the script
    EXPECT_FALSE(other.fields.contains("Access-Control-Allow-Origin"));
    EXPECT_EQ(text(other.fields.get("Vary")), "Origin");
    auto none = record(s, "GET", "/r");
    EXPECT_FALSE(none.fields.contains("Access-Control-Allow-Origin"));
    auto opaque = record(s, "GET", "/r", {{"Origin", "null"}});
    EXPECT_EQ(text(opaque.fields.get("Access-Control-Allow-Origin")), "null");   // named, so allowed

    http::server any;
    any.use(http::cors());
    any.route("/r", [](http::request, http::response_writer w) { w.write("r"); });
    auto star = record(any, "GET", "/r", {{"Origin", "https://x.example"}});
    EXPECT_EQ(text(star.fields.get("Access-Control-Allow-Origin")), "*");
    EXPECT_FALSE(star.fields.contains("Vary"));   // the answer is the same for every origin
    EXPECT_FALSE(star.fields.contains("Access-Control-Allow-Credentials"));
    auto null_any = record(any, "GET", "/r", {{"Origin", "null"}});
    EXPECT_FALSE(null_any.fields.contains("Access-Control-Allow-Origin"));   // * is every origin but the opaque one

    // credentials with "*": every site would read the answers made with the
    // user's cookies; refused. Named origins or a
    // predicate are taken, and the origin is echoed, never *
    EXPECT_THROW(http::cors({.credentials = true}), std::invalid_argument);
    EXPECT_THROW(http::cors({.origins = {sgcl::string("https://a.example"), sgcl::string("*")}, .credentials = true}), std::invalid_argument);
    http::server creds;
    creds.use(http::cors({.allow_origin = [](const sgcl::string& o) { return o.as_string_view().ends_with(".x.example"); }, .credentials = true}));
    creds.route("/r", [](http::request, http::response_writer w) { w.write("r"); });
    auto echoed = record(creds, "GET", "/r", {{"Origin", "https://app.x.example"}});
    EXPECT_EQ(text(echoed.fields.get("Access-Control-Allow-Origin")), "https://app.x.example");   // never * with credentials
    EXPECT_EQ(text(echoed.fields.get("Access-Control-Allow-Credentials")), "true");
    auto evil = record(creds, "GET", "/r", {{"Origin", "https://evil.example"}});
    EXPECT_FALSE(evil.fields.contains("Access-Control-Allow-Origin"));

    http::server pred;
    pred.use(http::cors({.allow_origin = [](const sgcl::string& o) { return o.as_string_view().ends_with(".corp.example"); }}));
    pred.route("/r", [](http::request, http::response_writer w) { w.write("r"); });
    EXPECT_EQ(text(record(pred, "GET", "/r", {{"Origin", "https://app.corp.example"}}).fields.get("Access-Control-Allow-Origin")),
              "https://app.corp.example");
    EXPECT_FALSE(record(pred, "GET", "/r", {{"Origin", "https://corp.example.evil"}}).fields.contains("Access-Control-Allow-Origin"));
}

TEST(HttpCors_Tests, Preflights) {
    http::server s;
    s.use(http::cors({.origins = {sgcl::string("https://a.example")}, .credentials = true, .max_age = 10min}));
    tracked_ptr ran = make_tracked<std::atomic<int>>(0);
    s.route("POST /items", [ran](http::request, http::response_writer w) {
        ++*ran;
        w.write("made");
    });
    Running run(s);
    http::client c;
    // a preflight of a POST route: answered by cors, not 405 by the router
    auto ok = send(c, "OPTIONS", run.url("/items"),
                   {{"Origin", "https://a.example"}, {"Access-Control-Request-Method", "PUT"}, {"Access-Control-Request-Headers", "x-token, content-type"}});
    ASSERT_TRUE(ok);
    EXPECT_EQ(ok->status(), 204);
    EXPECT_EQ(ok->header("Access-Control-Allow-Origin"), "https://a.example");
    EXPECT_EQ(ok->header("Access-Control-Allow-Credentials"), "true");
    EXPECT_EQ(ok->header("Access-Control-Allow-Methods"), "GET, HEAD, PUT, PATCH, POST, DELETE");
    EXPECT_EQ(ok->header("Access-Control-Allow-Headers"), "x-token, content-type");   // what it asked, none configured
    EXPECT_EQ(ok->header("Access-Control-Max-Age"), "600");
    EXPECT_EQ(ok->header("Vary"), "Origin, Access-Control-Request-Method, Access-Control-Request-Headers");
    EXPECT_EQ(*ok->text(), "");
    EXPECT_EQ(ran->load(), 0);
    // refused: another origin, a method not allowed; 204 with no permissions
    for (auto [origin, method] : {std::pair<const char*, const char*>{"https://evil.example", "PUT"}, {"https://a.example", "PURGE"}}) {
        auto no = send(c, "OPTIONS", run.url("/items"), {{"Origin", origin}, {"Access-Control-Request-Method", method}});
        ASSERT_TRUE(no);
        EXPECT_EQ(no->status(), 204);
        EXPECT_TRUE(no->header("Access-Control-Allow-Origin").empty()) << origin << " " << method;
        EXPECT_TRUE(no->header("Access-Control-Allow-Methods").empty());
        (void)no->text();
    }
    // OPTIONS without the request method is no preflight: the router's
    auto plain = send(c, "OPTIONS", run.url("/items"), {{"Origin", "https://a.example"}});
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->status(), 405);
    (void)plain->text();
    // the actual request after it
    auto made = send(c, "POST", run.url("/items"), {{"Origin", "https://a.example"}});
    ASSERT_TRUE(made);
    EXPECT_EQ(*made->text(), "made");
    EXPECT_EQ(ran->load(), 1);

    // headers configured: one not among them refused, a safelisted one allowed
    http::server h;
    h.use(http::cors({.headers = {sgcl::string("X-Token")}, .max_age = duration::zero()}));
    h.route("/x", [](http::request, http::response_writer w) { w.write("x"); });
    auto asked = record(h, "OPTIONS", "/x", {{"Origin", "https://b.example"}, {"Access-Control-Request-Method", "POST"},
                                             {"Access-Control-Request-Headers", "x-token,accept"}});
    EXPECT_EQ(asked.status, 204);
    EXPECT_EQ(text(asked.fields.get("Access-Control-Allow-Origin")), "*");
    EXPECT_EQ(text(asked.fields.get("Access-Control-Allow-Headers")), "X-Token");
    EXPECT_FALSE(asked.fields.contains("Access-Control-Max-Age"));   // zero: none
    auto refused = record(h, "OPTIONS", "/x", {{"Origin", "https://b.example"}, {"Access-Control-Request-Method", "POST"},
                                               {"Access-Control-Request-Headers", "x-other"}});
    EXPECT_EQ(refused.status, 204);
    EXPECT_FALSE(refused.fields.contains("Access-Control-Allow-Origin"));
}

// --- recovery --------------------------------------------------------------------------------

TEST(HttpRecovery_Tests, ThrownAndAnswered) {
    slog::memory kept;
    http::server s;
    s.on_error = [](const sgcl::string&) {};
    s.use(http::recovery({.log = slog::logger(kept)}));
    s.route("GET /plain", [](http::request, http::response_writer w) {
        w.set_header("X-Partial", "1");
        throw std::runtime_error("plain broke");
    });
    s.route("GET /task", [](http::request r, http::response_writer) -> async::task<> {
        (void)co_await r.async_text();
        throw std::runtime_error("task broke");
    });
    s.route("GET /odd", [](http::request, http::response_writer) { throw 7; });
    s.route("GET /flushed", [](http::request, http::response_writer w) -> async::task<> {
        w.write("half of it");
        (void)co_await w.async_flush();
        throw std::runtime_error("after the head");
    });
    Running run(s);
    http::client c;
    auto plain = c.get(run.url("/plain"));
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->status(), 500);
    EXPECT_TRUE(plain->header("X-Partial").empty());   // the handler's fields dropped
    EXPECT_EQ(*plain->text(), "Internal Server Error\n");
    auto task = c.get(run.url("/task"));
    ASSERT_TRUE(task);
    EXPECT_EQ(task->status(), 500);
    (void)task->text();
    auto odd = c.get(run.url("/odd"));
    ASSERT_TRUE(odd);
    EXPECT_EQ(odd->status(), 500);
    (void)odd->text();
    auto flushed = c.get(run.url("/flushed"));
    ASSERT_TRUE(flushed);
    EXPECT_EQ(flushed->status(), 200);
    auto rest = flushed->text();
    EXPECT_FALSE(rest);   // broken off: never taken for a whole body
    wait_for(kept, 4);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 4u);
    EXPECT_EQ(records[0].level(), slog::level::error);
    EXPECT_EQ(text_of(records[0], "path"), "/plain");
    EXPECT_EQ(text_of(records[0], "error"), "plain broke");
    EXPECT_EQ(text_of(records[1], "error"), "task broke");
    EXPECT_EQ(text_of(records[2], "error"), "an exception not of std::exception");
    EXPECT_EQ(text_of(records[3], "error"), "after the head");

    http::server own;
    own.use(http::recovery({.log = slog::logger(kept), .answer = [](const http::request&, http::response_writer& w, const sgcl::string& what) {
                                w.set_status(503);
                                w.write("sorry: " + what);
                            }}));
    own.route("GET /x", [](http::request, http::response_writer) { throw std::runtime_error("boom"); });
    auto answered = record(own, "GET", "/x");
    EXPECT_EQ(answered.status, 503);
    EXPECT_EQ(answered.body, "sorry: boom");
}

TEST(HttpRecovery_Tests, ADefaultConstructedRecoveryLogsToTheDefaultLogger) {
    // constructor (1): slog's default logger, read at each throw, and a 500;
    // a recovery moved from is the same recovery (package 1274)
    slog::memory kept;
    const slog::logger before = slog::default_logger();
    slog::set_default(slog::logger(kept));
    http::recovery r;
    http::recovery moved(std::move(r));
    http::server s;
    s.use(r);
    s.route("GET /x", [](http::request, http::response_writer) { throw std::runtime_error("used"); });
    auto used = record(s, "GET", "/x");
    http::server t;
    t.route("GET /y", r.wrap([](http::request, http::response_writer) { throw std::runtime_error("wrapped"); }));
    t.route("GET /z", moved.wrap([](http::request, http::response_writer) { throw std::runtime_error("moved"); }));
    auto wrapped = record(t, "GET", "/y");
    auto by_moved = record(t, "GET", "/z");
    wait_for(kept, 3);
    slog::set_default(before);
    EXPECT_EQ(used.status, 500);
    EXPECT_EQ(used.body, "Internal Server Error\n");
    EXPECT_EQ(wrapped.status, 500);
    EXPECT_EQ(by_moved.status, 500);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 3u);
    EXPECT_EQ(records[0].level(), slog::level::error);
    EXPECT_EQ(text_of(records[0], "path"), "/x");
    EXPECT_EQ(text_of(records[0], "error"), "used");
    EXPECT_EQ(text_of(records[1], "error"), "wrapped");
    EXPECT_EQ(text_of(records[2], "error"), "moved");
}

// --- request_log -----------------------------------------------------------------------------

TEST(HttpRequestLog_Tests, ARecordOnceTheResponseHasGone) {
    slog::memory kept;
    http::server s;
    s.route("GET /logged", http::request_log(slog::logger(kept)).wrap([](http::request, http::response_writer w) { w.write("12345"); }));
    s.route("GET /fail", http::request_log(slog::logger(kept)).wrap([](http::request, http::response_writer w) { w.error(503); }));
    s.route("GET /quiet", [](http::request, http::response_writer w) { w.write("q"); });
    Running run(s);
    http::client c;
    auto logged = send(c, "GET", run.url("/logged?x=1"), {{"X-Request-ID", "id-7"}, {"User-Agent", "t/1"}});
    ASSERT_TRUE(logged);
    EXPECT_EQ(*logged->text(), "12345");
    wait_for(kept, 1);
    auto quiet = c.get(run.url("/quiet"));
    ASSERT_TRUE(quiet);
    (void)quiet->text();
    auto fail = c.get(run.url("/fail"));
    ASSERT_TRUE(fail);
    (void)fail->text();
    wait_for(kept, 2);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 2u);   // the quiet route has none
    EXPECT_EQ(records[0].level(), slog::level::info);
    EXPECT_EQ(text_of(records[0], "method"), "GET");
    EXPECT_EQ(text_of(records[0], "path"), "/logged");
    EXPECT_EQ(text_of(records[0], "proto"), "HTTP/1.1");
    EXPECT_EQ(text_of(records[0], "status"), "200");
    EXPECT_EQ(text_of(records[0], "bytes"), "5");
    EXPECT_EQ(text_of(records[0], "request_id"), "id-7");
    EXPECT_EQ(text_of(records[0], "user_agent"), "t/1");
    EXPECT_NE(text_of(records[0], "duration"), "<none>");
    EXPECT_EQ(records[1].level(), slog::level::error);
    EXPECT_EQ(text_of(records[1], "status"), "503");
}

// --- body_limit ------------------------------------------------------------------------------

TEST(HttpBodyLimit_Tests, LengthAndChunks) {
    http::server s;
    tracked_ptr ran = make_tracked<std::atomic<int>>(0);
    s.route("POST /up", http::body_limit(10).wrap([ran](http::request r, http::response_writer w) -> async::task<> {
        ++*ran;
        auto t = co_await r.async_text();
        if (t) {
            w.write("got " + *t);
        }
    }));
    s.route("POST /free", [](http::request r, http::response_writer w) -> async::task<> {
        auto t = co_await r.async_text();
        w.write(sgcl::string(std::to_string(t->size())));
    });
    Running run(s);
    http::client c;
    auto small = send(c, "POST", run.url("/up"), {}, "0123456789");
    ASSERT_TRUE(small);
    EXPECT_EQ(*small->text(), "got 0123456789");
    auto big = send(c, "POST", run.url("/up"), {}, "0123456789A");
    ASSERT_TRUE(big);
    EXPECT_EQ(big->status(), 413);
    EXPECT_EQ(ran->load(), 1);   // refused before the handler
    (void)big->text();
    http::request chunked("POST", run.url("/up"));
    chunked.set_body(io::reader(make_tracked<io::buffer>(sgcl::string("0123456789ABCDEF"))));   // no length: chunked
    auto streamed = c.send(chunked);
    ASSERT_TRUE(streamed);
    EXPECT_EQ(streamed->status(), 413);
    (void)streamed->text();
    auto free = send(c, "POST", run.url("/free"), {}, "0123456789ABCDEF");
    ASSERT_TRUE(free);
    EXPECT_EQ(*free->text(), "16");   // the other route keeps the server's limit
}

// --- sessions --------------------------------------------------------------------------------

namespace {
    http::server session_routes(http::sessions store) {
        http::server s;
        s.use(store);
        s.route("POST /login", [](http::request r, http::response_writer w) {
            http::session ses(r);
            ses.renew();
            ses.set("user", r.query("name"));
            w.write("in");
        });
        s.route("GET /me", [](http::request r, http::response_writer w) {
            http::session ses(r);
            w.write(ses.get("user") + (ses.is_new() ? " new" : " old"));
        });
        s.route("POST /logout", [](http::request r, http::response_writer w) {
            http::session(r).destroy();
            w.write("out");
        });
        s.route("GET /count", [](http::request r, http::response_writer w) {
            http::session ses(r);
            auto n = ses.get("n");
            ses.set("n", sgcl::string(std::to_string(n.empty() ? 1 : std::atoi(n.c_str()) + 1)));
            w.write(ses.get("n"));
        });
        s.route("GET /stream", [](http::request r, http::response_writer w) -> async::task<> {
            http::session(r).set("streamed", "yes");
            w.write("a");
            (void)co_await w.async_flush();
            w.write("b");
        });
        return s;
    }
}

TEST(HttpSessions_Tests, InACookie) {
    auto key = crypto::random::secret(32);
    auto s = session_routes(http::sessions::in_cookie(key));
    auto anonymous = record(s, "GET", "/me");
    EXPECT_EQ(anonymous.body, " new");
    EXPECT_FALSE(anonymous.fields.contains("Set-Cookie"));   // nothing to keep: no cookie
    auto login = record(s, "POST", "/login?name=ann");
    std::string attrs;
    const std::string sealed = set_cookie(login.fields, "__Host-session", &attrs);
    ASSERT_FALSE(sealed.empty());
    EXPECT_NE(sealed.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"), 0u);
    EXPECT_NE(attrs.find("Path=/"), std::string::npos) << attrs;
    EXPECT_NE(attrs.find("Secure"), std::string::npos);
    EXPECT_NE(attrs.find("HttpOnly"), std::string::npos);
    EXPECT_NE(attrs.find("SameSite=Lax"), std::string::npos);
    EXPECT_NE(attrs.find("Max-Age=86400"), std::string::npos) << attrs;
    EXPECT_EQ(sealed.find("ann"), std::string::npos);   // sealed: not readable
    auto me = record(s, "GET", "/me", {{"Cookie", "__Host-session=" + sealed}});
    EXPECT_EQ(me.body, "ann old");
    EXPECT_FALSE(me.fields.contains("Set-Cookie"));   // unchanged: no cookie again
    // tampered with, or sealed under another key: a new session
    std::string bent = sealed;
    bent[bent.size() / 2] = bent[bent.size() / 2] == 'A' ? 'B' : 'A';
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + bent}}).body, " new");
    auto other = session_routes(http::sessions::in_cookie(crypto::random::secret(32)));
    EXPECT_EQ(record(other, "GET", "/me", {{"Cookie", "__Host-session=" + sealed}}).body, " new");
    // a key rotated: the previous one still opens
    auto rotated = session_routes(http::sessions::in_cookie(crypto::random::secret(32), key, {}));
    EXPECT_EQ(record(rotated, "GET", "/me", {{"Cookie", "__Host-session=" + sealed}}).body, "ann old");
    // values that change from request to request
    std::string jar;
    for (int i : range(3)) {
        auto n = record(s, "GET", "/count", jar.empty() ? Fields{} : Fields{{"Cookie", "__Host-session=" + jar}});
        EXPECT_EQ(n.body, std::to_string(i + 1));
        jar = set_cookie(n.fields, "__Host-session");
    }
    // destroyed: the cookie expired
    auto out = record(s, "POST", "/logout", {{"Cookie", "__Host-session=" + sealed}});
    std::string out_attrs;
    EXPECT_EQ(set_cookie(out.fields, "__Host-session", &out_attrs), "");
    EXPECT_NE(out_attrs.find("Max-Age=0"), std::string::npos) << out_attrs;
    // saved with the head of a flushed response
    Running run(s);
    http::client c;
    auto streamed = c.get(run.url("/stream"));
    ASSERT_TRUE(streamed);
    EXPECT_EQ(*streamed->text(), "ab");
    const std::string after = set_cookie(streamed->headers(), "__Host-session");
    ASSERT_FALSE(after.empty());
    auto read_back = send(c, "GET", run.url("/me"), {{"Cookie", "__Host-session=" + after}});
    ASSERT_TRUE(read_back);
    EXPECT_EQ(*read_back->text(), " old");
}

TEST(HttpSessions_Tests, InMemory) {
    auto store = http::sessions::in_memory();
    auto s = session_routes(store);
    EXPECT_EQ(store.size(), 0u);
    auto login = record(s, "POST", "/login?name=bob");
    const std::string id = set_cookie(login.fields, "__Host-session");
    ASSERT_EQ(id.size(), 22u);   // 128 bits, base64url
    EXPECT_EQ(store.size(), 1u);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id}}).body, "bob old");
    // renewed: a new id, the old one worth nothing
    auto again = record(s, "POST", "/login?name=bob", {{"Cookie", "__Host-session=" + id}});
    const std::string id2 = set_cookie(again.fields, "__Host-session");
    ASSERT_FALSE(id2.empty());
    EXPECT_NE(id2, id);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id}}).body, " new");
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}}).body, "bob old");
    EXPECT_EQ(store.size(), 1u);
    // a value changed keeps the id: no new cookie
    auto counted = record(s, "GET", "/count", {{"Cookie", "__Host-session=" + id2}});
    EXPECT_EQ(counted.body, "1");
    EXPECT_FALSE(counted.fields.contains("Set-Cookie"));
    EXPECT_EQ(record(s, "GET", "/count", {{"Cookie", "__Host-session=" + id2}}).body, "2");
    // an id never issued: a new session
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=AAAAAAAAAAAAAAAAAAAAAA"}}).body, " new");
    auto out = record(s, "POST", "/logout", {{"Cookie", "__Host-session=" + id2}});
    EXPECT_EQ(out.body, "out");
    EXPECT_EQ(store.size(), 0u);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}}).body, " new");
}

namespace {
    // A session's state seen from its handler, and where its id's bytes lay
    struct SeenId {
        tracked_ptr<http::detail::SessionState> state;
        const char* at = nullptr;
        size_t n = 0;
        bool cleared = false;   // the id gone right after the call that ends its use
    };

    void look(SeenId& seen, const http::request& r) {
        seen.state = http::detail::session_of(r);
        const std::string_view v = seen.state->id.as_string_view();
        seen.at = v.data();
        seen.n = v.size();
    }

    // Whether the n bytes at p, where an id lay inside a state still held, are all zero
    bool zeroed(const char* p, size_t n) {
        const volatile char* v = p;
        for (size_t i = 0; i < n; ++i) {
            if (v[i] != 0) {
                return false;
            }
        }
        return true;
    }
}

// The memory store's id is a bearer secret (RULES 3.17, DESIGN 973): the
// session's copy is zeroed when its request has ended, when the session is
// renewed and when it is destroyed, its bytes gone where they lay (22
// characters: inside the state, which the test holds). On ba5e1bd5f the id
// was a string that stayed until the collector took the state
TEST(HttpSessions_Tests, TheIdIsZeroedWhenItsUseEnds) {
    SeenId me, renewed, destroyed;
    auto store = http::sessions::in_memory();
    http::server s;
    s.use(store);
    s.route("POST /login", [](http::request r, http::response_writer w) {
        http::session(r).set("user", "bob");
        w.write("in");
    });
    s.route("GET /me", [&](http::request r, http::response_writer w) {
        look(me, r);
        w.write(http::session(r).get("user"));
    });
    s.route("POST /again", [&](http::request r, http::response_writer w) {
        look(renewed, r);
        http::session(r).renew();
        renewed.cleared = renewed.state->id.empty();
        w.write("again");
    });
    s.route("POST /logout", [&](http::request r, http::response_writer w) {
        look(destroyed, r);
        http::session(r).destroy();
        destroyed.cleared = destroyed.state->id.empty();
        w.write("out");
    });
    const std::string id = set_cookie(record(s, "POST", "/login").fields, "__Host-session");
    ASSERT_EQ(id.size(), 22u);
    // the request has ended: its session's copy zeroed
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id}}).body, "bob");
    ASSERT_TRUE(me.state);
    ASSERT_EQ(me.n, 22u);
    EXPECT_TRUE(me.state->id.empty());
    EXPECT_TRUE(zeroed(me.at, me.n));
    // renewed: the old id zeroed by renew() itself, a new one sent
    auto again = record(s, "POST", "/again", {{"Cookie", "__Host-session=" + id}});
    ASSERT_EQ(renewed.n, 22u);
    EXPECT_TRUE(renewed.cleared);
    EXPECT_TRUE(zeroed(renewed.at, renewed.n));
    const std::string id2 = set_cookie(again.fields, "__Host-session");
    ASSERT_EQ(id2.size(), 22u);
    EXPECT_NE(id2, id);
    EXPECT_TRUE(renewed.state->id.empty());   // the new id's copy too, as the request ended
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id}}).body, "");   // the old id worth nothing
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}}).body, "bob");
    // destroyed: zeroed by destroy(), the store's entry gone
    EXPECT_EQ(record(s, "POST", "/logout", {{"Cookie", "__Host-session=" + id2}}).body, "out");
    ASSERT_EQ(destroyed.n, 22u);
    EXPECT_TRUE(destroyed.cleared);
    EXPECT_TRUE(zeroed(destroyed.at, destroyed.n));
    EXPECT_EQ(store.size(), 0u);
}

// A handler that throws, served through the recorder: the throw comes out of serve() after the middlewares' end hook,
// so the session's id is zeroed there too. On 612743018 the recorder let the throw out before the hook
TEST(HttpSessions_Tests, TheIdIsZeroedWhenTheRecordedHandlerThrows) {
    SeenId seen;
    http::server s;
    s.use(http::sessions::in_memory());
    s.route("POST /login", [](http::request r, http::response_writer w) {
        http::session(r).set("user", "bob");
        w.write("in");
    });
    s.route("GET /boom", [&](http::request r, http::response_writer) {
        look(seen, r);
        throw std::runtime_error("boom");
    });
    const std::string id = set_cookie(record(s, "POST", "/login").fields, "__Host-session");
    ASSERT_EQ(id.size(), 22u);
    auto req = http::test_request("GET", "/boom");
    req.headers().add("Cookie", sgcl::string("__Host-session=" + id));
    http::response_recorder rec;
    EXPECT_THROW(rec.serve(s, req), std::runtime_error);
    ASSERT_TRUE(seen.state);
    ASSERT_EQ(seen.n, 22u);
    EXPECT_TRUE(seen.state->id.empty());
    EXPECT_TRUE(zeroed(seen.at, seen.n));
}

namespace {
    // What a handler on the server's thread saw, in managed memory (never the test's stack, RULES pitfall 11);
    // ended is set by an after_end hook the handler adds after the session's own, so it runs after the clear
    struct SeenOnServer {
        tracked_ptr<http::detail::SessionState> state;
        uintptr_t at = 0;
        size_t n = 0;
        uint64_t bytes = ~uint64_t(0);   // what the end hook was given
        std::atomic<bool> ended{false};
    };
}

// The same over a running server, HTTP/1.1 and h2c: each server path runs the session's after_end hook
// (src/net/http/server.cpp:233, src/net/http/detail/h2/serve.cpp:565), not only the recorder; the state read
// once the handler's own later hook has set `ended` (release, acquire: the clear happened before)
TEST(HttpSessions_Tests, TheIdIsZeroedOverHttp1AndH2) {
    for (bool h2 : {false, true}) {
        SCOPED_TRACE(h2 ? "h2c" : "HTTP/1.1");
        tracked_ptr seen = make_tracked<SeenOnServer>();
        http::server s;
        s.use(http::sessions::in_memory());
        s.h2c = h2;
        s.route("POST /login", [](http::request r, http::response_writer w) {
            http::session(r).set("user", "bob");
            w.write("in");
        });
        s.route("GET /me", [seen](http::request r, http::response_writer w) {
            seen->state = http::detail::session_of(r);
            const std::string_view v = seen->state->id.as_string_view();
            seen->at = reinterpret_cast<uintptr_t>(v.data());
            seen->n = v.size();
            http::detail::add_after_end(*http::detail::WriterAccess::impl(w), [seen](const http::detail::WriterImpl&, uint64_t) {
                seen->ended.store(true, std::memory_order_release);
            });
            w.write(http::session(r).get("user"));
        });
        Running run(s);
        http::client c;
        c.h2c = h2;
        auto login = send(c, "POST", run.url("/login"));
        ASSERT_TRUE(login);
        EXPECT_EQ(login->proto(), h2 ? "HTTP/2.0" : "HTTP/1.1");
        (void)login->text();
        const std::string id = set_cookie(login->headers(), "__Host-session");
        ASSERT_EQ(id.size(), 22u);
        auto me = send(c, "GET", run.url("/me"), {{"Cookie", "__Host-session=" + id}});
        ASSERT_TRUE(me);
        EXPECT_EQ(*me->text(), "bob");
        ASSERT_TRUE(test_wait::eventually([&] { return seen->ended.load(std::memory_order_acquire); }));
        ASSERT_TRUE(seen->state);
        ASSERT_EQ(seen->n, 22u);
        EXPECT_TRUE(seen->state->id.empty());
        EXPECT_TRUE(zeroed(reinterpret_cast<const char*>(seen->at), seen->n));
    }
}

namespace {
    // A hijacked request's answer, written raw over the connection taken over, the connection then closed
    async::task<> raw_answer(http::response_writer w) {
        auto taken = w.hijack();
        if (taken) {
            (void)co_await taken->first.async_write(sgcl::string("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nraw"));
            (void)taken->first.close();
        }
    }
}

// A hijacked request (hijack(), as every WebSocket's accept does) behind the memory store: the server runs the end
// hook once the handler's task has ended (server.cpp's hijacked branch, 0 bytes of body), so the session's id is
// zeroed there too. On 612743018 that branch returned before the hook: the id stayed in the state until the sweep
TEST(HttpSessions_Tests, TheIdIsZeroedWhenTheRequestIsHijacked) {
    tracked_ptr seen = make_tracked<SeenOnServer>();
    http::server s;
    s.use(http::sessions::in_memory());
    s.route("POST /login", [](http::request r, http::response_writer w) {
        http::session(r).set("user", "bob");
        w.write("in");
    });
    s.route("GET /raw", [seen](http::request r, http::response_writer w) {
        seen->state = http::detail::session_of(r);
        const std::string_view v = seen->state->id.as_string_view();
        seen->at = reinterpret_cast<uintptr_t>(v.data());
        seen->n = v.size();
        http::detail::add_after_end(*http::detail::WriterAccess::impl(w), [seen](const http::detail::WriterImpl&, uint64_t bytes) {
            seen->bytes = bytes;
            seen->ended.store(true, std::memory_order_release);
        });
        return raw_answer(w);
    });
    Running run(s);
    http::client c;
    auto login = send(c, "POST", run.url("/login"));
    ASSERT_TRUE(login);
    (void)login->text();
    const std::string id = set_cookie(login->headers(), "__Host-session");
    ASSERT_EQ(id.size(), 22u);
    auto raw = send(c, "GET", run.url("/raw"), {{"Cookie", "__Host-session=" + id}});
    ASSERT_TRUE(raw);
    EXPECT_EQ(*raw->text(), "raw");
    // the condition: the end hook ran (a later hook than the session's); 10 s a net (RULES 7, under load). Without
    // it the checks below still run, on a state no thread writes any more (the handler has answered and ended)
    EXPECT_TRUE(test_wait::eventually([&] { return seen->ended.load(std::memory_order_acquire); }, std::chrono::seconds(10)))
        << "the end hook never ran for the hijacked request";
    EXPECT_EQ(seen->bytes, 0u);   // no body sent by the server
    ASSERT_TRUE(seen->state);
    ASSERT_EQ(seen->n, 22u);
    EXPECT_TRUE(seen->state->id.empty());
    EXPECT_TRUE(zeroed(reinterpret_cast<const char*>(seen->at), seen->n));
}

// A hijacked exchange (hijack(), as every WebSocket's accept) behind request_log writes no record, as the server's
// access_log writes none: the end hook runs on the hijacked path (the session's id is zeroed there), but what the
// program wrote over the connection it took is not the writer's status. On 8f65cbb78 the hook logged it as a
// `request` of status 200 and 0 bytes
TEST(HttpRequestLog_Tests, AHijackedExchangeWritesNoRecord) {
    slog::memory kept;
    tracked_ptr ended = make_tracked<std::atomic<bool>>(false);
    http::server s;
    s.use(http::request_log(slog::logger(kept)));
    s.route("GET /raw", [ended](http::request, http::response_writer w) {
        // added after request_log's hook: it runs after it
        http::detail::add_after_end(*http::detail::WriterAccess::impl(w), [ended](const http::detail::WriterImpl&, uint64_t) {
            ended->store(true, std::memory_order_release);
        });
        return raw_answer(w);
    });
    s.route("GET /plain", [](http::request, http::response_writer w) { w.write("p"); });
    Running run(s);
    http::client c;
    auto raw = send(c, "GET", run.url("/raw"));
    ASSERT_TRUE(raw);
    EXPECT_EQ(*raw->text(), "raw");
    // the condition: the hijacked exchange's end hooks ran; 10 s a net (RULES 7, under load)
    ASSERT_TRUE(test_wait::eventually([&] { return ended->load(std::memory_order_acquire); }, std::chrono::seconds(10)));
    auto plain = send(c, "GET", run.url("/plain"));
    ASSERT_TRUE(plain);
    EXPECT_EQ(*plain->text(), "p");
    wait_for(kept, 1);
    auto records = kept.records();
    ASSERT_EQ(records.size(), 1u);   // the plain exchange's alone
    EXPECT_EQ(text_of(records[0], "path"), "/plain");
}

TEST(HttpSessions_Tests, TheirTime) {
    async::manual_clock clock;
    clock.install();
    auto store = http::sessions::in_memory({.max_age = 1h, .idle_timeout = 10min});
    auto s = session_routes(store);
    const std::string id = set_cookie(record(s, "POST", "/login?name=cy").fields, "__Host-session");
    clock.advance(9min);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id}}).body, "cy old");   // used: its idle time from now
    clock.advance(9min);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id}}).body, "cy old");
    clock.advance(11min);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id}}).body, " new");   // idle too long
    const std::string id2 = set_cookie(record(s, "POST", "/login?name=dee").fields, "__Host-session");
    for (int i : range(7)) {
        (void)i;
        clock.advance(9min);
        (void)record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}});
    }
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}}).body, " new");   // past max_age, used or not

    auto sealed_store = http::sessions::in_cookie(crypto::random::secret(32), {.max_age = 1h, .idle_timeout = 10min});
    auto c = session_routes(sealed_store);
    std::string cookie = set_cookie(record(c, "POST", "/login?name=eve").fields, "__Host-session");
    clock.advance(9min);
    auto used = record(c, "GET", "/me", {{"Cookie", "__Host-session=" + cookie}});
    EXPECT_EQ(used.body, "eve old");
    std::string attrs;
    const std::string refreshed = set_cookie(used.fields, "__Host-session", &attrs);
    ASSERT_FALSE(refreshed.empty());   // the last use is inside: sealed anew
    EXPECT_NE(attrs.find("Max-Age=3060"), std::string::npos) << attrs;   // what is left of the hour
    clock.advance(11min);
    EXPECT_EQ(record(c, "GET", "/me", {{"Cookie", "__Host-session=" + cookie}}).body, " new");   // the old cookie: idle too long
    EXPECT_EQ(record(c, "GET", "/me", {{"Cookie", "__Host-session=" + refreshed}}).body, " new");
    clock.uninstall();
}

// Many clients at once on one store: each its own session, none of another's
TEST(HttpSessions_Tests, ManyAtOnce) {
    for (bool sealed : {false, true}) {
        auto store = sealed ? http::sessions::in_cookie(crypto::random::secret(32)) : http::sessions::in_memory();
        Running run(session_routes(store));
        http::client c;
        c.max_idle_per_host = 64;
        auto one = [&run, c](int k) -> async::task<int> {
            auto login = co_await c.async_send(http::request("POST", run.url("/login?name=u" + std::to_string(k))));
            if (!login) {
                co_return -1;
            }
            (void)co_await login->async_text();
            const std::string cookie = "__Host-session=" + set_cookie(login->headers(), "__Host-session");
            std::string last;
            std::string jar = cookie;
            for (int i : range(5)) {
                (void)i;
                http::request req("GET", run.url("/count"));
                req.set_header("Cookie", sgcl::string(jar));
                auto n = co_await c.async_send(req);
                if (!n) {
                    co_return -2;
                }
                last = text(*co_await n->async_text());
                if (auto fresh = set_cookie(n->headers(), "__Host-session"); !fresh.empty()) {
                    jar = "__Host-session=" + fresh;   // the sealed store's cookie changes with its values
                }
            }
            http::request me("GET", run.url("/me"));
            me.set_header("Cookie", sgcl::string(jar));
            auto who = co_await c.async_send(me);
            if (!who) {
                co_return -3;
            }
            const std::string name = text(*co_await who->async_text());
            co_return last == "5" && name == "u" + std::to_string(k) + " old" ? 1 : 0;
        };
        vector<async::task<int>> all;
        for (int k : range(32)) {
            all.push_back(async::spawn(one(k)));
        }
        int good = 0;
        for (auto& t : all) {
            good += t.wait() == 1;
        }
        EXPECT_EQ(good, 32) << (sealed ? "in a cookie" : "in memory");
        if (!sealed) {
            EXPECT_EQ(store.size(), 32u);
        }
    }
}

// DESIGN 408: options a browser refuses, keys of the wrong length, a
// session asked for without the middleware, values too large for a cookie
TEST(HttpSessions_Tests, Boundaries) {
    auto key = crypto::random::secret(32);
    EXPECT_THROW((void)http::sessions::in_cookie(crypto::random::secret(16)), std::invalid_argument);
    EXPECT_THROW((void)http::sessions::in_memory({.domain = "example.com"}), std::invalid_argument);   // __Host- with a domain
    EXPECT_THROW((void)http::sessions::in_memory({.secure = false}), std::invalid_argument);
    EXPECT_THROW((void)http::sessions::in_memory({.cookie = "__Secure-s", .secure = false}), std::invalid_argument);
    EXPECT_THROW((void)http::sessions::in_memory({.cookie = "s", .secure = false, .same_site = "None"}), std::invalid_argument);
    EXPECT_THROW((void)http::sessions::in_memory({.cookie = "bad name"}), std::invalid_argument);
    EXPECT_NO_THROW((void)http::sessions::in_memory({.cookie = "sid", .domain = "example.com", .secure = false}));
    EXPECT_THROW(http::session(http::test_request("GET", "/")), std::invalid_argument);
    http::server s;
    s.use(http::sessions::in_cookie(key, {.cookie = "s", .max_age = duration::zero()}));
    s.route("GET /big", [](http::request r, http::response_writer w) {
        http::session(r).set("blob", sgcl::string(std::string(5000, 'x')));
        w.write("big");
    });
    s.route("GET /small", [](http::request r, http::response_writer w) {
        http::session ses(r);
        ses.set("a", "1");
        ses.set("a", "2");
        ses.erase("none");
        w.write(ses.get("a") + (ses.contains("a") ? "+" : "-") + (ses.id().empty() ? " noid" : " id"));
    });
    auto big = record(s, "GET", "/big");
    EXPECT_EQ(big.body, "big");
    EXPECT_FALSE(big.fields.contains("Set-Cookie"));   // too large to set: logged, not sent
    auto small = record(s, "GET", "/small");
    EXPECT_EQ(small.body, "2+ noid");
    std::string attrs;
    EXPECT_FALSE(set_cookie(small.fields, "s", &attrs).empty());
    EXPECT_EQ(attrs.find("Max-Age"), std::string::npos) << attrs;   // max_age zero: the browser's session
}

namespace {
    // A request of the session that loads it, then waits until `go` is set
    // before it changes and saves it: a slower request of the same client
    // (DESIGN 1002, the module review's probe p1)
    struct SlowRequest {
        async::event loaded;
        async::event go;
    };

    void add_slow_route(http::server& s, const tracked_ptr<SlowRequest>& slow) {
        s.route("GET /slow", [slow](http::request r, http::response_writer w) -> async::task<> {
            slow->loaded.set();
            co_await slow->go;   // loaded before the other request, saved after it
            http::session(r).set("seen", "1");
            w.write("slow");
        });
    }

    async::task<> serve_slow(http::server s, std::string cookie) {
        http::response_recorder rec;
        auto req = http::test_request("GET", "/slow");
        req.headers().add("Cookie", sgcl::string(cookie));
        co_await rec.async_serve(s, req);
    }
}

// A logout (destroy) ran while a slower request of the same session was
// under way: that request's save wrote the session back, so the cookie the
// logout ended was a live login again (on 00ffad52c: size 1 after the slow
// save, the old cookie "ann old"). The save now writes only a session the
// store still holds
TEST(HttpSessions_Tests, ALogoutIsNotUndoneByASlowerRequest) {
    auto store = http::sessions::in_memory();
    auto s = session_routes(store);
    auto slow = make_tracked<SlowRequest>();
    tracked_ptr<SlowRequest> held = std::move(slow);
    add_slow_route(s, held);
    const std::string id = set_cookie(record(s, "POST", "/login?name=ann").fields, "__Host-session");
    ASSERT_EQ(store.size(), 1u);
    const std::string cookie = "__Host-session=" + id;
    async::task<> b = async::spawn(serve_slow(s, cookie));
    held->loaded.wait();
    EXPECT_EQ(record(s, "POST", "/logout", {{"Cookie", cookie}}).body, "out");
    EXPECT_EQ(store.size(), 0u);
    held->go.set();
    b.wait();
    EXPECT_EQ(store.size(), 0u);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", cookie}}).body, " new");
}

// The same with a renew (a login again) in between: the slower request
// brought the old id back beside the new one (on 00ffad52c: size 2, the old
// cookie "ann old"); now the old id stays worth nothing and the renewed
// session is the one kept
TEST(HttpSessions_Tests, ARenewIsNotUndoneByASlowerRequest) {
    auto store = http::sessions::in_memory();
    auto s = session_routes(store);
    tracked_ptr<SlowRequest> held = make_tracked<SlowRequest>();
    add_slow_route(s, held);
    const std::string id = set_cookie(record(s, "POST", "/login?name=ann").fields, "__Host-session");
    const std::string cookie = "__Host-session=" + id;
    async::task<> b = async::spawn(serve_slow(s, cookie));
    held->loaded.wait();
    const std::string id2 = set_cookie(record(s, "POST", "/login?name=bea", {{"Cookie", cookie}}).fields, "__Host-session");
    ASSERT_FALSE(id2.empty());
    held->go.set();
    b.wait();
    EXPECT_EQ(store.size(), 1u);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", cookie}}).body, " new");
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}}).body, "bea old");
}

// A logout by a slower request after another request of the same session
// renewed it: the destroy looked the entry up by the key it loaded, found
// nothing (the renew had moved the entry to its new key) and dropped
// nothing, so the renewed session lived on (on 2e7b1df08: size 1, the new
// cookie "bea old"; the review's R3). The destroy now drops the entry the
// request loaded, under the key it has now
TEST(HttpSessions_Tests, ALogoutAfterARenewByAnotherRequestEndsTheRenewedSession) {
    auto store = http::sessions::in_memory();
    auto s = session_routes(store);
    tracked_ptr<SlowRequest> held = make_tracked<SlowRequest>();
    s.route("POST /slow-logout", [held](http::request r, http::response_writer w) -> async::task<> {
        held->loaded.set();
        co_await held->go;   // loaded before the renew, destroyed after it
        http::session(r).destroy();
        w.write("out");
    });
    const std::string id = set_cookie(record(s, "POST", "/login?name=ann").fields, "__Host-session");
    const std::string cookie = "__Host-session=" + id;
    async::task<> a = async::spawn([](http::server srv, std::string c) -> async::task<> {
        http::response_recorder rec;
        auto req = http::test_request("POST", "/slow-logout");
        req.headers().add("Cookie", sgcl::string(c));
        co_await rec.async_serve(srv, req);
    }(s, cookie));
    held->loaded.wait();
    const std::string id2 = set_cookie(record(s, "POST", "/login?name=bea", {{"Cookie", cookie}}).fields, "__Host-session");
    ASSERT_FALSE(id2.empty());
    EXPECT_EQ(store.size(), 1u);
    held->go.set();
    a.wait();
    EXPECT_EQ(store.size(), 0u);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}}).body, " new");
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", cookie}}).body, " new");
}

// Two renews of one session at once: the second finds the old id gone and
// saves nothing (no cookie, no second entry)
TEST(HttpSessions_Tests, ARenewOfASessionRenewedMeanwhileSavesNothing) {
    auto store = http::sessions::in_memory();
    auto s = session_routes(store);
    tracked_ptr<SlowRequest> held = make_tracked<SlowRequest>();
    s.route("POST /slow-login", [held](http::request r, http::response_writer w) -> async::task<> {
        held->loaded.set();
        co_await held->go;
        http::session ses(r);
        ses.renew();
        ses.set("user", "late");
        w.write("in");
    });
    const std::string id = set_cookie(record(s, "POST", "/login?name=ann").fields, "__Host-session");
    const std::string cookie = "__Host-session=" + id;
    http::response_recorder late;
    auto req = http::test_request("POST", "/slow-login");
    req.headers().add("Cookie", sgcl::string(cookie));
    async::task<> b = async::spawn(late.async_serve(s, req));
    held->loaded.wait();
    const std::string id2 = set_cookie(record(s, "POST", "/login?name=bea", {{"Cookie", cookie}}).fields, "__Host-session");
    held->go.set();
    b.wait();
    EXPECT_TRUE(set_cookie(late.headers(), "__Host-session").empty());
    EXPECT_EQ(store.size(), 1u);
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + id2}}).body, "bea old");
}

// The memory store held a session per cookieless request that set a value,
// with no bound (the module review's probe p2: 200000 in 1.07 s, 88 MB, on
// 00ffad52c size() 2 x max). Now at most max_sessions: past it the least
// recently used ends; a session used since stays, the newest are alive
TEST(HttpSessions_Tests, TheStoreKeepsMaxSessionsTheLeastRecentlyUsedEnded) {
    const size_t max = 100;
    auto store = http::sessions::in_memory({.max_sessions = max});
    auto s = session_routes(store);
    std::vector<std::string> ids;
    for (size_t i = 0; i < 2 * max; ++i) {
        ids.push_back(set_cookie(record(s, "POST", "/login?name=u").fields, "__Host-session"));
        ASSERT_EQ(ids.back().size(), 22u);
        if (i == max + 10) {
            // the 111th: 11 ended, the first one not among them (used at the
            // 51st, after the 50 that ended before it)
            EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids.front()}}).body, "u old");
            EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids[1]}}).body, " new");
        } else if (i == max / 2) {
            // the first one used again: the most recently used now
            EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids.front()}}).body, "u old");
        }
        EXPECT_LE(store.size(), max);
    }
    EXPECT_EQ(store.size(), max);
    // in the order of use: ids[101..110], the first one (used at the 111th),
    // ids[111..199]; the rest ended
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids.back()}}).body, "u old");
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids.front()}}).body, "u old");
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids[max + 1]}}).body, "u old");
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids[max]}}).body, " new");
    EXPECT_EQ(record(s, "GET", "/me", {{"Cookie", "__Host-session=" + ids[max - 1]}}).body, " new");
    EXPECT_EQ(store.size(), max);

    // a bound of 0 is 1: the newest session alone
    auto one = http::sessions::in_memory({.max_sessions = 0});
    auto o = session_routes(one);
    const std::string a = set_cookie(record(o, "POST", "/login?name=a").fields, "__Host-session");
    const std::string b = set_cookie(record(o, "POST", "/login?name=b").fields, "__Host-session");
    EXPECT_EQ(one.size(), 1u);
    EXPECT_EQ(record(o, "GET", "/me", {{"Cookie", "__Host-session=" + a}}).body, " new");
    EXPECT_EQ(record(o, "GET", "/me", {{"Cookie", "__Host-session=" + b}}).body, "b old");
}

// The expired sessions at the least recently used end leave as a save looks
// there: with an idle_timeout the whole store of idle ones goes at the next
// save, without a walk of the live ones
TEST(HttpSessions_Tests, IdleSessionsLeaveAtTheNextSave) {
    async::manual_clock clock;
    clock.install();
    auto store = http::sessions::in_memory({.idle_timeout = 10min});
    auto s = session_routes(store);
    for (int i : range(50)) {
        (void)i;
        (void)record(s, "POST", "/login?name=u");
    }
    EXPECT_EQ(store.size(), 50u);
    clock.advance(11min);
    (void)record(s, "POST", "/login?name=v");
    EXPECT_EQ(store.size(), 1u);
    clock.uninstall();
}

// What a kept session costs, up to the bound: n cookieless requests that set
// a value, each a session. The managed meter counts what was allocated (no
// collection between): per session the request's own objects (the request,
// its fields, the writer, the recorder: garbage the collector has not taken
// yet) and what the store keeps (the entry with its key and links, its
// values, the map's node). Measured in Debug once: 3197 B a session in
// all; bound 4096
TEST(HttpSessions_Tests, MemoryPerSessionMemoryLinear) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    auto gen = [](size_t n) {
        return n;
    };
    EXPECT_MEMORY_LINEAR(gen,
                         [](size_t n) {
                             auto store = http::sessions::in_memory();
                             auto s = session_routes(store);
                             for (size_t i = 0; i < n; ++i) {
                                 (void)record(s, "POST", "/login?name=u");
                             }
                             return store.size();
                         },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 4096, .allocated_per_unit = 4096});
}

// --- csrf ------------------------------------------------------------------------------------

namespace {
    const std::string& go_csrf_peer() {
        static std::string path = [] {
            if (!test_helpers::have_tool("go")) {
                return std::string();
            }
            return test_helpers::go_helper("tests/net/http/go_csrf/main.go", "sgcl_http_go_csrf");
        }();
        return path;
    }
}

TEST(HttpCsrf_Tests, TheOriginCheckAsGo) {
    if (go_csrf_peer().empty()) {
        GTEST_SKIP() << "no go to build the peer with";
    }
    test_helpers::helper_process p("'" + go_csrf_peer() + "'", test_helpers::ServeCap);   // stopped on every way out
    ASSERT_TRUE(p);
    const int port = p.read_port();
    ASSERT_GT(port, 0) << p.note();
    const std::string go = "http://127.0.0.1:" + std::to_string(port);
    http::server s;
    s.use(http::csrf({.trusted_origins = {sgcl::string("https://trusted.example")}}));
    s.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
    Running ours(s);
    struct Case {
        const char* method;
        std::vector<std::pair<std::string, std::string>> fields;   // "{host}" replaced by the server's host
    };
    const std::vector<Case> cases = {
        {"GET", {{"Sec-Fetch-Site", "cross-site"}}},
        {"HEAD", {{"Sec-Fetch-Site", "cross-site"}}},
        {"OPTIONS", {{"Sec-Fetch-Site", "cross-site"}}},
        {"POST", {}},
        {"POST", {{"Sec-Fetch-Site", "same-origin"}}},
        {"POST", {{"Sec-Fetch-Site", "none"}}},
        {"POST", {{"Sec-Fetch-Site", "same-site"}}},
        {"POST", {{"Sec-Fetch-Site", "cross-site"}}},
        {"POST", {{"Sec-Fetch-Site", "cross-site"}, {"Origin", "https://trusted.example"}}},
        {"POST", {{"Sec-Fetch-Site", "cross-site"}, {"Origin", "https://evil.example"}}},
        {"POST", {{"Sec-Fetch-Site", "same-origin"}, {"Origin", "https://evil.example"}}},
        {"POST", {{"Sec-Fetch-Site", ""}}},
        {"POST", {{"Sec-Fetch-Site", ""}, {"Origin", "http://{host}"}}},
        {"POST", {{"Sec-Fetch-Site", ""}, {"Origin", "https://evil.example"}}},
        {"POST", {{"Origin", "https://evil.example"}}},
        {"POST", {{"Origin", "https://trusted.example"}}},
        {"POST", {{"Origin", "http://{host}"}}},
        {"POST", {{"Origin", "https://{host}"}}},
        {"POST", {{"Origin", "null"}}},
        {"PUT", {{"Sec-Fetch-Site", "cross-site"}}},
        {"DELETE", {{"Origin", "https://evil.example"}}},
        {"PATCH", {{"Sec-Fetch-Site", "same-origin"}}},
    };
    http::client c;
    for (auto& k : cases) {
        auto one = [&](const std::string& base, const std::string& host) {
            http::request req(k.method, sgcl::string(base + "/"));
            std::string what = std::string(k.method);
            for (auto& f : k.fields) {
                std::string v = f.second;
                if (auto at = v.find("{host}"); at != std::string::npos) {
                    v.replace(at, 6, host);
                }
                req.headers().add(sgcl::string(f.first), sgcl::string(v));
            }
            auto res = c.send(req);
            EXPECT_TRUE(res);
            int st = res ? res->status() : 0;
            if (res) {
                (void)res->text();
            }
            return st;
        };
        const int theirs = one(go, "127.0.0.1:" + std::to_string(port));
        const int mine = one(ours.base, ours.host());
        std::string what = k.method;
        for (auto& f : k.fields) {
            what += " " + f.first + ": " + f.second;
        }
        EXPECT_EQ(mine, theirs) << what;
    }
    (void)c.get(sgcl::string(go + "/quit"));
}

// An empty Sec-Fetch-Site is taken as none sent, as Go's Header.Get gives
// "" for both: the Origin check decides (a proxy that blanks the field
// does not turn a same-origin request away)
TEST(HttpCsrf_Tests, AnEmptySecFetchSiteIsNoneSent) {
    http::server s;
    s.use(http::csrf());
    s.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
    EXPECT_EQ(record(s, "POST", "/", {{"Sec-Fetch-Site", ""}}).status, 200);
    EXPECT_EQ(record(s, "POST", "/", {{"Sec-Fetch-Site", " "}, {"Origin", "http://example.com"}}).status, 200);
    EXPECT_EQ(record(s, "POST", "/", {{"Sec-Fetch-Site", ""}, {"Origin", "https://evil.example"}}).status, 403);
    EXPECT_EQ(record(s, "POST", "/", {{"Sec-Fetch-Site", "cross-site"}, {"Origin", "http://example.com"}}).status, 403);
}

TEST(HttpCsrf_Tests, SynchronizerTokens) {
    http::server s;
    s.use(http::sessions::in_memory());
    s.use(http::csrf({.kind = http::csrf::tokens::synchronizer}));
    s.route("GET /form", [](http::request r, http::response_writer w) { w.write(http::csrf::token(r)); });
    s.route("POST /act", [](http::request r, http::response_writer w) -> async::task<> {
        auto f = co_await r.async_form();
        w.write("done " + (f ? f->get("item") : sgcl::string("?")));
    });
    auto page = record(s, "GET", "/form");
    const std::string token = page.body;
    EXPECT_EQ(token.size(), 43u);   // 256 bits, base64url
    const std::string id = set_cookie(page.fields, "__Host-session");
    ASSERT_FALSE(id.empty());   // the token lives in the session
    const std::string cookie = "__Host-session=" + id;
    EXPECT_EQ(record(s, "GET", "/form", {{"Cookie", cookie}}).body, token);   // the same while the session lasts
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}}).body, "done ");   // no form: no fields
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token + "x"}}).status, 403);
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", cookie}}).status, 403);
    EXPECT_EQ(record(s, "POST", "/act", {{"X-CSRF-Token", token}}).status, 403);   // another session: no token of its
    // in a urlencoded form's field: the body read for it, form() gives the fields after
    auto by_form = record(s, "POST", "/act", {{"Cookie", cookie}, {"Content-Type", "application/x-www-form-urlencoded"}},
                          ("item=book&csrf_token=" + token).c_str());
    EXPECT_EQ(by_form.status, 200);
    EXPECT_EQ(by_form.body, "done book");
    auto bad_form = record(s, "POST", "/act", {{"Cookie", cookie}, {"Content-Type", "application/x-www-form-urlencoded"}},
                           "item=book&csrf_token=nope");
    EXPECT_EQ(bad_form.status, 403);
    // the origin check comes first
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}, {"Sec-Fetch-Site", "cross-site"}}).status, 403);
    // without a sessions middleware: the program's mistake, a 500
    http::server bare;
    bare.on_error = [](const sgcl::string&) {};
    bare.use(http::csrf({.kind = http::csrf::tokens::synchronizer}));
    bare.route("GET /x", [](http::request, http::response_writer w) { w.write("x"); });
    Running run(bare);
    http::client c;
    auto broken = c.get(run.url("/x"));
    ASSERT_TRUE(broken);
    EXPECT_EQ(broken->status(), 500);
    (void)broken->text();
}

TEST(HttpCsrf_Tests, DoubleSubmitTokens) {
    auto key = crypto::random::secret(32);
    http::server s;
    s.use(http::csrf(key, {.kind = http::csrf::tokens::double_submit, .deny = [](const http::request&, http::response_writer& w) {
                               w.set_status(400);
                               w.write("refused");
                           }}));
    s.route("GET /form", [](http::request r, http::response_writer w) { w.write(http::csrf::token(r)); });
    s.route("POST /act", [](http::request, http::response_writer w) { w.write("done"); });
    auto page = record(s, "GET", "/form");
    const std::string token = page.body;
    std::string attrs;
    EXPECT_EQ(set_cookie(page.fields, "__Host-csrf", &attrs), token);
    EXPECT_NE(attrs.find("Secure"), std::string::npos);
    EXPECT_NE(attrs.find("HttpOnly"), std::string::npos);
    const std::string cookie = "__Host-csrf=" + token;
    EXPECT_EQ(record(s, "GET", "/form", {{"Cookie", cookie}}).body, token);   // the cookie's token again, no new cookie
    EXPECT_FALSE(record(s, "GET", "/form", {{"Cookie", cookie}}).fields.contains("Set-Cookie"));
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}}).body, "done");
    auto mismatch = record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", "other"}});
    EXPECT_EQ(mismatch.status, 400);
    EXPECT_EQ(mismatch.body, "refused");
    // a cookie not signed by the key: refused even when the field matches it
    const std::string forged = "abc.def";
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", "__Host-csrf=" + forged}, {"X-CSRF-Token", forged}}).status, 400);
    // another csrf of the same key takes the cookie (two processes behind one name)
    http::server twin;
    twin.use(http::csrf(key, {.kind = http::csrf::tokens::double_submit}));
    twin.route("POST /act", [](http::request, http::response_writer w) { w.write("done"); });
    EXPECT_EQ(record(twin, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}}).body, "done");
    http::server stranger;
    stranger.use(http::csrf({.kind = http::csrf::tokens::double_submit}));
    stranger.route("POST /act", [](http::request, http::response_writer w) { w.write("done"); });
    EXPECT_EQ(record(stranger, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}}).status, 403);
    // no tokens: token() is ""
    http::server plain;
    plain.use(http::csrf());
    plain.route("GET /t", [](http::request r, http::response_writer w) { w.write("[" + http::csrf::token(r) + "]"); });
    EXPECT_EQ(record(plain, "GET", "/t").body, "[]");
    EXPECT_EQ(http::csrf::token(http::test_request("GET", "/")), "");   // no middleware ran
}

// close() (DESIGN 1101, RULES 3.17): the key zeroed for the handle and every
// copy (the server's included); then the middleware fails closed, whatever
// its kind of tokens: an unsafe request refused as a failed check is (the
// deny option, or 403), even with a cookie and token that held before; a
// safe one passes, token() "" and no cookie set. A second close() does
// nothing. On 347bf2d48 csrf has no close(): the test does not compile
TEST(HttpCsrf_Tests, CloseFailsClosed) {
    auto key = crypto::random::secret(32);
    http::csrf guard(key, {.kind = http::csrf::tokens::double_submit, .deny = [](const http::request&, http::response_writer& w) {
                               w.set_status(400);
                               w.write("refused");
                           }});
    http::server s;
    s.use(guard);
    s.route("GET /form", [](http::request r, http::response_writer w) { w.write("[" + http::csrf::token(r) + "]"); });
    s.route("POST /act", [](http::request, http::response_writer w) { w.write("done"); });
    auto page = record(s, "GET", "/form");
    ASSERT_GT(page.body.size(), 2u);
    const std::string token = page.body.substr(1, page.body.size() - 2);
    ASSERT_NE(token.find('.'), std::string::npos);   // random "." HMAC
    const std::string cookie = "__Host-csrf=" + token;
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}}).body, "done");
    http::csrf copy = guard;
    copy.close();
    copy.close();   // a second: nothing
    auto refused = record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}});
    EXPECT_EQ(refused.status, 400);
    EXPECT_EQ(refused.body, "refused");
    auto again = record(s, "GET", "/form");
    EXPECT_EQ(again.status, 200);
    EXPECT_EQ(again.body, "[]");
    EXPECT_FALSE(again.fields.contains("Set-Cookie"));
    guard.close();   // the original after its copy: nothing
    EXPECT_EQ(record(s, "POST", "/act", {{"Cookie", cookie}, {"X-CSRF-Token", token}}).status, 400);
    // the origin check alone and the synchronizer: closed, an unsafe request
    // that passed before is refused, 403, a safe one passes
    http::csrf origin;
    http::server o;
    o.use(origin);
    o.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
    EXPECT_EQ(record(o, "POST", "/", {{"Sec-Fetch-Site", "same-origin"}}).status, 200);
    origin.close();
    EXPECT_EQ(record(o, "POST", "/", {{"Sec-Fetch-Site", "same-origin"}}).status, 403);
    EXPECT_EQ(record(o, "GET", "/").body, "ok");
    http::csrf sync({.kind = http::csrf::tokens::synchronizer});
    http::server y;
    y.use(http::sessions::in_memory());
    y.use(sync);
    y.route("GET /form", [](http::request r, http::response_writer w) { w.write("[" + http::csrf::token(r) + "]"); });
    y.route("POST /act", [](http::request, http::response_writer w) { w.write("done"); });
    auto form = record(y, "GET", "/form");
    const std::string sync_token = form.body.substr(1, form.body.size() - 2);
    ASSERT_EQ(sync_token.size(), 43u);
    const std::string session = "__Host-session=" + set_cookie(form.fields, "__Host-session");
    EXPECT_EQ(record(y, "POST", "/act", {{"Cookie", session}, {"X-CSRF-Token", sync_token}}).body, "done");
    sync.close();
    EXPECT_EQ(record(y, "POST", "/act", {{"Cookie", session}, {"X-CSRF-Token", sync_token}}).status, 403);
    EXPECT_EQ(record(y, "GET", "/form", {{"Cookie", session}}).body, "[]");
}

// --- rate_limit ------------------------------------------------------------------------------

TEST(HttpRateLimit_Tests, PerKey) {
    async::manual_clock clock;
    clock.install();
    auto limit = http::rate_limit(1, 2);   // a token a second, two at once
    http::server s;
    s.use(limit);
    s.route("/x", [](http::request, http::response_writer w) { w.write("ok"); });
    auto from = [&](const char* ip) {
        auto req = http::test_request("GET", "/x");
        http::detail::RequestAccess::impl(req)->remote = net::endpoint::parse(sgcl::string(std::string(ip) + ":1000")).value();
        http::response_recorder rec;
        rec.serve(s, req);
        return rec;
    };
    EXPECT_EQ(from("10.0.0.1").status(), 200);
    EXPECT_EQ(from("10.0.0.1").status(), 200);
    auto refused = from("10.0.0.1");
    EXPECT_EQ(refused.status(), 429);
    EXPECT_EQ(text(refused.header("Retry-After")), "1");
    EXPECT_EQ(from("10.0.0.2").status(), 200);   // another key, another bucket
    EXPECT_EQ(limit.keys(), 2u);
    clock.advance(std::chrono::seconds(1));
    EXPECT_EQ(from("10.0.0.1").status(), 200);   // a token again
    EXPECT_EQ(from("10.0.0.1").status(), 429);
    // idle buckets dropped
    clock.advance(std::chrono::minutes(11));
    EXPECT_EQ(from("10.0.0.3").status(), 200);
    EXPECT_EQ(limit.keys(), 1u);
    clock.uninstall();
}

// The default key (DESIGN 1248): an IPv6 address counts by its /64, an
// IPv4-mapped one as its IPv4 address. One client with 100 000 addresses of
// one /64 is one bucket, so it never pushes another client's bucket out of
// the table (at the default max_keys of 100 000, it did: the other's bucket
// dropped, its limit full again)
TEST(HttpRateLimit_Tests, AnIpv6AddressCountsByItsSlash64) {
    auto limit = http::rate_limit(0, 1);   // rate 0: the burst once, never again
    http::server s;
    s.use(limit);
    s.route("/x", [](http::request, http::response_writer w) { w.write("ok"); });
    auto from = [&](const std::string& ep) {
        auto req = http::test_request("GET", "/x");
        http::detail::RequestAccess::impl(req)->remote = net::endpoint::parse(sgcl::string(ep)).value();
        http::response_recorder rec;
        rec.serve(s, req);
        return rec.status();
    };
    EXPECT_EQ(from("10.0.0.9:1000"), 200);   // the other client's bucket, its token used
    EXPECT_EQ(from("10.0.0.9:1000"), 429);
    EXPECT_EQ(from("[2001:db8:1:2::1]:1000"), 200);
    char hex[64];
    size_t refused = 0;
    for (uint32_t i = 0; i < 100000; ++i) {
        std::snprintf(hex, sizeof hex, "[2001:db8:1:2:%x:%x:%x:%x]:1000", 0xa000 + (i & 7), i >> 16, (i >> 8) & 0xff, i & 0xff);
        refused += from(hex) == 429;
    }
    EXPECT_EQ(refused, 100000u);   // every address of the /64: its one bucket
    EXPECT_EQ(limit.keys(), 2u);
    EXPECT_EQ(from("10.0.0.9:1000"), 429);   // the other's bucket kept
    EXPECT_EQ(from("[::ffff:10.0.0.9]:1000"), 429);   // its IPv4-mapped address: the same client
    EXPECT_EQ(from("[2001:db8:1:3::1]:1000"), 200);   // another /64, another client
    EXPECT_EQ(from("[::ffff:10.0.0.10]:1000"), 200);
    EXPECT_EQ(from("10.0.0.10:1000"), 429);
    EXPECT_EQ(limit.keys(), 4u);
}

TEST(HttpRateLimit_Tests, KeysOfAFieldOrTheProgram) {
    http::server s;
    s.route("/h", http::rate_limit(0, 1, {.header = "X-API-Key"}).wrap([](http::request, http::response_writer w) { w.write("h"); }));
    s.route("/k", http::rate_limit(0, 1, {.key = [](const http::request& r) { return r.query("user"); }})
                      .wrap([](http::request, http::response_writer w) { w.write("k"); }));
    auto ask = [&](const char* target, const char* key) {
        auto req = http::test_request("GET", target);
        if (key) {
            req.set_header("X-API-Key", key);
        }
        http::response_recorder rec;
        rec.serve(s, req);
        return rec.status();
    };
    EXPECT_EQ(ask("/h", "a"), 200);
    EXPECT_EQ(ask("/h", "a"), 429);   // rate 0: the burst once, never again
    EXPECT_EQ(ask("/h", "b"), 200);
    EXPECT_EQ(ask("/h", nullptr), 200);   // no field: the key ""
    EXPECT_EQ(ask("/h", nullptr), 429);
    EXPECT_EQ(ask("/k?user=ann", nullptr), 200);
    EXPECT_EQ(ask("/k?user=ann", nullptr), 429);
    EXPECT_EQ(ask("/k?user=bob", nullptr), 200);
    // at most max_keys buckets
    auto few = http::rate_limit(100, 1, {.header = "X-API-Key", .max_keys = 3});
    http::server f;
    f.use(few);
    f.route("/", [](http::request, http::response_writer w) { w.write("f"); });
    for (int i : range(10)) {
        auto req = http::test_request("GET", "/");
        req.set_header("X-API-Key", sgcl::string(std::to_string(i)));
        http::response_recorder rec;
        rec.serve(f, req);
        EXPECT_EQ(rec.status(), 200);
    }
    EXPECT_LE(few.keys(), 3u);
    EXPECT_THROW(http::rate_limit(1, 0), std::invalid_argument);
    EXPECT_THROW(http::rate_limit(-1, 1), std::invalid_argument);
    EXPECT_THROW(http::rate_limit(std::nan(""), 1), std::invalid_argument);
}
