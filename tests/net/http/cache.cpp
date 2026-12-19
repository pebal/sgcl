//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The client's private cache (RFC 9111): the rules alone (directives, age,
// freshness, what is stored and served), then the client against a server
// of the library's that counts its requests: a fresh response served with
// none sent (HEAD too); validation by ETag and by Last-Modified (a 304
// refreshing the stored head); what is never stored (no-store, a body past
// the limit, a request with Authorization, a body not read to its end);
// Vary's variants; stale-while-revalidate with its background revalidation
// (and a second stale request while that revalidation is held at the origin);
// stale-if-error (a 503, a server gone); unsafe methods invalidating; the
// request's own directives (no-cache, max-age=0, only-if-cached); least
// recently used eviction; a cache in a directory read back by another;
// a decoded (gzip) body stored as decoded.
#include <src/net/http/detail/cache_control.h>
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async/event.h>
#include <sgcl/core/thread.h>
#include <sgcl/net/http/http.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/cache_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

using namespace sgcl;

namespace http = sgcl::net::http;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }
}

// --- the rules of RFC 9111, alone ------------------------------------------------------------

namespace {
    net::http::headers fields_of(std::initializer_list<std::pair<const char*, const char*>> f) {
        net::http::headers h;
        for (auto& x : f) {
            h.add(x.first, x.second);
        }
        return h;
    }
}

TEST(HttpCacheRules_Tests, Directives) {
    using net::http::detail::cache_control;
    auto cc = cache_control(fields_of({{"Cache-Control", "public, max-age=60, s-maxage=\"120\""}, {"Cache-Control", "no-cache=\"Set-Cookie, X\", max-age=5"}}));
    EXPECT_TRUE(cc.is_public);
    EXPECT_EQ(cc.max_age, 60);          // the first wins
    EXPECT_EQ(cc.s_maxage, 120);        // a quoted value taken
    EXPECT_FALSE(cc.no_cache);          // no-cache="fields" is about fields
    auto bad = cache_control(fields_of({{"Cache-Control", "max-age=abc, MAX-STALE, stale-while-revalidate=30, Stale-If-Error=600, no-store"}}));
    EXPECT_EQ(bad.max_age, 0);          // an invalid max-age is stale
    EXPECT_EQ(bad.max_stale, INT64_MAX);
    EXPECT_EQ(bad.stale_while_revalidate, 30);
    EXPECT_EQ(bad.stale_if_error, 600);
    EXPECT_TRUE(bad.no_store);
    EXPECT_EQ(net::http::detail::delta_seconds("99999999999"), 2147483648);
    EXPECT_EQ(net::http::detail::delta_seconds("-1"), -1);
    EXPECT_EQ(net::http::detail::delta_seconds(""), -1);
}

TEST(HttpCacheRules_Tests, AgeAndFreshness) {
    using namespace net::http::detail;
    // §4.2.3: the corrected initial age, then the time resident
    CacheTimes t{.request_time = 1000, .response_time = 1002, .date = 990, .age = 5};
    EXPECT_EQ(current_age(t, 1002), 12);   // max(1002-990, 5+2) = 12
    EXPECT_EQ(current_age(t, 1052), 62);
    auto h = fields_of({{"Date", "Tue, 14 Nov 2023 22:13:20 GMT"}, {"Expires", "Tue, 14 Nov 2023 22:23:20 GMT"}});
    auto times = cache_times(h, 1700000000, 1700000000);
    EXPECT_EQ(freshness_lifetime(h, cache_control(h), 200, times, 0.1, 86400), 600);
    auto ma = fields_of({{"Cache-Control", "max-age=30"}, {"Expires", "Tue, 14 Nov 2023 22:23:20 GMT"}});
    EXPECT_EQ(freshness_lifetime(ma, cache_control(ma), 200, times, 0.1, 86400), 30);   // max-age wins
    auto garbage = fields_of({{"Expires", "0"}});
    EXPECT_EQ(freshness_lifetime(garbage, cache_control(garbage), 200, times, 0.1, 86400), 0);   // in the past
    auto lm = fields_of({{"Date", "Tue, 14 Nov 2023 22:13:20 GMT"}, {"Last-Modified", "Tue, 14 Nov 2023 12:13:20 GMT"}});
    auto lt = cache_times(lm, 1700000000, 1700000000);
    EXPECT_EQ(freshness_lifetime(lm, cache_control(lm), 200, lt, 0.1, 86400), 3600);   // a tenth of ten hours
    EXPECT_EQ(freshness_lifetime(lm, cache_control(lm), 200, lt, 0.1, 600), 600);      // capped
    EXPECT_EQ(freshness_lifetime(lm, cache_control(lm), 302, lt, 0.1, 86400), 0);      // not heuristically cacheable
}

TEST(HttpCacheRules_Tests, StoredAndServed) {
    using namespace net::http::detail;
    net::http::headers none;
    auto plain = fields_of({});
    EXPECT_TRUE(storable("GET", 200, none, cache_control(none), plain, cache_control(plain)));
    EXPECT_FALSE(storable("POST", 200, none, cache_control(none), plain, cache_control(plain)));
    EXPECT_FALSE(storable("GET", 302, none, cache_control(none), plain, cache_control(plain)));
    auto explicit_302 = fields_of({{"Cache-Control", "max-age=60"}});
    EXPECT_TRUE(storable("GET", 302, none, cache_control(none), explicit_302, cache_control(explicit_302)));
    auto nostore = fields_of({{"Cache-Control", "no-store"}});
    EXPECT_FALSE(storable("GET", 200, none, cache_control(none), nostore, cache_control(nostore)));
    EXPECT_FALSE(storable("GET", 200, nostore, cache_control(nostore), plain, cache_control(plain)));
    auto authed = fields_of({{"Authorization", "Bearer x"}});
    EXPECT_FALSE(storable("GET", 200, authed, cache_control(authed), plain, cache_control(plain)));
    auto pub = fields_of({{"Cache-Control", "public"}});
    EXPECT_TRUE(storable("GET", 200, authed, cache_control(authed), pub, cache_control(pub)));
    auto star = fields_of({{"Vary", "Accept, *"}});
    EXPECT_FALSE(storable("GET", 200, none, cache_control(none), star, cache_control(star)));
    EXPECT_FALSE(storable("GET", 206, none, cache_control(none), plain, cache_control(plain)));
    // served: fresh, stale with swr, validate; the request's own limits
    CacheControl req, res;
    EXPECT_EQ(cache_verdict(req, res, 60, 10).use, CacheUse::fresh);
    EXPECT_EQ(cache_verdict(req, res, 60, 70).use, CacheUse::validate);
    res.stale_while_revalidate = 30;
    EXPECT_EQ(cache_verdict(req, res, 60, 70).use, CacheUse::stale_revalidating);
    EXPECT_EQ(cache_verdict(req, res, 60, 100).use, CacheUse::validate);
    res.must_revalidate = true;
    EXPECT_EQ(cache_verdict(req, res, 60, 70).use, CacheUse::validate);   // never stale
    res = CacheControl();
    res.stale_if_error = 100;
    EXPECT_TRUE(cache_verdict(req, res, 60, 120).stale_on_error);
    EXPECT_FALSE(cache_verdict(req, res, 60, 200).stale_on_error);
    req.max_age = 5;
    EXPECT_EQ(cache_verdict(req, CacheControl(), 60, 10).use, CacheUse::validate);
    req = CacheControl();
    req.min_fresh = 55;
    EXPECT_EQ(cache_verdict(req, CacheControl(), 60, 10).use, CacheUse::validate);
    req = CacheControl();
    req.max_stale = 20;
    EXPECT_EQ(cache_verdict(req, CacheControl(), 60, 75).use, CacheUse::fresh);
    req.no_cache = true;
    EXPECT_EQ(cache_verdict(req, CacheControl(), 60, 10).use, CacheUse::validate);
}

// --- the client and its cache ---------------------------------------------------------------

namespace {
    // A server whose routes count their requests and say what the cache needs
    struct Origin {
        std::atomic<int> fresh{0}, etag{0}, lm{0}, nostore{0}, vary{0}, swr{0}, sie{0}, big{0}, auth{0}, gz{0};
        std::atomic<int> validated{0};
        std::atomic<int> vary_auth{0}, vary_lang{0};
        std::atomic<int> swr_etag{0}, swr_renewed{0};
        http::server srv;

        Origin() {
            Origin* o = this;
            srv.route("GET /fresh", [o](http::request, http::response_writer w) {
                w.set_header("Cache-Control", "max-age=60");
                w.write("fresh-" + to_string(++o->fresh));
            });
            srv.route("POST /fresh", [](http::request, http::response_writer w) { w.write("posted"); });
            srv.route("GET /etag", [o](http::request r, http::response_writer w) {
                ++o->etag;
                w.set_header("Cache-Control", "no-cache");
                w.set_header("ETag", "\"v1\"");
                if (r.header("If-None-Match") == "\"v1\"") {
                    ++o->validated;
                    w.set_header("X-Renewed", "yes");
                    w.set_status(304);
                    return;
                }
                w.write("etag-" + to_string(o->etag.load()));
            });
            srv.route("GET /lm", [o](http::request r, http::response_writer w) {
                ++o->lm;
                w.set_header("Cache-Control", "max-age=0");
                w.set_header("Last-Modified", "Tue, 14 Nov 2023 12:00:00 GMT");
                if (r.header("If-Modified-Since") == "Tue, 14 Nov 2023 12:00:00 GMT") {
                    ++o->validated;
                    w.set_status(304);
                    return;
                }
                w.write("lm-" + to_string(o->lm.load()));
            });
            srv.route("GET /nostore", [o](http::request, http::response_writer w) {
                w.set_header("Cache-Control", "no-store, max-age=60");
                w.write("nostore-" + to_string(++o->nostore));
            });
            srv.route("GET /vary", [o](http::request r, http::response_writer w) {
                w.set_header("Cache-Control", "max-age=60");
                w.set_header("Vary", "Accept-Language");
                w.write(r.header("Accept-Language") + "-" + to_string(++o->vary));
            });
            srv.route("GET /swr", [o](http::request, http::response_writer w) {
                w.set_header("Cache-Control", "max-age=0, stale-while-revalidate=60");
                w.write("swr-" + to_string(++o->swr));
            });
            // stale at once and revalidated behind it; the validation
            // answered 304, which refreshes the stored entry (a copy of it)
            srv.route("GET /swr-etag", [o](http::request r, http::response_writer w) {
                w.set_header("Cache-Control", "max-age=0, stale-while-revalidate=60");
                w.set_header("ETag", "\"s1\"");
                if (r.header("If-None-Match") == "\"s1\"") {
                    ++o->swr_renewed;
                    w.set_status(304);
                    return;
                }
                w.write("swr-etag-" + to_string(++o->swr_etag));
            });
            srv.route("GET /sie", [o](http::request, http::response_writer w) {
                if (++o->sie > 1) {
                    w.set_status(503);
                    return;
                }
                w.set_header("Cache-Control", "max-age=0, stale-if-error=60");
                w.write("sie-1");
            });
            srv.route("GET /big", [o](http::request, http::response_writer w) {
                ++o->big;
                w.set_header("Cache-Control", "max-age=60");
                w.write(string(std::string(2000, 'b')));
            });
            srv.route("GET /auth", [o](http::request, http::response_writer w) {
                w.set_header("Cache-Control", "max-age=60");
                w.write("auth-" + to_string(++o->auth));
            });
            // Vary: Authorization on a shared response (§3.5: public): the
            // body names the user whose Basic value came, never the value
            srv.route("GET /vary-auth", [o](http::request r, http::response_writer w) {
                w.set_header("Cache-Control", "public, max-age=600");
                w.set_header("Vary", "Authorization");
                const sgcl::string a = r.header("Authorization");
                const char* user = a == "Basic YW5uOnB3" ? "ann" : a == "Basic Ym9iOnB3" ? "bob" : "other";   // base64 of "ann:pw" and "bob:pw" (RFC 4648 §4)
                w.write(user + ("-" + to_string(++o->vary_auth)));
            });
            srv.route("GET /vary-lang-public", [o](http::request, http::response_writer w) {
                w.set_header("Cache-Control", "public, max-age=600");
                w.set_header("Vary", "Accept-Language");
                w.write("lang-" + to_string(++o->vary_lang));
            });
        }
    };

    std::string body(const expected<http::response, io::error>& r) {
        if (!r) {
            return "error: " + text(r.error().message());
        }
        auto t = r->text();
        return t ? text(*t) : "error: " + text(t.error().message());
    }
}

TEST(HttpCache_Tests, FreshServedWithoutARequest) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    EXPECT_FALSE(c.cache);
    auto plain = c.get(ts.url() + "/fresh");
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->from_cache(), http::response::cache_status::none);   // no cache: none
    EXPECT_FALSE(plain->age());
    (void)plain->text();
    c.cache = http::cache();
    auto first = c.get(ts.url() + "/fresh");
    ASSERT_TRUE(first);
    EXPECT_EQ(first->from_cache(), http::response::cache_status::miss);
    EXPECT_EQ(body(first), "fresh-2");
    auto second = c.get(ts.url() + "/fresh");
    ASSERT_TRUE(second);
    EXPECT_EQ(second->from_cache(), http::response::cache_status::hit);
    EXPECT_EQ(body(second), "fresh-2");
    EXPECT_EQ(o.fresh.load(), 2);
    ASSERT_TRUE(second->age());
    EXPECT_FALSE(second->header("Age").empty());
    EXPECT_EQ(second->status(), 200);
    EXPECT_EQ(second->header("Cache-Control"), "max-age=60");
    // HEAD of what a GET stored: the head alone, from the cache
    auto head = c.send(http::request("HEAD", ts.url() + "/fresh"));
    ASSERT_TRUE(head);
    EXPECT_EQ(head->from_cache(), http::response::cache_status::hit);
    EXPECT_EQ(body(head), "");
    EXPECT_EQ(o.fresh.load(), 2);
    // a copy of the client shares the cache, and so does another client given it
    http::client other;
    other.cache = c.cache;
    EXPECT_EQ(body(other.get(ts.url() + "/fresh")), "fresh-2");
    EXPECT_EQ(c.cache->size(), 1u);
    EXPECT_EQ(c.cache->bytes(), 7u);
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, ValidatedByETagAndLastModified) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    EXPECT_EQ(body(c.get(ts.url() + "/etag")), "etag-1");
    auto again = c.get(ts.url() + "/etag");   // no-cache: asked again with If-None-Match, 304
    ASSERT_TRUE(again);
    EXPECT_EQ(again->from_cache(), http::response::cache_status::revalidated);
    EXPECT_EQ(again->status(), 200);
    EXPECT_EQ(again->header("X-Renewed"), "yes");   // the 304's fields merged into the stored head
    EXPECT_EQ(body(again), "etag-1");
    EXPECT_EQ(o.etag.load(), 2);
    EXPECT_EQ(body(c.get(ts.url() + "/lm")), "lm-1");
    auto lm = c.get(ts.url() + "/lm");
    ASSERT_TRUE(lm);
    EXPECT_EQ(lm->from_cache(), http::response::cache_status::revalidated);
    EXPECT_EQ(body(lm), "lm-1");
    EXPECT_EQ(o.validated.load(), 2);
    // a request with conditions of its own: the cache adds none, the 304 is the program's
    http::request own("GET", ts.url() + "/etag");
    own.set_header("If-None-Match", "\"other\"");
    auto mine = c.send(own);
    ASSERT_TRUE(mine);
    EXPECT_EQ(mine->status(), 200);
    EXPECT_EQ(body(mine), "etag-3");
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, WhatIsNotStored) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    http::cache::options opts;
    opts.max_entry_bytes = 1000;
    c.cache = http::cache(opts);
    EXPECT_EQ(body(c.get(ts.url() + "/nostore")), "nostore-1");
    EXPECT_EQ(body(c.get(ts.url() + "/nostore")), "nostore-2");
    (void)body(c.get(ts.url() + "/big"));
    (void)body(c.get(ts.url() + "/big"));
    EXPECT_EQ(o.big.load(), 2);   // past max_entry_bytes
    http::request authed("GET", ts.url() + "/auth");
    authed.set_header("Authorization", "Bearer x");
    EXPECT_EQ(body(c.send(authed)), "auth-1");
    EXPECT_EQ(body(c.send(authed)), "auth-2");   // §3.5: neither public nor must-revalidate
    auto unread = c.get(ts.url() + "/fresh");
    ASSERT_TRUE(unread);
    unread->close();   // the body not read to its end: nothing stored
    EXPECT_EQ(body(c.get(ts.url() + "/fresh")), "fresh-2");
    http::request nostore("GET", ts.url() + "/vary");
    nostore.set_header("Cache-Control", "no-store");
    (void)body(c.send(nostore));
    EXPECT_EQ(c.cache->size(), 1u);   // /fresh alone
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, VaryKeepsVariants) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    auto ask = [&](const char* lang) {
        http::request r("GET", ts.url() + "/vary");
        r.set_header("Accept-Language", lang);
        return body(c.send(r));
    };
    EXPECT_EQ(ask("pl"), "pl-1");
    EXPECT_EQ(ask("en"), "en-2");
    EXPECT_EQ(ask("pl"), "pl-1");
    EXPECT_EQ(ask("en"), "en-2");
    EXPECT_EQ(c.cache->size(), 2u);
    c.cache->erase(ts.url() + "/vary");
    EXPECT_EQ(c.cache->size(), 0u);
    EXPECT_EQ(ask("pl"), "pl-3");
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, StaleWhileRevalidate) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    EXPECT_EQ(body(c.get(ts.url() + "/swr")), "swr-1");
    auto stale = c.get(ts.url() + "/swr");   // stale at once (max-age=0): served, revalidated behind it
    ASSERT_TRUE(stale);
    EXPECT_EQ(stale->from_cache(), http::response::cache_status::stale);
    EXPECT_EQ(body(stale), "swr-1");
    (void)test_wait::eventually([&] { return o.swr.load() >= 2; });   // 30 s a net, not a measure
    EXPECT_EQ(o.swr.load(), 2);
    std::string now;
    // the background's response stored as its body ends (30 s a net, not a measure)
    for (const auto until = std::chrono::steady_clock::now() + test_wait::hang_net(); std::chrono::steady_clock::now() < until;) {
        now = body(c.get(ts.url() + "/swr"));
        if (now != "swr-1") {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_NE(now, "swr-1");
    ts.close();   // the handlers ended before the counters go
}

namespace {
    // The origin of AStaleRequestDuringTheRevalidationIsServedStaleAndStartsNone:
    // the first request answered at once, every later one counted as it
    // comes and held until the test sets `release` (the second is the
    // background revalidation the first stale answer started)
    struct HeldOrigin {
        std::atomic<int> asked{0};
        async::event revalidation_arrived;
        async::event release;
    };

    async::task<> answer_held(tracked_ptr<HeldOrigin> o, http::response_writer w) {
        const int n = ++o->asked;
        if (n >= 2) {
            o->revalidation_arrived.set();
            co_await o->release;
        }
        w.set_header("Cache-Control", "max-age=0, stale-while-revalidate=30");   // stale at once, served stale for 30 s
        w.write("held-" + to_string(n));
    }

    // The flag the client sets on an entry before the stale answer's send
    // returns and clears when its background revalidation's exchange and
    // body have ended (src/net/http/client.cpp: an atomic_ref)
    bool revalidating(const tracked_ptr<http::detail::CacheEntry>& e) {
        return std::atomic_ref<bool>(e->revalidating.on).load();
    }

    // The entries of the cache whose revalidation is running
    vector<tracked_ptr<http::detail::CacheEntry>> revalidating_entries(const http::cache& cache) {
        vector<tracked_ptr<http::detail::CacheEntry>> running;
        auto& st = *http::detail::CacheAccess::state(cache);
        std::lock_guard<std::mutex> g(st.lock);
        for (auto& [url, list] : st.entries) {
            for (auto& e : list) {
                if (revalidating(e)) {
                    running.push_back(e);
                }
            }
        }
        return running;
    }
}

// A second stale request for an entry while the background revalidation
// the first one started is held at the origin (its handler waits for the
// test's event): what the cache's page says of stale-while-revalidate
// ("serves it at once and asks behind it") holds for it too, and the
// revalidation running is not started again. The second request is served
// the stored response at once, stale, the origin asked no more; once the
// held revalidation ends, the entry is its answer. HttpCache_Tests.
// StaleWhileRevalidate above meets this overlap only when scheduling
// brings it; here the hold makes it
TEST(HttpCache_Tests, AStaleRequestDuringTheRevalidationIsServedStaleAndStartsNone) {
    tracked_ptr<HeldOrigin> o = make_tracked<HeldOrigin>();
    http::server srv;
    srv.route("GET /held", [o](http::request, http::response_writer w) { return answer_held(o, w); });
    http::test_server ts(srv);
    http::client c = ts.client();
    c.cache = http::cache();
    const sgcl::string url = ts.url() + "/held";
    EXPECT_EQ(body(c.get(url)), "held-1");   // stored
    auto first = c.get(url);                 // stale: served, revalidated behind it
    ASSERT_TRUE(first) << first.error().message();
    EXPECT_EQ(first->from_cache(), http::response::cache_status::stale);
    EXPECT_EQ(body(first), "held-1");
    // the revalidation at the origin, held there (30 s a net, not a measure)
    ASSERT_TRUE(test_wait::eventually([&] { return o->revalidation_arrived.is_set(); })) << "the background revalidation never reached the origin";
    const auto running = revalidating_entries(*c.cache);
    ASSERT_EQ(running.size(), 1u) << "the entry under revalidation";
    // the second stale request while the revalidation is held
    auto second = c.get(url);
    ASSERT_TRUE(second) << second.error().message();
    EXPECT_EQ(second->from_cache(), http::response::cache_status::stale);
    EXPECT_EQ(body(second), "held-1");       // the stored response: the revalidation has not ended
    EXPECT_TRUE(revalidating(running[0]));
    o->release.set();
    // the revalidation ends (30 s a net, not a measure): no other request
    // came to the origin, the second one started none of its own
    EXPECT_TRUE(test_wait::eventually([&] { return !revalidating(running[0]); })) << "the held revalidation did not end";
    EXPECT_EQ(o->asked.load(), 2) << "a revalidation more than the one held";
    // the entry is the revalidation's answer (stale at once again: served,
    // and revalidated behind it, the origin answering at once now)
    auto after = c.get(url);
    ASSERT_TRUE(after) << after.error().message();
    EXPECT_EQ(after->from_cache(), http::response::cache_status::stale);
    EXPECT_EQ(body(after), "held-2");
    EXPECT_TRUE(test_wait::eventually([&] { return revalidating_entries(*c.cache).empty(); })) << "the last revalidation did not end";
    EXPECT_EQ(o->asked.load(), 3);
    ts.close();   // the handlers ended before the origin goes
}

// Stale requests for one entry from many threads while the background
// revalidations' 304s refresh it (DESIGN 1423): a refresh copies the entry
// whose revalidating flag the sends exchange (std::atomic_ref) and whose
// use the sends' lookups write under the cache's lock. The copy read both
// as plain words before, data races by the memory model with no effect a
// program saw (the copy's flag was set false at once, its use by its
// store); the copy now reads neither (CacheRevalidating, CacheLastUse). Run
// once under the thread sanitizer on each side for the package
// (agent-tsan): no report on either, the old side's one run spent 27
// minutes in a stall of the scheduler; the fix rests on the accesses.
// Here every answer is the stored body and some refresh ran
TEST(HttpCache_Tests, StaleRequestsWhileARefreshIsStoredMeetNoRace) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    const sgcl::string url = ts.url() + "/swr-etag";
    ASSERT_EQ(body(c.get(url)), "swr-etag-1");
    const unsigned threads = std::max(8u, std::thread::hardware_concurrency());
    std::atomic<int> wrong{0};   // plain data from the threads, never a handle (pitfall 11)
    std::vector<sgcl::thread> all;
    for (unsigned t = 0; t < threads; ++t) {
        all.emplace_back([cache = c.cache, url, &wrong] {
            http::client own;   // a client of its own, the cache shared
            own.cache = cache;
            for (int i = 0; i < 40; ++i) {
                if (body(own.get(url)) != "swr-etag-1") {
                    ++wrong;
                }
            }
        });
    }
    for (auto& t : all) {
        t.join();
    }
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_EQ(o.swr_etag.load(), 1) << "the body sent once: every revalidation answered 304";
    (void)test_wait::eventually([&] { return o.swr_renewed.load() >= 1; });   // 30 s a net, not a measure
    EXPECT_GE(o.swr_renewed.load(), 1);
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, StaleIfError) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    EXPECT_EQ(body(c.get(ts.url() + "/sie")), "sie-1");
    auto failed = c.get(ts.url() + "/sie");   // 503: the stored one instead
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->from_cache(), http::response::cache_status::stale);
    EXPECT_EQ(failed->status(), 200);
    EXPECT_EQ(body(failed), "sie-1");
    EXPECT_EQ(o.sie.load(), 2);
    // a server gone: the stored one too
    c.cache->clear();
    http::client d;
    d.cache = http::cache();
    {
        Origin p;
        http::test_server gone(p.srv);
        EXPECT_EQ(body(d.get(gone.url() + "/sie")), "sie-1");
        sgcl::string url = gone.url() + "/sie";
        gone.close();
        auto down = d.get(url);
        ASSERT_TRUE(down);
        EXPECT_EQ(down->from_cache(), http::response::cache_status::stale);
        EXPECT_EQ(body(down), "sie-1");
    }
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, UnsafeMethodsInvalidate) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    EXPECT_EQ(body(c.get(ts.url() + "/fresh")), "fresh-1");
    EXPECT_EQ(body(c.post(ts.url() + "/fresh", "text/plain", "x")), "posted");
    EXPECT_EQ(c.cache->size(), 0u);
    EXPECT_EQ(body(c.get(ts.url() + "/fresh")), "fresh-2");
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, RequestDirectives) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    http::request only("GET", ts.url() + "/fresh");
    only.set_header("Cache-Control", "only-if-cached");
    auto none = c.send(only);   // nothing stored: 504, nothing sent
    ASSERT_TRUE(none);
    EXPECT_EQ(none->status(), 504);
    EXPECT_EQ(o.fresh.load(), 0);
    EXPECT_EQ(body(c.get(ts.url() + "/fresh")), "fresh-1");
    EXPECT_EQ(body(c.send(only)), "fresh-1");
    http::request nocache("GET", ts.url() + "/fresh");
    nocache.set_header("Cache-Control", "no-cache");   // validated: no validator, so asked whole
    EXPECT_EQ(body(c.send(nocache)), "fresh-2");
    http::request young("GET", ts.url() + "/fresh");
    young.set_header("Cache-Control", "max-age=0");   // §5.2.1.1: an age of 0 is still within it
    EXPECT_EQ(body(c.send(young)), "fresh-2");
    http::request older("GET", ts.url() + "/fresh");
    older.set_header("Cache-Control", "min-fresh=120");   // fresh for 60 s at most: asked again
    EXPECT_EQ(body(c.send(older)), "fresh-3");
    EXPECT_EQ(body(c.get(ts.url() + "/fresh")), "fresh-3");
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, LeastRecentlyUsed) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    http::cache::options opts;
    opts.max_bytes = 2500;
    c.cache = http::cache(opts);
    auto ask = [&](const char* lang) {
        http::request r("GET", ts.url() + "/vary");
        r.set_header("Accept-Language", string(std::string(1000, lang[0])));
        return c.send(r);
    };
    (void)body(ask("a"));
    (void)body(ask("b"));
    (void)body(ask("a"));   // a used last
    (void)body(ask("c"));   // past 2500: b goes
    EXPECT_EQ(c.cache->size(), 2u);
    EXPECT_EQ(ask("a")->from_cache(), http::response::cache_status::hit);
    EXPECT_EQ(ask("b")->from_cache(), http::response::cache_status::miss);
    c.cache->clear();
    EXPECT_EQ(c.cache->size(), 0u);
    EXPECT_EQ(c.cache->bytes(), 0u);
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, OnDisk) {
    Origin o;
    http::test_server ts(o.srv);
    auto dir = sgcl_test::temp_root() / ("sgcl_http_cache_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    sgcl::string d = sgcl::string(dir.string());
    {
        auto store = http::cache::on_disk(d);
        ASSERT_TRUE(store);
        http::client c;
        c.cache = *store;
        EXPECT_EQ(body(c.get(ts.url() + "/fresh")), "fresh-1");
        EXPECT_EQ(body(c.get(ts.url() + "/etag")), "etag-1");
        EXPECT_EQ(c.cache->size(), 2u);
    }
    std::filesystem::path junk = dir / "0000.head";
    std::FILE* f = std::fopen(junk.c_str(), "w");
    std::fputs("not a head", f);
    std::fclose(f);
    auto again = http::cache::on_disk(d);   // another cache of the directory: the entries read back, the junk removed
    ASSERT_TRUE(again);
    EXPECT_EQ(again->size(), 2u);
    EXPECT_FALSE(std::filesystem::exists(junk));
    http::client c;
    c.cache = *again;
    auto hit = c.get(ts.url() + "/fresh");
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->from_cache(), http::response::cache_status::hit);
    EXPECT_EQ(body(hit), "fresh-1");
    auto renewed = c.get(ts.url() + "/etag");
    ASSERT_TRUE(renewed);
    EXPECT_EQ(renewed->from_cache(), http::response::cache_status::revalidated);
    EXPECT_EQ(body(renewed), "etag-1");
    auto third = http::cache::on_disk(d);
    ASSERT_TRUE(third);
    http::client e;
    e.cache = *third;
    EXPECT_EQ(e.get(ts.url() + "/etag")->header("X-Renewed"), "yes");   // the 304's head written back
    third->erase(ts.url() + "/fresh");
    EXPECT_EQ(third->size(), 1u);
    third->clear();
    size_t files = 0;
    for (auto& entry : std::filesystem::directory_iterator(dir)) {
        (void)entry;
        ++files;
    }
    EXPECT_EQ(files, 0u);
    std::filesystem::remove_all(dir);
    EXPECT_FALSE(http::cache::on_disk("/dev/null/x"));
    ts.close();   // the handlers ended before the counters go
}

TEST(HttpCache_Tests, DecodedBodyStored) {
    http::server srv;
    std::atomic<int> asked{0};
    srv.use(http::compression());
    srv.route("GET /json", [&asked](http::request, http::response_writer w) {
        ++asked;
        w.set_header("Content-Type", "application/json");
        w.set_header("Cache-Control", "max-age=60");
        w.write(string(std::string(4000, 'j')));
    });
    http::test_server ts(srv);
    http::client c;
    c.cache = http::cache();
    auto first = c.get(ts.url() + "/json");
    ASSERT_TRUE(first);
    EXPECT_TRUE(first->uncompressed());
    EXPECT_EQ(body(first).size(), 4000u);
    auto second = c.get(ts.url() + "/json");
    ASSERT_TRUE(second);
    EXPECT_EQ(second->from_cache(), http::response::cache_status::hit);
    EXPECT_TRUE(second->uncompressed());
    EXPECT_TRUE(second->header("Content-Encoding").empty());
    EXPECT_EQ(body(second), std::string(4000, 'j'));
    EXPECT_EQ(asked.load(), 1);
    ts.close();   // the handlers ended before the counters go
}

// A head file of another program, or a damaged one, is read, not trusted:
// a number past INT64_MAX (19 digits fit the field) or "-" alone is no
// number, and the entry does not read back; INT64_MAX does, and a
// negative number within the field's 19 characters
TEST(HttpCacheRules_Tests, HeadNumbersPastInt64) {
    using http::detail::CacheState;
    auto head = [](const std::string& request_time) {
        auto field = [](const std::string& v) {
            return std::to_string(v.size()) + ":" + v + "\n";
        };
        return std::string(CacheState::HeadMagic) + field("http://h/") + field("0") + field("200") + field(request_time) + field("0") + field("0") +
               field("0") + field("0");
    };
    EXPECT_TRUE(CacheState::entry_of(head("0")));
    EXPECT_TRUE(CacheState::entry_of(head("-1")));
    EXPECT_TRUE(CacheState::entry_of(head("9223372036854775807")));
    EXPECT_TRUE(CacheState::entry_of(head("-999999999999999999")));
    EXPECT_FALSE(CacheState::entry_of(head("-9223372036854775807")));   // 20 characters: past the field
    EXPECT_FALSE(CacheState::entry_of(head("9223372036854775808")));
    EXPECT_FALSE(CacheState::entry_of(head("9999999999999999999")));
    EXPECT_FALSE(CacheState::entry_of(head("-9999999999999999999")));
    EXPECT_FALSE(CacheState::entry_of(head("-")));
    EXPECT_FALSE(CacheState::entry_of(head("1-")));
    EXPECT_FALSE(CacheState::entry_of(head("99999999999999999999")));   // 20 digits: past the field's 19
}

// --- Vary: Authorization (DESIGN 1033, review round 1, D1) -------------------------------------

namespace {
    // A request of the user, its Basic value set as the request's secret
    // (set_basic_auth) or as a field of the program's (set_header)
    http::request as_user(const sgcl::string& url, bool secret, const char* user) {
        http::request r("GET", url);
        if (secret) {
            r.set_basic_auth(user, "pw");
        } else {
            r.set_header("Authorization", std::string_view(user) == "ann" ? "Basic YW5uOnB3" : "Basic Ym9iOnB3");
        }
        return r;
    }
}

// A response varying on Authorization is a variant per credential (RFC
// 9111 §4.1), whichever form the request gives it in: the secret of
// set_basic_auth or a field. Two users, each served its own; the control,
// a Vary without authorization, serves the first user's to the second.
// On 788b07b44 the secret was not looked at (the fields alone): bob got
// ann's response
TEST(HttpCache_Tests, VaryByAuthorizationKeepsUsersApart) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    const sgcl::string url = ts.url() + "/vary-auth";
    int n = 0;
    for (const bool secret : {true, false}) {
        const char* form = secret ? "set_basic_auth" : "set_header";
        c.cache->clear();
        for (const char* user : {"ann", "bob"}) {
            auto first = c.send(as_user(url, secret, user));
            ASSERT_TRUE(first) << form;
            EXPECT_EQ(first->from_cache(), http::response::cache_status::miss) << form << " " << user;
            EXPECT_EQ(body(first), std::string(user) + "-" + std::to_string(++n)) << form;
        }
        for (const char* user : {"ann", "bob"}) {
            auto again = c.send(as_user(url, secret, user));
            ASSERT_TRUE(again) << form;
            EXPECT_EQ(again->from_cache(), http::response::cache_status::hit) << form << " " << user;
            EXPECT_EQ(body(again), std::string(user) + "-" + std::to_string(n - (std::string_view(user) == "ann" ? 1 : 0))) << form;
        }
        EXPECT_EQ(c.cache->size(), 2u) << form;
    }
    EXPECT_EQ(o.vary_auth.load(), 4);
    // the control: Vary names another field; the response is public, one variant for both
    const sgcl::string lang = ts.url() + "/vary-lang-public";
    for (const bool secret : {true, false}) {
        c.cache->clear();
        auto ann = c.send(as_user(lang, secret, "ann"));
        ASSERT_TRUE(ann);
        EXPECT_EQ(ann->from_cache(), http::response::cache_status::miss);
        const std::string first = body(ann);
        auto bob = c.send(as_user(lang, secret, "bob"));
        ASSERT_TRUE(bob);
        EXPECT_EQ(bob->from_cache(), http::response::cache_status::hit);
        EXPECT_EQ(body(bob), first);
    }
    EXPECT_EQ(o.vary_lang.load(), 2);
    ts.close();   // the handlers ended before the counters go
}

// What a variant on Authorization keeps is a keyed digest of the value
// (HMAC-SHA256 under the cache's own random key, never written anywhere),
// never the credential: the files of a cache in a directory hold neither
// user's Basic value, in either form. A cache made anew over the directory
// has another key: the entries varying on Authorization miss (asked again,
// then served), never a wrong hit; one not varying on it still hits. On
// 2a30b3ac8 the field's value was the variant's key, on disk too; on
// 788b07b44 the secret's variant was keyed by nothing and the new cache hit
TEST(HttpCache_Tests, VaryByAuthorizationKeepsNoCredential) {
    Origin o;
    http::test_server ts(o.srv);
    auto dir = sgcl_test::temp_root() / ("sgcl_http_cache_vary_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    const sgcl::string d = sgcl::string(dir.string());
    const sgcl::string url = ts.url() + "/vary-auth";
    {
        auto store = http::cache::on_disk(d);
        ASSERT_TRUE(store);
        http::client c;
        c.cache = *store;
        EXPECT_EQ(body(c.send(as_user(url, true, "ann"))), "ann-1");
        EXPECT_EQ(body(c.send(as_user(url, false, "bob"))), "bob-2");
        EXPECT_EQ(body(c.get(ts.url() + "/fresh")), "fresh-1");
        EXPECT_EQ(c.cache->size(), 3u);
    }
    size_t files = 0;
    for (auto& entry : std::filesystem::directory_iterator(dir)) {
        std::FILE* f = std::fopen(entry.path().c_str(), "rb");
        ASSERT_TRUE(f);
        std::string bytes;
        char buf[4096];
        for (size_t k; (k = std::fread(buf, 1, sizeof buf, f)) > 0;) {
            bytes.append(buf, k);
        }
        std::fclose(f);
        ++files;
        EXPECT_EQ(bytes.find("YW5uOnB3"), std::string::npos) << entry.path();
        EXPECT_EQ(bytes.find("Ym9iOnB3"), std::string::npos) << entry.path();
    }
    EXPECT_GT(files, 0u);
    auto again = http::cache::on_disk(d);   // another cache of the directory: another key
    ASSERT_TRUE(again);
    EXPECT_EQ(again->size(), 3u);
    http::client c;
    c.cache = *again;
    auto ann = c.send(as_user(url, true, "ann"));
    ASSERT_TRUE(ann);
    EXPECT_EQ(ann->from_cache(), http::response::cache_status::miss);
    EXPECT_EQ(body(ann), "ann-3");
    auto bob = c.send(as_user(url, false, "bob"));
    ASSERT_TRUE(bob);
    EXPECT_EQ(bob->from_cache(), http::response::cache_status::miss);
    EXPECT_EQ(body(bob), "bob-4");
    auto ann_again = c.send(as_user(url, true, "ann"));
    ASSERT_TRUE(ann_again);
    EXPECT_EQ(ann_again->from_cache(), http::response::cache_status::hit);
    EXPECT_EQ(body(ann_again), "ann-3");
    auto fresh = c.get(ts.url() + "/fresh");
    ASSERT_TRUE(fresh);
    EXPECT_EQ(fresh->from_cache(), http::response::cache_status::hit);
    c.cache->clear();
    std::filesystem::remove_all(dir);
    ts.close();   // the handlers ended before the counters go
}

// A request that could never be sent is refused whether or not the cache
// holds its answer (DESIGN 1033, review round 2): a fresh entry of the URL
// stored, then the same URL with a secret holding CR LF, and with a field
// holding CR LF: each refused with the error a client without a cache
// gives, the cache not asked. On 80efcd3f6 both were answered from the
// cache with 200 (the check ran on the hop, after the lookup)
TEST(HttpCache_Tests, UnsendableRequestRefusedBeforeTheCache) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c;
    c.cache = http::cache();
    http::client plain;   // no cache: the error the send gives
    const sgcl::string url = ts.url() + "/fresh";
    EXPECT_EQ(body(c.get(url)), "fresh-1");
    auto stored = c.get(url);
    ASSERT_TRUE(stored);
    EXPECT_EQ(stored->from_cache(), http::response::cache_status::hit);
    (void)body(stored);
    for (const bool secret : {true, false}) {
        const char* form = secret ? "set_authorization" : "set_header";
        http::request r("GET", url);
        if (secret) {
            r.set_authorization("x\r\ny");
        } else {
            r.set_header("X-A", "x\r\ny");
        }
        auto cached = c.send(r);
        ASSERT_FALSE(cached) << form << ": answered " << (cached ? cached->status() : 0);
        auto direct = plain.send(r);
        ASSERT_FALSE(direct) << form;
        EXPECT_EQ(cached.error().code(), std::make_error_code(std::errc::invalid_argument)) << form;
        EXPECT_EQ(text(cached.error().message()), text(direct.error().message())) << form;
        r.set_authorization(string_view());
    }
    EXPECT_EQ(o.fresh.load(), 1);   // nothing went
    ts.close();   // the handlers ended before the counters go
}
