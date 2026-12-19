//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The client's cache on any bytes (the readers parse the input's own bytes,
// or a malloc copy of exactly a piece: ASan sees past neither, as it would
// not past a managed copy): the input as a Cache-Control value (its
// directives read, the verdicts of every age taken), as a head file of a
// cache in a directory (read back, written again, read again the same),
// and as the server's answers (split at the first 0xFF: the first answer,
// then the answer to every later request) to a client with a cache asking
// the same URL three times and once with HEAD. What must hold:
//   - never a crash, never a hang;
//   - delta-seconds are -1 or within [0, 2^31]; a verdict's age is the one
//     given;
//   - a head that reads back writes the same bytes again;
//   - a response the cache served as a hit sent no request; an empty cache
//     holds no bytes;
//   - every revalidation a stale response started behind it
//     (stale-while-revalidate) has ended before the next request and
//     before the input ends, and every connection's task, once the idle
//     connections are closed, before the input ends: within a net of 30 s,
//     or the input fails with its figures.
// The server is a managed object that the dial's closure (the client's
// field) and every connection's task hold. A revalidation in the
// background dials when its task runs, after the send that served the
// stale response returned, also after the client's object is gone
// (package 1424: the server was a plain struct in this frame and the wait
// at the end counted only the dials made; on a loaded machine such a dial
// came after that wait had seen every connection ended, and its
// connection's task read the server's answers after this function had
// returned, freed or another input's). The waits below count the
// revalidations the cache has started, not only the dials made.
// SGCL_FUZZ_CACHE_DIAL_DELAY=<ms>: every dial of an input after its first
// waits so long before it connects, which puts a background
// revalidation's dial well after the send that started it, as a loaded
// machine may (the control of those waits).
// fuzz timeout: 40 (the net of a wait, 30 s, and 10 s to spare; an input's runs take milliseconds)
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/cache_fuzz.cpp)
// or the library's own driver.
#include <sgcl/net/http/http.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/cache_state.h>
#include <src/net/http/detail/cache_control.h>

#include <sgcl/async/timer.h>

#include <atomic>
#include <chrono>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // A copy of exactly the bytes in malloc memory, for a reader to parse:
    // ASan sees a read past its end, which in a managed copy (or a string's
    // spare capacity) it would not
    struct Exact {
        char* p;
        size_t n;

        explicit Exact(std::string_view v)
        : p(static_cast<char*>(std::malloc(v.size() ? v.size() : 1))), n(v.size()) {
            std::copy(v.begin(), v.end(), p);
        }

        Exact(const Exact&) = delete;
        Exact& operator=(const Exact&) = delete;

        ~Exact() {
            std::free(p);
        }

        std::string_view view() const noexcept {
            return std::string_view(p, n);
        }
    };

    // What the connections answer, and how many were made and ended; held
    // by the dial's closure and by every connection's task
    struct Server {
        string first, rest;
        std::atomic<int> dials{0};
        std::atomic<int> ended{0};
        std::atomic<int> calls{0};   // dial calls, the delay's count
        std::atomic<bool> open{true};   // false once the input has ended
        long delay_ms = 0;
    };

    async::task<> serve(net::connection c, tracked_ptr<Server> s, int n) {
        std::string got;
        vector<byte> buf(4096);   // managed: an async read keeps its buffer (DESIGN 825)
        while (got.find("\r\n\r\n") == std::string::npos) {
            auto r = co_await c.async_read(buf.as_slice());
            if (!r || *r == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf.data()), *r);
        }
        check(s->open.load());   // no connection's task outlives its input
        (void)co_await c.async_write(n == 1 ? s->first : s->rest);
        (void)co_await c.async_close();
        ++s->ended;
    }

    async::task<expected<net::connection, io::error>> dial(tracked_ptr<Server> s) {
        if (s->delay_ms > 0 && ++s->calls > 1) {
            co_await async::sleep(std::chrono::milliseconds(s->delay_ms));
        }
        auto [a, b] = net::connection::in_memory();
        async::go(serve(b, s, ++s->dials));
        co_return a;
    }

    void check_delta(int64_t v) {
        check(v == -1 || (v >= 0 && v <= 2147483648));
    }

    using Entries = vector<tracked_ptr<http::detail::CacheEntry>>;

    // the flag as the client writes it (src/net/http/client.cpp: an atomic_ref)
    bool revalidating(http::detail::CacheEntry& e) {
        return std::atomic_ref<bool>(e.revalidating.on).load();
    }

    // The entries a background revalidation works on, added to `running`:
    // the client sets the flag before the send that served the stale
    // response returns, and clears it when the revalidation's exchange and
    // its body have ended; its dial comes in between
    void note_revalidations(const http::cache& cache, Entries& running) {
        auto& st = *http::detail::CacheAccess::state(cache);
        std::lock_guard<std::mutex> g(st.lock);
        for (auto& [url, list] : st.entries) {
            for (auto& e : list) {
                if (revalidating(*e)) {
                    running.push_back(e);
                }
            }
        }
    }

    // Waits until every revalidation noted has ended (`what` = revalidations)
    // or, after them, until every connection's task has ended (`what` =
    // connections). A dial comes only from a send, which has returned, or
    // from a revalidation, whose flag drops after its last dial: with the
    // flags down no dial is still to come. A connection's task ends only
    // when the whole answer is written, and an in-memory write waits for
    // the other end's reads, so a task whose answer has bytes past what the
    // client read (past a body's length, a HEAD's body) stays in its write
    // while its connection is idle in the pool: the connections are waited
    // for only after close_idle_connections(). 30 s a net, not a measure
    // (an exchange over memory takes milliseconds; the client's own timeout
    // is 5 s a request): past it the input fails with its figures
    enum class Wait { revalidations, connections };

    void settle(const Server& s, const Entries& running, Wait what, const char* where) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;) {
            size_t busy = 0;
            for (auto& e : running) {
                busy += revalidating(*e) ? 1 : 0;
            }
            const int ended = s.ended.load();
            const int dials = s.dials.load();
            if (busy == 0 && (what == Wait::revalidations || ended >= dials)) {
                return;
            }
            if (std::chrono::steady_clock::now() > until) {
                std::fprintf(stderr, "cache_fuzz: %s: not settled in 30 s: %d dials, %d connections ended, %zu of %zu revalidations running\n",
                             where, dials, ended, busy, running.size());
                check(false);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::string_view in(reinterpret_cast<const char*>(data), size);

    // the directives, read from the input's own bytes (exactly its size, not a managed copy)
    http::detail::CacheControl cc;
    http::detail::cache_control_value(in, cc);
    for (int64_t v : {cc.max_age, cc.s_maxage, cc.min_fresh, cc.stale_while_revalidate, cc.stale_if_error}) {
        check_delta(v);
    }
    check(cc.max_stale == -1 || cc.max_stale >= 0);
    for (int64_t age : {int64_t(0), int64_t(1), int64_t(59), int64_t(60), int64_t(86400)}) {
        check(http::detail::cache_verdict(cc, cc, 60, age).age == age);
    }

    // a head file
    if (auto e = http::detail::CacheState::entry_of(in)) {
        http::detail::CacheState st;
        const std::string again = st.head_of(*e);
        Exact exact(again);
        auto back = http::detail::CacheState::entry_of(exact.view());
        check(back && st.head_of(*back) == again);
    }

    // the server's answers
    tracked_ptr<Server> s = make_tracked<Server>();
    const size_t cut = in.find('\xff');
    s->first = string(in.substr(0, cut));
    s->rest = string(cut == std::string_view::npos ? in : in.substr(cut + 1));
    if (const char* d = std::getenv("SGCL_FUZZ_CACHE_DIAL_DELAY")) {
        s->delay_ms = std::strtol(d, nullptr, 10);
    }
    Entries running;
    {
        http::client c;
        c.dial = [s](const net::url&, async::stop_token) { return dial(s); };
        c.max_redirects = 2;
        c.timeout = std::chrono::seconds(5);
        c.cache = http::cache();
        for (int k = 0; k < 4; ++k) {
            // the revalidations the sends before started ended first: their
            // dials are no dials of this request
            settle(*s, running, Wait::revalidations, "before a request");
            running.clear();
            const int before = s->dials.load();
            auto r = c.send(http::request(k == 3 ? "HEAD" : "GET", "http://cache.test/a"));
            if (r) {
                (void)r->text();
                if (r->from_cache() == http::response::cache_status::hit) {
                    check(s->dials.load() == before);
                }
            }
            note_revalidations(*c.cache, running);
        }
        if (c.cache->size() == 0) {
            check(c.cache->bytes() == 0);
        }
        // the revalidations a stale response started ended, then the idle
        // connections closed (one stays its idle_timeout, 90 s, after its
        // client is gone; a task still writing to it ends at its close),
        // then every connection's task ended, before the input does
        settle(*s, running, Wait::revalidations, "at the end");
        c.close_idle_connections();
        settle(*s, running, Wait::connections, "after closing the idle connections");
    }
    s->open.store(false);
    return 0;
}
