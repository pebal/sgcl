//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The idempotency middleware: a repeat replayed (the handler run once), a
// repeat while the first runs (409, waiting on an event of the first, no
// sleep), another body under the key (422), 5xx, streamed and hijacked responses not
// kept, expiry on the manual clock, scopes, the bounds of the store, the
// field's forms and limits; through a recorder and a server.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/idempotency.h>
#include <sgcl/net/http/problem.h>
#include <sgcl/async/event.h>
#include <sgcl/async/timer.h>
#include <src/net/http/detail/server_state.h>

#include <atomic>
#include <string>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    struct Result {
        int status;
        std::string body;
        std::string replayed;
        std::string cookie;
    };

    Result post(const http::server& s, const char* key, const char* body, const char* path = "/pay", const char* auth = nullptr, bool raw_key = false) {
        auto r = http::test_request("POST", path, body);
        if (key) {
            // an sf-String as draft-07 §2.1 writes it; a key given with its
            // own quote (or raw_key) is sent as it is
            const std::string k = key[0] == '"' || raw_key ? std::string(key) : "\"" + std::string(key) + "\"";
            r.headers().add("Idempotency-Key", sgcl::string(k));
        }
        if (auth) {
            r.headers().add("Authorization", auth);
        }
        http::response_recorder rec;
        rec.serve(s, r);
        return {rec.status(), text(rec.body()), text(rec.header("Idempotent-Replayed")), text(rec.header("Set-Cookie"))};
    }

    // A server whose handler counts its runs and echoes the body it read
    http::server counting(const http::idempotency& idem, std::atomic<int>& runs, int status = 201) {
        http::server s;
        s.use(idem);
        // a task: the body read with co_await (a blocking text() on a worker
        // is Debug's assertion)
        s.route("/", [&runs, status](http::request r, http::response_writer w) -> async::task<> {
            const int n = ++runs;
            auto body = co_await r.async_text();
            w.set_status(status);
            w.add_cookie(http::cookie(sgcl::string("seen"), sgcl::string(std::to_string(n))));
            w.set_header("X-Run", sgcl::string(std::to_string(n)));
            w.write(sgcl::string("paid:") + *body);
        });
        return s;
    }
}

TEST(HttpIdempotency_Tests, ARepeatIsReplayed) {
    std::atomic<int> runs{0};
    http::idempotency idem;
    auto s = counting(idem, runs);
    auto a = post(s, "k-1", "amount=10");
    EXPECT_EQ(a.status, 201);
    EXPECT_EQ(a.body, "paid:amount=10");   // the handler read the body the middleware had read
    EXPECT_EQ(a.replayed, "");
    auto b = post(s, "k-1", "amount=10");
    EXPECT_EQ(b.status, 201);
    EXPECT_EQ(b.body, "paid:amount=10");
    EXPECT_EQ(b.replayed, "true");
    EXPECT_EQ(b.cookie, "");               // Set-Cookie is the first response's alone
    EXPECT_EQ(runs.load(), 1);
    // a quoted key (an sf-string) is the same key
    EXPECT_EQ(post(s, "\"k-1\"", "amount=10").replayed, "true");
    // another key runs
    EXPECT_EQ(post(s, "k-2", "amount=10").replayed, "");
    EXPECT_EQ(runs.load(), 2);
    EXPECT_EQ(idem.keys(), 2u);
}

TEST(HttpIdempotency_Tests, AnotherRequestUnderTheKeyIs422) {
    std::atomic<int> runs{0};
    http::idempotency idem;
    auto s = counting(idem, runs);
    EXPECT_EQ(post(s, "k", "amount=10").status, 201);
    auto other = post(s, "k", "amount=99");
    EXPECT_EQ(other.status, 422);
    // another operation (path) under the key: its own first request
    // (draft-07: a key is reused only with another payload of the same operation)
    auto path = post(s, "k", "amount=10", "/refund");
    EXPECT_EQ(path.status, 201);
    EXPECT_EQ(path.replayed, "");
    EXPECT_EQ(runs.load(), 2);
}

TEST(HttpIdempotency_Tests, ARepeatWhileTheFirstRunsIs409) {
    http::server s;
    s.use(http::idempotency());
    async::event inside, release;
    std::atomic<int> runs{0};
    s.route("/", [&](http::request, http::response_writer w) -> async::task<> {
        ++runs;
        inside.set();
        co_await release;
        w.write("done");
    });
    auto r1 = http::test_request("POST", "/", "x");
    r1.headers().add("Idempotency-Key", "\"same\"");
    http::response_recorder first;
    auto running = async::spawn(first.async_serve(s, r1));
    inside.wait();   // the first is in its handler
    http::response_recorder second;
    auto r2 = http::test_request("POST", "/", "x");
    r2.headers().add("Idempotency-Key", "\"same\"");
    second.serve(s, r2);
    EXPECT_EQ(second.status(), 409);
    EXPECT_EQ(second.header("Retry-After"), "1");
    EXPECT_EQ(second.header("Content-Type"), "application/problem+json");
    release.set();
    running.wait();
    EXPECT_EQ(first.status(), 200);
    EXPECT_EQ(text(first.body()), "done");
    // now answered: replayed
    http::response_recorder third;
    auto r3 = http::test_request("POST", "/", "x");
    r3.headers().add("Idempotency-Key", "\"same\"");
    third.serve(s, r3);
    EXPECT_EQ(third.header("Idempotent-Replayed"), "true");
    EXPECT_EQ(runs.load(), 1);
}

TEST(HttpIdempotency_Tests, FailuresAndStreamsAreNotKept) {
    std::atomic<int> runs{0};
    http::idempotency idem;
    auto s = counting(idem, runs, 503);
    EXPECT_EQ(post(s, "k", "a").status, 503);
    EXPECT_EQ(post(s, "k", "a").replayed, "");   // a 5xx: the key let go of, run again
    EXPECT_EQ(runs.load(), 2);
    EXPECT_EQ(idem.keys(), 0u);
    // a response past max_response: not kept
    std::atomic<int> big_runs{0};
    http::idempotency small({.max_response = 8});
    auto t = counting(small, big_runs);
    EXPECT_EQ(post(t, "k", "0123456789").status, 201);
    EXPECT_EQ(post(t, "k", "0123456789").replayed, "");
    EXPECT_EQ(big_runs.load(), 2);
    // a flushed one: not kept
    http::server f;
    f.use(http::idempotency());
    std::atomic<int> flushed{0};
    f.route("/", [&](http::request, http::response_writer w) -> async::task<> {
        ++flushed;
        w.write("part");
        (void)co_await w.async_flush();
        w.write("rest");
    });
    http::test_server ts(f);
    auto c = ts.client();
    for (int i = 0; i < 2; ++i) {
        http::request r(sgcl::string("POST"), ts.url() + "/");
        r.set_header(sgcl::string("Idempotency-Key"), sgcl::string("\"s\""));
        r.set_body(sgcl::string("b"));
        auto resp = c.send(r);
        ASSERT_TRUE(resp);
        EXPECT_EQ(text(*resp->text()), "partrest");
        EXPECT_EQ(resp->header("Idempotent-Replayed"), "");
    }
    EXPECT_EQ(flushed.load(), 2);
}

namespace {
    // A hijacked answer: the connection taken over, a raw response written, the connection closed
    async::task<> hijacked_answer(http::response_writer w) {
        auto taken = w.hijack();
        if (taken) {
            (void)co_await taken->first.async_write(sgcl::string("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nraw"));
            (void)taken->first.close();
        }
    }

    // What the hijacking handler counts, in managed memory: its runs, and its own end hook's (added after the
    // middleware's, so it runs after the key is let go of)
    struct HijackRuns {
        std::atomic<int> runs{0};
        std::atomic<int> ended{0};
    };
}

// A hijacked response is not kept, its key let go of when its handler's task has ended (the server's end hook runs on
// the hijacked path), so a retry runs again. On 612743018 the hook never ran there: the key stayed running, every
// retry a 409
TEST(HttpIdempotency_Tests, AHijackedResponseLetsItsKeyGo) {
    tracked_ptr seen = make_tracked<HijackRuns>();
    http::server s;
    http::idempotency idem;
    s.use(idem);
    s.route("POST /up", [seen](http::request, http::response_writer w) {
        seen->runs.fetch_add(1);
        http::detail::add_after_end(*http::detail::WriterAccess::impl(w), [seen](const http::detail::WriterImpl&, uint64_t) {
            seen->ended.fetch_add(1, std::memory_order_release);
        });
        return hijacked_answer(w);
    });
    http::test_server ts(s);
    auto c = ts.client();
    http::request r(sgcl::string("POST"), ts.url() + "/up");
    r.set_header(sgcl::string("Idempotency-Key"), sgcl::string("\"h\""));
    r.set_body(sgcl::string("b"));
    auto first = c.send(r);
    ASSERT_TRUE(first);
    EXPECT_EQ(text(*first->text()), "raw");
    // the condition: the first request's end hook ran; 10 s a net (RULES 7, under load)
    EXPECT_TRUE(test_wait::eventually([&] { return seen->ended.load(std::memory_order_acquire) == 1; }, std::chrono::seconds(10)));
    EXPECT_EQ(idem.keys(), 0u);
    auto again = c.send(r);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->status(), 200);   // run again, not 409
    EXPECT_EQ(text(*again->text()), "raw");
    EXPECT_EQ(seen->runs.load(), 2);
}

TEST(HttpIdempotency_Tests, KeysExpire) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs{0};
    http::idempotency idem({.keep = std::chrono::minutes(10)});
    auto s = counting(idem, runs);
    post(s, "k", "a");
    clock.advance(9min);
    EXPECT_EQ(post(s, "k", "a").replayed, "true");
    clock.advance(2min);
    EXPECT_EQ(post(s, "k", "a").replayed, "");
    EXPECT_EQ(runs.load(), 2);
}

TEST(HttpIdempotency_Tests, ScopesKeepClientsApart) {
    std::atomic<int> runs{0};
    http::idempotency idem;
    auto s = counting(idem, runs);
    post(s, "k", "a", "/pay", "Bearer alice");
    EXPECT_EQ(post(s, "k", "a", "/pay", "Bearer bob").replayed, "");
    EXPECT_EQ(post(s, "k", "a", "/pay", "Bearer alice").replayed, "true");
    EXPECT_EQ(runs.load(), 2);
    // the program's scope
    std::atomic<int> runs2{0};
    http::idempotency by_header({.scope = [](const http::request& r) { return r.header("X-Tenant"); }});
    auto t = counting(by_header, runs2);
    auto send = [&](const char* tenant) {
        auto r = http::test_request("POST", "/", "a");
        r.headers().add("Idempotency-Key", "\"k\"");
        r.headers().add("X-Tenant", tenant);
        http::response_recorder rec;
        rec.serve(t, r);
        return text(rec.header("Idempotent-Replayed"));
    };
    EXPECT_EQ(send("one"), "");
    EXPECT_EQ(send("two"), "");
    EXPECT_EQ(send("one"), "true");
}

TEST(HttpIdempotency_Tests, TheFieldsBounds) {
    std::atomic<int> runs{0};
    http::idempotency required({.required = true});
    auto s = counting(required, runs);
    EXPECT_EQ(post(s, nullptr, "a").status, 400);
    EXPECT_EQ(post(s, std::string(255, 'k').c_str(), "a").status, 201);
    EXPECT_EQ(post(s, std::string(256, 'k').c_str(), "a").status, 400);
    EXPECT_EQ(post(s, "\"\"", "a").status, 400);
    // draft-07 §2.1: an sf-String (RFC 9651 §3.3.3), its escapes \" and \\
    // read, its parameters ignored; a bare token, another escape, a control
    // character, no closing quote: 400
    EXPECT_EQ(post(s, "\"a\\\"b\"", "a").status, 201);
    EXPECT_EQ(post(s, "\"a\\\"b\";p=1", "a").replayed, "true");    // the same key, its parameter aside
    EXPECT_EQ(post(s, "bare-token", "a", "/pay", nullptr, true).status, 400);
    EXPECT_EQ(post(s, "\"a\\nb\"", "a").status, 400);
    EXPECT_EQ(post(s, "\"open", "a").status, 400);
    EXPECT_EQ(post(s, "\"tab\there\"", "a").status, 400);
    EXPECT_EQ(post(s, "\"k\" junk", "a").status, 400);
    EXPECT_EQ(runs.load(), 2);
    // other methods untouched; not required: no key, no store
    http::idempotency optional_key;
    std::atomic<int> runs2{0};
    auto t = counting(optional_key, runs2);
    EXPECT_EQ(post(t, nullptr, "a").status, 201);
    EXPECT_EQ(post(t, nullptr, "a").status, 201);
    auto g = http::test_request("GET", "/");
    g.headers().add("Idempotency-Key", "\"k\"");
    http::response_recorder rec;
    rec.serve(t, g);
    EXPECT_EQ(runs2.load(), 3);
    EXPECT_EQ(optional_key.keys(), 0u);
}

TEST(HttpIdempotency_Tests, TheDraftsProblems) {
    // draft-07 §2.7: 400, 422, 409 problems with its titles; the program's
    // documentation as their type and a Link (rel="describedby")
    std::atomic<int> runs{0};
    http::idempotency idem({.required = true, .documentation = "https://developer.example.com/idempotency"});
    auto s = counting(idem, runs);
    auto missing = http::test_request("POST", "/pay", "a");
    http::response_recorder rec;
    rec.serve(s, missing);
    EXPECT_EQ(rec.status(), 400);
    auto pm = http::problem::parse(rec.body());
    ASSERT_TRUE(pm);
    EXPECT_EQ(pm->type, "https://developer.example.com/idempotency");
    EXPECT_EQ(pm->title, "Idempotency-Key is missing");
    EXPECT_EQ(rec.header("Link"), "<https://developer.example.com/idempotency>; rel=\"describedby\"; type=\"text/html\"");
    post(s, "k", "one");
    auto reuse = http::test_request("POST", "/pay", "two");
    reuse.headers().add("Idempotency-Key", "\"k\"");
    http::response_recorder r2;
    r2.serve(s, reuse);
    EXPECT_EQ(r2.status(), 422);
    EXPECT_EQ(http::problem::parse(r2.body())->title, "Idempotency-Key is already used");
}

TEST(HttpIdempotency_Tests, TheStoreIsBounded) {
    // max_keys: an entry weighs max_bytes / max_keys and its response, so
    // the count stays near max_keys whatever the keys a client turns over
    std::atomic<int> runs{0};
    http::idempotency idem({.max_keys = 50, .max_bytes = 50 * 4096});
    auto s = counting(idem, runs);
    for (int i = 0; i < 2000; ++i) {
        post(s, ("k" + std::to_string(i)).c_str(), "a");
    }
    EXPECT_LE(idem.keys(), 50u);
    EXPECT_GE(idem.keys(), 25u);
    // max_bytes: large responses take the place of many keys
    std::atomic<int> runs2{0};
    http::idempotency heavy({.max_keys = 100000, .max_bytes = 64 * 1024});
    http::server h;
    h.use(heavy);
    h.route("/", [&](http::request, http::response_writer w) {
        ++runs2;
        w.write(sgcl::string(std::string(8000, 'x')));
    });
    for (int i = 0; i < 200; ++i) {
        post(h, ("k" + std::to_string(i)).c_str(), "a");
    }
    EXPECT_LE(heavy.keys(), 8u);   // 64 KiB / 8 KB
}

// L2 of the review (c1-g4a-2026-10-19): a key whose request runs is never
// given up to the store's bound: another client turning over many keys of
// its own while it runs leaves it, so a retry is 409, not a second run
TEST(HttpIdempotency_Tests, ARunningKeyOutlastsTheBound) {
    http::server s;
    s.use(http::idempotency({.max_keys = 4, .max_bytes = 4 * 4096, .scope = [](const http::request& r) { return r.header("X-Client"); }}));
    async::event inside, release;
    std::atomic<int> runs{0};
    s.route("/", [&](http::request r, http::response_writer w) -> async::task<> {
        if (r.header("X-Client") == "alice" && ++runs == 1) {
            inside.set();
            co_await release;
        }
        w.write("done");
    });
    auto send = [&](const char* client, const std::string& key) {
        auto r = http::test_request("POST", "/", "x");
        r.headers().add("Idempotency-Key", sgcl::string("\"" + key + "\""));
        r.headers().add("X-Client", client);
        return r;
    };
    http::response_recorder first;
    auto running = async::spawn(first.async_serve(s, send("alice", "pay")));
    inside.wait();
    for (int i = 0; i < 200; ++i) {
        http::response_recorder other;
        other.serve(s, send("mallory", "k" + std::to_string(i)));
    }
    http::response_recorder retry;
    retry.serve(s, send("alice", "pay"));
    EXPECT_EQ(retry.status(), 409);
    release.set();
    running.wait();
    EXPECT_EQ(first.status(), 200);
    EXPECT_EQ(runs.load(), 1);
}

// FIX 3 (the re-review's L2): a client's answered keys are bounded by its
// own share (max_keys_per_client, and as much of max_bytes): past it its
// own oldest go, never another client's. Mallory turns over 1500 keys in a
// store of 1000; alice's answered key is still replayed
TEST(HttpIdempotency_Tests, AClientsKeysPushOutOnlyItsOwn) {
    std::atomic<int> runs{0};
    http::idempotency idem({.max_keys = 1000, .max_keys_per_client = 10, .max_bytes = 1000 * 4096});
    auto s = counting(idem, runs);
    EXPECT_EQ(post(s, "pay", "a", "/pay", "Bearer alice").replayed, "");
    for (int i = 0; i < 1500; ++i) {
        post(s, ("k" + std::to_string(i)).c_str(), "a", "/pay", "Bearer mallory");
    }
    EXPECT_EQ(post(s, "pay", "a", "/pay", "Bearer alice").replayed, "true");
    EXPECT_LE(idem.keys(), 11u);   // mallory's 10 and alice's 1
    // mallory's newest kept, its oldest given up
    EXPECT_EQ(post(s, "k1499", "a", "/pay", "Bearer mallory").replayed, "true");
    const int before = runs.load();
    EXPECT_EQ(post(s, "k0", "a", "/pay", "Bearer mallory").replayed, "");
    EXPECT_EQ(runs.load(), before + 1);
}

// What a kept key costs: n POSTs with their own keys, each kept. The
// managed meter counts what was allocated (no collection between): per key
// the request's own objects (the request, its fields, the writer, the
// recorder: garbage the collector has not taken yet) and what the store
// keeps (the entry, the key, the response's fields and 2 bytes of body, the
// cache's node and the box of its re-weighing put, the client's record of
// it). Measured in Debug once: 3060 B a key in all (FIX 4); bound 4096
TEST(HttpIdempotency_Tests, MemoryPerKeyMemoryLinear) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    auto gen = [](size_t n) {
        return n;
    };
    EXPECT_MEMORY_LINEAR(gen,
                         [](size_t n) {
                             http::idempotency idem;
                             http::server s;
                             s.use(idem);
                             s.route("/", [](http::request, http::response_writer w) {
                                 w.write("ok");
                             });
                             for (size_t i = 0; i < n; ++i) {
                                 auto r = http::test_request("POST", "/");
                                 r.headers().add("Idempotency-Key", sgcl::string("\"key-" + std::to_string(i) + "\""));
                                 http::response_recorder rec;
                                 rec.serve(s, r);
                             }
                             return idem.keys();
                         },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 4096, .allocated_per_unit = 4096});
}

namespace {
    // The managed bytes of the live objects after full collections (the
    // garbage of the requests gone, what the store and its accounts hold
    // left): each object's and buffer's slot, as the type statistics count
    // it (live_bytes of the statistics counts whole pages)
    size_t live_after_collection() {
        collector::force_collect(true);
        size_t n = 0;
        for (auto& t : collector::get_type_statistics()) {
            n += t.live_bytes;
        }
        return n;
    }

    // `clients` clients, each one key answered with `kib` KiB, through a
    // middleware of max_keys 1000 and max_bytes 4 MB: the managed bytes it
    // leaves alive. by_header: a client is its X-Client (the program's
    // scope, a stable identity); else the default scope with a new
    // Authorization value per request
    size_t live_bytes_of_many_clients(int clients, size_t kib, bool by_header) {
        http::idempotency_options o{.max_keys = 1000, .max_bytes = 1000 * 4096};
        if (by_header) {
            o.scope = [](const http::request& r) { return r.header("X-Client"); };
        }
        http::idempotency idem(o);
        http::server s;
        s.use(idem);
        const sgcl::string big(std::string(kib << 10, 'r'));
        s.route("/", [&big](http::request r, http::response_writer w) -> async::task<> {
            (void)co_await r.async_bytes();
            w.write(big);
        });
        const size_t before = live_after_collection();
        for (int i = 0; i < clients; ++i) {
            auto r = http::test_request("POST", "/", "x");
            r.headers().add(by_header ? "X-Client" : "Authorization", sgcl::string("client-" + std::to_string(i)));
            r.headers().add("Idempotency-Key", "\"k\"");
            http::response_recorder rec;
            rec.serve(s, r);
            EXPECT_EQ(rec.status(), 200);
        }
        const size_t after = live_after_collection();
        return after > before ? after - before : 0;
    }
}

// N1 of the FIX 3 check (reviews/c1-g4a-2026-10-19.md): the clients'
// accounts held a reference to every answered entry, so the responses the
// store had given up stayed alive: 2000 clients x 60 KiB (each in a slot of
// 64 KiB) kept ~131 MB alive against max_bytes 4 MB. Now the accounts hold
// a key and two numbers per answered key: the live bytes stay within
// max_bytes and a slack of half of it (the bodies' slots past their bytes,
// 1/16; the store's nodes; the 2000 clients' records, ~250 B each; the
// compaction's allowance, max_bytes / 8). A warm-up first (pitfall 21).
// Measured on the final code (Release): 4.43-4.50 MB by X-Client,
// 4.52-4.65 MB by Authorization; on ed0129a1c: 137.8 MB, 137.9 MB
TEST(HttpIdempotency_Tests, ManyClientsStayWithinMaxBytes) {
    (void)live_bytes_of_many_clients(10, 1, true);
    const size_t bound = 1000 * 4096 + 1000 * 4096 / 2;
    const size_t by_header = live_bytes_of_many_clients(2000, 60, true);
    EXPECT_LE(by_header, bound) << by_header << " managed bytes alive by X-Client";
    const size_t by_auth = live_bytes_of_many_clients(2000, 60, false);
    EXPECT_LE(by_auth, bound) << by_auth << " managed bytes alive by Authorization";
}

// The accounts look entries up without touching them: before, a client's
// keep refreshed its oldest key's recency (and counted a hit), so alice's
// older key outlived her newer one. A store of three: alice's a1 and a2,
// bob's b1, then bob's b2 gives up the least recently used, a1
TEST(HttpIdempotency_Tests, TheAccountsLeaveTheRecencyAlone) {
    std::atomic<int> runs{0};
    http::idempotency idem({.max_keys = 4, .max_bytes = 4 * 4096});   // an entry weighs 4096 and its response: three fit
    auto s = counting(idem, runs);
    post(s, "a1", "a", "/pay", "Bearer alice");
    post(s, "a2", "a", "/pay", "Bearer alice");
    post(s, "b1", "a", "/pay", "Bearer bob");
    EXPECT_EQ(idem.keys(), 3u);
    post(s, "b2", "a", "/pay", "Bearer bob");
    EXPECT_EQ(idem.keys(), 3u);
    EXPECT_EQ(post(s, "a2", "a", "/pay", "Bearer alice").replayed, "true");   // ed0129a1c: "" (a2 given up, a1 refreshed by the account)
    EXPECT_EQ(post(s, "b1", "a", "/pay", "Bearer bob").replayed, "true");
    EXPECT_EQ(runs.load(), 4);
}

// A request the application rejected as unauthenticated or forbidden is
// not kept: the key let go of, so that a client's retry with its
// credentials runs (and an attacker's 401s weigh nothing in the store)
TEST(HttpIdempotency_Tests, RejectedAsUnauthenticatedIsNotKept) {
    for (int code : {401, 403}) {
        std::atomic<int> runs{0};
        http::idempotency idem;
        auto s = counting(idem, runs, code);
        EXPECT_EQ(post(s, "k", "a").status, code);
        EXPECT_EQ(post(s, "k", "a").replayed, "");   // ed0129a1c: "true"
        EXPECT_EQ(runs.load(), 2) << code;
        EXPECT_EQ(idem.keys(), 0u) << code;
    }
}
