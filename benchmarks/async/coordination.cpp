//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The async module's coordination of callers: a rate limiter,
// singleflight, retry, the semaphore's amounts and watch. One case
// per run; prints one line, ns per operation, for compare.sh
// (CASES=coordination). benchmarks/go/coordination is the Go side (the
// algorithms of golang.org/x/time/rate and golang.org/x/sync/singleflight
// written out, the x modules not being on this machine; a retry loop of
// the same policy, Go having none).
//
//   coordination allow sgcl [n]      allow() with tokens always there (1e9 a second, a burst of 1e9), one thread
//   coordination deny sgcl [n]       allow() of an empty bucket (1 a second, burst 1, taken), one thread
//   coordination allowpar sgcl [n]   allow() from 8 threads on one bucket with tokens always there, per call
//   coordination setlimitmany sgcl [n] [k]  k threads (2 x the cores) on one bucket, each set_limit() then allow() in
//                                    turn: per pair; the change's lock and the allowers waiting out a frozen epoch
//   coordination waitnow sgcl [n]    co_await wait() in a task with the tokens there
//   coordination paced sgcl [n]      co_await wait() in a task at 10000 a second, burst 1: per wait (100 us is exact)
//   coordination sfsolo sgcl [n]     singleflight run(key, f) on a thread, one caller, f returns at once: a call made and ended
//   coordination sftask sgcl [n]     the same, co_await in a task
//   coordination sfpar sgcl [n]      8 threads on 16 keys, f returns at once: per call
//   coordination sfmany sgcl [n] [k]  k threads (2 x the cores) on one key, f returns at once: per call; the shard's lock
//                                    under as many callers as it can have at once (RULES 7, DESIGN 1122)
//   coordination sfshared sgcl [n]   8 tasks on one key, f 2 us of work: per caller's call (most of them join)
//   coordination retryok sgcl [n]    retry(f) on a thread, f a value at once: per retry
//   coordination retrytask sgcl [n]  the same, co_await in a task
//   coordination retryfail sgcl [n]  retry(f) on a thread, f failing three times then a value, waits of zero: per retry
//   coordination semone sgcl [n]     acquire(1).wait() and release(1) on a thread, nobody waiting: per pair
//   coordination semth sgcl [n] [k]  k threads (2 x the cores) on a semaphore of 4, acquire(1).wait() and release(1):
//                                    per pair; the semaphore's lock and its waiters parked
//   coordination semweighted sgcl [n] 8 tasks taking 1 to 8 of 16 permits and giving them back: per acquire and release
//   coordination semselect sgcl [n]  select(on_acquire(1), otherwise) on a thread with permits free, the body giving its
//                                    permit back: per select (sgcl only, an A/B case: Go's Weighted is no case of a select)
//   coordination semselwait sgcl [n] semweighted through select(on_acquire(w), a channel nobody sends on): per acquire
//                                    and release (sgcl only, an A/B case)
//   coordination semsellost sgcl [n] select(on_acquire(1), otherwise) on a thread behind a waiter of all the permits, which
//                                    never fits: every select lost, its case cancelled; per select (an A/B case)
//   coordination grouplimit sgcl [n] a task_group of 8 at once, n children each yielding once: per child
//   coordination barrier sgcl [n]    4 tasks through a barrier, n phases: per phase
//   coordination poolget sgcl [n]    get() and the lease's end of an idle resource on a thread: per pair
//   coordination poolgetref sgcl [n] poolget of a resource that holds a tracked word (a pool<tracked_ptr<T>>): per pair
//   coordination poolpar sgcl [n]    16 tasks on a pool of 4, a yield while held: per get and give back
//   coordination pooltimed sgcl [n]  poolpar with get(1 h): every get that waits waits on a select of its grant and a
//                                    timeout; per get and give back (an A/B case)
//   coordination breaker sgcl [n]    a successful call through a closed circuit breaker: per call
//   coordination debounce sgcl [n]   calls of a debounce in a burst: per call
//   coordination throttle sgcl [n]   calls of a throttle in a burst: per call
//   coordination watchsend sgcl [n]  watch<long>::send on a thread, nobody waiting: per send
//   coordination watchload sgcl [n]  receiver::load() on a thread: per load
//   coordination watchpong sgcl [n]  two tasks, each waiting on changed() of the other's watch, then sending: per round trip
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/async.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace async = sgcl::async;

    // The many-threads side of the scenarios (RULES 7, DESIGN 1122): twice
    // the cores, unless the case is given its k
    unsigned many_threads(int argc, char** argv, int at) {
        if (argc > at && std::atol(argv[at]) > 0) {
            return unsigned(std::atol(argv[at]));
        }
        unsigned c = std::thread::hardware_concurrency();
        return c ? 2 * c : 16;
    }

    // k threads, each running body(n / k) on its own stack, joined
    template<class F>
    void on_threads(unsigned k, F body) {
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&body] { body(); });
        }
        for (auto& t : ts) {
            t.join();
        }
    }

    void report(const char* what, double wall, long ops) {
        std::printf("coordination %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    async::task<long> flights_solo(async::singleflight flights, long n) {
        long sum = 0;
        sgcl::string key("key");
        for (long i = 0; i < n; ++i) {
            sum += co_await flights.run(key, [i] { return i; });
        }
        co_return sum;
    }

    // The work of a shared call: 2 us of the processor, so that the
    // callers that join a call are those of the same 2 us on both sides (a
    // yield's length is the scheduler's, and Go's Gosched is not ours)
    long spin_2us() {
        auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(2);
        while (std::chrono::steady_clock::now() < until) {
        }
        return 1;
    }

    async::task<long> flights_shared(async::singleflight flights, long n) {
        long sum = 0;
        sgcl::string key("key");
        for (long i = 0; i < n; ++i) {
            sum += co_await flights.run(key, [] { return spin_2us(); });
        }
        co_return sum;
    }

    sgcl::expected<long, int> succeed(long i) {
        return i;
    }

    async::task<long> retries_in_task(long n) {
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            sum += *co_await async::retry([i] { return succeed(i); });
        }
        co_return sum;
    }

    async::task<> child_yield(std::atomic<long>& done) {
        co_await async::yield();
        ++done;
    }

    async::task<> phases(async::barrier b, long n) {
        for (long i = 0; i < n; ++i) {
            co_await b.arrive_and_wait();
        }
    }

    async::task<long> pooled(async::pool<long> p, long n, bool timed = false) {
        long k = 0;
        for (long i = 0; i < n; ++i) {
            auto r = timed ? co_await p.get(std::chrono::hours(1)) : co_await p.get();
            k += **r;
            co_await async::yield();
        }
        co_return k;
    }

    // Takes w permits and gives them back, n times
    async::task<long> weighted(async::semaphore& s, long w, long n) {
        long k = 0;
        for (long i = 0; i < n; ++i) {
            k += co_await s.acquire((size_t)w);
            s.release((size_t)w);
        }
        co_return k;
    }

    // The same through a select, beside a channel nobody sends on: the
    // case waits on the semaphore's list whenever the permits are not free
    async::task<long> weighted_select(async::semaphore& s, async::channel<void> never, long w, long n) {
        long k = 0;
        for (long i = 0; i < n; ++i) {
            k += 1 - (long)co_await async::select(s.on_acquire((size_t)w, [] {}), never.on_receive([] {}));
            s.release((size_t)w);
        }
        co_return k;
    }

    // One side of the ping-pong over two watches: waits for the other's
    // change, then sends its own
    async::task<long> pong(async::watch<long>::receiver in, async::watch<long> out, long n, bool first) {
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            if (first) {
                out.send(i);
            }
            if (!co_await in.changed()) {
                break;
            }
            sum += *in.load();
            if (!first) {
                out.send(i);
            }
        }
        co_return sum;
    }

    async::task<long> waits(async::rate_limiter lim, long n) {
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            ok += (bool)co_await lim.acquire();
        }
        co_return ok;
    }
}

int main(int argc, char** argv) {
    std::string what = argc > 1 ? argv[1] : "";
    std::string v = argc > 2 ? argv[2] : "";
    if (!bench::has_variant(v.c_str(), {"sgcl"})) {
        std::fprintf(stderr, "usage: coordination <allow|deny|allowpar|waitnow|paced|sfsolo|sftask|sfpar|sfmany|sfshared|setlimitmany|semth|retryok|retrytask|retryfail|semone|semweighted|semselect|semselwait|semsellost|grouplimit|barrier|poolget|poolgetref|poolpar|pooltimed|breaker|debounce|throttle|watchsend|watchload|watchpong> sgcl [n] [k]\n");
        return 2;
    }
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    long sum = 0;
    if (what == "allow") {
        n = n ? n : 20'000'000;
        async::rate_limiter lim(1e9, 1'000'000'000);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += lim.allow();
        }
        report("allow", bench::seconds_since(t0), n);
    } else if (what == "deny") {
        n = n ? n : 20'000'000;
        async::rate_limiter lim(1.0, 1);
        sum += lim.allow();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += lim.allow();
        }
        report("deny", bench::seconds_since(t0), n);
    } else if (what == "allowpar") {
        n = n ? n : 4'000'000;
        async::rate_limiter lim(1e9, 1'000'000'000);
        std::atomic<long> total{0};
        auto t0 = bench::Clock::now();
        {
            std::vector<std::thread> ts;
            for (int t = 0; t < 8; ++t) {
                ts.emplace_back([&] {
                    async::rate_limiter mine = lim;   // on this thread's stack: a handle never in a std::thread's closure
                    long k = 0;
                    for (long i = 0; i < n; ++i) {
                        k += mine.allow();
                    }
                    total += k;
                });
            }
            for (auto& t : ts) {
                t.join();
            }
        }
        sum += total;
        report("allowpar", bench::seconds_since(t0), 8 * n);
    } else if (what == "waitnow") {
        n = n ? n : 5'000'000;
        async::rate_limiter lim(1e9, 1'000'000'000);
        auto t0 = bench::Clock::now();
        sum += async::spawn(waits(lim, n)).wait();
        report("waitnow", bench::seconds_since(t0), n);
    } else if (what == "paced") {
        n = n ? n : 10'000;
        async::rate_limiter lim(10'000.0, 1);
        (void)lim.allow();
        auto t0 = bench::Clock::now();
        sum += async::spawn(waits(lim, n)).wait();
        report("paced", bench::seconds_since(t0), n);
    } else if (what == "sfsolo") {
        n = n ? n : 5'000'000;
        async::singleflight flights;
        sgcl::string key("key");
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += flights.run(key, [i] { return i; }).wait();
        }
        report("sfsolo", bench::seconds_since(t0), n);
    } else if (what == "sftask") {
        n = n ? n : 5'000'000;
        async::singleflight flights;
        auto t0 = bench::Clock::now();
        sum += async::spawn(flights_solo(flights, n)).wait();
        report("sftask", bench::seconds_since(t0), n);
    } else if (what == "sfpar") {
        n = n ? n : 1'000'000;
        async::singleflight flights;
        std::atomic<long> total{0};
        auto t0 = bench::Clock::now();
        {
            std::vector<std::thread> ts;
            for (int t = 0; t < 8; ++t) {
                ts.emplace_back([&, t] {
                    async::singleflight mine = flights;   // on this thread's stack
                    sgcl::string keys[16];
                    for (int k = 0; k < 16; ++k) {
                        keys[k] = sgcl::to_string(k);
                    }
                    long k = 0;
                    for (long i = 0; i < n; ++i) {
                        k += mine.run(keys[(i + t) & 15], [i] { return i; }).wait();
                    }
                    total += k;
                });
            }
            for (auto& t : ts) {
                t.join();
            }
        }
        sum += total;
        report("sfpar", bench::seconds_since(t0), 8 * n);
    } else if (what == "sfmany") {
        n = n ? n : 2'000'000;
        const unsigned k = many_threads(argc, argv, 4);
        n -= n % k;
        async::singleflight flights;
        std::atomic<long> total{0};
        auto t0 = bench::Clock::now();
        on_threads(k, [&] {
            async::singleflight mine = flights;   // on this thread's stack
            sgcl::string key("key");
            long s = 0;
            for (long i = 0; i < n / k; ++i) {
                s += mine.run(key, [i] { return i; }).wait();
            }
            total += s;
        });
        double wall = bench::seconds_since(t0);
        sum += total;
        std::printf("coordination sfmany threads=%u ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, n / wall, wall, bench::cpu_seconds());
    } else if (what == "setlimitmany") {
        n = n ? n : 1'000'000;
        const unsigned k = many_threads(argc, argv, 4);
        n -= n % k;
        async::rate_limiter lim(1e9, 1'000'000'000);
        std::atomic<long> total{0};
        auto t0 = bench::Clock::now();
        on_threads(k, [&] {
            async::rate_limiter mine = lim;   // on this thread's stack
            long s = 0;
            for (long i = 0; i < n / k; ++i) {
                mine.set_limit((i & 1) ? 1e9 : 2e9);
                s += mine.allow();
            }
            total += s;
        });
        double wall = bench::seconds_since(t0);
        sum += total;
        std::printf("coordination setlimitmany threads=%u ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, n / wall, wall, bench::cpu_seconds());
    } else if (what == "semth") {
        n = n ? n : 2'000'000;
        const unsigned k = many_threads(argc, argv, 4);
        n -= n % k;
        async::semaphore sem(4);
        std::atomic<long> total{0};
        auto t0 = bench::Clock::now();
        on_threads(k, [&] {
            long s = 0;
            for (long i = 0; i < n / k; ++i) {
                s += sem.acquire(1).wait();
                sem.release(1);
            }
            total += s;
        });
        double wall = bench::seconds_since(t0);
        sum += total;
        std::printf("coordination semth threads=%u ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, n / wall, wall, bench::cpu_seconds());
    } else if (what == "sfshared") {
        n = n ? n : 500'000;
        async::singleflight flights;
        std::vector<async::task<long>> ts;
        auto t0 = bench::Clock::now();
        for (int t = 0; t < 8; ++t) {
            ts.push_back(async::spawn(flights_shared(flights, n)));
        }
        for (auto& t : ts) {
            sum += t.wait();
        }
        report("sfshared", bench::seconds_since(t0), 8 * n);
    } else if (what == "retryok") {
        n = n ? n : 10'000'000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += *async::retry([i] { return succeed(i); }).wait();
        }
        report("retryok", bench::seconds_since(t0), n);
    } else if (what == "retrytask") {
        n = n ? n : 10'000'000;
        auto t0 = bench::Clock::now();
        sum += async::spawn(retries_in_task(n)).wait();
        report("retrytask", bench::seconds_since(t0), n);
    } else if (what == "retryfail") {
        n = n ? n : 5'000'000;
        async::retry_policy policy;
        policy.initial = sgcl::duration::zero();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            int left = 3;
            sum += *async::retry([&left, i]() -> sgcl::expected<long, int> {
                if (left-- > 0) {
                    return sgcl::unexpected(left);
                }
                return i;
            }, policy).wait();
        }
        report("retryfail", bench::seconds_since(t0), n);
    } else if (what == "semone") {
        n = n ? n : 20'000'000;
        async::semaphore s(8);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += s.acquire(1).wait();
            s.release(1);
        }
        report("semone", bench::seconds_since(t0), n);
    } else if (what == "semweighted") {
        n = n ? n : 1'000'000;
        async::semaphore s(16);
        std::vector<async::task<long>> ts;
        auto t0 = bench::Clock::now();
        for (long w = 1; w <= 8; ++w) {
            ts.push_back(async::spawn(weighted(s, w, n)));
        }
        for (auto& t : ts) {
            sum += t.wait();
        }
        report("semweighted", bench::seconds_since(t0), 8 * n);
    } else if (what == "semselect") {
        n = n ? n : 10'000'000;
        async::semaphore s(8);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += 1 - (long)async::select(s.on_acquire(1, [&s] { s.release(1); }), async::otherwise([] {})).wait();
        }
        report("semselect", bench::seconds_since(t0), n);
    } else if (what == "semselwait") {
        n = n ? n : 500'000;
        async::semaphore s(16);
        async::channel<void> never;
        std::vector<async::task<long>> ts;
        auto t0 = bench::Clock::now();
        for (long w = 1; w <= 8; ++w) {
            ts.push_back(async::spawn(weighted_select(s, never, w, n)));
        }
        for (auto& t : ts) {
            sum += t.wait();
        }
        report("semselwait", bench::seconds_since(t0), 8 * n);
    } else if (what == "semsellost") {
        n = n ? n : 10'000'000;
        async::semaphore s(0, 4);
        auto head = s.on_acquire(4, [] {});   // waits for good: every select behind it is lost
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += (long)async::select(s.on_acquire(1, [] {}), async::otherwise([] {})).wait();
        }
        report("semsellost", bench::seconds_since(t0), n);
    } else if (what == "grouplimit") {
        n = n ? n : 200'000;
        std::atomic<long> done{0};
        auto t0 = bench::Clock::now();
        {
            async::task_group g(8);
            for (long i = 0; i < n; ++i) {
                g.go(child_yield(done));
            }
            g.wait();
        }
        report("grouplimit", bench::seconds_since(t0), n);
        sum += done.load();
    } else if (what == "barrier") {
        n = n ? n : 200'000;
        async::barrier b(4);
        std::vector<async::task<>> ts;
        auto t0 = bench::Clock::now();
        for (int i = 0; i < 4; ++i) {
            ts.push_back(async::spawn(phases(b, n)));
        }
        for (auto& t : ts) {
            t.wait();
        }
        report("barrier", bench::seconds_since(t0), n);
    } else if (what == "poolget") {
        n = n ? n : 10'000'000;
        async::pool<long> p([k = 0L]() mutable { return ++k; }, {.max_size = 4});
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = p.get().wait();
            sum += **r;
        }
        report("poolget", bench::seconds_since(t0), n);
    } else if (what == "poolgetref") {
        n = n ? n : 10'000'000;
        async::pool<sgcl::tracked_ptr<long>> p([k = 0L]() mutable { return sgcl::make_tracked<long>(++k); }, {.max_size = 4});
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = p.get().wait();
            sum += ***r;
        }
        report("poolgetref", bench::seconds_since(t0), n);
    } else if (what == "poolpar") {
        n = n ? n : 500'000;
        async::pool<long> p([k = 0L]() mutable { return ++k; }, {.max_size = 4});
        std::vector<async::task<long>> ts;
        auto t0 = bench::Clock::now();
        for (int i = 0; i < 16; ++i) {
            ts.push_back(async::spawn(pooled(p, n)));
        }
        for (auto& t : ts) {
            sum += t.wait();
        }
        report("poolpar", bench::seconds_since(t0), 16 * n);
    } else if (what == "pooltimed") {
        n = n ? n : 500'000;
        async::pool<long> p([k = 0L]() mutable { return ++k; }, {.max_size = 4});
        std::vector<async::task<long>> ts;
        auto t0 = bench::Clock::now();
        for (int i = 0; i < 16; ++i) {
            ts.push_back(async::spawn(pooled(p, n, true)));
        }
        for (auto& t : ts) {
            sum += t.wait();
        }
        report("pooltimed", bench::seconds_since(t0), 16 * n);
    } else if (what == "breaker") {
        n = n ? n : 20'000'000;
        async::circuit_breaker b;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = b.call([i]() -> sgcl::expected<long, int> { return i; });
            sum += **r;
        }
        report("breaker", bench::seconds_since(t0), n);
    } else if (what == "debounce") {
        n = n ? n : 10'000'000;
        std::atomic<long> runs{0};
        async::debounce d(std::chrono::hours(1), [&runs] { ++runs; });
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            d();
        }
        report("debounce", bench::seconds_since(t0), n);
        d.cancel();
    } else if (what == "throttle") {
        n = n ? n : 10'000'000;
        std::atomic<long> runs{0};
        async::throttle t(std::chrono::hours(1), [&runs] { ++runs; });
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            t();
        }
        report("throttle", bench::seconds_since(t0), n);
        t.cancel();
    } else if (what == "watchsend") {
        n = n ? n : 10'000'000;
        async::watch<long> w(0);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            w.send(i);
        }
        report("watchsend", bench::seconds_since(t0), n);
        sum += *w.load();
    } else if (what == "watchload") {
        n = n ? n : 50'000'000;
        async::watch<long> w(1);
        auto r = w.subscribe();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sum += *r.load();
        }
        report("watchload", bench::seconds_since(t0), n);
    } else if (what == "watchpong") {
        n = n ? n : 500'000;
        async::watch<long> a(-1), b(-1);
        auto ra = a.subscribe();
        auto rb = b.subscribe();
        auto t0 = bench::Clock::now();
        async::task<long> x = async::spawn(pong(rb, a, n, true));
        async::task<long> y = async::spawn(pong(ra, b, n, false));
        sum += x.wait() + y.wait();
        report("watchpong", bench::seconds_since(t0), n);
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    if (sum < 0) {
        std::printf("%ld\n", sum);
    }
}
