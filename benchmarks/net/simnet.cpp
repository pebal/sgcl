//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::simulated_network: what the simulation costs, its connections with no
// delay between two hosts, both ends tasks. One case per run; prints one
// line, ns per operation, for compare.sh (CASES=simnet). The Go side
// (benchmarks/go/simnet) is net.Pipe, Go's connection in memory (a
// rendezvous, no buffer: the nearest thing the standard library has).
//
//   simnet pingpong sgcl [n]    64 B there and back over a simulated connection: per round trip
//   simnet stream sgcl [mb]     mb megabytes one way, 32 KB writes: per byte, and GB/s
//   simnet pipe_pingpong sgcl [n]  the same pingpong over connection::in_memory, the module's net.Pipe: per round trip
//   simnet pipe_pingpongmany sgcl [n] [k]  pipe_pingpong over k connection::in_memory pairs at once (2 x the cores:
//                               more tasks than workers): per round trip of all (RULES 7, DESIGN 1122)
//   simnet pipe_stream sgcl [mb]   the same stream over connection::in_memory: per byte, and GB/s (Go's stream is its twin)
//   simnet udp sgcl [n]         a datagram of 64 B sent and received between two hosts, in turn: per datagram (no Go side)
//   simnet lines sgcl [n]       n lines of 64 B (the new line counted) one way over a simulated connection, written
//                               32 KB at a time, read by async_read_line: per line (the line buffer's raw reads,
//                               which try the network before a frame of their own, DESIGN 875 O3; Go: bufio.Reader's
//                               ReadString over net.Pipe, not like for like, as stream)
//   simnet pipe_lines sgcl [n]  the same lines over connection::in_memory: per line (Go's lines is its twin)
#include <benchmarks/common.h>
#include <benchmarks/placement.h>   // SGCL_BENCH_PAD_PAGES: the scheduler's objects moved on purpose, for A/B runs
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>

#include <algorithm>
#include <cstdio>
#include <thread>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;

    void report(const char* what, double wall, double ops, double bytes = 0) {
        if (bytes > 0) {
            std::printf("simnet %s ns/op=%.3f GB/s=%.2f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, bytes / wall / 1e9, wall, bench::cpu_seconds());
        } else {
            std::printf("simnet %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
        }
    }

    async::task<> echo(net::connection c) {
        vector<byte> b(64);
        for (;;) {
            auto n = co_await c.async_read_full(b);
            if (!n || *n == 0) {
                co_return;
            }
            if (!co_await c.async_write(b)) {
                co_return;
            }
        }
    }

    async::task<bool> pingpong(net::connection c, long n) {
        vector<byte> b(64);
        for (long i = 0; i < n; ++i) {
            if (!co_await c.async_write(b)) {
                co_return false;
            }
            auto r = co_await c.async_read_full(b);
            if (!r || *r != 64) {
                co_return false;
            }
        }
        co_return true;
    }

    async::task<uint64_t> sink(net::connection c) {
        vector<byte> b(32 * 1024);
        uint64_t total = 0;
        for (;;) {
            auto n = co_await c.async_read(b);
            if (!n || *n == 0) {
                co_return total;
            }
            total += *n;
        }
    }

    async::task<bool> source(net::connection c, uint64_t bytes) {
        vector<byte> b(32 * 1024);
        for (uint64_t sent = 0; sent < bytes; sent += b.size()) {
            if (!co_await c.async_write(b)) {
                co_return false;
            }
        }
        co_return (bool)c.close_write();
    }

    constexpr size_t LineBytes = 64;   // a line of the lines case, its new line counted

    // n lines of LineBytes, 32 KB a write (512 lines), then the end
    async::task<bool> line_source(net::connection c, long n) {
        vector<byte> b(32 * 1024);
        for (size_t i = 0; i < b.size(); ++i) {
            b[i] = byte(i % LineBytes == LineBytes - 1 ? '\n' : 'a' + i % 26);
        }
        const long per_write = long(b.size() / LineBytes);
        for (long sent = 0; sent < n; sent += per_write) {
            const long k = std::min(per_write, n - sent);
            if (!co_await c.async_write(b.as_slice().first(size_t(k) * LineBytes))) {
                co_return false;
            }
        }
        co_return (bool)c.close_write();
    }

    // The lines read to the end: how many, each checked for its length
    async::task<long> line_sink(net::connection c) {
        long lines = 0;
        for (;;) {
            auto line = co_await c.async_read_line();
            if (!line || !*line) {
                co_return lines;
            }
            if ((**line).size() != LineBytes - 1) {
                co_return -1;
            }
            ++lines;
        }
    }

    async::task<net::connection> accept_one(net::listener l) {
        auto c = co_await l.async_accept();
        co_return c ? *c : net::connection();
    }

    // Two hosts and a connection between them: the server's end, the client's
    struct Pair {
        net::simulated_network sim;
        net::connection server, client;

        Pair() {
            sim.install();
            auto a = sim.add_host("a");
            auto l = a.run(net::tcp::async_listen(":1")).wait().value();
            auto accepting = async::spawn(a.run(accept_one(l)));
            client = net::tcp::connect("a:1").value();
            server = accepting.wait();
        }
    };
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: simnet <pingpong|stream|pipe_pingpong|pipe_pingpongmany|pipe_stream|udp|lines|pipe_lines> sgcl [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    bool ok = true;
    if (what == "pingpong" || what == "pipe_pingpong") {
        long n = argc > 3 ? std::atol(argv[3]) : 1000000;
        net::connection server, client;
        optional<Pair> pair;
        if (what == "pingpong") {
            pair.emplace();
            server = pair->server;
            client = pair->client;
        } else {
            auto p = net::connection::in_memory();
            server = p.first;
            client = p.second;
        }
        auto echoing = async::spawn(echo(server));
        auto t0 = bench::Clock::now();
        ok = async::spawn(pingpong(client, n)).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        (void)client.close();
        echoing.wait();
    } else if (what == "pipe_pingpongmany") {
        long n = argc > 3 && std::atol(argv[3]) > 0 ? std::atol(argv[3]) : 1000000;
        unsigned k = argc > 4 && std::atol(argv[4]) > 0 ? unsigned(std::atol(argv[4])) : 2 * std::max(1u, std::thread::hardware_concurrency());
        n -= n % k;
        sgcl::vector<sgcl::net::connection> clients;
        sgcl::vector<sgcl::async::task<>> echoes;
        for (unsigned t = 0; t < k; ++t) {
            auto p = net::connection::in_memory();
            echoes.push_back(async::spawn(echo(p.first)));
            clients.push_back(p.second);
        }
        sgcl::vector<sgcl::async::task<bool>> pings;
        auto t0 = bench::Clock::now();
        for (auto& c : clients) {
            pings.push_back(async::spawn(pingpong(c, n / k)));
        }
        for (auto& p : pings) {
            ok = p.wait() && ok;
        }
        double wall = bench::seconds_since(t0);
        std::printf("simnet pipe_pingpongmany pairs=%u ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / double(n), double(n) / wall, wall, bench::cpu_seconds());
        for (auto& c : clients) {
            (void)c.close();
        }
        for (auto& e : echoes) {
            e.wait();
        }
    } else if (what == "stream" || what == "pipe_stream") {
        long mb = argc > 3 ? std::atol(argv[3]) : 1024;
        uint64_t bytes = uint64_t(mb) << 20;
        net::connection server, client;
        optional<Pair> pair;
        if (what == "stream") {
            pair.emplace();
            server = pair->server;
            client = pair->client;
        } else {
            auto p = net::connection::in_memory();
            server = p.first;
            client = p.second;
        }
        auto receiving = async::spawn(sink(server));
        auto t0 = bench::Clock::now();
        ok = async::spawn(source(client, bytes)).wait();
        ok &= receiving.wait() == bytes;
        report(what.c_str(), bench::seconds_since(t0), double(bytes), double(bytes));
    } else if (what == "udp") {
        long n = argc > 3 ? std::atol(argv[3]) : 1000000;
        net::simulated_network sim;
        sim.install();
        auto a = sim.add_host("a");
        auto there = a.run(net::udp::async_bind(":9")).wait().value();
        auto here = net::udp::connect("a:9").value();
        vector<byte> b(64);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok &= (bool)here.send(b);
            ok &= (bool)there.receive_from(b);
        }
        report("udp", bench::seconds_since(t0), double(n));
    } else if (what == "lines" || what == "pipe_lines") {
        long n = argc > 3 ? std::atol(argv[3]) : 1000000;
        net::connection server, client;
        optional<Pair> pair;
        if (what == "lines") {
            pair.emplace();
            server = pair->server;
            client = pair->client;
        } else {
            auto p = net::connection::in_memory();
            server = p.first;
            client = p.second;
        }
        auto reading = async::spawn(line_sink(server));
        auto t0 = bench::Clock::now();
        ok = async::spawn(line_source(client, n)).wait();
        ok &= reading.wait() == n;
        report(what.c_str(), bench::seconds_since(t0), double(n));
    } else {
        return 2;
    }
    return ok ? 0 : 1;
}
