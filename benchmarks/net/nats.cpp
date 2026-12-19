//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::nats: the module's client against a minimal server of this program's
// own (exact subjects and a last "*" token, which the requests' inbox
// takes: the routing is not what is measured).
// One case per run; prints one line, ns per operation, for compare.sh
// (CASES=nats). Go's standard library has no NATS: the Go side
// (benchmarks/go/nats) is a minimal client by hand from the protocol's
// documentation, against the same server.
//
//   nats server               the server on 127.0.0.1: prints "port N", serves until killed
//   nats <case> sgcl ADDR [n] [size] [form]
//                             the module's client against the server at ADDR, the payload of
//                             `size` bytes (64 by default) given as `form` (DESIGN 1037): string (a
//                             string kept by the program: shared), literal (a char pointer: its
//                             bytes copied at the call, as a literal's), vector (a vector<byte>:
//                             shared; "unsupported" on a library without the bytes forms):
//     nats_publish            publications, then a flush (PING, PONG): per message
//     nats_publish_sync       the same by the synchronous form, from the program's thread: per message
//     nats_pubsub             from one connection to a subscriber on another: per message received
//     nats_request            a request and its reply through a responder on another connection: per request
//     nats_request_many       requests from 64 tasks at once on one client, each task's replies waited for in turn,
//                             8 responder tasks on another client: per request (DESIGN 1122, 1427: the requests'
//                             bookkeeping and the watch of their deadlines under many threads); no Go side
//     nats_request_conns      the same from 8 clients: per request; no Go side
//     nats_swing              100 clients at once, each a burst of 8 publications of 64 KiB and a flush, in
//                             rounds (n, 20 by default), each round awaited whole: every client's outbox grows past
//                             what its socket takes and comes back as its flusher drains it; per publication, with
//                             the collector's line (SGCL_BENCH_GC=1) for the cycles and the collector's CPU (DESIGN
//                             1413: the outboxes counted); no Go side
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>
#include <sgcl/net/nats.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    namespace nats = sgcl::net::nats;

    // Whether the client takes the payload P (a vector<byte> since DESIGN 1037)
    template<class P>
    concept NatsTakes = requires(const nats::client& c, const string& s, const P& p) { c.async_publish(s, p); };

    // The payload of a case in its form: the publication's task. A template,
    // so that a form the library does not take is never instantiated
    template<class V>
    async::task<expected<void, io::error>> publish_as(const nats::client& nc, const string& subject, const std::string& form, const string& kept,
                                                      const char* literal, const V& bytes) {
        if constexpr (NatsTakes<V>) {
            if (form == "vector") {
                return nc.async_publish(subject, bytes);
            }
        }
        if (form == "literal") {
            return nc.async_publish(subject, literal);
        }
        return nc.async_publish(subject, kept);
    }

    template<class V>
    expected<void, io::error> publish_sync_as(const nats::client& nc, const string& subject, const std::string& form, const string& kept, const char* literal,
                                              const V& bytes) {
        if constexpr (NatsTakes<V>) {
            if (form == "vector") {
                return nc.publish(subject, bytes);
            }
        }
        if (form == "literal") {
            return nc.publish(subject, literal);
        }
        return nc.publish(subject, kept);
    }

    template<class V>
    async::task<expected<nats::message, io::error>> request_as(const nats::client& nc, const string& subject, const std::string& form, const string& kept,
                                                               const char* literal, const V& bytes) {
        if constexpr (NatsTakes<V>) {
            if (form == "vector") {
                return nc.async_request(subject, bytes);
            }
        }
        if (form == "literal") {
            return nc.async_request(subject, literal);
        }
        return nc.async_request(subject, kept);
    }

    void report(const char* what, double wall, double ops) {
        std::printf("nats %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    struct Peer {
        async::channel<std::string> out{1024};
    };

    // One client's burst of nats_swing: `count` publications, then a flush
    async::task<bool> swing_burst(nats::client c, string subject, string data, int count) {
        bool good = true;
        for (int b = 0; b < count; ++b) {
            good &= bool(co_await c.async_publish(subject, data));
        }
        good &= bool(co_await c.async_flush());
        co_return good;
    }

    struct Server {
        std::mutex mu;
        int next = 0;
        map<int, tracked_ptr<Peer>> peers;
        std::multimap<std::string, std::pair<int, std::string>> subs;   // subject: peer, sid
    };

    // a batch of the broker's at the end of the block it gathers into
    void append(sgcl::vector<byte>& all, const std::string& batch) {
        const auto* b = reinterpret_cast<const byte*>(batch.data());
        all.insert(all.end(), b, b + batch.size());
    }

    async::task<> writer(net::connection c, tracked_ptr<Peer> p) {
        // the batches gathered straight into one managed block, kept for
        // every write (each write awaited before the block is filled
        // again): no copy into a string of the batch first, and no block a
        // write (an async write keeps a slice with its owner, DESIGN 825)
        sgcl::vector<byte> all;
        for (;;) {
            auto b = co_await p->out.receive();
            if (!b) {
                co_return;
            }
            all.clear();
            append(all, *b);
            while (all.size() < (1 << 20)) {
                auto more = p->out.try_receive();
                if (!more) {
                    break;
                }
                append(all, *more);
            }
            if (!co_await c.async_write(all.as_slice())) {
                co_return;
            }
        }
    }

    async::task<> serve(Server* srv, net::connection c) {
        tracked_ptr p = make_tracked<Peer>();
        int id;
        {
            std::lock_guard g(srv->mu);
            id = ++srv->next;
            srv->peers[id] = p;
        }
        async::go(writer(c, p));
        (void)co_await p->out.send(std::string("INFO {\"server_id\":\"BENCH\",\"max_payload\":1048576,\"headers\":true}\r\n"));
        std::string buf;
        sgcl::vector<byte> block(65536);   // managed: an async read keeps its buffer (DESIGN 825)
        for (;;) {
            size_t at = 0;
            std::string out;
            std::vector<std::pair<int, std::string>> routed;   // peer, bytes
            for (;;) {
                size_t eol = buf.find("\r\n", at);
                if (eol == std::string::npos) {
                    break;
                }
                std::string_view line(buf.data() + at, eol - at);
                if (line.rfind("PUB ", 0) == 0) {
                    size_t sp1 = line.find(' ', 4);
                    std::string subject(line.substr(4, sp1 - 4));
                    size_t last = line.rfind(' ');
                    std::string reply = last > sp1 ? std::string(line.substr(sp1 + 1, last - sp1 - 1)) : std::string();
                    size_t n = std::stoul(std::string(line.substr(last + 1)));
                    if (buf.size() < eol + 2 + n + 2) {
                        break;
                    }
                    std::string_view data(buf.data() + eol + 2, n);
                    {
                        std::lock_guard g(srv->mu);
                        for (auto it = srv->subs.begin(); it != srv->subs.end(); ++it) {
                            const std::string& f = it->first;
                            bool match = f == subject;
                            if (!match && f.size() >= 2 && f.compare(f.size() - 2, 2, ".*") == 0) {
                                std::string_view prefix(f.data(), f.size() - 1);
                                match = subject.size() > prefix.size() && subject.compare(0, prefix.size(), prefix) == 0 &&
                                        subject.find('.', prefix.size()) == std::string::npos;
                            }
                            if (!match) {
                                continue;
                            }
                            std::string msg = "MSG " + subject + " " + it->second.second + (reply.empty() ? "" : " " + reply) + " " + std::to_string(n) + "\r\n";
                            msg.append(data);
                            msg += "\r\n";
                            routed.push_back({it->second.first, std::move(msg)});
                        }
                    }
                    at = eol + 2 + n + 2;
                    continue;
                }
                if (line.rfind("SUB ", 0) == 0) {
                    size_t sp = line.find(' ', 4);
                    std::string subject(line.substr(4, sp - 4));
                    std::string sid(line.substr(line.rfind(' ') + 1));
                    std::lock_guard g(srv->mu);
                    srv->subs.insert({subject, {id, sid}});
                } else if (line == "PING") {
                    out += "PONG\r\n";
                }
                at = eol + 2;
            }
            buf.erase(0, at);
            if (!out.empty()) {
                (void)co_await p->out.send(std::move(out));
            }
            for (auto& [peer, msg] : routed) {
                tracked_ptr<Peer> to;
                {
                    std::lock_guard g(srv->mu);
                    auto it = srv->peers.find(peer);
                    if (it != srv->peers.end()) {
                        to = it->second;
                    }
                }
                if (to) {
                    (void)co_await to->out.send(std::move(msg));
                }
            }
            auto r = co_await c.async_read(block.as_slice());
            if (!r || *r == 0) {
                break;
            }
            buf.append(reinterpret_cast<const char*>(block.data()), *r);
        }
        {
            std::lock_guard g(srv->mu);
            srv->peers.erase(id);
            for (auto it = srv->subs.begin(); it != srv->subs.end();) {
                it = it->second.first == id ? srv->subs.erase(it) : std::next(it);
            }
        }
        p->out.close();
        (void)c.close();
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: nats server | nats <nats_publish|nats_publish_sync|nats_pubsub|nats_request|nats_request_many|nats_request_conns|nats_swing> sgcl ADDR [n] [size] [string|literal|vector]\n");
        return 2;
    }
    const std::string what = argv[1];
    if (what == "server") {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        std::printf("port %u\n", unsigned(l.local_endpoint().port()));
        std::fflush(stdout);
        tracked_ptr srv = make_tracked<Server>();   // managed (it holds a map of handles), kept by this frame
        async::spawn([](net::listener l, tracked_ptr<Server> srv) -> async::task<> {
            for (;;) {
                auto c = co_await l.async_accept();
                if (!c) {
                    co_return;
                }
                async::go(serve(srv.get(), *c));
            }
        }(l, srv)).wait();
        return 0;
    }
    if (argc < 4) {
        return 2;
    }
    bench::Deadline deadline(what);   // every case waits for replies of a server
    string addr(argv[3]);
    long n = argc > 4 ? std::atol(argv[4]) : 0;
    const size_t size = argc > 5 ? size_t(std::atol(argv[5])) : 64;
    const std::string form = argc > 6 ? argv[6] : "string";
    if (form != "string" && form != "literal" && form != "vector") {
        std::fprintf(stderr, "nats: unknown form %s\n", form.c_str());
        return 2;
    }
    if (form == "vector" && !NatsTakes<vector<byte>>) {
        std::printf("nats %s unsupported: no bytes form\n", what.c_str());
        return 3;
    }
    auto nc = nats::client::connect(addr).value();
    const string data(std::string(size, 'd'));
    const std::string literal_text(size, 'd');
    const char* literal = literal_text.c_str();
    vector<byte> bytes(size);
    for (auto& b : bytes) {
        b = byte('d');
    }
    bool ok = true;
    if (what == "nats_publish_sync") {
        // the synchronous form from this thread (publish(...) waits for its
        // task): where the form lends or copies its payload shows (DESIGN 1037 Q2)
        n = n ? n : 200000;
        const string subject("bench");
        auto pass = [&](long count) {
            for (long i = 0; i < count; ++i) {
                ok &= bool(publish_sync_as(nc, subject, form, data, literal, bytes));
            }
            ok &= bool(nc.flush());
        };
        pass(std::max(long(1), n / 10));   // warm-up
        auto t0 = bench::Clock::now();
        pass(n);
        report("nats_publish_sync", bench::seconds_since(t0), double(n));
        nc.close();
        return ok ? 0 : 1;
    }
    auto run = [&]() -> async::task<> {
        if (what == "nats_publish") {
            n = n ? n : 1000000;
            const string subject("bench");
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await publish_as(nc, subject, form, data, literal, bytes));
            }
            ok &= bool(co_await nc.async_flush());
            report("nats_publish", bench::seconds_since(t0), double(n));
        } else if (what == "nats_pubsub") {
            n = n ? n : 500000;
            // Every message received, as Go's subscriber, which reads the
            // socket and so holds its publisher back through the
            // connection's flow, receives them all. The module's client
            // keeps up to options::queue (65536) messages a subscription
            // and drops what comes past them (a slow consumer, as NATS's
            // clients do, counted by subscription::dropped()): a publisher
            // that ran ahead of the subscriber by more lost messages, and
            // the case waited forever for one (DESIGN 807). So the
            // publisher stays at most Window messages ahead of what was
            // received, half the queue: nothing is dropped, and the
            // subscription is the client's default. It ends after n
            // messages (UNSUB with a maximum): a message dropped all the
            // same ends the receive loop with a failure, not a wait.
            constexpr long Window = 32768;
            struct Progress {
                std::atomic<long> received = {0};
            };
            tracked_ptr progress = make_tracked<Progress>();
            auto sc = (co_await nats::client::async_connect(addr)).value();
            auto sub = (co_await sc.async_subscribe(string("bench.sub"))).value();
            ok &= bool(co_await sub.async_unsubscribe(uint64_t(n)));
            ok &= bool(co_await sc.async_flush());
            auto t0 = bench::Clock::now();
            const long window = std::max(long(1), std::min(Window, long((size_t(64) << 20) / std::max(size, size_t(1)))));   // at most 64 MiB ahead
            auto pub = async::spawn([](nats::client nc, std::string form, string data, const char* literal, vector<byte> bytes, long n, long window,
                                       tracked_ptr<Progress> progress) -> async::task<bool> {
                bool ok = true;
                const string subject("bench.sub");
                for (long i = 0; i < n; ++i) {
                    if ((i & 1023) == 0 || window < 1024) {
                        while (i - progress->received.load(std::memory_order_relaxed) > window) {
                            co_await async::yield();
                        }
                    }
                    ok &= bool(co_await publish_as(nc, subject, form, data, literal, bytes));
                }
                co_return ok;
            }(nc, form, data, literal, bytes, n, window, progress));
            long received = 0;
            while (received < n) {
                auto m = co_await sub.async_receive();
                if (!m || m->data.size() != size) {
                    ok = false;
                    break;
                }
                progress->received.store(++received, std::memory_order_relaxed);
            }
            ok &= co_await pub;
            if (!ok || sub.dropped()) {
                std::printf("nats_pubsub FAILED: received %ld of %ld, dropped %llu\n", received, n, (unsigned long long)sub.dropped());
                ok = false;
            } else {
                report("nats_pubsub", bench::seconds_since(t0), double(n));
            }
            sc.close();
        } else if (what == "nats_request") {
            n = n ? n : 50000;
            auto rc = (co_await nats::client::async_connect(addr)).value();
            auto svc = (co_await rc.async_subscribe(string("bench.svc"))).value();
            ok &= bool(co_await rc.async_flush());
            auto responder = async::spawn([](nats::client rc, nats::subscription svc) -> async::task<> {
                for (;;) {
                    auto m = co_await svc.async_receive();
                    if (!m) {
                        co_return;
                    }
                    (void)co_await rc.async_respond(*m, m->data);
                }
            }(rc, svc));
            auto t0 = bench::Clock::now();
            const string subject("bench.svc");
            for (long i = 0; i < n; ++i) {
                auto r = co_await request_as(nc, subject, form, data, literal, bytes);
                ok &= r && r->data.size() == size;
            }
            report("nats_request", bench::seconds_since(t0), double(n));
            rc.close();
            co_await responder;
        } else if (what == "nats_request_many" || what == "nats_request_conns") {
            // 64 requesting tasks at once, more than the machine's cores
            // (DESIGN 1122), on this client or over 8 clients, and 8
            // responders sharing one subscription on another client
            constexpr int Tasks = 64, Clients = 8, Responders = 8;
            n = n ? n : 100000;
            const long each = std::max(long(1), n / Tasks);
            auto rc = (co_await nats::client::async_connect(addr)).value();
            auto svc = (co_await rc.async_subscribe(string("bench.svc"))).value();
            ok &= bool(co_await rc.async_flush());
            vector<async::task<>> responders;
            for (int k = 0; k < Responders; ++k) {
                responders.push_back(async::spawn([](nats::client rc, nats::subscription svc) -> async::task<> {
                    for (;;) {
                        auto m = co_await svc.async_receive();
                        if (!m) {
                            co_return;
                        }
                        (void)co_await rc.async_respond(*m, m->data);
                    }
                }(rc, svc)));
            }
            vector<nats::client> clients;
            clients.push_back(nc);
            if (what == "nats_request_conns") {
                for (int k = 1; k < Clients; ++k) {
                    auto other = co_await nats::client::async_connect(addr);
                    if (!other) {
                        ok = false;
                        co_return;
                    }
                    clients.push_back(*other);
                }
            }
            auto t0 = bench::Clock::now();
            vector<async::task<bool>> all;
            for (int k = 0; k < Tasks; ++k) {
                all.push_back(async::spawn([](nats::client c, std::string form, string data, const char* literal, vector<byte> bytes, long each,
                                              size_t size) -> async::task<bool> {
                    bool good = true;
                    const string subject("bench.svc");
                    for (long i = 0; i < each; ++i) {
                        auto r = co_await request_as(c, subject, form, data, literal, bytes);
                        good &= r && r->data.size() == size;
                    }
                    co_return good;
                }(clients[size_t(k) % clients.size()], form, data, literal, bytes, each, size)));
            }
            for (auto& one : all) {
                ok &= co_await std::move(one);
            }
            report(what.c_str(), bench::seconds_since(t0), double(each * Tasks));
            rc.close();
            for (auto& r : responders) {
                co_await std::move(r);
            }
            for (size_t k = 1; k < clients.size(); ++k) {
                clients[k].close();
            }
        } else if (what == "nats_swing") {
            n = n ? n : 20;
            constexpr int Clients = 100;
            constexpr int Burst = 8;
            vector<nats::client> clients;
            for (int k = 0; k < Clients; ++k) {
                auto c = co_await nats::client::async_connect(addr);
                if (!c) {
                    ok = false;
                    co_return;
                }
                clients.push_back(*c);
            }
            const string big(std::string(65536, 'd'));
            const string subject("bench");
            for (auto& c : clients) {   // a warm-up round
                ok &= co_await swing_burst(c, subject, big, 1);
            }
            bench::GcLine gc;
            auto t0 = bench::Clock::now();
            for (long r = 0; r < n; ++r) {
                vector<async::task<bool>> bursts;
                for (auto& c : clients) {
                    bursts.push_back(async::spawn(swing_burst(c, subject, big, Burst)));
                }
                for (auto& b : bursts) {
                    ok &= co_await std::move(b);
                }
            }
            const double ops = double(n) * Clients * Burst;
            report("nats_swing", bench::seconds_since(t0), ops);
            gc.print("nats_swing", ops);
            for (auto& c : clients) {
                c.close();
            }
        } else {
            ok = false;
        }
        nc.close();
    };
    async::spawn(run()).wait();
    return ok ? 0 : 1;
}
