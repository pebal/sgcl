//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav: the module's server of a temporary directory and its client,
// over one connection. One case per run; prints one line, ns per operation,
// for compare.sh (CASES=webdav). Go's standard library has no WebDAV
// (x/net/webdav is not taken): the Go side (benchmarks/go/webdav) is
// net/http's server and client, GET by http.FileServer, PUT and PROPFIND by
// hand (encoding/xml), the same tree.
//
//   webdav server DIR [share]  the server of DIR under /dav on 127.0.0.1: prints "port N", serves until killed
//                              (with SGCL_BENCH_SERVER_STATS=1 until its standard input ends, then prints
//                              "server cycles=N cpu=S maxrss_mb=M", as s3's server);
//                              share: its max_locks_per_client (the lock cases fill the table from one client)
//   webdav <case> sgcl ADDR [n] the module's client against the server at ADDR:
//     webdav_get               GET of a file of 64 KB: per request
//     webdav_put               PUT of 64 KB: per request
//     webdav_propfind          PROPFIND, Depth 1, of a collection of 100 files, read into resources: per request
//     webdav_fill              n locks taken on new files of /held (the table the lock cases run against): per lock
//     webdav_lock              LOCK and UNLOCK of /lk.bin, with the locks of webdav_fill held: per pair
//     webdav_put_small         PUT of 16 bytes to /small.bin, with the locks of webdav_fill held: per request
//   (with the reference, benchmarks/go/webdav against benchmarks/go/xwebdav, x/net's server with its memory locks)
#include <benchmarks/common.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

namespace {
    using namespace sgcl;
    namespace dav = sgcl::net::webdav;

    void report(const char* what, double wall, double ops) {
        std::printf("webdav %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: webdav server DIR [share] | webdav <webdav_get|webdav_put|webdav_propfind|webdav_fill|webdav_lock|webdav_put_small> sgcl ADDR [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    if (what == "server") {
        dav::server_options o{.prefix = "/dav", .allow_anonymous = true};   // open, as the Go side's x/net webdav server (no authentication) (DESIGN 1465)
        if (argc > 3) {
            o.max_locks_per_client = size_t(std::atol(argv[3]));
        }
        dav::server d(string(argv[2]), o);
        net::http::server srv;
        srv.route("/dav/", [d](net::http::request r, net::http::response_writer w) { return d.async_serve(r, w); });
        auto l = net::tcp::listen("127.0.0.1:0").value();
        std::printf("port %u\n", unsigned(l.local_endpoint().port()));
        std::fflush(stdout);
        if (const char* e = std::getenv("SGCL_BENCH_SERVER_STATS"); e && std::string(e) == "1") {
            // served until the standard input ends, then the server's side
            // of the run: the collector's cycles, the process's CPU time and
            // its peak resident memory (DESIGN 1429)
            auto serving = async::spawn(srv.async_serve(l));
            char buf[256];
            while (std::fread(buf, 1, sizeof buf, stdin) > 0) {
            }
            rusage r;
            ::getrusage(RUSAGE_SELF, &r);
            std::printf("server cycles=%zu cpu=%.2fs maxrss_mb=%.1f\n", collector::get_statistics().cycles, bench::cpu_seconds(), double(r.ru_maxrss) / (1 << 20));
            std::fflush(stdout);
            std::_Exit(0);
        }
        (void)srv.serve(l);
        return 0;
    }
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    if (argc < 4) {
        return 2;
    }
    dav::client c(string::concat("http://", string(argv[3]), "/dav/"));
    long n = argc > 4 ? std::atol(argv[4]) : 0;
    bool ok = true;
    string body(std::string(65536, 'w'));
    auto run = [&]() -> async::task<> {
        if (what == "webdav_get") {
            n = n ? n : 20000;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto r = co_await c.async_read(string("/data.bin"));
                ok &= r && r->size() == 65536;
            }
            report("webdav_get", bench::seconds_since(t0), double(n));
        } else if (what == "webdav_put") {
            n = n ? n : 10000;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await c.async_write(string("/put.bin"), body));
            }
            report("webdav_put", bench::seconds_since(t0), double(n));
        } else if (what == "webdav_propfind") {
            n = n ? n : 5000;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto r = co_await c.async_list(string("/many"));
                ok &= r && r->size() == 100;
            }
            report("webdav_propfind", bench::seconds_since(t0), double(n));
        } else if (what == "webdav_fill") {
            n = n ? n : 1000;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await c.async_lock(string::concat("/held/h", std::to_string(i), "-", std::to_string(::getpid())), std::chrono::hours(1)));
            }
            report("webdav_fill", bench::seconds_since(t0), double(n));
        } else if (what == "webdav_lock") {
            n = n ? n : 5000;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto token = co_await c.async_lock(string("/lk.bin"), std::chrono::hours(1));
                ok &= token && bool(co_await c.async_unlock(string("/lk.bin"), *token));
            }
            report("webdav_lock", bench::seconds_since(t0), double(n));
        } else if (what == "webdav_put_small") {
            n = n ? n : 10000;
            string small("0123456789abcdef");
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await c.async_write(string("/small.bin"), small));
            }
            report("webdav_put_small", bench::seconds_since(t0), double(n));
        } else {
            ok = false;
        }
    };
    async::spawn(run()).wait();
    return ok ? 0 : 1;
}
