//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::jsonrpc: the module's peers over TCP, one JSON a line, and its
// methods on their own. One case per run; prints one line, ns per
// operation, for compare.sh (CASES=jsonrpc). The Go side
// (benchmarks/go/jsonrpc) is Go's net/rpc/jsonrpc, client and server (JSON-RPC
// 1.0 over a stream of JSON values: the same exchange of an object each way).
//
//   jsonrpc server               the module's server on 127.0.0.1: prints "port N", serves until killed
//   jsonrpc server_length        the same, each message framed by its Content-Length (LSP's framing)
//   jsonrpc <case> sgcl ADDR [n] the module's peer against the server at ADDR:
//     jsonrpc_call               "add" of two integers, one call at a time: per call
//     jsonrpc_call_length        the same framed by Content-Length, against server_length; no Go
//                                equivalent (net/rpc/jsonrpc frames by the JSON value alone)
//     jsonrpc_parallel           the same from 64 tasks at once over one connection: per call
//   jsonrpc jsonrpc_handle sgcl [n]  a request's text handled by the methods into the response's text (no network): per request
//   jsonrpc jsonrpc_batch sgcl [n]   batches of 1 000 "add" calls over HTTP (the module's client, its
//                                    methods served by an http::server of this process): per call; no Go
//                                    equivalent (net/rpc/jsonrpc has no batch)
//   jsonrpc jsonrpc_dropped sgcl [n] n links (100 by default) over in-memory pairs, one JSON a line, each sent 1 MiB
//                                    of a line never ended and let go of with both ends open: the link's buffer
//                                    waits for the collector (DESIGN 1402, probe 1385's F2); prints the
//                                    collector's cycles during the loop and the peak resident memory; no Go side
#include <benchmarks/common.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>
#include <sgcl/net/http.h>
#include <sgcl/net/jsonrpc.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;
    namespace rpc = sgcl::net::jsonrpc;
    using encoding::json;

    void report(const char* what, double wall, double ops) {
        std::printf("jsonrpc %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    // The peak resident memory of the process, MB
    double peak_mb() {
#if defined(_WIN32)
        return 0;
#else
        rusage r;
        ::getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
        return double(r.ru_maxrss) / (1 << 20);
#else
        return double(r.ru_maxrss) / 1024;
#endif
#endif
    }

    // One link of jsonrpc_dropped, let go of in a frame of its own (nothing of
    // it left on the stack): part of a line in its buffer, both ends open
    SGCL_NOINLINE bool dropped_link(span<const byte> part, const rpc::peer::options& o) {
        auto ends = net::connection::in_memory();
        auto peer = rpc::peer::connect(ends.second, o);
        const byte one[1] = {byte('x')};
        bool ok = ends.first.write(part).has_value();
        ok &= ends.first.write(span<const byte>(one, 1)).has_value();   // taken once the part is in the link's buffer
        return ok;
    }

    rpc::methods arith() {
        rpc::methods m;
        m.add("add", [](const json& p) -> expected<json, rpc::error> { return json(p["a"].as_int(0) + p["b"].as_int(0)); });
        return m;
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: jsonrpc <server|server_length> | jsonrpc <jsonrpc_call|jsonrpc_call_length|jsonrpc_parallel> sgcl ADDR [n] | jsonrpc <jsonrpc_handle|jsonrpc_batch> sgcl [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    rpc::peer::options o;
    o.framing = what == "server_length" || what == "jsonrpc_call_length" ? rpc::framing::content_length : rpc::framing::line;
    if (what == "server" || what == "server_length") {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        std::printf("port %u\n", unsigned(l.local_endpoint().port()));
        std::fflush(stdout);
        o.methods = arith();
        async::spawn([](net::listener l, rpc::peer::options o) -> async::task<> {
            for (;;) {
                auto c = co_await l.async_accept();
                if (!c) {
                    co_return;
                }
                async::go([](rpc::peer p) -> async::task<> { (void)co_await p.async_wait(); }(rpc::peer::connect(*c, o)));
            }
        }(l, o)).wait();
        return 0;
    }
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    if (what == "jsonrpc_handle") {
        long n = argc > 3 ? std::atol(argv[3]) : 300000;
        rpc::methods m = arith();
        string text(R"({"jsonrpc":"2.0","method":"add","params":{"a":20,"b":22},"id":1})");
        size_t total = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            total += m.handle(text)->size();
        }
        report("jsonrpc_handle", bench::seconds_since(t0), double(n));
        return total ? 0 : 1;
    }
    if (what == "jsonrpc_batch") {
        long n = argc > 3 ? std::atol(argv[3]) : 200;   // batches
        rpc::methods m = arith();
        net::http::server srv;
        srv.route("/rpc", [m](net::http::request req, net::http::response_writer w) { return m.async_serve(req, w); });
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        rpc::client client(string("http://" + std::string(l.local_endpoint().to_string().as_string_view()) + "/rpc"));
        vector<rpc::batch_entry> batch;
        for (int i = 0; i < 1000; ++i) {
            batch.push_back({string("add"), json::object({{string("a"), json(i)}, {string("b"), json(1)}}), false});
        }
        bool ok = true;
        auto one = [&] {
            auto r = client.batch(batch);
            ok &= r && r->size() == 1000 && (*r)[999] && (*r)[999]->as_int(0) == 1000;
        };
        one();   // the connection made and the path warmed first
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            one();
        }
        report("jsonrpc_batch", bench::seconds_since(t0), double(n) * 1000);
        srv.close();
        (void)serving.wait();
        return ok ? 0 : 1;
    }
    if (what == "jsonrpc_dropped") {
        const long n = argc > 3 && std::atol(argv[3]) > 0 ? std::atol(argv[3]) : 100;
        const std::string part = "{\"jsonrpc\":\"2.0\",\"method\":\"m\",\"params\":\"" + std::string(size_t(1) << 20, 'x');
        const span<const byte> bytes(reinterpret_cast<const byte*>(part.data()), part.size());
        bool ok = true;
        const size_t c0 = collector::get_statistics().cycles;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok &= dropped_link(bytes, o);
        }
        const double wall = bench::seconds_since(t0);
        std::printf("jsonrpc jsonrpc_dropped n=%ld ns/op=%.1f cycles=%zu peak_mb=%.1f wall=%.2fs cpu=%.2fs\n", n, wall * 1e9 / double(n),
                    collector::get_statistics().cycles - c0, peak_mb(), wall, bench::cpu_seconds());
        return ok ? 0 : 1;
    }
    if (argc < 4) {
        return 2;
    }
    auto c = net::tcp::connect(string(argv[3])).value();
    auto p = rpc::peer::connect(c, o);
    long n = argc > 4 ? std::atol(argv[4]) : 0;
    bool ok = true;
    auto args = json::object({{string("a"), json(20)}, {string("b"), json(22)}});
    auto run = [&]() -> async::task<> {
        if (what == "jsonrpc_call" || what == "jsonrpc_call_length") {
            n = n ? n : 50000;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto r = co_await p.async_call(string("add"), args);
                ok &= r && r->as_int(0) == 42;
            }
            report(what.c_str(), bench::seconds_since(t0), double(n));
        } else if (what == "jsonrpc_parallel") {
            n = n ? n : 640000;
            auto t0 = bench::Clock::now();
            vector<async::task<bool>> all;
            for (int k = 0; k < 64; ++k) {
                all.push_back(async::spawn([](rpc::peer p, json args, long m) -> async::task<bool> {
                    bool ok = true;
                    for (long i = 0; i < m; ++i) {
                        auto r = co_await p.async_call(string("add"), args);
                        ok &= r && r->as_int(0) == 42;
                    }
                    co_return ok;
                }(p, args, n / 64)));
            }
            for (auto& t : all) {
                ok &= co_await t;
            }
            report("jsonrpc_parallel", bench::seconds_since(t0), double(n));
        } else {
            ok = false;
        }
        p.close();
    };
    async::spawn(run()).wait();
    return ok ? 0 : 1;
}
