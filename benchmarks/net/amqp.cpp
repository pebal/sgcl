//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::amqp: the module's client against a minimal broker of this program's
// own. One case per run; prints one line, ns per operation, for compare.sh
// (CASES=amqp). Go's standard library has no AMQP: the Go side
// (benchmarks/go/amqp) is a minimal client by hand from the specification,
// against the same broker.
//
//   amqp server               the broker on 127.0.0.1: prints "port N", serves until killed
//   amqp <case> sgcl ADDR [n] [size] [form]
//                             the module's client against the broker at ADDR, the body of `size`
//                             bytes (64 by default) given as `form` (DESIGN 1037): string (a string
//                             kept by the program: shared), literal (a char pointer: its bytes
//                             copied at the call, as a literal's), vector (a vector<byte>: shared;
//                             "unsupported" on a library without the bytes forms):
//     amqp_publish            publications, then a declaration as the point they all arrived: per message
//     amqp_confirm            publications with publisher confirms, each waited for: per message
//     amqp_consume            deliveries of `size` bytes the broker streams to a consumer, each acked: per delivery
//     amqp_confirm_many       publications with publisher confirms from 64 tasks at once over 8 channels of one
//                             connection, each task's waited for in turn: per message (DESIGN 1122, 1427: the
//                             confirms' bookkeeping and the watch of their deadlines under many threads); no Go side
//     amqp_confirm_conns      the same over 8 connections of one channel each: per message; no Go side
//     amqp_get                basic.get and its message of `size` bytes (the queue "bench:SIZE", "bench" for 64),
//                             in turn, after 1000 gets of warm-up: per get
//     amqp_get_64k            amqp_get of 65536 bytes
//   amqp table_write sgcl [n] the headers of a message written (AmqpWriter::table, no broker): ten
//                             entries, strings, integers, a timestamp, a boolean, an array of three
//                             strings and a table of two: per table
//   amqp table_read sgcl [n]  those headers read (AmqpReader::table, no broker; the walk of DESIGN 1213):
//                             per table; no Go side
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <benchmarks/placement.h>   // SGCL_BENCH_PAD_PAGES: the scheduler's objects moved on purpose, for A/B runs
#include <src/net/amqp/detail/codec.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>
#include <sgcl/net/amqp.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    namespace ad = sgcl::net::amqp::detail;
    namespace amqp = sgcl::net::amqp;

    // The collector's counters over the timed part (bench::GcLine, printed
    // after the case's line when SGCL_BENCH_GC=1 is set)
    std::optional<bench::GcLine> timed_gc;

    bench::Clock::time_point timed_start() {
        timed_gc.emplace();
        return bench::Clock::now();
    }

    void report(const char* what, double wall, double ops) {
        std::printf("amqp %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
        if (timed_gc) {
            timed_gc->print(what, ops);
        }
    }

    // Whether the channel takes the body P (a vector<byte> since DESIGN 1037)
    template<class P>
    concept AmqpTakes = requires(const amqp::channel& c, const string& s, const P& p) { c.async_publish(s, s, p); };

    // The body of a case in its form: the publication's task. A template, so
    // that a form the library does not take is never instantiated
    template<class V>
    async::task<expected<void, io::error>> publish_as(const amqp::channel& ch, const string& exchange, const string& key, const std::string& form,
                                                      const string& kept, const char* literal, const V& bytes) {
        if constexpr (AmqpTakes<V>) {
            if (form == "vector") {
                return ch.async_publish(exchange, key, bytes);
            }
        }
        if (form == "literal") {
            return ch.async_publish(exchange, key, literal);
        }
        return ch.async_publish(exchange, key, kept);
    }

    void method(std::string& out, uint16_t ch, uint32_t m, void (*args)(ad::AmqpWriter&, const void*) = nullptr, const void* ctx = nullptr) {
        size_t at = ad::amqp_method_begin(out, ch, m);
        ad::AmqpWriter w(out);
        if (args) {
            args(w, ctx);
        }
        w.finish();
        ad::amqp_frame_end(out, at);
    }

    const std::string Body(64, 'm');

    // a batch of the broker's at the end of the block it gathers into
    void append(sgcl::vector<byte>& all, const std::string& batch) {
        const auto* b = reinterpret_cast<const byte*>(batch.data());
        all.insert(all.end(), b, b + batch.size());
    }

    // What the broker writes, by a task of its own: reading never waits for
    // a write (a consumer's acks keep coming while deliveries go out)
    async::task<> writer(net::connection c, async::channel<std::string> out) {
        // the batches gathered straight into one managed block, kept for
        // every write (each write awaited before the block is filled
        // again): no copy into a string of the batch first, and no block a
        // write (an async write keeps a slice with its owner, DESIGN 825)
        sgcl::vector<byte> all;
        for (;;) {
            auto b = co_await out.receive();
            if (!b) {
                co_return;
            }
            all.clear();
            append(all, *b);
            while (all.size() < (1 << 20)) {
                auto more = out.try_receive();
                if (!more) {
                    break;
                }
                append(all, *more);
            }
            if (!co_await c.async_write(all.as_slice())) {
                out.close();
                co_return;
            }
        }
    }

    // n deliveries of `size` bytes (64 by default) to the consumer "ctag" of the channel
    async::task<> stream(async::channel<std::string> outq, uint16_t ch, long n, uint64_t first, size_t size) {
        const std::string body = size == 64 ? Body : std::string(size, 'm');
        std::string out;
        for (long i = 0; i < n; ++i) {
            uint64_t t = first + uint64_t(i) + 1;
            method(out, ch, ad::m::basic_deliver, [](ad::AmqpWriter& w, const void* p) {
                w.shortstr("ctag");
                w.u64(*static_cast<const uint64_t*>(p));
                w.bit(false);
                w.shortstr("");
                w.shortstr("bench");
            }, &t);
            ad::amqp_content(out, ch, amqp::properties(), body, 131072);
            if (out.size() > (1 << 16) || i + 1 == n) {
                if (!co_await outq.send(std::move(out))) {
                    co_return;
                }
                out = std::string();
            }
        }
    }

    // The broker: the handshake, channels, declarations answered, every
    // publication counted (and acked with confirms), a consumer of
    // "stream:N" sent N deliveries, a get answered with a message (of SIZE
    // bytes from the queue "name:SIZE", else 64)
    async::task<> serve(net::connection c) {
        async::channel<std::string> outq(256);
        async::go(writer(c, outq));
        std::string buf, out;
        sgcl::vector<byte> block(65536);   // managed: an async read keeps its buffer (DESIGN 825)
        auto read = [&]() -> async::task<bool> {
            auto r = co_await c.async_read(block.as_slice());
            if (!r || *r == 0) {
                co_return false;
            }
            buf.append(reinterpret_cast<const char*>(block.data()), *r);
            co_return true;
        };
        while (buf.size() < 8) {
            if (!co_await read()) {
                co_return;
            }
        }
        buf.erase(0, 8);
        method(out, 0, ad::m::connection_start, [](ad::AmqpWriter& w, const void*) {
            w.u8(0);
            w.u8(9);
            w.table({});
            w.longstr("PLAIN");
            w.longstr("en_US");
        });
        uint64_t published = 0, tag = 0;
        std::string get_body = Body;
        // a channel's confirms and its publications' numbers, its own (0-9-1:
        // a channel numbers its publications from 1 once confirm.select is
        // taken), by the channel's number up to the channel_max of the tune
        std::vector<uint8_t> confirms(2048);
        std::vector<uint64_t> seq(2048);
        int stage = 0;   // 1 header due, 2 body due
        uint64_t body_left = 0;
        for (;;) {
            if (!out.empty()) {
                if (!co_await outq.send(std::move(out))) {
                    co_return;
                }
                out = std::string();
            }
            size_t at = 0;
            for (;;) {
                uint8_t type = 0;
                uint16_t ch = 0;
                uint32_t size = 0;
                if (!ad::amqp_frame_head(std::string_view(buf).substr(at), type, ch, size) || buf.size() - at < size_t(size) + 8) {
                    break;
                }
                std::string_view payload(buf.data() + at + 7, size);
                at += size_t(size) + 8;
                if (type == ad::FrameHeader) {
                    ad::AmqpReader r(payload);
                    (void)r.u32();
                    body_left = r.u64();
                    stage = 2;
                    if (body_left == 0) {
                        stage = 0;
                        ++published;
                        if (ch < confirms.size() && confirms[ch]) {
                            uint64_t s = ++seq[ch];
                            method(out, ch, ad::m::basic_ack, [](ad::AmqpWriter& w, const void* p) {
                                w.u64(*static_cast<const uint64_t*>(p));
                                w.bit(false);
                            }, &s);
                        }
                    }
                    continue;
                }
                if (type == ad::FrameBody) {
                    body_left -= std::min<uint64_t>(body_left, payload.size());
                    if (body_left == 0) {
                        stage = 0;
                        ++published;
                        if (ch < confirms.size() && confirms[ch]) {
                            uint64_t s = ++seq[ch];
                            method(out, ch, ad::m::basic_ack, [](ad::AmqpWriter& w, const void* p) {
                                w.u64(*static_cast<const uint64_t*>(p));
                                w.bit(false);
                            }, &s);
                        }
                    }
                    continue;
                }
                if (type != ad::FrameMethod || payload.size() < 4) {
                    continue;
                }
                uint32_t m = uint32_t(uint8_t(payload[0])) << 24 | uint32_t(uint8_t(payload[1])) << 16 | uint32_t(uint8_t(payload[2])) << 8 | uint8_t(payload[3]);
                ad::AmqpReader r(payload.substr(4));
                switch (m) {
                    case ad::m::connection_start_ok:
                        method(out, 0, ad::m::connection_tune, [](ad::AmqpWriter& w, const void*) {
                            w.u16(2047);
                            w.u32(131072);
                            w.u16(0);
                        });
                        break;
                    case ad::m::connection_open:
                        method(out, 0, ad::m::connection_open_ok, [](ad::AmqpWriter& w, const void*) { w.shortstr(""); });
                        break;
                    case ad::m::connection_close:
                        method(out, 0, ad::m::connection_close_ok);
                        (void)co_await outq.send(std::move(out));
                        outq.close();
                        co_return;
                    case ad::m::channel_open:
                        method(out, ch, ad::m::channel_open_ok, [](ad::AmqpWriter& w, const void*) { w.longstr(""); });
                        break;
                    case ad::m::channel_close:
                        if (ch < confirms.size()) {
                            confirms[ch] = 0;   // the number freed: a channel opened on it starts anew
                            seq[ch] = 0;
                        }
                        method(out, ch, ad::m::channel_close_ok);
                        break;
                    case ad::m::confirm_select:
                        if (ch < confirms.size()) {
                            confirms[ch] = 1;
                        }
                        method(out, ch, ad::m::confirm_select_ok);
                        break;
                    case ad::m::queue_declare: {
                        (void)r.u16();
                        std::string name(r.shortstr());
                        struct A {
                            std::string name;
                            uint32_t n;
                        } a{name, uint32_t(published)};
                        method(out, ch, ad::m::queue_declare_ok, [](ad::AmqpWriter& w, const void* p) {
                            auto& a = *static_cast<const A*>(p);
                            w.shortstr(a.name);
                            w.u32(a.n);
                            w.u32(0);
                        }, &a);
                        break;
                    }
                    case ad::m::basic_qos:
                        method(out, ch, ad::m::basic_qos_ok);
                        break;
                    case ad::m::basic_publish:
                        stage = 1;
                        break;
                    case ad::m::basic_consume: {
                        (void)r.u16();
                        std::string queue(r.shortstr());
                        method(out, ch, ad::m::basic_consume_ok, [](ad::AmqpWriter& w, const void*) { w.shortstr("ctag"); });
                        long n = queue.rfind("stream:", 0) == 0 ? std::atol(queue.c_str() + 7) : 0;
                        const size_t colon = queue.find(':', 7);   // "stream:N:SIZE": deliveries of SIZE bytes
                        const size_t size = colon == std::string::npos ? 64 : size_t(std::atol(queue.c_str() + colon + 1));
                        // the deliveries by a task of their own: this one goes on reading the acks
                        async::go(stream(outq, ch, n, tag, size));
                        tag += uint64_t(n);
                        break;
                    }
                    case ad::m::basic_get: {
                        (void)r.u16();
                        std::string queue(r.shortstr());
                        const size_t colon = queue.find(':');
                        const size_t size = colon == std::string::npos ? 64 : size_t(std::atol(queue.c_str() + colon + 1));
                        if (get_body.size() != size) {
                            get_body.assign(size, 'm');
                        }
                        uint64_t t = ++tag;
                        method(out, ch, ad::m::basic_get_ok, [](ad::AmqpWriter& w, const void* p) {
                            w.u64(*static_cast<const uint64_t*>(p));
                            w.bit(false);
                            w.shortstr("");
                            w.shortstr("bench");
                            w.u32(1000);
                        }, &t);
                        ad::amqp_content(out, ch, amqp::properties(), get_body, 131072);
                        break;
                    }
                    default:
                        break;   // acks and the rest: nothing to answer
                }
            }
            buf.erase(0, at);
            if (!out.empty()) {
                continue;
            }
            if (!co_await read()) {
                outq.close();
                co_return;
            }
        }
        (void)stage;
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: amqp server | amqp <table_write|table_read> sgcl [n] | amqp <amqp_publish|amqp_confirm|amqp_confirm_many|amqp_confirm_conns|amqp_consume|amqp_get|amqp_get_64k> sgcl ADDR [n] [size] [string|literal|vector]\n");
        return 2;
    }
    const std::string what = argv[1];
    if (what == "server") {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        std::printf("port %u\n", unsigned(l.local_endpoint().port()));
        std::fflush(stdout);
        async::spawn([](net::listener l) -> async::task<> {
            for (;;) {
                auto c = co_await l.async_accept();
                if (!c) {
                    co_return;
                }
                async::go(serve(*c));
            }
        }(l)).wait();
        return 0;
    }
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    if (what == "table_write" || what == "table_read") {
        long n = argc > 3 ? std::atol(argv[3]) : 5000000;
        const amqp::table headers{{"content-kind", amqp::field("order")},
                                  {"tenant", amqp::field("acme-europe")},
                                  {"attempt", amqp::field(int32_t(3))},
                                  {"size", amqp::field(int64_t(123456789))},
                                  {"urgent", amqp::field(true)},
                                  {"sent", amqp::field::timestamp(time::datetime::from_unix(1791203400, time::zone::utc()))},
                                  {"x-death-count", amqp::field::uint8(1)},
                                  {"route", amqp::field(vector<amqp::field>{amqp::field("eu"), amqp::field("de"), amqp::field("waw")})},
                                  {"trace", amqp::field(amqp::table{{"id", amqp::field("4bf92f3577b34da6")}, {"sampled", amqp::field(true)}})},
                                  {"x-match", amqp::field("all")}};
        std::string out;
        size_t total = 0;
        if (what == "table_read") {
            ad::AmqpWriter w(out);
            w.table(headers);
            auto t0 = timed_start();
            for (long i = 0; i < n; ++i) {
                ad::AmqpReader r(out);
                total += r.table().size();
            }
            report("table_read", bench::seconds_since(t0), double(n));
            return total == 10 * size_t(n) ? 0 : 1;
        }
        auto t0 = timed_start();
        for (long i = 0; i < n; ++i) {
            out.clear();
            ad::AmqpWriter w(out);
            w.table(headers);
            total += out.size();
        }
        report("table_write", bench::seconds_since(t0), double(n));
        return total > size_t(n) ? 0 : 1;
    }
    if (argc < 4) {
        return 2;
    }
    string url = string::concat("amqp://guest:guest@", string(argv[3]), "/");
    long n = argc > 4 ? std::atol(argv[4]) : 0;
    const size_t size = argc > 5 ? size_t(std::atol(argv[5])) : what == "amqp_get_64k" ? 65536 : 64;
    const std::string form = argc > 6 ? argv[6] : "string";
    if (form != "string" && form != "literal" && form != "vector") {
        std::fprintf(stderr, "amqp: unknown form %s\n", form.c_str());
        return 2;
    }
    if (form == "vector" && !AmqpTakes<vector<byte>>) {
        std::printf("amqp %s unsupported: no bytes form\n", what.c_str());
        return 3;
    }
    auto c = amqp::client::connect(url).value();
    auto ch = c.open_channel().value();
    const string body(std::string(size, 'm'));
    const std::string literal_text(size, 'm');
    const char* literal = literal_text.c_str();
    vector<byte> bytes(size);
    for (auto& b : bytes) {
        b = byte('m');
    }
    const string exchange, key("bench");
    bool ok = true;
    auto run = [&]() -> async::task<> {
        if (what == "amqp_publish") {
            n = n ? n : 1000000;
            auto t0 = timed_start();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await publish_as(ch, exchange, key, form, body, literal, bytes));
            }
            auto q = co_await ch.async_declare_queue(string("bench"));
            ok &= q && q->messages == uint32_t(n);
            report("amqp_publish", bench::seconds_since(t0), double(n));
        } else if (what == "amqp_confirm") {
            n = n ? n : 50000;
            ok &= bool(co_await ch.async_confirm());
            auto t0 = timed_start();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await publish_as(ch, exchange, key, form, body, literal, bytes));
            }
            report("amqp_confirm", bench::seconds_since(t0), double(n));
        } else if (what == "amqp_confirm_many" || what == "amqp_confirm_conns") {
            // 64 tasks at once, more than the machine's cores (DESIGN 1122),
            // over 8 channels of this connection or 8 connections of a
            // channel each; every publication confirmed (a nack or a
            // timeout fails the case)
            constexpr int Tasks = 64, Lanes = 8;
            n = n ? n : 200000;
            const long each = std::max(long(1), n / Tasks);
            vector<amqp::client> clients;
            vector<amqp::channel> lanes;
            for (int k = 0; k < Lanes; ++k) {
                amqp::client lc = c;
                if (what == "amqp_confirm_conns") {
                    auto other = co_await amqp::client::async_connect(url);
                    if (!other) {
                        ok = false;
                        co_return;
                    }
                    lc = *other;
                    clients.push_back(lc);
                }
                auto lane = co_await lc.async_open_channel();
                if (!lane || !co_await lane->async_confirm()) {
                    ok = false;
                    co_return;
                }
                lanes.push_back(*lane);
            }
            auto t0 = timed_start();
            vector<async::task<bool>> all;
            for (int k = 0; k < Tasks; ++k) {
                all.push_back(async::spawn([](amqp::channel lane, string exchange, string key, std::string form, string kept, const char* literal, vector<byte> bytes,
                                              long each) -> async::task<bool> {
                    bool good = true;
                    for (long i = 0; i < each; ++i) {
                        good &= bool(co_await publish_as(lane, exchange, key, form, kept, literal, bytes));
                    }
                    co_return good;
                }(lanes[size_t(k % Lanes)], exchange, key, form, body, literal, bytes, each)));
            }
            for (auto& one : all) {
                ok &= co_await std::move(one);
            }
            report(what.c_str(), bench::seconds_since(t0), double(each * Tasks));
            for (auto& other : clients) {
                (void)co_await other.async_close();
            }
        } else if (what == "amqp_consume") {
            n = n ? n : 1000000;
            auto t0 = timed_start();
            auto in = co_await ch.async_consume(string(std::string("stream:") + std::to_string(n) + ":" + std::to_string(size)));
            ok &= bool(in);
            for (long i = 0; ok && i < n; ++i) {
                auto d = co_await in->async_receive();
                ok &= d && d->body.size() == size;
                if (d) {
                    ok &= bool(co_await ch.async_ack(d->delivery_tag));
                }
            }
            report("amqp_consume", bench::seconds_since(t0), double(n));
        } else if (what == "amqp_get" || what == "amqp_get_64k") {
            n = n ? n : what == "amqp_get" ? 50000 : 20000;
            // "bench" for the 64 bytes of the broker's default: the method
            // frame stays within std::string's inline 22 bytes, as it was
            const string queue(size == 64 ? std::string("bench") : std::string("bench:") + std::to_string(size));
            for (long i = 0; i < 1000; ++i) {   // warm-up, not counted
                auto d = co_await ch.async_get(queue);
                ok &= d && *d && (*d)->body.size() == size;
            }
            auto t0 = timed_start();
            for (long i = 0; i < n; ++i) {
                auto d = co_await ch.async_get(queue);
                ok &= d && *d && (*d)->body.size() == size;
            }
            report(what.c_str(), bench::seconds_since(t0), double(n));
        } else {
            ok = false;
        }
        (void)co_await c.async_close();
    };
    async::spawn(run()).wait();
    return ok ? 0 : 1;
}
