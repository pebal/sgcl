//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sim::explore (DESIGN 531, 609) on the sketch's scenarios: the bugs it
// finds (a check-then-act across an await, an increment applied twice when
// its answer was lost to a partition, records acknowledged before they were
// durable), the seed that replays them, the fault list shrunk to what the
// bug needs; and the summary of the seeds that passed.
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>

#include <chrono>
#include <cstdlib>
#include <string>

namespace {
    using namespace std::chrono_literals;
    using sim_test::with_dir;

    // --- a cache that loads on a miss: two tasks that miss both load ----------
    struct cache {
        tracked_ptr<map<string, int>> values = make_tracked<map<string, int>>();
        tracked_ptr<int> loads = make_tracked<int>(0);

        async::task<int> get(string key) {
            if (auto it = values->find(key); it != values->end()) {
                co_return it->second;
            }
            co_await async::sleep(10ms);   // the load, a round trip
            ++*loads;
            (*values)[key] = 42;
            co_return 42;
        }
    };

    async::task<> loads_once(sim::world w) {
        cache c;
        async::wait_group wg;
        auto rnd = w.random();
        for (int i : range(8)) {
            wg.add(1);
            async::go([&c, wg, delay = rnd.next_int(0, 60)]() -> async::task<> {
                co_await async::sleep(duration(std::chrono::milliseconds(delay)));
                (void)co_await c.get("k");
                wg.done();
            });
        }
        co_await wg;
        w.check(*c.loads == 1, "the value was loaded " + to_string(*c.loads) + " times");
    }

    // --- a counter over the network, through partitions ----------------------
    async::task<> serve_counter(net::listener l, bool dedupe) {
        tracked_ptr value = make_tracked<int64_t>(0);
        tracked_ptr seen = make_tracked<set<string>>();
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (c.error().is_closed()) {
                    co_return;
                }
                continue;   // an accept's error (ECONNABORTED: the simulation's accept_error found the server that ended on it)
            }
            async::go([c = *c, value, seen, dedupe]() -> async::task<> {
                for (;;) {
                    auto line = co_await c.async_read_line();
                    if (!line || !*line) {
                        co_return;
                    }
                    string id((**line).as_string_view().substr(4));
                    if (!dedupe || seen->insert(id).second) {
                        ++*value;
                    }
                    (void)co_await c.async_write(to_string(*value) + "\n");
                }
            });
        }
    }

    async::task<expected<int64_t, string>> increment(string id, time_point deadline) {
        while (clock::now() < deadline) {
            auto c = co_await net::tcp::async_connect("counter:7");
            if (c) {
                c->set_deadline(clock::now() + 2s);
                if (co_await c->async_write("inc " + id + "\n")) {
                    auto line = co_await c->async_read_line();
                    if (line && *line) {
                        co_return std::stoll(std::string((**line).as_string_view()));
                    }
                }
                (void)c->close();
            }
            co_await async::sleep(500ms);
        }
        co_return unexpected(string("gave up"));
    }

    async::task<> counter(sim::world w, bool dedupe) {
        auto server = w.add_machine("counter");
        auto client = w.add_machine("client");
        auto l = co_await server.run(net::tcp::async_listen(":7"));
        w.check(bool(l), "listening");
        async::go(server.run(serve_counter(*l, dedupe)));
        const int64_t cut_at = w.random().next_int(0, 20'000);
        async::go([w, server, client, cut_at]() -> async::task<> {
            co_await async::sleep(duration(std::chrono::milliseconds(cut_at)));
            w.network().partition(server.host(), client.host());
            co_await async::sleep(30s);
            w.network().heal();
        });
        int64_t last = 0;
        for (int i : range(20)) {
            auto v = co_await client.run(increment("r" + to_string(i), clock::now() + 2min));
            w.check(bool(v), "increment " + to_string(i) + " gave up");
            w.check(*v == last + 1, "increment " + to_string(i) + " moved the counter by " + to_string(*v - last));
            last = *v;
        }
    }

    async::task<> counter_dedupe(sim::world w) {
        co_await counter(w, true);
    }

    async::task<> counter_no_dedupe(sim::world w) {
        co_await counter(w, false);
    }

    // --- a WAL: records acknowledged must survive a power loss --------------
    std::string frame_of(const std::string& record) {
        uint32_t sum = 2166136261u;
        for (unsigned char ch : record) {
            sum = (sum ^ ch) * 16777619u;
        }
        std::string f(8, '\0');
        const uint32_t n = uint32_t(record.size());
        std::memcpy(f.data(), &n, 4);
        std::memcpy(f.data() + 4, &sum, 4);
        return f + record;
    }

    size_t records_in(const vector<byte>& bytes) {
        size_t count = 0;
        size_t at = 0;
        const char* p = reinterpret_cast<const char*>(bytes.data());
        while (at + 8 <= bytes.size()) {
            uint32_t n, sum;
            std::memcpy(&n, p + at, 4);
            std::memcpy(&sum, p + at + 4, 4);
            if (n == 0 || at + 8 + n > bytes.size()) {
                break;
            }
            uint32_t check = 2166136261u;
            for (size_t i = 0; i < n; ++i) {
                check = (check ^ (unsigned char)p[at + 8 + i]) * 16777619u;
            }
            if (check != sum) {
                break;   // torn or corrupt: the end
            }
            ++count;
            at += 8 + n;
        }
        return count;
    }

    async::task<> writer(string path, async::channel<int> acked, bool sync) {
        auto f = co_await io::async_open(path, io::open_flags::write | io::open_flags::create | io::open_flags::append);
        if (!f) {
            co_return;
        }
        // the file's name durable before its first record is acknowledged:
        // a file's sync keeps its data, its directory's sync its name (fsync(2);
        // the simulation found the WAL that skipped it: every record lost
        // with the name at a power loss)
        auto dir = co_await io::async_open(io::path::dir(path));
        if (!dir || !co_await dir->async_sync()) {
            co_return;
        }
        for (int i = 0;; ++i) {
            const string frame(frame_of("record " + std::to_string(i)));
            if (!co_await f->async_write(frame)) {
                co_return;
            }
            if (sync && !co_await f->async_sync()) {
                co_return;
            }
            if (!co_await acked.send(i)) {
                co_return;
            }
        }
    }

    async::task<> wal(sim::world w, bool sync) {
        auto db = w.add_machine("db");
        w.set_faults(fault::none);   // a quiet setup: the directory and its name durable before the program starts
        co_await db.run([]() -> async::task<> {
            (void)io::mkdir("/data");
            auto root = io::open("/");
            if (root) {
                (void)root->sync();
            }
            co_return;
        }());
        w.set_faults(fault::all);
        async::channel<int> acked(100000);
        async::go(db.run(writer("/data/wal", acked, sync)));
        co_await async::sleep(duration(std::chrono::microseconds(w.random().next_int(1, 200'000))));
        db.crash(io::crash_kind::power);
        acked.close();
        int last = -1;
        while (auto i = acked.try_receive()) {
            last = *i;
        }
        db.restart();
        // a read's EIO is no empty log: read again (the simulation found the
        // recovery that took one for an empty log, every record lost)
        auto got = co_await db.run([]() -> async::task<size_t> {
            for (int attempt = 0; attempt < 20; ++attempt) {
                auto bytes = co_await io::async_read_file("/data/wal");
                if (bytes) {
                    co_return records_in(*bytes);
                }
                if (bytes.error().is_not_found()) {
                    co_return 0;
                }
            }
            co_return 0;
        }());
        w.check(int(got) > last, "acknowledged record " + to_string(last) + " lost; " + to_string(got) + " recovered");
        w.sometimes(int(got) > last + 1, "unacknowledged records survived");
    }

    async::task<> wal_synced(sim::world w) {
        co_await wal(w, true);
    }

    async::task<> wal_unsynced(sim::world w) {
        co_await wal(w, false);
    }

    // --- a bug that needs one fault among many -----------------------------
    async::task<> needs_hit_17(sim::world w) {
        bool seventeen = false;
        for (int i = 0; i < 30; ++i) {
            if (buggify() && i == 17) {
                seventeen = true;
            }
        }
        w.check(!seventeen, "the 18th hit fired");
        co_return;
    }

    sim::explore_options exploring(size_t seeds, sim::options o = {}) {
        return sim_test::explore(sim::explore_options{.seeds = seeds, .run = std::move(o)});
    }
}

TEST(SimExplore_Tests, FindsTheLostUpdateAndReplaysIt) {
    auto r = sim::explore(loads_once, exploring(1000, sim::options{.faults = fault::none}));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind(), sim::failure_kind::check);
    const std::string sig(r.error().signature().as_string_view());
    EXPECT_EQ(sig.rfind("the value was loaded ", 0), 0u) << sig;
    EXPECT_FALSE(r.error().trace_path().empty());
    auto again = sim::run(r.error().seed(), loads_once, with_dir(sim::options{.faults = fault::none, .allow = r.error().faults()}));
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().signature(), r.error().signature());
    EXPECT_EQ(again.error().step(), r.error().step());
}

// The partitions alone (the library's faults off): with the default
// faults on, the simulation found that a connect whose SYNs are lost waits
// for the connect's timeout (75 s, as a kernel's), past the client's
// deadline of two minutes, which is the program's to bound
TEST(SimExplore_Tests, TheCounterSurvivesPartitionsWithItsDedupe) {
    auto r = sim::explore(counter_dedupe, exploring(25, sim::options{.faults = fault::none}));
    EXPECT_TRUE(r) << r.error().message();
    if (r) {
        EXPECT_EQ(r->seeds, 25u);
        EXPECT_GT(r->steps, 25u);
    }
}

TEST(SimExplore_Tests, WithoutTheDedupeAnIncrementIsAppliedTwice) {
    auto r = sim::explore(counter_no_dedupe, exploring(400, sim::options{.faults = fault::none}));
    ASSERT_FALSE(r);
    EXPECT_NE(std::string(r.error().signature().as_string_view()).find("moved the counter by"), std::string::npos) << r.error().message();
}

TEST(SimExplore_Tests, SyncedRecordsSurviveAPowerLoss) {
    auto r = sim::explore(wal_synced, exploring(40));
    EXPECT_TRUE(r) << r.error().message();
}

TEST(SimExplore_Tests, UnsyncedRecordsAreLost) {
    auto r = sim::explore(wal_unsynced, exploring(200));
    ASSERT_FALSE(r);
    EXPECT_NE(std::string(r.error().signature().as_string_view()).find("acknowledged record"), std::string::npos) << r.error().message();
}

TEST(SimExplore_Tests, ShrinksToTheOneFaultTheBugNeeds) {
    auto r = sim::explore(needs_hit_17, exploring(200, sim::options{.swarm = false, .site_activation = 1.0, .site_rate = 0.5}));
    ASSERT_FALSE(r);
    ASSERT_EQ(r.error().faults().size(), 1u) << r.error().message();
    const std::string id(r.error().faults()[0].as_string_view());
    EXPECT_EQ(id.rfind("user@tests/sim/explore.cpp:", 0), 0u) << id;
    EXPECT_EQ(id.substr(id.size() - 3), "#17") << id;
    auto replay = sim::run(r.error().seed(), needs_hit_17,
                           with_dir(sim::options{.swarm = false, .site_activation = 1.0, .site_rate = 0.5, .allow = r.error().faults()}));
    ASSERT_FALSE(replay);
    EXPECT_EQ(replay.error().signature(), r.error().signature());
}

TEST(SimExplore_Tests, TheSummaryOfSeedsThatPassed) {
    auto r = sim::explore([](sim::world w) -> async::task<> {
        co_await async::sleep(1ms);
        w.sometimes(w.seed() % 2 == 0, "an even seed");
        w.sometimes(false, "never");
    }, exploring(10));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->seeds, 10u);
    ASSERT_EQ(r->never_reached.size(), 1u);
    EXPECT_EQ(r->never_reached[0], string("never"));
    EXPECT_GT(r->wall, duration::zero());
}

TEST(SimExplore_Tests, AWallLimitStopsEarly) {
    auto e = exploring(1000);
    e.wall_limit = duration(std::chrono::nanoseconds(1));
    auto r = sim::explore([](sim::world) -> async::task<> { co_return; }, e);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->seeds, 1u);   // the limit looked at after each seed
}

TEST(SimExplore_Tests, TheEnvironmentPicksOneSeed) {
    ASSERT_EQ(::setenv("SGCL_SIM_SEED", "41", 1), 0);
    tracked_ptr seeds = make_tracked<vector<uint64_t>>();
    auto r = sim::explore([seeds](sim::world w) -> async::task<> {
        seeds->push_back(w.seed());
        co_return;
    }, exploring(100));
    ::unsetenv("SGCL_SIM_SEED");
    ASSERT_TRUE(r);
    ASSERT_EQ(seeds->size(), 1u);
    EXPECT_EQ((*seeds)[0], 41u);
}

TEST(SimExplore_Tests, AnEmptySeedRange) {
    auto r = sim::explore([](sim::world) -> async::task<> { co_return; }, exploring(0));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->seeds, 0u);
    EXPECT_EQ(r->steps, 0u);
}
