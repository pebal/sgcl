//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::delay_queue and io::follow under the simulation (DESIGN 625; the
// library's sim variant): the queue's one timer is the run's timer, so its
// elements come out at their virtual times in any schedule a seed draws; a
// file followed on the run's simulated disk (no events there: the poll on
// the run's clock) through a rename + create and a truncation, the lines in
// their order. Each run checked under several seeds, the same seed the same
// trace.
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>

#include <string>

namespace {
    using namespace std::chrono_literals;
    using sim_test::quiet;

    // Three producers insert at drawn times, two receivers take; every
    // element comes out once, not before its time, in the order of times
    async::task<> queue_run(sim::world w) {
        async::delay_queue<int> q;
        tracked_ptr out = make_tracked<vector<pair<int64_t, int64_t>>>();   // (due, came out) in nanoseconds
        tracked_ptr due = make_tracked<vector<int64_t>>();
        const time_point start = clock::now();
        auto rnd = w.random();
        async::wait_group producers;
        for (int p = 0; p < 3; ++p) {
            producers.add(1);
            async::go([q, producers, due, p, rnd, start]() mutable -> async::task<> {
                for (int i = 0; i < 20; ++i) {
                    const auto d = duration(std::chrono::milliseconds(rnd.next_int(0, 500)));
                    due->push_back((clock::now() + d - start).count());
                    q.insert(int(due->size() - 1), d);
                    co_await async::sleep(duration(std::chrono::milliseconds(rnd.next_int(0, 30))));
                }
                (void)p;
                producers.done();
            });
        }
        async::wait_group receivers;
        for (int r = 0; r < 2; ++r) {
            receivers.add(1);
            async::go([q, receivers, out, due, start]() mutable -> async::task<> {
                while (auto v = co_await q.receive()) {
                    out->push_back({(*due)[size_t(*v)], (clock::now() - start).count()});
                }
                receivers.done();
            });
        }
        co_await producers;
        co_await async::sleep(duration(std::chrono::seconds(1)));   // the last due within it
        q.close();
        co_await receivers;
        w.check(out->size() == 60, "every element came out once");
        for (auto& [d, came] : *out) {
            w.check(came >= d, "never before its time");
        }
    }

    // A log followed on the simulated disk
    async::task<> follow_run(sim::world w) {
        (void)io::mkdir_all("/sim/logs");
        (void)io::write_file("/sim/logs/app.log", "");
        auto f = io::follow("/sim/logs/app.log", {.poll = duration(std::chrono::milliseconds(100))});
        w.check(bool(f), "followed");
        if (!f) {
            co_return;
        }
        tracked_ptr got = make_tracked<string>();
        async::wait_group reading;
        reading.add(1);
        async::go([fo = *f, got, reading]() mutable -> async::task<> {
            io::buffered_reader r(fo);
            while (auto line = co_await r.async_read_line()) {
                if (!*line) {
                    break;
                }
                *got = *got + string((*line)->data(), (*line)->size()) + "\n";
            }
            reading.done();
        });
        auto append = [](const char* path, const std::string& text) -> async::task<> {
            auto file = io::open(string(path), io::open_flags::write | io::open_flags::create | io::open_flags::append);
            if (file) {
                const string held(text);   // an async write keeps its bytes with their owner (DESIGN 825)
                (void)co_await file->async_write(slice<const byte>(held));
                (void)file->close();
            }
        };
        co_await append("/sim/logs/app.log", "one\n");
        co_await async::sleep(duration(std::chrono::milliseconds(300)));
        (void)io::rename("/sim/logs/app.log", "/sim/logs/app.log.1");
        co_await append("/sim/logs/app.log.1", "two\n");   // into the old file after the rename
        co_await append("/sim/logs/app.log", "three\n");
        co_await async::sleep(duration(std::chrono::milliseconds(300)));
        if (auto t = io::open("/sim/logs/app.log", io::open_flags::write | io::open_flags::truncate)) {   // truncated in place (copytruncate)
            (void)t->close();
        }
        co_await append("/sim/logs/app.log", "four\n");
        co_await async::sleep(duration(std::chrono::milliseconds(300)));
        f->close();
        co_await reading;
        w.check(got->str() == "one\ntwo\nthree\nfour\n", "the lines in their order, through both rotations");
        w.check(f->rotations() == 2, "two rotations followed");
    }
}

TEST(SimDelayQueue_Tests, ElementsAtTheirVirtualTimes) {
    for (uint64_t seed = 1; seed <= 8; ++seed) {
        auto r = sim::run(seed, queue_run, quiet());
        ASSERT_TRUE(r) << seed << ": " << r.error().message();
    }
    auto a = sim::run(5, queue_run, quiet());
    auto b = sim::run(5, queue_run, quiet());
    ASSERT_TRUE(a && b);
    EXPECT_EQ(a->trace_hash, b->trace_hash);   // the same seed, the same run
}

TEST(SimFollow_Tests, ThroughRotationsOnTheSimulatedDisk) {
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        auto r = sim::run(seed, follow_run, quiet());
        ASSERT_TRUE(r) << seed << ": " << r.error().message();
    }
}
