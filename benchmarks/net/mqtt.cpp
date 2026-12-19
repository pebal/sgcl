//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::mqtt: the module's client through the module's broker to another of
// its clients, on the loopback. One case per run; prints one line, ns per
// message, for compare.sh (CASES=mqtt). Go's standard library has no MQTT
// and a comparison with a broker of another implementation (mosquitto is not
// installed here) would measure that broker: the numbers are compared with
// this program's own earlier runs.
//
//   mqtt <case> sgcl [n] [size] [form] [subscribers]
//                  the payload of `size` bytes (64 by default) given as `form` (DESIGN
//                  1037): string (a string kept by the program: shared), literal (a char
//                  pointer: its bytes copied at the call, as a literal's), vector (a
//                  vector<byte>: shared; "unsupported" on a library without the bytes
//                  forms), for mqtt_qos0, mqtt_qos1, mqtt_qos2 and mqtt_fanout
//     mqtt_qos0      n messages at QoS 0, publisher to subscriber: per message
//     mqtt_qos1      the same at QoS 1, each publication waiting for its PUBACK: per message
//     mqtt_qos2      the same at QoS 2 (PUBREC, PUBREL, PUBCOMP): per message
//     mqtt_qos1_par  QoS 1 with 64 publications in flight (64 tasks): per message
//     mqtt_4k        n messages of 4 KB at QoS 0: per message, and MB/s
//     mqtt_fanout    QoS 0 messages to `subscribers` subscribers (16 by default): per delivery
//     mqtt_retained  n retained messages at QoS 1 from one client, each waiting for its PUBACK, over 500
//                    topics in turn (each publication after the first 500 replaces one): the broker's
//                    retain path with its client's share: the share by peer address,
//                    max_retained_per_address = 1000 (DESIGN 1248, 1314; the broker has no authenticate,
//                    so max_retained_per_client counts nothing): per message
//     mqtt_message   a message made of a kept topic and a literal payload of 64 bytes (no network): per message
//     mqtt_message_kept  the same, the payload a string kept by the program: per message
#include <benchmarks/common.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>
#include <sgcl/net/mqtt.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;
    namespace mqtt = sgcl::net::mqtt;

    // Whether the client takes the payload P (a vector<byte> since DESIGN 1037)
    template<class P>
    concept MqttTakes = requires(const mqtt::client& c, const string& s, const P& p) { c.async_publish(s, p); };

    // The payload of a case in its form: the publication's task. A template,
    // so that a form the library does not take is never instantiated
    template<class V>
    async::task<expected<void, io::error>> publish_as(const mqtt::client& c, const string& topic, const std::string& form, const string& kept,
                                                      const char* literal, const V& bytes, mqtt::qos q) {
        if constexpr (MqttTakes<V>) {
            if (form == "vector") {
                return c.async_publish(topic, bytes, q);
            }
        }
        if (form == "literal") {
            return c.async_publish(topic, literal, q);
        }
        return c.async_publish(topic, kept, q);
    }

    void report(const char* what, double wall, double ops, double bytes = 0) {
        // cycles: the collector's in the whole process, the broker's among them (DESIGN 1429)
        const size_t cycles = collector::get_statistics().cycles;
        if (bytes > 0) {
            std::printf("mqtt %s ns/op=%.1f ops/s=%.0f MB/s=%.1f wall=%.2fs cpu=%.2fs cycles=%zu\n", what, wall * 1e9 / ops, ops / wall, bytes / wall / 1e6, wall,
                        bench::cpu_seconds(), cycles);
        } else {
            std::printf("mqtt %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs cycles=%zu\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds(), cycles);
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) != "sgcl") {
        std::fprintf(stderr, "usage: mqtt <mqtt_qos0|mqtt_qos1|mqtt_qos2|mqtt_qos1_par|mqtt_4k|mqtt_fanout|mqtt_message|mqtt_message_kept> sgcl [n] [size] [string|literal|vector] [subscribers]\n");
        return 2;
    }
    const std::string what = argv[1];
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    const size_t size = argc > 4 ? size_t(std::atol(argv[4])) : 64;
    const std::string form = argc > 5 ? argv[5] : "string";
    const int subscribers = argc > 6 ? std::atoi(argv[6]) : 16;
    if (form != "string" && form != "literal" && form != "vector") {
        std::fprintf(stderr, "mqtt: unknown form %s\n", form.c_str());
        return 2;
    }
    if (form == "vector" && !MqttTakes<vector<byte>>) {
        std::printf("mqtt %s unsupported: no bytes form\n", what.c_str());
        return 3;
    }
    const string kept_payload(std::string(size, 'x'));
    const std::string literal_text(size, 'x');
    const char* literal = literal_text.c_str();
    vector<byte> bytes(size);
    for (auto& b : bytes) {
        b = byte('x');
    }
    if (what == "mqtt_message" || what == "mqtt_message_kept") {
        n = n ? n : 5000000;
        const string topic("sensors/hall/temperature");
        const string kept(std::string(64, 'x'));
        const bool literal = what == "mqtt_message";
        size_t total = 0;
        auto pass = [&](long count) {
            if (literal) {
                for (long i = 0; i < count; ++i) {
                    total += mqtt::message(topic, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx").payload.size();
                }
            } else {
                for (long i = 0; i < count; ++i) {
                    total += mqtt::message(topic, kept).payload.size();
                }
            }
        };
        pass(n / 10);   // warm-up
        auto t0 = bench::Clock::now();
        pass(n);
        report(what.c_str(), bench::seconds_since(t0), double(n));
        return total == size_t(n + n / 10) * 64 ? 0 : 1;
    }
    mqtt::broker b;
    b.allow_anonymous = true;   // open: the clients connect without a name (no Go side: Go has no broker) (DESIGN 1465)
    b.max_queued = 1 << 22;   // no message dropped for a subscriber behind the publisher: every one counted
    b.max_queued_bytes = 0;   // nor for its bytes (payloads up to 1 MiB)
    b.maximum_packet_size = 16 << 20;
    if (what == "mqtt_retained") {
        b.max_retained_per_address = 1000;   // the retain path with a client's share (the address's: no authenticate)
    }
    auto l = net::tcp::listen("127.0.0.1:0");
    if (!l) {
        return 1;
    }
    auto serving = async::spawn(b.async_serve(*l));
    string url = string::concat("mqtt://", l->local_endpoint().to_string());
    mqtt::client::options o;
    o.max_received = 100000;
    auto pub = mqtt::client::connect(url, o).value();
    bool ok = true;
    auto run = [&]() -> async::task<> {
        if (what == "mqtt_retained") {
            n = n ? n : 20000;
            vector<string> topics;
            for (int i = 0; i < 500; ++i) {
                topics.push_back(string("retained/" + std::to_string(i)));
            }
            for (long i = 0; i < 1000; ++i) {   // warmed up: every topic retained once, then replaced
                ok &= bool(co_await pub.async_publish(topics[size_t(i % 500)], kept_payload, mqtt::qos::at_least_once, true));
            }
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await pub.async_publish(topics[size_t(i % 500)], kept_payload, mqtt::qos::at_least_once, true));
            }
            report("mqtt_retained", bench::seconds_since(t0), double(n));
            co_return;
        }
        if (what == "mqtt_fanout") {
            n = n ? n : 20000;
            vector<mqtt::client> subs;
            for (int i = 0; i < subscribers; ++i) {
                auto s = co_await mqtt::client::async_connect(url, o);
                ok &= bool(s);
                (void)co_await s->async_subscribe("fan");
                subs.push_back(*s);
            }
            auto t0 = bench::Clock::now();
            auto drain = [&](mqtt::client s) -> async::task<long> {
                long got = 0;
                while (got < n) {
                    if (!co_await s.async_receive()) {
                        break;
                    }
                    ++got;
                }
                co_return got;
            };
            vector<async::task<long>> readers;
            for (auto& s : subs) {
                readers.push_back(async::spawn(drain(s)));
            }
            const string fan("fan");
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await publish_as(pub, fan, form, kept_payload, literal, bytes, mqtt::qos::at_most_once));
            }
            long total = 0;
            for (auto& r : readers) {
                total += co_await std::move(r);
            }
            report("mqtt_fanout", bench::seconds_since(t0), double(total));
            ok &= total == n * subscribers;
            co_return;
        }
        auto sub = (co_await mqtt::client::async_connect(url, o)).value();
        (void)co_await sub.async_subscribe("bench", mqtt::qos::exactly_once);
        mqtt::qos q = what == "mqtt_qos2" ? mqtt::qos::exactly_once : (what == "mqtt_qos1" || what == "mqtt_qos1_par") ? mqtt::qos::at_least_once : mqtt::qos::at_most_once;
        bool big = what == "mqtt_4k";
        n = n ? n : (q == mqtt::qos::at_most_once ? 200000 : what == "mqtt_qos1_par" ? 100000 : 20000);
        if (big) {
            n = argc > 3 ? n : 50000;
        }
        if (what == "mqtt_qos1_par") {
            n = (n / 64) * 64;
        }
        const string payload(big ? std::string(4096, 'x') : std::string(size, 'x'));
        const string topic("bench");
        auto drain = [&]() -> async::task<long> {
            long got = 0;
            while (got < n) {
                if (!co_await sub.async_receive()) {
                    break;
                }
                ++got;
            }
            co_return got;
        };
        auto t0 = bench::Clock::now();
        auto reader = async::spawn(drain());
        if (what == "mqtt_qos1_par") {
            auto worker = [&](long count) -> async::task<bool> {
                bool good = true;
                for (long i = 0; i < count; ++i) {
                    good &= bool(co_await pub.async_publish("bench", payload, q));
                }
                co_return good;
            };
            vector<async::task<bool>> ws;
            for (int k = 0; k < 64; ++k) {
                ws.push_back(async::spawn(worker(n / 64)));
            }
            for (auto& w : ws) {
                ok &= co_await std::move(w);
            }
        } else {
            for (long i = 0; i < n; ++i) {
                ok &= bool(big ? co_await pub.async_publish(topic, payload, q) : co_await publish_as(pub, topic, form, payload, literal, bytes, q));
            }
        }
        long got = co_await std::move(reader);
        ok &= got == n;
        report(what.c_str(), bench::seconds_since(t0), double(n), big ? double(n) * 4096 : 0);
    };
    async::spawn(run()).wait();
    b.close();
    serving.wait();
    return ok ? 0 : 1;
}
