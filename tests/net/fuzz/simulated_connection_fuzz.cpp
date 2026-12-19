//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A connection of net::simulated_network, between the main machine of a
// sgcl::sim run and a machine "b", driven by a sequence of operations read
// from the input, against a model of its two directions: the bytes written
// and not yet read, in order. The bytes choose the run's seed, its schedule
// and the fault classes that may fire (short reads and writes, a connection
// reset, a refused connect or accept, a late wake or timer, the line
// buffer's fills of a few bytes), and one task
// holds both ends in the run's virtual time while the operations change the
// path under the bytes on their way: latencies, a bandwidth and a jitter set
// and lifted, partitions
// and heals (the bytes held leave at the heal, in order), the clock moved
// on. What must hold:
//   - what is read is what the model has, in order, none lost or doubled:
//     by async_read in pieces (at least a byte, at most what was written
//     and not read), by async_read_full, by async_read_line (the line
//     buffer's raw reader tries the network first, DESIGN 875, O3), and the
//     end after close_write, whose writer's next write fails;
//   - a reset ends the connection with ECONNRESET (or the end, or EPIPE, as
//     the page says of a reset that arrived), after which nothing more is
//     asked of it;
//   - a read on a path without conditions, not cut, whose bytes all arrived
//     before (the clock past the last conditioned arrival) takes no virtual
//     time, unless a late wake or timer may fire. What DESIGN 875's O4
//     changed, that such a read reads no clock (the arrivals set back to
//     none once the conditioned ones are past), no public call shows: an
//     arrival that has passed and none give the same bytes in the same
//     virtual time, so only the unit test, which sees the segments, checks
//     it (SimulatedNetwork_Tests.SegmentsAfterLiftedConditionsArriveAtOnce);
//   - the same seed and options give the same trace hash and steps, run
//     twice in this process (the simulation's promise for one build).
// A write never waits for room in this one task: the harness writes only
// what the direction's buffer takes.
//
// The input: the seed (4 bytes), the schedule, the fault classes (2 bytes:
// the bits of sgcl::fault, but bit 10, timeout, which nothing in the library
// draws, stands for small_buffers, bit 16, past the two bytes; a
// static_assert holds every allowed class reachable from them), then
// operations of four bytes (what, the direction and an argument, a
// length of two bytes), as many as the work budget lets run: the bytes
// written and read, each operation counted as OpCost more and each byte of
// a line read where small_buffers may fire as FillCost (each may be a fill
// of its own, a read on the network), at most Budget and PerInputByte a
// byte of the input: 5 MB and 8 a byte, about 128 writes of 16 KB read back
// or 1 280 operations that move few bytes, 3 300 of them at 1 MB. A long
// input so reaches long sequences (the waiters' and the pipes' pruning)
// while its time and memory stay bounded by its length (about 2 bytes of
// memory a unit of work, none collected within the input:
// tests/fuzz/memory_bounds.txt). Under the fuzzer's sanitizers the costliest
// 1 MB input, writes_16k repeated, takes 6.2 s for its two runs (load 18;
// at 64 a byte, 43.6 s), 3.1 s a run; the memory mode runs an input over
// its bound again while it stays over, three runs in one call at most
// (tests/fuzz/memory.cpp), and the line below leaves room for a loaded
// machine.
// DESIGN 881 made this budget; the merge 6141a7357 (conservative-stack into
// later-items-encoding) dropped it, and the seed lines_256_small_buffers
// went back to 15.3 MB at 1031 bytes, over the row (DESIGN 948).
// fuzz timeout: 45 (a 1 MB input run three times: 9.3 s under the sanitizers, about five times that on a loaded machine)
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/simulated_connection_fuzz.cpp),
// linked with a library of the simulation's variant (the line below), or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
// fuzz library: SGCL_SIMULATION=1
#include <sgcl/async.h>
#include <sgcl/net/net.h>
#include <sgcl/sim.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr size_t Buffer = 16 * 1024;   // what a write may leave unread in a direction (the network's buffer is 256 KB)
    constexpr size_t OpCost = 4096;            // an operation's work beside its bytes (its tasks, its turns of the run)
    constexpr size_t Budget = 5u << 20;        // the work of any input: 128 writes of 16 KB read back, 256 operations
    constexpr size_t PerInputByte = 8;         // and this much more a byte of the input
    constexpr size_t FillCost = 256;           // a byte of a line read where small_buffers may fire: each byte may be a fill of its own, a read on the network (about 1.7 KB of a fill's tasks and segments, none collected within the input)
    constexpr size_t Header = 7;           // the seed, the schedule, the faults

    // The classes a connection meets; small_buffers shrinks the line buffer's fills to 1-7 bytes (io's
    // buffered reader, src/io/buffered.cpp): read_line over the network in many tries, a try that takes part of
    // what arrived (DESIGN 875, O3). timeout is left out: nothing in the library draws it (its name only)
    constexpr fault Allowed = fault::short_io | fault::connection_reset | fault::connect_error | fault::accept_error | fault::delayed_wake | fault::late_timer | fault::small_buffers;

    // A run's classes from the header's two fault bytes (bits 0-15 of sgcl::fault): small_buffers is bit 16,
    // so the excluded timeout bit stands for it, and the seeds keep their layout
    constexpr fault faults_of(uint8_t low, uint8_t high) noexcept {
        uint32_t bits = uint32_t(low) | uint32_t(high) << 8;
        if (bits & uint32_t(fault::timeout)) {
            bits |= uint32_t(fault::small_buffers);
        }
        return fault(bits & uint32_t(Allowed));
    }
    static_assert(faults_of(0xFF, 0xFF) == Allowed, "every allowed class is reachable from the two fault bytes");
    static_assert(faults_of(0x00, 0x04) == fault::small_buffers, "small_buffers alone, from the timeout bit");

    // How many inputs reached the small refills, over the process's inputs, reported at its exit: those that
    // allowed small_buffers and read a line (the buffered reader's fill asks the class's knob), and of those
    // with small_buffers alone, the ones whose run fired a fault (exactly the small refills: no other class
    // may fire there); an input the memory mode runs again (tests/fuzz/memory.cpp) counts once a run.
    // 60 s from the seeds: asked in 298 of 2912 inputs, alone in 166 of them, fired in 159 (the seed
    // lines_small_buffers is one that fires); another 60 s, 225 of 3939, 168, 160. A count of zero where a
    // run has had its chance fails the run at its exit (DESIGN 879): none asked in 1 000 inputs (one in 10
    // to 18 asks), or none fired in 16 that had small_buffers alone (about 19 in 20 fire) — the mapping of
    // the fault bytes, the class's knob in the line buffer or the count lost (a copy whose mapping dropped
    // small_buffers: asked in 0 of 1549, the run failed). A replay of a few inputs (tests/fuzz/driver.cpp)
    // checks nothing
    constexpr size_t ReachInputs = 1000;
    constexpr size_t ReachAlone = 16;

    struct Reach {
        size_t inputs = 0;
        size_t asked = 0;     // small_buffers allowed, a line read
        size_t alone = 0;     // of them, small_buffers the only class
        size_t fired = 0;     // of those, a small refill fired
    };
    Reach reach;

    void report_reach() {
        std::fprintf(stderr, "simulated_connection: small refills asked in %zu of %zu inputs; small_buffers alone in %zu of them, fired in %zu\n",
                     reach.asked, reach.inputs, reach.alone, reach.fired);
        const bool unasked = reach.inputs >= ReachInputs && reach.asked == 0;
        const bool unfired = reach.alone >= ReachAlone && reach.fired == 0;
        if (unasked || unfired) {
            std::fprintf(stderr, "simulated_connection: the small refills were %s: the run fails\n", unasked ? "never asked" : "never fired");
        }
        check(!unasked && !unfired);
    }

    struct Direction {
        std::deque<uint8_t> unread;   // written, not yet read
        bool write_closed = false;
        uint8_t next = 0;             // the next byte written
    };

    // The faults a connection's end may meet: ECONNRESET, or what follows a reset that arrived
    bool reset_like(const io::error& e) {
        return e.code() == std::errc::connection_reset || e.code() == std::errc::broken_pipe || e.is_closed();
    }

    async::task<net::connection> accept_one(net::listener l) {
        for (int k = 0; k < 1000; ++k) {   // an accept's fault: the next one
            auto c = co_await l.async_accept();
            if (c) {
                co_return *c;
            }
            if (c.error().is_closed()) {
                break;
            }
        }
        co_return net::connection();
    }

    async::task<> drive(sim::world world, const uint8_t* data, size_t size, bool timing, size_t* lines) {
        net::simulated_network& sim = world.network();
        auto machine = world.add_machine("b");
        auto b = machine.host();
        auto l = co_await machine.run(net::tcp::async_listen(":1"));
        check((bool)l);
        auto accepting = async::spawn(machine.run(accept_one(*l)));
        auto c = co_await net::tcp::async_connect("b:1");
        if (!c) {   // a refused connect (a fault): nothing to read
            (void)l->close();
            (void)co_await accepting;
            co_return;
        }
        net::connection s = co_await accepting;
        check((bool)s);
        bool broken = false;   // a reset met: nothing more is asked of the connection
        // an operation's error: a reset's, and the connection is done
        auto failed = [&](const io::error& e) {
            check(reset_like(e));
            broken = true;
        };
        net::connection ends[2] = {*c, s};   // direction d: ends[d] writes, ends[1 - d] reads
        Direction dirs[2];
        bool cut = false;
        bool conditioned = false;    // a link with conditions is set now
        time_point settled;          // past it, every byte written so far has arrived (an upper bound)
        bool held = false;           // bytes were written across the cut: they leave at the heal
        vector<byte> out;            // a write's bytes, and a read's room, one each for the input
        out.resize(Buffer);
        vector<byte> room;
        room.resize(Buffer);

        // an upper bound of the arrival of n bytes written now under the link set (latency, jitter, bandwidth)
        duration latency = duration::zero(), jitter = duration::zero();
        uint64_t bandwidth = 0;
        // (the path's bandwidth may be busy with both directions' unread bytes, each at most Buffer)
        auto due_now = [&] {
            time_point due = sgcl::clock::now() + latency + jitter;
            if (bandwidth) {
                due += int64_t((2 * Buffer * 1000000000ull + bandwidth - 1) / bandwidth) * nanosecond;
            }
            return due;
        };
        auto note_write = [&] {
            if (cut) {
                held = true;
            } else {
                settled = std::max(settled, due_now());
            }
        };
        auto heal = [&] {   // the held bytes leave now, after what was on its way
            sim.heal();
            cut = false;
            if (held) {
                settled = std::max(settled, due_now());
                held = false;
            }
        };

        const size_t budget = Budget + PerInputByte * size;
        const bool small_fills = (faults_of(data[5], data[6]) & fault::small_buffers) ? true : false;   // a line read's fills may be of 1-7 bytes
        size_t spent = 0;   // the work done: OpCost an operation, and the bytes it wrote or read
        for (size_t i = Header; i + 3 < size && !broken && spent < budget; i += 4) {
            spent += OpCost;
            const uint8_t what = data[i], arg = data[i + 1];
            const int d = arg & 1;
            const size_t n = (size_t(data[i + 2]) | size_t(data[i + 3]) << 8) % Buffer + 1;
            Direction& dir = dirs[d];
            const net::connection& w = ends[d];
            const net::connection& r = ends[1 - d];
            switch (what % 10) {
            case 0:
            case 1: {   // a write of n bytes, or of a line of arg / 2 % 64 letters and its end
                if (dir.write_closed) {
                    auto wr = co_await w.async_write(out.as_slice().first(1));
                    check(!wr);
                    if (!wr.error().is_closed()) {
                        failed(wr.error());
                    }
                    break;
                }
                const bool line = what % 10 == 1;
                const size_t len = line ? size_t(arg >> 1) % 64 + 1 : n;
                if (dir.unread.size() + len > Buffer) {
                    break;   // the write would wait for room: not in this one task
                }
                for (size_t k = 0; k < len; ++k) {
                    uint8_t v = line ? (k + 1 == len ? uint8_t('\n') : uint8_t('a' + (dir.next++ % 26))) : dir.next++;
                    out[k] = byte(v);
                    dir.unread.push_back(v);
                }
                spent += len;
                auto wr = co_await w.async_write(out.as_slice().first(len));
                if (!wr) {
                    failed(wr.error());
                    break;
                }
                check(*wr == len);
                sgcl_fuzz::output(len);   // the bytes moved (the row is per input byte: memory_bounds.txt)
                note_write();
                break;
            }
            case 2: {   // a read of at most n bytes: at least one, the model's first ones
                if (dir.unread.empty()) {
                    break;
                }
                if (cut) {
                    heal();
                }
                const time_point before = sgcl::clock::now();
                const bool at_once = timing && !conditioned && !held && before >= settled;
                auto rd = co_await r.async_read(room.as_slice().first(n));
                if (!rd) {
                    failed(rd.error());
                    break;
                }
                check(*rd >= 1 && *rd <= std::min(n, dir.unread.size()));
                spent += *rd;
                for (size_t k = 0; k < *rd; ++k) {
                    check(uint8_t(room[k]) == dir.unread.front());
                    dir.unread.pop_front();
                }
                check(!at_once || sgcl::clock::now() == before);
                break;
            }
            case 3: {   // a read_full of what is there, at most n
                const size_t m = std::min(n, dir.unread.size());
                if (m == 0) {
                    break;
                }
                if (cut) {
                    heal();
                }
                auto rd = co_await r.async_read_full(room.as_slice().first(m));
                if (!rd) {
                    failed(rd.error());   // a reset part way: the bytes before it are not counted
                    break;
                }
                check(*rd == m);
                spent += m;
                for (size_t k = 0; k < m; ++k) {
                    check(uint8_t(room[k]) == dir.unread.front());
                    dir.unread.pop_front();
                }
                break;
            }
            case 4: {   // a line, when the model holds a whole one
                auto end = std::find(dir.unread.begin(), dir.unread.end(), uint8_t('\n'));
                if (end == dir.unread.end()) {
                    break;
                }
                if (cut) {
                    heal();
                }
                const size_t len = size_t(end - dir.unread.begin());
                ++*lines;
                auto line = co_await r.async_read_line();
                if (!line) {
                    failed(line.error());
                    break;
                }
                check(bool(*line));
                const string& got = **line;
                size_t want = len;
                if (want > 0 && dir.unread[want - 1] == uint8_t('\r')) {
                    --want;   // read_line drops a CR before the LF
                }
                check(got.size() == want);
                spent += small_fills ? (len + 1) * FillCost : len + 1;
                for (size_t k = 0; k < want; ++k) {
                    check(uint8_t(got[k]) == dir.unread[k]);
                }
                dir.unread.erase(dir.unread.begin(), end + 1);
                break;
            }
            case 5: {   // conditions on the link, both ways
                latency = int64_t(arg >> 1) % 4 * millisecond;
                jitter = (arg >> 3) & 1 ? millisecond : duration::zero();
                bandwidth = data[i + 2] % 3 == 0 ? 0 : 1000ull * (1 + data[i + 3]);
                sim.set_link(sim.main_host(), b, {.latency = latency, .jitter = jitter, .bandwidth = bandwidth});
                conditioned = latency != duration::zero() || jitter != duration::zero() || bandwidth != 0;
                break;
            }
            case 6:   // the conditions lifted
                latency = jitter = duration::zero();
                bandwidth = 0;
                sim.set_link(sim.main_host(), b, {});
                conditioned = false;
                break;
            case 7:   // a cut, or a heal
                if (arg & 2) {
                    sim.partition(sim.main_host(), b);
                    cut = true;
                } else {
                    heal();
                }
                break;
            case 8:   // the clock moved on
                co_await async::sleep(int64_t(n) * millisecond);
                break;
            default:   // close_write; once the model is drained, the end is read
                if (!dir.write_closed) {
                    auto done = w.close_write();
                    if (!done) {
                        failed(done.error());
                        break;
                    }
                    dir.write_closed = true;
                } else if (dir.unread.empty()) {
                    if (cut) {
                        heal();
                    }
                    auto rd = co_await r.async_read(room.as_slice().first(n));
                    if (!rd) {
                        failed(rd.error());
                        break;
                    }
                    check(*rd == 0);
                }
                break;
            }
        }
        // what is left read, in order, the cut healed
        if (cut) {
            heal();
        }
        for (int d = 0; d < 2 && !broken; ++d) {
            Direction& dir = dirs[d];
            while (!dir.unread.empty()) {
                auto rd = co_await ends[1 - d].async_read(room.as_slice());
                if (!rd) {
                    failed(rd.error());
                    break;
                }
                check(*rd >= 1 && *rd <= dir.unread.size());
                for (size_t k = 0; k < *rd; ++k) {
                    check(uint8_t(room[k]) == dir.unread.front());
                    dir.unread.pop_front();
                }
            }
        }
        (void)ends[0].close();
        (void)ends[1].close();
        (void)l->close();
    }

    struct Outcome {
        bool ok;
        uint64_t hash;
        uint64_t steps;
        size_t faults;   // fired
        size_t lines;    // read_line calls
    };

    Outcome once(uint64_t seed, const sim::options& o, const uint8_t* data, size_t size, bool timing) {
        size_t lines = 0;
        size_t* counted = &lines;
        auto r = sim::run(seed, [data, size, timing, counted](sim::world w) { return drive(w, data, size, timing, counted); }, o);
        if (r) {
            return Outcome{true, r->trace_hash, r->steps, r->faults, lines};
        }
        std::fprintf(stderr, "simulated_connection: %s\n", r.error().message().c_str());   // the failure, before the trap
        return Outcome{false, 0, r.error().step(), 0, lines};
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < Header) {
        return 0;
    }
    uint64_t seed = 0;
    for (size_t i = 0; i < 4; ++i) {
        seed = seed << 8 | data[i];
    }
    sim::options o;
    o.trace = sim::trace_level::off;
    o.order = data[4] % 3 == 0 ? sim::schedule::random : data[4] % 3 == 1 ? sim::schedule::pct : sim::schedule::fifo;
    o.faults = faults_of(data[5], data[6]);
    o.swarm = false;
    o.link = {};   // no conditions but the operations'
    const bool timing = !(o.faults & (fault::delayed_wake | fault::late_timer));
    const Outcome a = once(seed, o, data, size, timing);
    const Outcome b = once(seed, o, data, size, timing);
    check(a.ok == b.ok && a.hash == b.hash && a.steps == b.steps && a.faults == b.faults);   // determinism
    check(a.ok);
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    ++reach.inputs;
    if ((o.faults & fault::small_buffers) && a.lines > 0) {
        ++reach.asked;
        if (o.faults == fault::small_buffers) {
            ++reach.alone;
            reach.fired += a.faults > 0;
        }
    }
    return 0;
}
