//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::delay_queue (DESIGN 625): what an element costs, on the manual
// clock (the work of the queue, not the waiting). The Go side
// (benchmarks/go/delay) is the pattern Go programs write by hand: a
// container/heap of the elements with their indexes, a time.Timer reset to
// the earliest when it moves earlier, the same times. Prints one line:
// case=<name> impl=sgcl ns=<per element> n=<elements>.
//
//   delay delay_insert_receive [n]   n elements (1 M) at times in one second (a fixed draw), the clock
//                                    advanced in 1000 steps of a millisecond, each step taking every
//                                    element due: per element, insert and receive
//   delay delay_reset_heavy [n]      n keys (100 k) at times in [1 s, 2 s], each reset 10 times to a
//                                    new time in it (the session expiry pattern), then drained: per
//                                    operation (an insert, ten resets, a receive)
//   delay delay_insert_earlier [n]   n elements (100 k) inserted at times that move earlier each
//                                    time (an hour, then a nanosecond less...): every insert re-arms
//                                    the queue's timer (DESIGN 1005: a managed Timer each); per insert
//   delay delay_close [n]            n elements (100 k) an hour ahead, then the close, which drops
//                                    them: per element of the close alone, 20 rounds
//   delay delay_insert_arm [n]       n rounds (200 k) of a new queue, one element an hour ahead (the
//                                    insert of an element not due arms the queue's new timer: its push
//                                    into the timers' shard, DESIGN 1523) and the close that cancels
//                                    it: per round
//   delay delay_remove [n]           n elements (100 k) an hour ahead, then each taken back by its key
//                                    in the order of insertion: per remove alone, 10 rounds
//   delay delay_string_insert_receive [n]  delay_insert_receive of strings (200 k), one shared value: the
//                                    values' table of an element that may hold a tracked word, grown
//                                    outside the lock (DESIGN 1509)
//   delay delay_string_insert [n]    the inserts of delay_string_insert_receive alone (200 k), the
//                                    values' table grown as they come: per insert
//   delay delay_string_close [n]     delay_close of strings (100 k): the dropped values' room made
//                                    outside the lock (DESIGN 1509)
//   delay delay_threads [n]          as many senders as the cores, each inserting n strings (20 k) due at
//                                    once, and half as many receivers plus two taking them by
//                                    receive().wait(): per element, the wall time of the whole run
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/async.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;

namespace {
    struct Rng {
        uint64_t s = 0x9E3779B97F4A7C15ull;

        uint64_t next() noexcept {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            return s;
        }
    };
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: delay <case> [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    async::manual_clock clk;
    clk.install();
    const time_point start = clk.now();
    Rng rng;
    if (what == "delay_insert_receive") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 1000000;
        async::delay_queue<uint64_t> q;
        uint64_t sum = 0;
        size_t got = 0;
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            q.insert(i, start + std::chrono::nanoseconds(rng.next() % 1000000000));
        }
        for (int step = 1; step <= 1000; ++step) {
            clk.advance_to(start + std::chrono::milliseconds(step));
            while (auto v = q.try_receive()) {
                sum += *v;
                ++got;
            }
        }
        const double wall = bench::seconds_since(t0);
        std::printf("case=delay_insert_receive impl=sgcl ns=%.2f n=%zu got=%zu sum=%llu\n", wall * 1e9 / double(n), n, got, (unsigned long long)sum);
        return got == n ? 0 : 1;
    }
    if (what == "delay_reset_heavy") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 100000;
        async::delay_queue<uint64_t> q;
        std::vector<async::delay_queue<uint64_t>::key> keys;   // plain keys: two integers each
        keys.reserve(n);
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            keys.push_back(q.insert(i, start + std::chrono::seconds(1) + std::chrono::nanoseconds(rng.next() % 1000000000)));
        }
        for (int round = 0; round < 10; ++round) {
            for (size_t i = 0; i < n; ++i) {
                (void)q.reset(keys[i], start + std::chrono::seconds(1) + std::chrono::nanoseconds(rng.next() % 1000000000));
            }
        }
        clk.advance_to(start + std::chrono::seconds(2));
        size_t got = 0;
        while (q.try_receive()) {
            ++got;
        }
        const double wall = bench::seconds_since(t0);
        std::printf("case=delay_reset_heavy impl=sgcl ns=%.2f n=%zu got=%zu\n", wall * 1e9 / double(n * 12), n, got);
        return got == n ? 0 : 1;
    }
    if (what == "delay_insert_earlier") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 100000;
        async::delay_queue<uint64_t> q;
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            q.insert(i, start + std::chrono::hours(1) - std::chrono::nanoseconds(i));
        }
        const double wall = bench::seconds_since(t0);
        q.close();
        std::printf("case=delay_insert_earlier impl=sgcl ns=%.2f n=%zu size=%zu\n", wall * 1e9 / double(n), n, q.size());
        return 0;
    }
    if (what == "delay_insert_arm") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 200000;
        size_t left = 0;
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            async::delay_queue<uint64_t> q;
            q.insert(i, start + std::chrono::hours(1) + std::chrono::nanoseconds(rng.next() % 1000000000));
            q.close();
            left += q.size();
        }
        const double wall = bench::seconds_since(t0);
        std::printf("case=delay_insert_arm impl=sgcl ns=%.2f n=%zu left=%zu\n", wall * 1e9 / double(n), n, left);
        return left == 0 ? 0 : 1;
    }
    if (what == "delay_close") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 100000;
        constexpr int Rounds = 20;
        double wall = 0;
        size_t left = 0;
        for (int round = 0; round < Rounds; ++round) {
            async::delay_queue<uint64_t> q;
            for (size_t i = 0; i < n; ++i) {
                q.insert(i, start + std::chrono::hours(1) + std::chrono::nanoseconds(rng.next() % 1000000000));
            }
            const auto t0 = bench::Clock::now();
            q.close();
            wall += bench::seconds_since(t0);
            left += q.size();
        }
        std::printf("case=delay_close impl=sgcl ns=%.2f n=%zu left=%zu\n", wall * 1e9 / double(n * Rounds), n, left);
        return left == 0 ? 0 : 1;
    }
    if (what == "delay_remove") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 100000;
        constexpr int Rounds = 10;
        double wall = 0;
        size_t back = 0;
        std::vector<async::delay_queue<uint64_t>::key> keys;
        keys.reserve(n);
        for (int round = 0; round < Rounds; ++round) {
            async::delay_queue<uint64_t> q;
            keys.clear();
            for (size_t i = 0; i < n; ++i) {
                keys.push_back(q.insert(i, start + std::chrono::hours(1) + std::chrono::nanoseconds(rng.next() % 1000000000)));
            }
            const auto t0 = bench::Clock::now();
            for (size_t i = 0; i < n; ++i) {
                back += q.remove(keys[i]).has_value();
            }
            wall += bench::seconds_since(t0);
        }
        std::printf("case=delay_remove impl=sgcl ns=%.2f n=%zu back=%zu\n", wall * 1e9 / double(n * Rounds), n, back);
        return back == n * Rounds ? 0 : 1;
    }
    if (what == "delay_string_insert_receive") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 200000;
        const string value("session-0123456789");
        async::delay_queue<string> q;
        size_t bytes = 0;
        size_t got = 0;
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            q.insert(value, start + std::chrono::nanoseconds(rng.next() % 1000000000));
        }
        for (int step = 1; step <= 1000; ++step) {
            clk.advance_to(start + std::chrono::milliseconds(step));
            while (auto v = q.try_receive()) {
                bytes += v->size();
                ++got;
            }
        }
        const double wall = bench::seconds_since(t0);
        std::printf("case=delay_string_insert_receive impl=sgcl ns=%.2f n=%zu got=%zu bytes=%zu\n", wall * 1e9 / double(n), n, got, bytes);
        return got == n ? 0 : 1;
    }
    if (what == "delay_string_insert") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 200000;
        const string value("session-0123456789");
        async::delay_queue<string> q;
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            q.insert(value, start + std::chrono::hours(1) + std::chrono::nanoseconds(rng.next() % 1000000000));
        }
        const double wall = bench::seconds_since(t0);
        const size_t held = q.size();
        q.close();
        std::printf("case=delay_string_insert impl=sgcl ns=%.2f n=%zu held=%zu\n", wall * 1e9 / double(n), n, held);
        return held == n ? 0 : 1;
    }
    if (what == "delay_string_close") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 100000;
        constexpr int Rounds = 20;
        const string value("session-0123456789");
        double wall = 0;
        size_t left = 0;
        for (int round = 0; round < Rounds; ++round) {
            async::delay_queue<string> q;
            for (size_t i = 0; i < n; ++i) {
                q.insert(value, start + std::chrono::hours(1) + std::chrono::nanoseconds(rng.next() % 1000000000));
            }
            const auto t0 = bench::Clock::now();
            q.close();
            wall += bench::seconds_since(t0);
            left += q.size();
        }
        std::printf("case=delay_string_close impl=sgcl ns=%.2f n=%zu left=%zu\n", wall * 1e9 / double(n * Rounds), n, left);
        return left == 0 ? 0 : 1;
    }
    if (what == "delay_threads") {
        const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 20000;
        const int cores = int(std::max(1u, std::thread::hardware_concurrency()));
        const int senders = cores;
        const int receivers = cores / 2 + 2;
        const size_t total = n * size_t(senders);
        const string value("session-0123456789");
        async::delay_queue<string> q;
        std::atomic<size_t> got{0};
        const auto t0 = bench::Clock::now();
        std::vector<std::thread> rs;
        for (int r = 0; r < receivers; ++r) {
            rs.emplace_back([&] {
                while (auto v = q.receive().wait()) {
                    if (got.fetch_add(1, std::memory_order_relaxed) + 1 == total) {
                        q.close();
                    }
                }
            });
        }
        std::vector<std::thread> ss;
        for (int s = 0; s < senders; ++s) {
            ss.emplace_back([&] {
                for (size_t i = 0; i < n; ++i) {
                    q.insert(value, start);
                }
            });
        }
        for (auto& t : ss) {
            t.join();
        }
        for (auto& t : rs) {
            t.join();
        }
        const double wall = bench::seconds_since(t0);
        std::printf("case=delay_threads impl=sgcl ns=%.2f n=%zu threads=%d got=%zu\n", wall * 1e9 / double(total), total, senders + receivers, got.load());
        return got.load() == total ? 0 : 1;
    }
    std::fprintf(stderr, "no such case: %s\n", what.c_str());
    return 2;
}
