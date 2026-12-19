//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The per-call costs of the 1c g4a package (DESIGN 629): one case per run,
// one line, ns per operation, for compare.sh. Go's side of the webhooks is
// benchmarks/go/webhook (crypto/hmac by hand, the same body).
//
//   g4a accepts                 request::accepts of a browser's Accept, two offers
//   g4a shed_off|shed_on        a GET through a recorder, without and with load_shed
//   g4a idem_off|idem_miss|idem_hit   a POST of 1 KiB, without the middleware, a new key, a kept key
//   g4a webhook_sign|webhook_verify   1 KiB body
//   g4a assets_url              assets::url among 1000 files
//   g4a html_plain|html_nonce   w.html of a page of 2 KiB with 4 scripts, without and with csp
//   g4a upload_server DIR [nosync]  http::uploads over io::dir_fs(DIR) on 127.0.0.1: prints "port N", serves until killed
//                               (a whole upload removed by on_complete; appends of up to 16 MiB)
//   g4a upload URL BYTES [tus]  the client: BYTES of a generator in chunks of 8 MiB to URL, MB/s
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/html.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    // BYTES of an xorshift's bytes, made as they are read: what is sent costs no memory
    struct Generated {
        using families = sgcl::families<sgcl::io::family::reader>;   // a stream of io's (DESIGN 763: membership is the line)
        uint64_t left;
        uint64_t x = 0x9E3779B97F4A7C15ull;

        expected<size_t, io::error> read(span<byte> out) {
            const size_t n = size_t(std::min<uint64_t>(left, out.size()));
            for (size_t i = 0; i < n; i += 8) {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                for (size_t k = 0; k < 8 && i + k < n; ++k) {
                    out[i + k] = byte(x >> (8 * k));
                }
            }
            left -= n;
            return n;
        }
    };

    template<class F>
    void run(const char* name, long n, F f) {
        for (long i = 0; i < n / 10 + 1; ++i) {
            f(i);   // warm: first blocks, tables
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            f(i);
        }
        const double s = bench::seconds_since(t0);
        std::printf("g4a %s ns/op=%.1f wall=%.2fs cpu=%.2fs\n", name, s * 1e9 / double(n), s, bench::cpu_seconds());
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: g4a <case> [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    long n = argc > 2 ? std::atol(argv[2]) : 0;
    std::atomic<size_t> sink{0};
    if (what == "accepts") {
        auto r = http::test_request("GET", "/");
        r.headers().add("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,*/*;q=0.8");
        const vector<string> offers = {string("application/json"), string("text/html")};
        run("accepts", n ? n : 2000000, [&](long) { sink += r.accepts(offers).size(); });
    } else if (what == "shed_off" || what == "shed_on") {
        http::server s;
        if (what == "shed_on") {
            s.use(http::load_shed());
        }
        s.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
        run(what.c_str(), n ? n : 300000, [&](long) {
            http::response_recorder rec;
            rec.serve(s, http::test_request("GET", "/"));
            sink += size_t(rec.status());
        });
    } else if (what.starts_with("idem_")) {
        http::server s;
        if (what != "idem_off") {
            s.use(http::idempotency());
        }
        s.route("/", [](http::request r, http::response_writer w) -> async::task<> {
            auto b = co_await r.async_bytes();
            w.write(string(std::to_string(b ? b->size() : 0)));
        });
        const string body(std::string(1024, 'p'));
        run(what.c_str(), n ? n : 200000, [&](long i) {
            auto r = http::test_request("POST", "/", body);
            if (what != "idem_off") {
                r.headers().add("Idempotency-Key", what == "idem_hit" ? string("\"same-key\"") : string("\"key-" + std::to_string(i) + "\""));   // sf-Strings (draft-07)
            }
            http::response_recorder rec;
            rec.serve(s, r);
            sink += size_t(rec.status());
        });
    } else if (what == "webhook_sign" || what == "webhook_verify") {
        const crypto::secret_text secret("whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw");
        const std::string body(1024, 'w');
        const span<const byte> b(reinterpret_cast<const byte*>(body.data()), body.size());
        const auto at = time::datetime::from_unix(1700000000, time::zone::utc());
        if (what == "webhook_sign") {
            run("webhook_sign", n ? n : 1000000, [&](long) { sink += net::http::webhook::sign(secret, string("msg_1"), at, b).size(); });
        } else {
            const auto h = net::http::webhook::sign(secret, string("msg_1"), at, b);
            net::http::webhook::verify_options o{.at = at};
            o.secrets.push_back(secret.clone());
            run("webhook_verify", n ? n : 1000000, [&](long) { sink += bool(net::http::webhook::verify(h, b, o)); });
        }
    } else if (what == "assets_url") {
        auto t = io::memory_fs();
        for (int i = 0; i < 1000; ++i) {
            const string c("export const v = " + std::to_string(i) + ";");
            (void)t.write_file(string("m" + std::to_string(i) + ".js"), slice<const byte>(c));
        }
        auto a = http::assets::load(t, {.compress = false}).value();
        const string name("m537.js");
        run("assets_url", n ? n : 2000000, [&](long) { sink += a.url(name).size(); });
    } else if (what == "html_plain" || what == "html_nonce") {
        std::string src;
        for (int i = 0; i < 4; ++i) {
            src += "<script>f" + std::to_string(i) + "()</script><p>{{ title }}</p>" + std::string(400, 'x');
        }
        auto page = txt::html_stencil(string(src));
        http::server s;
        if (what == "html_nonce") {
            s.use(http::csp());
        }
        s.route("/", [page](http::request, http::response_writer w) { (void)w.html(page, txt::object{{"title", "a & b"}}); });
        run(what.c_str(), n ? n : 300000, [&](long) {
            http::response_recorder rec;
            rec.serve(s, http::test_request("GET", "/"));
            sink += size_t(rec.status());
        });
    } else if (what == "upload_server" && argc > 2) {
        auto disk = io::dir_fs(string(argv[2])).value();
        http::uploads up(disk, {.max_size = uint64_t(4) << 30,
                                .on_complete = [disk](const string&, const string& name, uint64_t) {
                                    (void)disk.remove(name);
                                },
                                .sync = !(argc > 3 && std::string(argv[3]) == "nosync")});
        http::server srv;
        srv.max_body_bytes = uint64_t(16) << 20;
        srv.route("/uploads/", up.serve());
        auto l = net::tcp::listen("127.0.0.1:0").value();
        std::printf("port %u\n", unsigned(l.local_endpoint().port()));
        std::fflush(stdout);
        (void)srv.serve(l);
    } else if (what == "upload" && argc > 3) {
        const uint64_t bytes = std::strtoull(argv[3], nullptr, 10);
        http::client c;
        http::upload_client_options o;
        o.prefer_tus = argc > 4 && std::string(argv[4]) == "tus";
        auto t0 = bench::Clock::now();
        auto url = http::upload(c, string(argv[2]), io::reader(make_tracked<Generated>(Generated{bytes})), bytes, o);
        const double s = bench::seconds_since(t0);
        if (!url) {
            std::fprintf(stderr, "upload: %s\n", std::string(url.error().message().as_string_view()).c_str());
            return 1;
        }
        std::printf("g4a upload%s MB/s=%.1f wall=%.2fs cpu=%.2fs\n", o.prefer_tus ? "_tus" : "", double(bytes) / s / 1e6, s, bench::cpu_seconds());
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    return sink.load() == 42 ? 1 : 0;
}
