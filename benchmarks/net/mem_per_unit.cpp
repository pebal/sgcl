//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Memory per unit of the network servers and clients (DESIGN 558, third
// addendum): bytes per idle connection, per open HTTP/2 stream, per session,
// per subscription, per pending task. The module's side of a pair whose Go
// side and driver are benchmarks/go/netmem (`netmem run <case> sgcl|go N`
// starts this program, opens the units against it or serves it, and measures
// the process from outside: phys_footprint and the resident size). This
// program only serves (or opens its own units, as a client) and answers the
// driver's checkpoints with what the process can see of itself: the managed
// heap after a full collection (live and committed) and the malloc heap in
// use, and at the last checkpoint the managed types whose live bytes grew,
// per unit (collector::get_type_statistics).
//
//   mem_per_unit server <case>
//       tcp        a task per accepted connection reading into 1 KB
//       tls        the same over TLS 1.3 (X25519, the ECDSA P-256 leaf of tests/net/tls_testdata)
//       http       http::server: GET /hello, POST /upload (the body read whole), /ws (WebSocket, receive),
//                  GET /events (one event, then the stream held)
//       http_h2    the same with h2c (HTTP/2 by prior knowledge), max_concurrent_streams the default (250)
//       http_h2_wide  the same with max_concurrent_streams 10000 (h2_stream: N streams on one connection)
//       imap       imap::server over a memory_backend of user u, password p (max_connections and its share per address none)
//       smtp       smtp::server, a handler that drops the message (max_connections and its share per address none)
//       mqtt       mqtt::broker (max_subscriptions none)
//     prints "port N", then reads commands from stdin: "mark" (a checkpoint, the base), "measure N"
//     (a checkpoint and the types grown since the mark, per N units), "quit"
//   mem_per_unit client <case> <port> <N> <W>
//       tcp_c      N connections held          tls_c   N TLS 1.3 connections held (no read pending)
//       h1_c       one http::client, a GET of /hello to each of N origins (ports port..port+W+N-1):
//                  the connections idle in its pool
//       h2_c       the same with h2c (HTTP/2 by prior knowledge): N idle HTTP/2 connections
//       h2s_c      one h2c client, N GETs of /slow on one origin whose responses stay open (each held
//                  by its task): N open streams
//       task       N tasks waiting for one event (no network)
//     W units first (warm-up, in the base), the checkpoint "base", N units, a second's wait, the
//     checkpoint "measure"; at each the line of numbers, then a line from stdin before going on
//
// Run from the root of the tree (the certificates' paths). The lines:
//   stats managed=<B> committed=<B> malloc=<B> active=<handlers or units the program counts>
//   type objs=<per unit> bytes=<per unit> <name>
//   end
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/mqtt.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cxxabi.h>
#include <iostream>
#include <map>
#include <string>
#include <thread>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

namespace {
    using namespace sgcl;
    using namespace sgcl::async;

    std::atomic<long> active{0};   // handlers waiting, or units held, as the case counts them

    size_t malloc_in_use() {
#if defined(__APPLE__)
        malloc_statistics_t s{};
        malloc_zone_statistics(nullptr, &s);
        return s.size_in_use;
#else
        return mallinfo2().uordblks + mallinfo2().hblkhd;
#endif
    }

    struct TypeCount {
        size_t objects = 0;
        size_t bytes = 0;
    };

    using TypeMap = std::map<std::string, TypeCount>;

    std::string type_name(const std::type_info* t, bool buffers) {
        int status = 0;
        char* d = abi::__cxa_demangle(t->name(), nullptr, nullptr, &status);
        std::string s = status == 0 && d ? d : t->name();
        std::free(d);
        if (buffers) {
            s += " [buffer]";
        }
        // the names of the library's templates run to kilobytes: the head is enough to find the type
        for (const char* ns : {"sgcl::net::http::detail::", "sgcl::net::detail::", "sgcl::async::detail::", "sgcl::detail::", "sgcl::"}) {
            for (size_t at; (at = s.find(ns)) != std::string::npos;) {
                s.erase(at, std::strlen(ns));
            }
        }
        if (s.size() > 160) {
            s.resize(160);
            s += "...";
        }
        return s;
    }

    TypeMap types_now() {
        TypeMap m;
        for (auto& t : collector::get_type_statistics()) {
            auto& c = m[type_name(t.type, t.buffers)];
            c.objects += t.live_objects;
            c.bytes += t.live_bytes;
        }
        return m;
    }

    struct Checkpoint {
        size_t managed = 0;
        size_t committed = 0;
        size_t malloc = 0;
        TypeMap types;
    };

    Checkpoint checkpoint(bool types) {
        collector::force_collect(true);
        collector::force_collect(true);
        Checkpoint c;
        if (types) {
            c.types = types_now();   // a full cycle of its own first
        }
        auto s = collector::get_statistics();
        c.managed = s.live_bytes;
        c.committed = s.committed_bytes;
        c.malloc = malloc_in_use();
        std::printf("stats managed=%zu committed=%zu malloc=%zu active=%ld\n", c.managed, c.committed, c.malloc, active.load());
        std::fflush(stdout);
        return c;
    }

    void print_types(const Checkpoint& base, const Checkpoint& now, long units) {
        std::vector<std::pair<long, std::string>> grown;
        std::map<std::string, std::pair<long, long>> delta;
        for (auto& [name, c] : now.types) {
            auto it = base.types.find(name);
            long db = long(c.bytes) - long(it == base.types.end() ? 0 : it->second.bytes);
            long dobj = long(c.objects) - long(it == base.types.end() ? 0 : it->second.objects);
            if (db > 0) {
                delta[name] = {dobj, db};
                grown.push_back({db, name});
            }
        }
        std::sort(grown.begin(), grown.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < grown.size() && i < 25; ++i) {
            auto& d = delta[grown[i].second];
            std::printf("type objs=%.2f bytes=%.1f %s\n", double(d.first) / double(units), double(d.second) / double(units), grown[i].second.c_str());
        }
        std::printf("end\n");
        std::fflush(stdout);
    }

    std::string slurp(const char* path) {
        std::FILE* f = std::fopen(path, "rb");
        std::string s;
        if (!f) {
            return s;
        }
        char b[4096];
        size_t n;
        while ((n = std::fread(b, 1, sizeof b, f)) > 0) {
            s.append(b, n);
        }
        std::fclose(f);
        return s;
    }

    net::tls::config tls_server_config() {
        net::tls::config c;
        c.identities = {net::tls::identity(sgcl::string(slurp("tests/net/tls_testdata/ecdsa.pem")), sgcl::string(slurp("tests/net/tls_testdata/ecdsa.key")).as_span())};
        c.groups = {net::tls::group::x25519};
        return c;
    }

    net::tls::config tls_client_config() {
        net::tls::config c;
        c.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp("tests/net/tls_testdata/ca.pem")));
        c.server_name = "localhost";
        c.groups = {net::tls::group::x25519};
        return c;
    }

    // tcp, tls: a task per connection reading into 1 KB until the end
    task<> hold(net::connection c) {
        tracked_ptr<array<byte, 1024>> block = make_tracked<array<byte, 1024>>();
        slice<byte> buf(block, block->data(), block->size());
        active.fetch_add(1);
        for (;;) {
            auto r = co_await c.async_read(buf);
            if (!r || *r == 0) {
                break;
            }
        }
        active.fetch_sub(1);
        (void)c.close();
    }

    task<> accept_all(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            go(hold(*c));
        }
    }

    net::http::server http_server(bool h2, bool wide, event stop) {
        net::http::server s;
        s.h2c = h2;
        if (wide) {
            s.max_concurrent_streams = 10000;   // h2_stream's N streams on one connection
        }
        s.route("GET /hello", [](net::http::request, net::http::response_writer w) { w.write("hello, world\n"); });
        s.route("POST /upload", [](net::http::request r, net::http::response_writer w) -> task<> {
            active.fetch_add(1);
            auto body = co_await r.async_text();
            active.fetch_sub(1);
            w.write(body ? "ok\n" : "error\n");
        });
        s.route("/ws", [](net::http::request req, net::http::response_writer w) -> task<> {
            auto c = co_await net::http::websocket::async_accept(req, w);
            if (!c) {
                co_return;
            }
            active.fetch_add(1);
            for (;;) {
                auto m = co_await c->async_receive();
                if (!m) {
                    break;
                }
            }
            active.fetch_sub(1);
        });
        s.route("GET /events", [stop](net::http::request, net::http::response_writer w) -> task<> {
            net::http::event_stream events(w);
            net::http::event e;
            e.data = "hello";
            if (!co_await events.async_send(e)) {
                co_return;
            }
            active.fetch_add(1);
            co_await stop;
            active.fetch_sub(1);
        });
        return s;
    }

    int run_server(const std::string& what) {
        event stop;
        auto l = net::tcp::listen("127.0.0.1:0");
        if (!l) {
            std::fprintf(stderr, "listen: %s\n", std::string(l.error().message().as_string_view()).c_str());
            return 1;
        }
        net::listener listener = *l;
        net::http::server hs;
        net::imap::server imap_server;
        net::smtp::server smtp_server;
        net::mqtt::broker broker;
        optional<task<>> accepting;
        optional<task<expected<void, io::error>>> serving;
        if (what == "tcp") {
            accepting = spawn(accept_all(listener));
        } else if (what == "tls") {
            listener.close();
            auto t = net::tls::listen("127.0.0.1:0", tls_server_config());
            if (!t) {
                std::fprintf(stderr, "tls listen: %s\n", std::string(t.error().message().as_string_view()).c_str());
                return 1;
            }
            listener = *t;
            accepting = spawn(accept_all(listener));
        } else if (what == "http" || what == "http_h2" || what == "http_h2_wide") {
            hs = http_server(what != "http", what == "http_h2_wide", stop);
            serving = spawn(hs.async_serve(listener));
        } else if (what == "imap") {
            net::imap::memory_backend mail;
            mail.add_user("u", "p");
            imap_server.backend = mail;
            imap_server.max_connections = 0;   // 1000 by default: the units of N = 4000
            imap_server.max_connections_per_address = 0;   // 100 by default, and the units come from one address
            serving = spawn(imap_server.async_serve(listener));
        } else if (what == "smtp") {
            smtp_server.hostname = "bench.test";
            smtp_server.handle([](net::smtp::message) {});
            smtp_server.max_connections = 0;   // 1000 by default: the units of N = 4000
            smtp_server.max_connections_per_address = 0;   // 100 by default, and the units come from one address
            serving = spawn(smtp_server.async_serve(listener));
        } else if (what == "mqtt") {
            broker.max_subscriptions = 0;   // 1000 per session by default: mqtt_sub's units
            broker.allow_anonymous = true;   // open: the units connect without a name (DESIGN 1465)
            serving = spawn(broker.async_serve(listener));
        } else {
            std::fprintf(stderr, "unknown server case %s\n", what.c_str());
            return 2;
        }
        std::printf("port %u\n", unsigned(listener.local_endpoint().port()));
        std::fflush(stdout);
        Checkpoint base;
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line == "mark") {
                base = checkpoint(true);
            } else if (line.rfind("measure ", 0) == 0) {
                long units = std::atol(line.c_str() + 8);
                Checkpoint now = checkpoint(true);
                print_types(base, now, units > 0 ? units : 1);
            } else if (line == "quit") {
                break;
            }
        }
        std::_Exit(0);   // the units are the driver's to close: no orderly shutdown measured or waited for
    }

    void wait_line() {
        std::string line;
        std::getline(std::cin, line);
    }

    // A checkpoint of a client: the numbers, the types when asked, then a line from the driver
    Checkpoint client_checkpoint(bool types) {
        Checkpoint c = checkpoint(types);
        wait_line();
        return c;
    }

    task<vector<net::connection>> open_tcp(sgcl::string address, long n) {
        vector<net::connection> out;
        for (long i = 0; i < n; ++i) {
            auto c = co_await net::tcp::async_connect(address);
            if (!c) {
                std::fprintf(stderr, "connect: %s\n", std::string(c.error().message().as_string_view()).c_str());
                break;
            }
            out.push_back(*c);
            active.fetch_add(1);
        }
        co_return out;
    }

    task<vector<net::connection>> open_tls(sgcl::string address, net::tls::config cfg, long n) {
        vector<net::connection> out;
        for (long i = 0; i < n; ++i) {
            auto c = co_await net::tls::async_connect(address, cfg);
            if (!c) {
                std::fprintf(stderr, "tls connect: %s\n", std::string(c.error().message().as_string_view()).c_str());
                break;
            }
            out.push_back(*c);
            active.fetch_add(1);
        }
        co_return out;
    }

    task<long> get_each(net::http::client client, unsigned first_port, long n) {
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto url = sgcl::string("http://127.0.0.1:" + std::to_string(first_port + unsigned(i)) + "/hello");
            auto res = co_await client.async_get(url);
            if (!res) {
                std::fprintf(stderr, "get: %s\n", std::string(res.error().message().as_string_view()).c_str());
                break;
            }
            auto text = co_await res->async_text();
            if (text && text->size() == 13) {
                ++ok;
                active.fetch_add(1);
            }
        }
        co_return ok;
    }

    task<> hold_stream(net::http::client client, sgcl::string url, event stop) {
        auto res = co_await client.async_get(url);
        if (!res) {
            std::fprintf(stderr, "get: %s\n", std::string(res.error().message().as_string_view()).c_str());
            co_return;
        }
        active.fetch_add(1);
        co_await stop;   // the response held, its body unread: the stream open
    }

    task<> wait_for(event e) {
        active.fetch_add(1);
        co_await e;
    }

    void wait_active(long target) {
        for (int i = 0; i < 3000 && active.load() < target; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    int run_client(const std::string& what, unsigned port, long n, long w) {
        const std::string host = "127.0.0.1:" + std::to_string(port);
        const sgcl::string address(host);
        event stop;
        Checkpoint base;
        if (what == "tcp_c" || what == "tls_c") {
            const bool tls = what == "tls_c";
            auto cfg = tls_client_config();
            auto warm = tls ? spawn(open_tls(address, cfg, w)).wait() : spawn(open_tcp(address, w)).wait();
            base = client_checkpoint(true);
            auto units = tls ? spawn(open_tls(address, cfg, n)).wait() : spawn(open_tcp(address, n)).wait();
            std::this_thread::sleep_for(std::chrono::seconds(1));
            Checkpoint now = client_checkpoint(true);
            print_types(base, now, n);
            wait_line();
            (void)warm.size();
            (void)units.size();
        } else if (what == "h1_c" || what == "h2_c") {
            net::http::client client;
            client.proxy = net::http::proxy();
            client.h2c = what == "h2_c";
            spawn(get_each(client, port, w)).wait();
            base = client_checkpoint(true);
            spawn(get_each(client, port + unsigned(w), n)).wait();
            std::this_thread::sleep_for(std::chrono::seconds(1));
            Checkpoint now = client_checkpoint(true);
            print_types(base, now, n);
            wait_line();
        } else if (what == "h2s_c") {
            net::http::client client;
            client.proxy = net::http::proxy();
            client.h2c = true;
            spawn(get_each(client, port, 1)).wait();
            active.store(0);
            const sgcl::string slow("http://" + host + "/slow");
            for (long i = 0; i < w; ++i) {
                go(hold_stream(client, slow, stop));
            }
            wait_active(w);
            base = client_checkpoint(true);
            for (long i = 0; i < n; ++i) {
                go(hold_stream(client, slow, stop));
            }
            wait_active(w + n);
            std::this_thread::sleep_for(std::chrono::seconds(1));
            Checkpoint now = client_checkpoint(true);
            print_types(base, now, n);
            wait_line();
        } else if (what == "task") {
            for (long i = 0; i < w; ++i) {
                go(wait_for(stop));
            }
            wait_active(w);
            base = client_checkpoint(true);
            for (long i = 0; i < n; ++i) {
                go(wait_for(stop));
            }
            wait_active(w + n);
            std::this_thread::sleep_for(std::chrono::seconds(1));
            Checkpoint now = client_checkpoint(true);
            print_types(base, now, n);
            wait_line();
        } else {
            std::fprintf(stderr, "unknown client case %s\n", what.c_str());
            return 2;
        }
        std::_Exit(0);
    }
}

int main(int argc, char** argv) {
    rlimit r{};
    if (::getrlimit(RLIMIT_NOFILE, &r) == 0) {
        r.rlim_cur = r.rlim_max == RLIM_INFINITY ? 65536 : std::min<rlim_t>(r.rlim_max, 65536);
        (void)::setrlimit(RLIMIT_NOFILE, &r);
    }
    if (argc >= 3 && std::string(argv[1]) == "server") {
        return run_server(argv[2]);
    }
    if (argc >= 6 && std::string(argv[1]) == "client") {
        return run_client(argv[2], unsigned(std::atol(argv[3])), std::atol(argv[4]), std::atol(argv[5]));
    }
    std::fprintf(stderr, "usage: mem_per_unit server <tcp|tls|http|http_h2|http_h2_wide|imap|smtp|mqtt> | mem_per_unit client <tcp_c|tls_c|h1_c|h2_c|h2s_c|task> <port> <N> <W>\n");
    return 2;
}
