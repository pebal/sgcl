//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::grpc: the module's channel against its server in one process, h2c on
// the loopback, one channel (one HTTP/2 connection). One case per run;
// prints one line, ns per operation, for compare.sh (CASES=grpc). The Go
// side is grpc-go doing the same in one process (a program of the scratch
// module that holds grpc-go, never in the repository: compare.sh takes its
// binary from SGCL_GRPC_GO_BENCH). SGCL_BENCH_GC=1 adds the collector's
// line over each timed loop (benchmarks/gc_line.h).
//
//   grpc unary sgcl [n]        a unary call of a 64-byte message and its echo, one after another: per call
//   grpc unary_par sgcl [n]    the same from 64 tasks at once over the one channel: per call
//   grpc stream sgcl [n]       n messages of 64 B the server streams to one call: per message
//   grpc bidi sgcl [n]         a message of 64 B there and back on one bidirectional call: per round trip
//   grpc unary_large sgcl [n]  a unary call of 1 MB and an echo of 16 B: per call, and MB/s up
//   grpc unary_creds sgcl [n]  the unary call with the channel's credentials hook handing out a bearer token
//                              of 40 characters (crypto::secret_text) before each call: per call
//   grpc grpc_dropped_pending sgcl [n]  n bidirectional calls (100 by default), each sending a message of 1 MiB to a
//                              server whose max_receive is 64 KiB: its reader refuses the message by its prefix and
//                              its handler, waiting for it, ends the call, the rest of the message framed and
//                              waiting in the call's request stream when the call ends; prints the collector's
//                              cycles during the loop and the peak resident memory (DESIGN 1402, 1412); no Go side
//   grpc grpc_metadata sgcl [n]       a metadata of three entries (add, set, add_binary of 16 bytes) by literal keys, no network: per metadata
//   grpc grpc_metadata_kept sgcl [n]  the same, the keys strings the program keeps: per metadata
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/net.h>
#include <sgcl/net/grpc.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;
    namespace grpc = sgcl::net::grpc;

    struct msg {
        vector<byte> body;

        void describe(field_list& f) {
            f.add("body", body).number(1);
        }
    };

    void report(const char* what, double wall, double ops, double bytes = 0) {
        if (bytes > 0) {
            std::printf("grpc %s ns/op=%.1f MB/s=%.1f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, bytes / wall / 1e6, wall, bench::cpu_seconds());
        } else {
            std::printf("grpc %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
        }
    }

    async::task<expected<void, grpc::error>> stream_n(grpc::context, msg m, async::channel<msg> out) {
        long n = long(m.body.size());   // the count rides in the request's length
        msg one{vector<byte>(64)};
        for (long i = 0; i < n; ++i) {
            if (!co_await out.send(one)) {
                break;
            }
        }
        co_return expected<void, grpc::error>();
    }

    async::task<expected<void, grpc::error>> echo_each(grpc::context, async::channel<msg> in, async::channel<msg> out) {
        while (auto m = co_await in.receive()) {
            if (!co_await out.send(*m)) {
                break;
            }
        }
        co_return expected<void, grpc::error>();
    }

    // The message waited for: the large one refused by its prefix (the
    // refusing server's max_receive), which ends the requests, so that the
    // client has framed it before the call ends; a handler that refused at
    // once would end the call before the client framed anything (DESIGN 1412)
    async::task<expected<void, grpc::error>> refuse(grpc::context, async::channel<msg> in, async::channel<msg>) {
        (void)co_await in.receive();
        co_return unexpected(grpc::error(grpc::code::unavailable, "refused"));
    }

    // grpc_dropped_pending: one call; the status is the server's refusal, or
    // the message's send cut short by the call's end
    async::task<bool> dropped_pending(grpc::channel ch) {
        auto call = ch.bidi_stream<msg, msg>("/bench.Echo/Refuse");
        auto out = call.requests();
        (void)co_await out.send(msg{vector<byte>(size_t(1) << 20)});
        auto r = co_await call.async_finish();
        co_return !r;
    }

    async::task<bool> calls(grpc::channel ch, long n) {
        msg m{vector<byte>(64)};
        for (long i = 0; i < n; ++i) {
            auto r = co_await ch.async_call<msg, msg>("/bench.Echo/Unary", m);
            if (!r || r->body.size() != 64) {
                co_return false;
            }
        }
        co_return true;
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: grpc <unary|unary_par|stream|bidi|unary_large|unary_creds|grpc_metadata|grpc_metadata_kept> sgcl [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    if (what == "grpc_metadata" || what == "grpc_metadata_kept") {
        n = n ? n : 2000000;
        const string user("x-user"), trace("x-trace-id"), raw_key("x-raw-bin");
        const string value("user-7"), id("4bf92f3577b34da6");
        const vector<byte> raw(16, byte(0x5a));
        const bool literal = what == "grpc_metadata";
        size_t total = 0;
        auto pass = [&](long count) {
            for (long i = 0; i < count; ++i) {
                grpc::metadata m;
                if (literal) {
                    m.add("x-user", value).set("x-trace-id", id).add_binary("x-raw-bin", raw);
                } else {
                    m.add(user, value).set(trace, id).add_binary(raw_key, raw);
                }
                total += m.size();
            }
        };
        pass(n / 10);   // warm-up
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        pass(n);
        report(what.c_str(), bench::seconds_since(t0), double(n));
        gc.print(what.c_str(), double(n));
        return total == size_t(n + n / 10) * 3 ? 0 : 1;
    }
    grpc::server srv;
    srv.unary<msg, msg>("/bench.Echo/Unary", [](grpc::context, msg m) {
        if (m.body.size() > 64) {
            return msg{vector<byte>(16)};
        }
        return m;
    });
    srv.server_streaming<msg, msg>("/bench.Echo/Stream", stream_n);
    srv.bidi_streaming<msg, msg>("/bench.Echo/Bidi", echo_each);
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(srv.async_serve(l));
    grpc::channel ch("http://" + l.local_endpoint().to_string());
    if (!ch.call<msg, msg>("/bench.Echo/Unary", {vector<byte>(64)})) {   // the connection made first
        return 1;
    }
    bool ok = true;
    if (what == "unary") {
        n = n ? n : 100000;
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        ok = async::spawn(calls(ch, n)).wait();
        report("unary", bench::seconds_since(t0), double(n));
        gc.print("unary", double(n));
    } else if (what == "unary_par") {
        n = n ? n : 640000;
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        vector<async::task<bool>> all;
        for (int k = 0; k < 64; ++k) {
            all.push_back(async::spawn(calls(ch, n / 64)));
        }
        for (auto& t : all) {
            ok &= t.wait();
        }
        report("unary_par", bench::seconds_since(t0), double(n / 64 * 64));
        gc.print("unary_par", double(n / 64 * 64));
    } else if (what == "stream") {
        n = n ? n : 1000000;
        auto run = [](grpc::channel ch, long n) -> async::task<bool> {   // received in a task, as Go's in a goroutine
            auto call = ch.server_stream<msg, msg>("/bench.Echo/Stream", {vector<byte>(size_t(n))});
            auto in = call.responses();
            long got = 0;
            while (auto m = co_await in.receive()) {
                got += m->body.size() == 64;
            }
            co_return (bool)co_await call.async_finish() && got == n;
        };
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        ok = async::spawn(run(ch, n)).wait();
        report("stream", bench::seconds_since(t0), double(n));
        gc.print("stream", double(n));
    } else if (what == "bidi") {
        n = n ? n : 100000;
        auto run = [](grpc::channel ch, long n) -> async::task<bool> {
            auto call = ch.bidi_stream<msg, msg>("/bench.Echo/Bidi");
            auto out = call.requests();
            auto in = call.responses();
            msg m{vector<byte>(64)};
            for (long i = 0; i < n; ++i) {
                if (!co_await out.send(m)) {
                    co_return false;
                }
                if (!co_await in.receive()) {
                    co_return false;
                }
            }
            out.close();
            co_return (bool)co_await call.async_finish();
        };
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        ok = async::spawn(run(ch, n)).wait();
        report("bidi", bench::seconds_since(t0), double(n));
        gc.print("bidi", double(n));
    } else if (what == "unary_creds") {
        n = n ? n : 100000;
        grpc::channel::options co;
        co.credentials_over_plaintext = true;   // h2c on the loopback
        co.credentials = []() -> async::task<expected<crypto::secret_text, grpc::error>> {
            co_return crypto::secret_text("Bearer 0123456789abcdef0123456789abcdef");
        };
        grpc::channel cc("http://" + l.local_endpoint().to_string(), co);
        ok = bool(cc.call<msg, msg>("/bench.Echo/Unary", {vector<byte>(64)}));   // its connection made first
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        ok = ok && async::spawn(calls(cc, n)).wait();
        report("unary_creds", bench::seconds_since(t0), double(n));
        gc.print("unary_creds", double(n));
        cc.close();
    } else if (what == "grpc_dropped_pending") {
        n = n ? n : 100;
        grpc::server::options ro;
        ro.max_receive = size_t(64) << 10;   // the message refused by its prefix
        grpc::server refusing(ro);
        refusing.bidi_streaming<msg, msg>("/bench.Echo/Refuse", refuse);
        auto rl = net::tcp::listen("127.0.0.1:0").value();
        auto rserving = async::spawn(refusing.async_serve(rl));
        grpc::channel rch("http://" + rl.local_endpoint().to_string());
        const size_t c0 = collector::get_statistics().cycles;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n && ok; ++i) {
            ok = async::spawn(dropped_pending(rch)).wait();
        }
        const double wall = bench::seconds_since(t0);
        rch.close();
        refusing.close();
        (void)rserving.wait();
        double peak_mb = 0;
#if !defined(_WIN32)
        rusage ru;
        ::getrusage(RUSAGE_SELF, &ru);
#if defined(__APPLE__)
        peak_mb = double(ru.ru_maxrss) / (1 << 20);
#else
        peak_mb = double(ru.ru_maxrss) / 1024;
#endif
#endif
        std::printf("grpc grpc_dropped_pending n=%ld ns/op=%.1f cycles=%zu peak_mb=%.1f wall=%.2fs cpu=%.2fs\n", n, wall * 1e9 / double(n),
                    collector::get_statistics().cycles - c0, peak_mb, wall, bench::cpu_seconds());
    } else if (what == "unary_large") {
        n = n ? n : 2000;
        msg big{vector<byte>(1 << 20)};
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n && ok; ++i) {
            auto r = ch.call<msg, msg>("/bench.Echo/Unary", big);
            ok = r && r->body.size() == 16;
        }
        report("unary_large", bench::seconds_since(t0), double(n), double(n) * (1 << 20));
        gc.print("unary_large", double(n));
    } else {
        return 2;
    }
    srv.close();
    return ok ? 0 : 1;
}
