//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The world of sgcl::sim (DESIGN 531, 609): the bytes choose a seed, the
// options (the schedule, PCT's depth, the fault classes, swarm, the sites'
// rates, the disk's and the network's conditions) and one of the built-in
// scenarios, each a program of tasks, timers, channels, a blocking job, a
// disk and a network between two machines with a crash. What must hold:
//   - a run that must pass passes (its own checks hold whatever the
//     schedule and the faults: the scenarios handle every fault they meet);
//   - the same seed and options give the same trace hash and steps
//     (determinism), run twice in this process;
//   - a run never fails with a kind its scenario cannot produce (an escape,
//     a deadlock, a time or step limit).
// Built with libFuzzer (tests/fuzz/run.sh tests/sim/fuzz/sim_world_fuzz.cpp),
// linked with a library of the simulation's variant (the line below).
// fuzz library: SGCL_SIMULATION=1
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/sim.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {
    using namespace sgcl;
    using namespace std::chrono_literals;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Bytes {
        const uint8_t* p;
        size_t n;
        size_t at = 0;

        uint8_t next() {
            return at < n ? p[at++] : 0;
        }
    };

    // Tasks, sleeps, yields and a channel: every task ends, whatever the order
    async::task<> tasks(sim::world w) {
        async::channel<int> ch(2);
        async::wait_group wg;
        auto rnd = w.random();
        const int n = int(rnd.next_int(1, 9));
        for (int i : range(n)) {
            wg.add(1);
            async::go([ch, wg, d = rnd.next_int(0, 20), i]() -> async::task<> {
                co_await async::sleep(duration(std::chrono::milliseconds(d)));
                (void)co_await ch.send(i);
                co_await async::yield();
                wg.done();
            });
        }
        int got = 0;
        for (int i = 0; i < n; ++i) {
            if (co_await ch.receive()) {
                ++got;
            }
        }
        co_await wg;
        w.check(got == n, "every value received");
        int v = co_await async::spawn_blocking([] { return 7; });
        w.check(v == 7, "a blocking job");
    }

    // A file on a machine's disk, written, synced, read back; the faults
    // of the disk are errors the task tolerates (it checks only what
    // succeeded)
    async::task<> disk(sim::world w) {
        auto m = w.add_machine("store");
        auto ok = co_await m.run([]() -> async::task<bool> {
            auto f = co_await io::async_open("/f", io::open_flags::read | io::open_flags::write | io::open_flags::create);
            if (!f) {
                co_return true;
            }
            auto wr = co_await f->async_write(string("payload"));
            if (!wr) {
                co_return true;
            }
            (void)co_await f->async_sync();
            vector<byte> room(16);
            auto r = co_await f->async_read_at(room.as_slice(), 0);
            if (!r) {
                co_return true;
            }
            // what was read is a prefix of what was written (a short read), or all of it
            co_return *r <= 7 && std::string(reinterpret_cast<const char*>(room.data()), *r) == std::string("payload").substr(0, *r);
        }());
        w.check(ok, "the bytes read are the ones written");
    }

    // An echo over the network, its server's machine crashed midway: the
    // client sees an answer, an error or a timeout, never a wrong answer
    async::task<> network(sim::world w) {
        auto server = w.add_machine("srv");
        auto l = co_await server.run(net::tcp::async_listen(":9"));
        w.check(bool(l), "listening");
        async::go(server.run([](net::listener l) -> async::task<> {
            for (;;) {
                auto c = co_await l.async_accept();
                if (!c) {
                    continue;   // an accept's error: the server goes on
                }
                async::go([c = *c]() -> async::task<> {
                    auto line = co_await c.async_read_line();
                    if (line && *line) {
                        (void)co_await c.async_write(**line + "\n");
                    }
                });
            }
        }(*l)));
        const int64_t crash_at = w.random().next_int(0, 40);
        async::go([server, crash_at]() -> async::task<> {
            co_await async::sleep(duration(std::chrono::milliseconds(crash_at)));
            server.crash(io::crash_kind::power);
        });
        for (int i = 0; i < 3; ++i) {
            auto c = co_await net::tcp::async_connect("srv:9");
            if (!c) {
                continue;
            }
            c->set_deadline(clock::now() + 5s);
            const string text = "m" + to_string(i);
            if (!co_await c->async_write(text + "\n")) {
                continue;
            }
            auto line = co_await c->async_read_line();
            if (line && *line) {
                w.check(**line == text, "an echo is the line sent");
            }
        }
    }

    using Scenario = async::task<> (*)(sim::world);
    const Scenario scenarios[] = {&tasks, &disk, &network};

    struct Outcome {
        bool ok;
        uint64_t hash;
        uint64_t steps;
        sim::failure_kind kind;
    };

    Outcome once(uint64_t seed, Scenario s, const sim::options& o) {
        auto r = sim::run(seed, s, o);
        if (r) {
            return Outcome{true, r->trace_hash, r->steps, sim::failure_kind::check};
        }
        std::fprintf(stderr, "sim_world: %s\n", r.error().message().c_str());   // the failure, before the trap
        return Outcome{false, 0, r.error().step(), r.error().kind()};
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Bytes in{data, size};
    uint64_t seed = 0;
    for (int i = 0; i < 4; ++i) {
        seed = seed << 8 | in.next();
    }
    const Scenario scenario = scenarios[in.next() % 3];
    sim::options o;
    o.trace = sim::trace_level::off;
    const uint8_t order = in.next();
    o.order = order % 3 == 0 ? sim::schedule::random : order % 3 == 1 ? sim::schedule::pct : sim::schedule::fifo;
    o.pct_depth = 1 + in.next() % 5;
    uint32_t faults = 0;
    for (int i = 0; i < 3; ++i) {
        faults = faults << 8 | in.next();
    }
    o.faults = fault(faults & 0x1FFFFu);   // the library's classes; the program's own points are not the scenarios'
    o.swarm = in.next() & 1;
    o.site_activation = double(in.next()) / 255.0;
    o.site_rate = double(in.next()) / 255.0;
    o.disk.latency = duration(std::chrono::microseconds(in.next()));
    o.disk.slow = double(in.next() % 16) / 64.0;
    o.link.latency = duration(std::chrono::microseconds(in.next() * 10));
    o.link.jitter = duration(std::chrono::microseconds(in.next() * 10));
    o.step_limit = 2'000'000;
    const Outcome a = once(seed, scenario, o);
    const Outcome b = once(seed, scenario, o);
    check(a.ok == b.ok && a.hash == b.hash && a.steps == b.steps && a.kind == b.kind);   // determinism
    check(a.ok);   // every scenario handles every fault it meets
    return 0;
}
