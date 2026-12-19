//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::s3 and net::sigv4: the module's server and its client over one kept
// connection on the loopback, and SigV4's signing alone. One case per run;
// prints one line, ns per operation, for compare.sh (CASES=s3). Go's
// standard library has no S3: the Go side (benchmarks/go/s3) is net/http's
// server and client with SigV4 written by hand (crypto/hmac, crypto/sha256),
// the server keeping objects as this one does — in a map, or in files
// written to a temporary name, synced (File.Sync: F_FULLFSYNC on macOS, as
// io's sync) and renamed, with a JSON file of the object's description
// beside it written the same way.
//
//   s3 server DIR|-            the server (keys demo/demo-secret) of DIR, or of memory for "-",
//                              on 127.0.0.1: prints "port N", serves until killed; with
//                              SGCL_BENCH_SERVER_STATS=1 until its standard input ends, then prints
//                              "server cycles=N cpu=S maxrss_mb=M" (the collector's cycles, the
//                              process's CPU time and peak resident memory)
//   s3 <case> sgcl ADDR [n]    the module's client against the server at ADDR (bucket "bench"
//                              made, the objects of the reads written first):
//     s3_put_1k, s3_put_1m     PUT of 1 KB, of 1 MB, with the client's CRC32 (its default): per request
//     s3_put_16m               PUT of 16 MiB (one request: part_size), async_put of a slice, sent as
//                              it is (DESIGN 1007): per request
//     s3_put_1k_sync,          the same PUTs of 1 KB and 16 MiB through the synchronous put of a
//     s3_put_16m_sync          span, which copies the body once into the call's own: per request
//     s3_put_1k_nosum          PUT of 1 KB with options::checksum none, the work of Go's side (which
//                              computes no checksum; the server's CRC64NVME of its own still made)
//     s3_get_1k, s3_get_1m     GET of 1 KB, of 1 MB read whole: per request
//     s3_put_1k_sse_s3,        the same PUT and GET of 1 KB with SSE-S3: a data key drawn, wrapped
//     s3_get_1k_sse_s3         under the server's master key and kept with the object; on the GET
//                              unwrapped and the block decrypted (Go's side has no SSE: no reference)
//     s3_head                  HEAD: per request
//     s3_list                  ListObjectsV2 of 100 objects, read into a listing: per request
//     s3_bucket                CreateBucket then DeleteBucket of an empty bucket: per pair (Go's side
//                              keeps no buckets: no reference)
//   s3 sigv4_sign sgcl - [n]   a GET request signed (canonical request, string to sign, HMAC
//                              chain of the day's key cached by nothing): per signature
//   s3 sigv4_sign_token sgcl - [n]
//                              the same with a session token of 470 characters: the token a secret
//                              field, the canonical request in wiping storage (DESIGN 1347)
//     s3_put_1k_sse_c          (of s3 <case> sgcl ADDR) PUT of 1 KB with an SSE-C key: the key's
//                              base64 a secret field of each request; the server encrypts the
//                              object under it (Go's side has no SSE: no reference)
//   s3 presign_get_literal sgcl - [n]
//                              client::presign_get of bucket "bench" and key "photos/2026/a.jpg",
//                              both literals, no request sent (the URL's key chain, canonical
//                              request and signature): per URL (no Go side: Go's standard
//                              library has no presign, the aws sdk is not on this machine)
//   s3 presign_get_kept sgcl - [n]
//                              the same, bucket and key strings the program keeps
#include <benchmarks/common.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/net.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;
    namespace s3 = sgcl::net::s3;
    namespace http = sgcl::net::http;

    void report(const char* what, double wall, double ops) {
        std::printf("s3 %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: s3 server DIR|- | s3 <case> sgcl ADDR [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    if (what == "server") {
        auto st = std::string(argv[2]) == "-" ? expected<s3::storage, io::error>(s3::storage::memory()) : s3::storage::directory(string(argv[2]));
        if (!st) {
            std::fprintf(stderr, "storage: %s\n", std::string(st.error().message().as_string_view()).c_str());
            return 1;
        }
        s3::server_options o;
        o.keys.push_back(s3::key{"demo", "demo-secret", {}, true});
        // SSE-S3 for the cases that ask for it (the others write plain objects)
        o.master_key = crypto::secret_bytes(32);
        s3::server srv(*st, o);
        http::server front;
        front.max_body_bytes = 0;
        front.route("/", srv.handler());
        auto l = net::tcp::listen("127.0.0.1:0").value();
        std::printf("port %u\n", unsigned(l.local_endpoint().port()));
        std::fflush(stdout);
        if (const char* e = std::getenv("SGCL_BENCH_SERVER_STATS"); e && std::string(e) == "1") {
            // served until the standard input ends, then the server's side
            // of the run: the collector's cycles, the process's CPU time and
            // its peak resident memory (DESIGN 1429)
            auto serving = async::spawn(front.async_serve(l));
            char buf[256];
            while (std::fread(buf, 1, sizeof buf, stdin) > 0) {
            }
            rusage r;
            ::getrusage(RUSAGE_SELF, &r);
            std::printf("server cycles=%zu cpu=%.2fs maxrss_mb=%.1f\n", collector::get_statistics().cycles, bench::cpu_seconds(), double(r.ru_maxrss) / (1 << 20));
            std::fflush(stdout);
            std::_Exit(0);
        }
        (void)front.serve(l);
        return 0;
    }
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    if (argc < 4) {
        return 2;
    }
    long n = argc > 4 ? std::atol(argv[4]) : 0;
    bool ok = true;
    if (what == "sigv4_sign" || what == "sigv4_sign_token") {
        n = n ? n : 200000;
        net::sigv4::credentials c;
        c.access_key = "AKIAIOSFODNN7EXAMPLE";
        c.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
        if (what == "sigv4_sign_token") {
            c.session_token = "IQoJb3JpZ2luX2VjEOn//////////wEaCXVzLWVhc3QtMSJHMEUCIQDcZ3bT7ZxXvQ0P8LkJQ9ZGv6x2mW0m4m5d0yJvC2N1gAIgS5L8wq3yW0QmH0lC0O4lQ0d3uJ0sD9Q8n0F5pR8r2fEq+gIIqv//////////ARAAGgw2MDk4ODI1NjMyNzMiDP8h0n1s0C3l8U1s0yqZAp3O8Yf6qK2j9mS0dR8xZ3qX0kV1a9N5w2p0Ls1b4k3uY7z8T0fH2m6G1d9xP4cQ5rV0kE3nW8j2yA7tL1sB6oF9iM4hU0gZ5qC3vX8eD2wR7aT1yN6pK0bJ9cS4fO3lH5mG8uI2zE1xQ7dV0rA6nW9tY3kL4jP5sB8oM2cF1hU7gZ0qC6vX3eD9wR4aT8yN1pK5bJ2cS7fO0lH3mG6uI9zE4xQ1dV8rA3nW6tY0kL7jP2sB5oM9cF4hU1gZ7qC3vX0eD6wR9aT";
        }
        net::sigv4::options o;
        o.time = time::datetime::from_unix(1369353600, time::zone::utc());
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            http::request r("GET", "https://examplebucket.s3.amazonaws.com/test.txt?list-type=2&prefix=photos%2F");
            r.set_header("Range", "bytes=0-9");
            r.set_header("X-Amz-Content-Sha256", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
            net::sigv4::sign(r, c, o);
            ok &= !r.header("Authorization").empty();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        return ok ? 0 : 1;
    }
    if (what == "presign_get_literal" || what == "presign_get_kept") {
        n = n ? n : 200000;
        s3::options po;
        po.credentials.access_key = "AKIAIOSFODNN7EXAMPLE";
        po.credentials.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
        po.region = "us-east-1";
        s3::client pc("http://127.0.0.1:9000", po);
        const string bucket("bench"), key("photos/2026/a.jpg");
        const bool literal = what == "presign_get_literal";
        auto loop = [&](long count) {
            for (long i = 0; i < count; ++i) {
                auto u = literal ? pc.presign_get("bench", "photos/2026/a.jpg") : pc.presign_get(bucket, key);
                ok &= u.has_value() && u->size() > 100;
            }
        };
        loop(n / 10);   // warmed up first
        auto t0 = bench::Clock::now();
        loop(n);
        report(what.c_str(), bench::seconds_since(t0), double(n));
        return ok ? 0 : 1;
    }
    s3::options so;
    so.credentials.access_key = "demo";
    so.credentials.secret_key = "demo-secret";
    so.retries = 0;
    if (what == "s3_put_1k_nosum") {
        so.checksum = s3::checksum::none;
    }
    const bool sse_s3 = what == "s3_put_1k_sse_s3" || what == "s3_get_1k_sse_s3";
    s3::put_options po;
    if (sse_s3) {
        po.server_side = s3::sse::s3;
    }
    if (what == "s3_put_1k_sse_c") {
        crypto::secret_bytes k(32);
        crypto::random::fill(k);
        po.sse_customer = s3::sse_customer_key(k);
    }
    s3::client c(string::concat("http://", string(argv[3])), so);
    const sgcl::string kb(std::string(1024, 'k'));   // the bodies the puts keep: owned (DESIGN 682)
    const sgcl::string mb(std::string(1 << 20, 'm'));
    if (what == "s3_put_1k_sync" || what == "s3_put_16m_sync") {
        // the synchronous form, on this thread: the caller's bytes as a span
        const bool big = what == "s3_put_16m_sync";
        n = n ? n : big ? 20 : 2000;
        const std::string mine(big ? size_t(16) << 20 : 1024, 'm');
        const span<const byte> body(reinterpret_cast<const byte*>(mine.data()), mine.size());
        (void)c.create_bucket("bench");
        ok &= bool(c.put("bench", "put.bin", body, po));   // warmed up first
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok &= bool(c.put("bench", "put.bin", body, po));
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        return ok ? 0 : 1;
    }
    const sgcl::string m16(std::string(size_t(16) << 20, 'm'));
    auto run = [&]() -> async::task<> {
        (void)co_await c.async_create_bucket("bench");
        if (what == "s3_put_1k" || what == "s3_put_1m" || what == "s3_put_16m" || what == "s3_put_1k_nosum" || what == "s3_put_1k_sse_s3" ||
            what == "s3_put_1k_sse_c") {
            const bool big = what == "s3_put_1m";
            const bool huge = what == "s3_put_16m";
            n = n ? n : huge ? 20 : big ? 300 : 2000;
            const slice<const byte> body(huge ? m16 : big ? mb : kb);
            ok &= bool(co_await c.async_put("bench", "put.bin", body, po));   // warmed up first
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await c.async_put("bench", "put.bin", body, po));
            }
            report(what.c_str(), bench::seconds_since(t0), double(n));
        } else if (what == "s3_get_1k" || what == "s3_get_1m" || what == "s3_head" || what == "s3_get_1k_sse_s3") {
            const bool big = what == "s3_get_1m";
            n = n ? n : big ? 2000 : 20000;
            const slice<const byte> body(big ? mb : kb);
            ok &= bool(co_await c.async_put("bench", "get.bin", body, po));
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                if (what == "s3_head") {
                    auto h = co_await c.async_head("bench", "get.bin");
                    ok &= h && h->size == body.size();
                } else {
                    auto o = co_await c.async_get("bench", "get.bin");
                    if (!o) {
                        ok = false;
                        continue;
                    }
                    auto b = co_await o->async_bytes();
                    ok &= b && b->size() == body.size();
                }
            }
            report(what.c_str(), bench::seconds_since(t0), double(n));
        } else if (what == "s3_list") {
            n = n ? n : 5000;
            for (int i = 0; i < 100; ++i) {
                ok &= bool(co_await c.async_put("bench", string(std::string("many/object-") + std::to_string(i)), string("x")));
            }
            s3::list_options lo;
            lo.prefix = "many/";
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto l = co_await c.async_list("bench", lo);
                ok &= l && l->objects.size() == 100;
            }
            report("s3_list", bench::seconds_since(t0), double(n));
        } else if (what == "s3_bucket") {
            n = n ? n : 5000;
            ok &= bool(co_await c.async_create_bucket("made"));   // warmed up first
            ok &= bool(co_await c.async_remove_bucket("made"));
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await c.async_create_bucket("made"));
                ok &= bool(co_await c.async_remove_bucket("made"));
            }
            report("s3_bucket", bench::seconds_since(t0), double(n));
        } else {
            ok = false;
        }
    };
    async::spawn(run()).wait();
    return ok ? 0 : 1;
}
