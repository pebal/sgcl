//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::amqp's client against the test broker (server.h) and its codec on
// its own: the frames and field tables of the specification by hand.
#include <tests/types.h>
#include <tests/net/amqp/server.h>
#include <tests/common/eventually.h>
#include <tests/common/small_stack.h>
// the library's own connection over a socket of the test's (src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/amqp/client_state.h>   // AmqpConnState::looks (DESIGN 1082, 1085)

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <set>
#include <thread>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

using namespace amqp_test;

namespace {
    amqp::channel open(const amqp::client& c) {
        return c.open_channel().value();
    }

    std::string hex(std::string_view b) {
        static constexpr char d[] = "0123456789abcdef";
        std::string out;
        for (char x : b) {
            out += d[uint8_t(x) >> 4];
            out += d[uint8_t(x) & 15];
        }
        return out;
    }
}

TEST(AmqpCodec, FramesAndTables) {
    // queue.declare of "q" on channel 1, as the specification lays it out (§4.2.3, §1.9)
    std::string out;
    size_t at = ad::amqp_method_begin(out, 1, ad::m::queue_declare);
    ad::AmqpWriter w(out);
    w.u16(0);
    w.shortstr("q");
    w.bit(false);   // passive
    w.bit(true);    // durable
    w.bit(false);   // exclusive
    w.bit(true);    // auto-delete
    w.bit(false);   // no-wait
    w.table({});
    ad::amqp_frame_end(out, at);
    EXPECT_EQ(hex(out), "01" "0001" "0000000d" "0032000a" "0000" "0171" "0a" "00000000" "ce");
    // every type of a field table, written and read back
    amqp::table nested{{"n", amqp::field(int32_t(7))}};
    amqp::table t{{"none", amqp::field()},
                  {"bool", amqp::field(true)},
                  {"i8", amqp::field::int8(-5)},
                  {"u8", amqp::field::uint8(250)},
                  {"i16", amqp::field::int16(-30000)},
                  {"u16", amqp::field::uint16(60000)},
                  {"i32", amqp::field(int32_t(-2000000000))},
                  {"u32", amqp::field::uint32(4000000000u)},
                  {"i64", amqp::field(int64_t(-9000000000000000000))},
                  {"f", amqp::field::float32(1.5f)},
                  {"d", amqp::field(2.25)},
                  {"dec", amqp::field::decimal(2, 12345)},
                  {"s", amqp::field("text")},
                  {"x", amqp::field::bytes(sgcl::string(std::string("\0\1\2", 3)))},
                  {"t", amqp::field::timestamp(time::datetime::from_unix(1700000000, time::zone::utc()))},
                  {"a", amqp::field(vector<amqp::field>{amqp::field(int32_t(1)), amqp::field("two"), amqp::field(nested)})},
                  {"tbl", amqp::field(nested)}};
    std::string bytes;
    ad::AmqpWriter tw(bytes);
    tw.table(t);
    ad::AmqpReader tr(bytes);
    auto back = tr.table();
    ASSERT_TRUE(tr.ok);
    EXPECT_TRUE(tr.done());
    EXPECT_TRUE(back == t);
    EXPECT_EQ(*amqp::find(back, "dec")->as_double(), 123.45);
    EXPECT_EQ(amqp::find(back, "t")->as_timestamp()->unix_seconds(), 1700000000);
    EXPECT_EQ(*amqp::find(back, "u32")->as_int(), 4000000000);
    EXPECT_FALSE(amqp::find(back, "missing"));
    // the bytes of a table as RabbitMQ writes one: {"a": 'I' 1}
    ad::AmqpReader rr(std::string_view("\x00\x00\x00\x07\x01" "a" "I\x00\x00\x00\x01", 12));
    auto one = rr.table();
    ASSERT_TRUE(rr.ok);
    EXPECT_EQ(*amqp::find(one, "a")->as_int(), 1);
    // properties, every one of them
    amqp::properties p;
    p.content_type = "application/json";
    p.content_encoding = "gzip";
    p.headers = {{"k", amqp::field("v")}};
    p.delivery_mode = amqp::delivery_mode::persistent;
    p.priority = 5;
    p.correlation_id = "c1";
    p.reply_to = "r1";
    p.expiration = "60000";
    p.message_id = "m1";
    p.timestamp = time::datetime::from_unix(1700000001, time::zone::utc());
    p.type = "t1";
    p.user_id = "guest";
    p.app_id = "a1";
    std::string pb;
    ad::AmqpWriter pw(pb);
    pw.properties(p);
    ad::AmqpReader pr(pb);
    auto q = pr.properties();
    EXPECT_TRUE(pr.ok && pr.done());
    EXPECT_TRUE(q == p);
    // short and broken input reads as not ok, never past its end
    for (size_t n = 0; n < bytes.size(); ++n) {
        ad::AmqpReader cut(std::string_view(bytes).substr(0, n));
        (void)cut.table();
        EXPECT_FALSE(cut.ok);
    }
    amqp::field f = amqp::field(amqp::table{});
    for (int i = 0; i < 40; ++i) {
        f = amqp::field(amqp::table{{"a", f}});
    }
    std::string deep;
    ad::AmqpWriter dw(deep);
    dw.table({{"a", f}});
    ad::AmqpReader dr(deep);
    (void)dr.table();
    EXPECT_FALSE(dr.ok);   // past 32 tables in tables
}

namespace {
    std::string be32(uint32_t v) {
        return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    }

    // t_0 = {}, t_k = {"k": t_(k-1)}
    amqp::table table_chain(int n) {
        amqp::table t;
        for (int k = 1; k <= n; ++k) {
            t = amqp::table{{"k", amqp::field(t)}};
        }
        return t;
    }

    // a_0 = [], a_k = [a_(k-1)], `bottom` in the innermost when given
    amqp::field array_chain(int n, const amqp::field* bottom = nullptr) {
        amqp::field a = bottom ? amqp::field(vector<amqp::field>{*bottom}) : amqp::field(vector<amqp::field>{});
        for (int k = 1; k <= n; ++k) {
            a = amqp::field(vector<amqp::field>{a});
        }
        return a;
    }
}

// Tables and arrays 10 000 deep, built by the program, written and compared
// by loops (DESIGN 545) on a thread of 128 KB, where the writer's and ==
// recursion of a level a table ended the process. The bytes derived from
// §4.2.5.5: a table is its length and its entries (a shortstr name, a tag, a
// value), an 'F' value a table, an 'A' value its length and its values
// (t_k's entries are 7 bytes and t_(k-1)'s; a_k is 5 bytes and a_(k-1))
TEST(AmqpCodec, VeryDeepTablesWrittenAndComparedOnASmallStack) {
    constexpr int N = 10000;
    const amqp::table tables = table_chain(N);
    const amqp::table tables2 = table_chain(N);
    const amqp::field arrays = array_chain(N);
    const amqp::field one(int32_t(1)), two(int32_t(2));
    const amqp::field arrays_one = array_chain(N, &one);
    const amqp::field arrays_one2 = array_chain(N, &one);
    const amqp::field arrays_two = array_chain(N, &two);
    amqp::table renamed = amqp::table{{"j", amqp::field(table_chain(N - 1))}};
    std::string table_bytes, array_bytes, value_bytes;
    bool same_tables = false, same_arrays = false, differs_leaf = true, differs_key = true, differs_kind = true;
    small_stack::on_stack([&] {
        ad::AmqpWriter w(table_bytes);
        w.table(tables);
        ad::AmqpWriter a(array_bytes);
        a.table({{"a", arrays}});
        ad::AmqpWriter v(value_bytes);
        v.value(arrays);
        same_tables = amqp::field(tables) == amqp::field(tables2);
        same_arrays = arrays_one == arrays_one2;
        differs_leaf = arrays_one == arrays_two;
        differs_key = amqp::field(tables) == amqp::field(renamed);
        differs_kind = arrays == amqp::field(tables);
    }, 128 * 1024);
    std::string want = be32(7 * N);
    for (int k = N; k >= 1; --k) {
        want += "\x01kF" + be32(uint32_t(7 * (k - 1)));
    }
    EXPECT_TRUE(table_bytes == want);
    std::string arr;
    for (int k = N; k >= 0; --k) {
        arr += "A" + be32(uint32_t(5 * k));
    }
    EXPECT_TRUE(value_bytes == arr);
    EXPECT_TRUE(array_bytes == be32(uint32_t(2 + arr.size())) + "\x01" "a" + arr);
    EXPECT_TRUE(same_tables);
    EXPECT_TRUE(same_arrays);
    EXPECT_FALSE(differs_leaf);
    EXPECT_FALSE(differs_key);
    EXPECT_FALSE(differs_kind);
    // a small value's bytes, by hand: {"a": A[I 1, F{"b": V}]}
    std::string small;
    ad::AmqpWriter sw(small);
    sw.table({{"a", amqp::field(vector<amqp::field>{amqp::field(int32_t(1)), amqp::field(amqp::table{{"b", amqp::field()}})})}});
    EXPECT_EQ(hex(small), "00000014" "0161" "41" "0000000d" "49" "00000001" "46" "00000003" "0162" "56");
    // == of small values as before: kinds, a scalar each, an entry's name,
    // order, a decimal's scale
    EXPECT_TRUE(amqp::field(int32_t(1)) == amqp::field(int32_t(1)));
    EXPECT_FALSE(amqp::field(int32_t(1)) == amqp::field(int64_t(1)));
    EXPECT_FALSE(amqp::field::decimal(1, 5) == amqp::field::decimal(2, 5));
    EXPECT_TRUE(amqp::field(amqp::table{{"a", amqp::field(1.5)}, {"b", amqp::field("x")}}) == amqp::field(amqp::table{{"a", amqp::field(1.5)}, {"b", amqp::field("x")}}));
    EXPECT_FALSE(amqp::field(amqp::table{{"a", amqp::field(1.5)}, {"b", amqp::field("x")}}) == amqp::field(amqp::table{{"b", amqp::field("x")}, {"a", amqp::field(1.5)}}));
    EXPECT_FALSE(amqp::field(amqp::table{{"a", amqp::field()}}) == amqp::field(amqp::table{{"a", amqp::field()}, {"b", amqp::field()}}));
    EXPECT_FALSE(amqp::field(vector<amqp::field>{}) == amqp::field(amqp::table{}));
    EXPECT_TRUE(amqp::field(vector<amqp::field>{amqp::field("s")}) == amqp::field(vector<amqp::field>{amqp::field("s")}));
    EXPECT_FALSE(amqp::field("s") == amqp::field::bytes("s"));
}

// The frames of == are as many as the values are deep, not as wide (a
// cursor an array or a table, DESIGN 554): a flat array of 100 000 tables
// keeps the inline frames; tables 10 000 deep hold a frame a level, 32
// bytes each
TEST(AmqpCodec, CompareHoldsAFrameALevel) {
    vector<amqp::field> rows, rows2;
    for (int i = 0; i < 100000; ++i) {
        rows.push_back(amqp::field(amqp::table{{"n", amqp::field(int32_t(i))}}));
        rows2.push_back(amqp::field(amqp::table{{"n", amqp::field(int32_t(i))}}));
    }
    const amqp::field wide(rows), wide2(rows2);
    ad::AmqpCompare c;
    EXPECT_TRUE(c.equal(wide, wide2));
    EXPECT_EQ(c.frames.capacity(), 16u);   // never past the inline frames
    const amqp::field deep(table_chain(10000)), deep2(table_chain(10000));
    ad::AmqpCompare e;
    EXPECT_TRUE(e.equal(deep, deep2));
    EXPECT_GE(e.frames.capacity(), 10000u);
    EXPECT_LE(e.frames.capacity(), 20000u);   // doubling
    EXPECT_EQ(sizeof(ad::AmqpCompare::Frame), 32u);
}

TEST(AmqpClient, ConnectAndRefusals) {
    Broker b;
    auto c = amqp::client::connect(b.url());
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_TRUE(*c);
    EXPECT_FALSE(c->blocked());
    auto wrong = amqp::client::connect(b.url("guest:nope@"));
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), amqp::errc::access_refused);
    auto vhost = amqp::client::connect(sgcl::string("amqp://guest:guest@127.0.0.1:" + std::to_string(b.port()) + "/other"));
    ASSERT_FALSE(vhost);
    EXPECT_EQ(vhost.error().code(), amqp::errc::not_allowed);
    EXPECT_EQ(amqp::client::connect("http://127.0.0.1/").error().code(), net::errc::unsupported_scheme);
    EXPECT_FALSE(amqp::client::connect("amqp://127.0.0.1:1/"));
    // a peer that is no AMQP broker: an HTTP server's answer
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto other = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            vector<byte> buf(64);   // managed: an async read keeps its buffer (DESIGN 825)
            (void)co_await c->async_read(buf.as_slice());
            std::string v = std::string("AMQP\x00\x00\x09\x00", 8);
            (void)co_await c->async_write(v);
            (void)c->close();
        }
    }(l));
    auto old = amqp::client::connect(sgcl::string("amqp://" + str(l.local_endpoint().to_string()) + "/"));
    ASSERT_FALSE(old);
    EXPECT_EQ(old.error().code(), amqp::errc::not_implemented);
    other.wait();
    EXPECT_TRUE(c->close());
    EXPECT_FALSE(c->open_channel());
    amqp::client none;
    EXPECT_FALSE(none);
}

TEST(AmqpClient, PublishAndGet) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    auto q = ch.declare_queue("tasks").value();
    EXPECT_EQ(str(q.name), "tasks");
    EXPECT_EQ(q.messages, 0u);
    amqp::properties p;
    p.content_type = "text/plain";
    p.message_id = "id-1";
    p.headers = {{"attempt", amqp::field(int32_t(3))}};
    p.delivery_mode = amqp::delivery_mode::persistent;
    ASSERT_TRUE(ch.publish("", "tasks", "hello", p));
    ASSERT_TRUE(ch.publish("", "tasks", ""));
    // a body of several frames
    std::string big(300000, 'x');
    for (size_t i = 0; i < big.size(); ++i) {
        big[i] = char('a' + i % 26);
    }
    ASSERT_TRUE(ch.publish("", "tasks", sgcl::string(big)));
    EXPECT_EQ(ch.declare_queue("tasks", {.passive = true})->messages, 3u);
    auto d = ch.get("tasks").value();
    ASSERT_TRUE(d);
    EXPECT_EQ(str(d->text()), "hello");
    EXPECT_TRUE(d->properties == p);
    EXPECT_EQ(str(d->routing_key), "tasks");
    EXPECT_EQ(d->message_count, 2u);
    EXPECT_FALSE(d->redelivered);
    ASSERT_TRUE(ch.ack(d->delivery_tag));
    auto empty = ch.get("tasks", true).value();
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->body.size(), 0u);
    auto large = ch.get("tasks", true).value();
    ASSERT_TRUE(large);
    EXPECT_EQ(str(large->text()), big);
    EXPECT_FALSE(ch.get("tasks").value());   // get-empty
    // a server-named queue
    auto named = ch.declare_queue("", {.exclusive = true}).value();
    EXPECT_EQ(str(named.name).rfind("amq.gen-", 0), 0u);
    EXPECT_EQ(ch.purge_queue("tasks").value(), 0u);
    EXPECT_TRUE(ch.publish("", "tasks", "x"));
    EXPECT_EQ(ch.delete_queue("tasks").value(), 1u);
    EXPECT_TRUE(ch.close());
    EXPECT_FALSE(ch.publish("", "tasks", "x"));
    EXPECT_TRUE(c.close());
}

TEST(AmqpClient, ConsumeAckNackReject) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    ch.declare_queue("jobs").value();
    ASSERT_TRUE(ch.qos(2));
    auto in = ch.consume("jobs").value();
    EXPECT_EQ(str(in.tag()).rfind("amq.ctag-", 0), 0u);
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(ch.publish("", "jobs", sgcl::string("job " + std::to_string(i))));
    }
    auto d0 = in.receive().value();
    auto d1 = in.receive().value();
    EXPECT_EQ(str(d0.text()), "job 0");
    EXPECT_EQ(str(d1.text()), "job 1");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(in.try_receive());   // prefetch 2: no third until one is acked
    ASSERT_TRUE(ch.ack(d0.delivery_tag));
    auto d2 = in.receive().value();
    EXPECT_EQ(str(d2.text()), "job 2");
    ASSERT_TRUE(ch.nack(d1.delivery_tag));   // back to the queue, redelivered
    auto again = in.receive().value();
    EXPECT_EQ(str(again.text()), "job 1");
    EXPECT_TRUE(again.redelivered);
    ASSERT_TRUE(ch.reject(d2.delivery_tag, false));   // dropped
    ASSERT_TRUE(ch.ack(again.delivery_tag));
    std::set<std::string> rest;
    for (int i = 0; i < 2; ++i) {
        auto d = in.receive().value();
        rest.insert(str(d.text()));
        ASSERT_TRUE(ch.ack(d.delivery_tag, true));
    }
    EXPECT_EQ(rest, (std::set<std::string>{"job 3", "job 4"}));
    ASSERT_TRUE(in.cancel());
    EXPECT_FALSE(in.receive());
    // an unknown delivery tag: the broker closes the channel (406), the connection goes on
    auto bad = open(c);
    ASSERT_TRUE(bad.ack(999));
    auto after = bad.declare_queue("jobs");
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), amqp::errc::precondition_failed);
    EXPECT_TRUE(open(c).declare_queue("jobs"));
}

TEST(AmqpClient, Exchanges) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    for (auto q : {"a", "b", "c"}) {
        ch.declare_queue(q).value();
    }
    ASSERT_TRUE(ch.declare_exchange("logs", {.type = "fanout"}));
    ASSERT_TRUE(ch.bind_queue("a", "logs", ""));
    ASSERT_TRUE(ch.bind_queue("b", "logs", ""));
    ASSERT_TRUE(ch.publish("logs", "", "to all"));
    ASSERT_TRUE(ch.declare_exchange("events", {.type = "topic"}));
    ASSERT_TRUE(ch.bind_queue("a", "events", "order.*"));
    ASSERT_TRUE(ch.bind_queue("c", "events", "#.error"));
    ASSERT_TRUE(ch.publish("events", "order.created", "o1"));
    ASSERT_TRUE(ch.publish("events", "payment.card.error", "e1"));
    ASSERT_TRUE(ch.publish("events", "order.created.late", "none"));
    ASSERT_TRUE(ch.declare_exchange("match", {.type = "headers"}));
    ASSERT_TRUE(ch.bind_queue("b", "match", "", {{"x-match", amqp::field("all")}, {"format", amqp::field("pdf")}, {"type", amqp::field("report")}}));
    amqp::properties pdf;
    pdf.headers = {{"format", amqp::field("pdf")}, {"type", amqp::field("report")}};
    ASSERT_TRUE(ch.publish("match", "", "report.pdf", pdf));
    pdf.headers = {{"format", amqp::field("pdf")}};
    ASSERT_TRUE(ch.publish("match", "", "only-format", pdf));
    auto drain = [&](const char* q) {
        std::vector<std::string> out;
        while (auto d = ch.get(q, true).value()) {
            out.push_back(str(d->text()));
        }
        return out;
    };
    EXPECT_EQ(drain("a"), (std::vector<std::string>{"to all", "o1"}));
    EXPECT_EQ(drain("b"), (std::vector<std::string>{"to all", "report.pdf"}));
    EXPECT_EQ(drain("c"), (std::vector<std::string>{"e1"}));
    ASSERT_TRUE(ch.unbind_queue("a", "logs", ""));
    ASSERT_TRUE(ch.publish("logs", "", "after unbind"));
    EXPECT_TRUE(drain("a").empty());
    // redeclared with another type: 406, the channel closed
    auto wrong = ch.declare_exchange("logs", {.type = "direct"});
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), amqp::errc::precondition_failed);
    EXPECT_FALSE(ch.declare_queue("a"));   // the channel is gone
    auto ch2 = open(c);
    auto missing = ch2.declare_exchange("nowhere", {.passive = true});
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), amqp::errc::not_found);
    EXPECT_NE(str(missing.error().path()).find("nowhere"), std::string::npos);
    auto ch3 = open(c);
    ASSERT_TRUE(ch3.delete_exchange("logs"));
    // publication to an exchange that is not there: the channel closes
    ASSERT_TRUE(ch3.publish("logs", "", "x"));
    EXPECT_EQ(ch3.declare_queue("a").error().code(), amqp::errc::not_found);
}

TEST(AmqpClient, ReturnsAndConfirms) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    ch.declare_queue("q").value();
    ASSERT_TRUE(ch.confirm());
    ASSERT_TRUE(ch.publish("", "q", "confirmed"));
    ASSERT_TRUE(ch.publish("", "nowhere", "lost", {}, {.mandatory = true}));   // acked, and given back
    auto r = ch.receive_returned().value();
    EXPECT_EQ(r.reply_code, 312);
    EXPECT_EQ(str(r.reply_text), "NO_ROUTE");
    EXPECT_EQ(str(r.routing_key), "nowhere");
    EXPECT_EQ(str(r.text()), "lost");
    EXPECT_FALSE(ch.try_receive_returned());
    b.nack_publications = true;
    auto nacked = ch.publish("", "q", "refused");
    ASSERT_FALSE(nacked);
    EXPECT_EQ(nacked.error().code(), amqp::errc::nacked);
    b.nack_publications = false;
    // many at once from several tasks over one channel: each its own ack
    vector<async::task<bool>> all;
    for (int i = 0; i < 100; ++i) {
        all.push_back(async::spawn([](amqp::channel ch, int i) -> async::task<bool> {
            co_return bool(co_await ch.async_publish("", "q", sgcl::string(std::to_string(i))));
        }(ch, i)));
    }
    for (auto& t : all) {
        EXPECT_TRUE(t.wait());
    }
    EXPECT_EQ(b.queue_depth("q"), 102u);
}

TEST(AmqpClient, ManyChannelsAndConsumers) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto setup = open(c);
    setup.declare_queue("work").value();
    constexpr int Consumers = 4, Messages = 2000;
    vector<async::task<int>> workers;
    std::atomic<int> got{0};
    for (int i = 0; i < Consumers; ++i) {
        auto ch = open(c);
        ch.qos(10).value();
        auto in = ch.consume("work").value();
        workers.push_back(async::spawn([](amqp::channel ch, amqp::consumer in, std::atomic<int>* got) -> async::task<int> {
            int n = 0;
            for (;;) {
                auto d = co_await in.async_receive();
                if (!d) {
                    co_return n;
                }
                ++n;
                (void)co_await ch.async_ack(d->delivery_tag);
                if (++*got == Messages) {
                    co_return n;
                }
            }
        }(ch, in, &got)));
    }
    vector<async::task<bool>> publishers;
    for (int p = 0; p < 4; ++p) {
        publishers.push_back(async::spawn([](amqp::channel ch) -> async::task<bool> {
            for (int i = 0; i < Messages / 4; ++i) {
                if (!co_await ch.async_publish("", "work", sgcl::string("m"))) {
                    co_return false;
                }
            }
            co_return true;
        }(open(c))));
    }
    for (auto& p : publishers) {
        EXPECT_TRUE(p.wait());
    }
    EXPECT_TRUE(test_wait::eventually([&] { return got.load() >= Messages; }));
    EXPECT_EQ(got.load(), Messages);
    EXPECT_TRUE(c.close());   // ends the consumers waiting
    int total = 0;
    for (auto& w : workers) {
        total += w.wait();
    }
    EXPECT_GE(total, Messages);
}

TEST(AmqpClient, BrokerEvents) {
    Broker b;
    b.block_on_open = true;
    auto c = amqp::client::connect(b.url()).value();
    EXPECT_TRUE(test_wait::eventually([&] { return c.blocked(); }));
    // a queue deleted under its consumer: RabbitMQ's cancel notification
    auto ch = open(c);
    ch.declare_queue("gone").value();
    auto in = ch.consume("gone").value();
    open(c).delete_queue("gone").value();
    auto r = in.receive();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), amqp::errc::not_found);
    // the broker closes the connection: every channel's next call has its reason
    b.close_all(320, "CONNECTION_FORCED - broker forced connection closure with reason 'shutdown'");
    for (int i = 0; i < 100 && ch.declare_queue("x"); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto e = ch.declare_queue("x");
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), amqp::errc::connection_forced);
}

TEST(AmqpClient, Heartbeats) {
    Broker b;
    b.heartbeat = 1;
    amqp::client::options o;
    o.heartbeat = std::chrono::seconds(1);
    // a method's wait past the hang net below: a connection that missed the
    // silence would end this test by that wait, with ETIMEDOUT
    o.timeout = std::chrono::seconds(60);
    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = open(c);
    std::this_thread::sleep_for(std::chrono::milliseconds(2600));   // idle past two intervals: the heartbeats keep it
    EXPECT_TRUE(ch.declare_queue("alive"));
    b.silent = true;   // a peer that stops: two intervals without a frame end the connection
    auto start = sgcl::clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(2600));
    auto r = ch.declare_queue("dead");
    ASSERT_FALSE(r);
    // ended by the missed heartbeats (the read deadline of two intervals),
    // not by the method's own timeout: the reason tells them apart
    EXPECT_EQ(r.error().code(), amqp::errc::connection_forced);
    EXPECT_EQ(str(r.error().path()), "missed heartbeats");
    // a net (RULES, tests under load), not a measure
    EXPECT_LT(sgcl::clock::now() - start, std::chrono::seconds(30));
}

// A reply that comes after its method's timeout (net-msg 11): the broker
// holds a queue.declare-ok past the client's timeout (and the channel's
// close-ok behind it). The method fails with ETIMEDOUT, its channel ends,
// and the late reply ends nothing else: another channel publishes and gets
// afterwards, and the timed-out channel's id is free again once its
// close-ok came. On the code before the fix the late declare-ok ended the
// connection ("a reply nobody asked for"). The held answers go when the
// test lets them go, after the timeout, never by a time of their own; the
// other channel's get then answers behind them on the same connection, so
// they were read before it returned
TEST(AmqpClient, ALateReplyEndsOnlyItsChannel) {
    Broker b;
    amqp::client::options o;
    // every method of the test waits this long: the answered ones never
    // reach it on a loaded machine, the held one always does
    o.timeout = std::chrono::seconds(2);
    o.channel_max = 2;   // two ids: the timed-out one must come back for the third open
    auto c = amqp::client::connect(b.url(), o).value();
    auto slow = open(c);
    auto other = open(c);
    ASSERT_TRUE(other.declare_queue("work"));
    b.hold_declare = true;
    auto r = slow.declare_queue("late");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::timed_out);
    EXPECT_FALSE(slow.publish("", "work", "x"));   // the channel ended
    b.let_go_held();   // the held declare-ok and close-ok come now, late
    ASSERT_TRUE(test_wait::eventually([&] { return b.held_released.load() == 1; }));
    ASSERT_TRUE(other.publish("", "work", "after"));
    auto d = other.get("work", true);
    ASSERT_TRUE(d) << str(d.error().message());
    ASSERT_TRUE(*d);
    EXPECT_EQ(str((*d)->text()), "after");
    auto third = c.open_channel();   // the timed-out channel's id, freed at its close-ok
    ASSERT_TRUE(third) << str(third.error().message());
    EXPECT_TRUE(third->declare_queue("again"));
    EXPECT_TRUE(c.close());
}

// A method's timeout is one deadline the connection's watch looks after
// (DESIGN 1048), in place of a timer of its own: under the test's clock, a
// get whose answer the broker holds still waits a millisecond before its
// deadline, and fails with ETIMEDOUT at it; the watch had gone idle before
// (every earlier method answered, past each deadline it had seen), so the
// get rang it. The channel then answers its end to every call, two in a
// row; the late answer the test lets go ends nothing else: the other
// channel gets twice in a row. Each advance returns once the tasks it woke
// reached their next waits (manual_clock): no wait on the wall's time
TEST(AmqpClient, AMethodTimesOutAtItsDeadlineNeverBefore) {
    Broker b;
    async::manual_clock clock;   // declared after the broker: the steady clock again before the broker ends
    amqp::client::options o;
    o.timeout = std::chrono::seconds(30);
    o.heartbeat = duration();
    auto c = amqp::client::connect(b.url(), o).value();
    auto slow = open(c);
    auto other = open(c);
    ASSERT_TRUE(other.declare_queue("work"));
    ASSERT_TRUE(other.publish("", "work", "held"));
    clock.install();
    clock.advance(o.timeout + std::chrono::seconds(1));   // the watch past every deadline it saw: idle
    b.hold_get = true;
    auto waiting = async::spawn(slow.async_get("work"));
    ASSERT_TRUE(test_wait::eventually([&] { return b.gets.load() == 1; }));
    clock.advance(o.timeout - std::chrono::milliseconds(1));   // waits for the get's task to wait first: its deadline stored
    EXPECT_FALSE(waiting.done());
    clock.advance(std::chrono::milliseconds(1));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.done(); }));
    auto r = waiting.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::timed_out);
    // the channel's end, to every later call
    auto again = slow.get("work");
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), std::errc::timed_out);
    auto declare = slow.declare_queue("x");
    ASSERT_FALSE(declare);
    EXPECT_EQ(declare.error().code(), std::errc::timed_out);
    // the steady clock again before the broker's connections end: their
    // last wait (Broker::serve) is a sleep, which the test's clock would hold
    clock.uninstall();
    b.let_go_held();   // the held get-ok and the channel's close-ok come now, late
    ASSERT_TRUE(test_wait::eventually([&] { return b.held_released.load() == 1; }));
    ASSERT_TRUE(other.declare_queue("after"));
    ASSERT_TRUE(other.publish("", "after", "1"));
    ASSERT_TRUE(other.publish("", "after", "2"));
    for (const char* want : {"1", "2"}) {
        auto d = other.get("after", true);
        ASSERT_TRUE(d) << str(d.error().message());
        ASSERT_TRUE(*d);
        EXPECT_EQ(str((*d)->text()), want);
    }
    EXPECT_TRUE(c.close());
}

// Two methods waiting at once on two channels, the second sent 10 s after
// the first (test's clock): the watch sleeps until the earlier deadline,
// ends that method alone, then sleeps until the later one
TEST(AmqpClient, TwoDeadlinesComeDueInTheirOrder) {
    Broker b;
    async::manual_clock clock;
    amqp::client::options o;
    o.timeout = std::chrono::seconds(30);
    o.heartbeat = duration();
    auto c = amqp::client::connect(b.url(), o).value();
    auto first = open(c);
    auto second = open(c);
    auto third = open(c);
    ASSERT_TRUE(third.declare_queue("q"));
    clock.install();
    b.hold_get = true;
    auto a = async::spawn(first.async_get("q"));
    ASSERT_TRUE(test_wait::eventually([&] { return b.gets.load() == 1; }));
    clock.advance(std::chrono::seconds(10));
    b.hold_declare = true;
    int declares = b.declares.load();
    auto d = async::spawn(second.async_declare_queue(sgcl::string("q2")));
    ASSERT_TRUE(test_wait::eventually([&] { return b.declares.load() == declares + 1; }));
    clock.advance(std::chrono::seconds(20));   // the first's deadline
    ASSERT_TRUE(test_wait::eventually([&] { return a.done(); }));
    EXPECT_FALSE(d.done());
    auto ra = a.wait();
    ASSERT_FALSE(ra);
    EXPECT_EQ(ra.error().code(), std::errc::timed_out);
    clock.advance(std::chrono::seconds(10) - std::chrono::milliseconds(1));
    EXPECT_FALSE(d.done());
    clock.advance(std::chrono::milliseconds(1));   // the second's
    ASSERT_TRUE(test_wait::eventually([&] { return d.done(); }));
    auto rd = d.wait();
    ASSERT_FALSE(rd);
    EXPECT_EQ(rd.error().code(), std::errc::timed_out);
    clock.uninstall();   // the steady clock again before the broker's connections end (Broker::serve sleeps)
    EXPECT_TRUE(third.declare_queue("still"));   // the connection and its third channel go on
    EXPECT_TRUE(c.close());
}

// A confirmed publication's timeout is one deadline the connection's watch
// looks after, as a method's (DESIGN 1427), in place of a timer of its own:
// under the test's clock, a publication whose ack the broker holds still
// waits a millisecond before its deadline and fails with ETIMEDOUT at it.
// Unlike a method's, the channel goes on: the late ack, let go of after,
// settles nothing, and the next publication is confirmed by its own ack
TEST(AmqpClient, AConfirmTimesOutAtItsDeadlineNeverBefore) {
    Broker b;
    async::manual_clock clock;   // declared after the broker: the steady clock again before the broker ends
    amqp::client::options o;
    o.timeout = std::chrono::seconds(30);
    o.heartbeat = duration();
    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    ASSERT_TRUE(ch.confirm());
    ASSERT_TRUE(ch.publish("", "q", "first"));
    clock.install();
    clock.advance(o.timeout + std::chrono::seconds(1));   // the watch past every deadline it saw: idle
    b.hold_confirm = true;
    const long before = b.published.load();
    auto waiting = async::spawn(ch.async_publish("", "q", sgcl::string("held")));
    ASSERT_TRUE(test_wait::eventually([&] { return b.published.load() == before + 1; }));
    clock.advance(o.timeout - std::chrono::milliseconds(1));   // waits for the publication's task to wait first: its deadline stored
    EXPECT_FALSE(waiting.done());
    clock.advance(std::chrono::milliseconds(1));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.done(); }));
    auto r = waiting.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::timed_out);
    clock.uninstall();   // the steady clock again before the broker's connections end (Broker::serve sleeps)
    b.let_go_held();     // the held ack comes now, late: it settles nothing
    ASSERT_TRUE(test_wait::eventually([&] { return b.held_released.load() == 1; }));
    auto after = ch.publish("", "q", "after");
    ASSERT_TRUE(after) << str(after.error().message());
    EXPECT_EQ(b.queue_depth("q"), 3u);   // the channel went on: the held publication too was routed
    EXPECT_TRUE(c.close());
}

// Two confirmed publications of one channel waiting at once, the second
// 10 s after the first (test's clock; the first's ack held, the second's
// behind it): the watch sleeps until the first's deadline, ends that
// publication alone, then sleeps until the second's
TEST(AmqpClient, TwoConfirmsComeDueInTheirOrder) {
    Broker b;
    async::manual_clock clock;
    amqp::client::options o;
    o.timeout = std::chrono::seconds(30);
    o.heartbeat = duration();
    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    ASSERT_TRUE(ch.confirm());
    clock.install();
    b.hold_confirm = true;
    const long before = b.published.load();
    auto first = async::spawn(ch.async_publish("", "q", sgcl::string("1")));
    ASSERT_TRUE(test_wait::eventually([&] { return b.published.load() == before + 1; }));
    clock.advance(std::chrono::seconds(10));
    auto second = async::spawn(ch.async_publish("", "q", sgcl::string("2")));
    ASSERT_TRUE(test_wait::eventually([&] { return b.published.load() == before + 2; }));
    clock.advance(std::chrono::seconds(20));   // the first's deadline
    ASSERT_TRUE(test_wait::eventually([&] { return first.done(); }));
    EXPECT_FALSE(second.done());
    auto r1 = first.wait();
    ASSERT_FALSE(r1);
    EXPECT_EQ(r1.error().code(), std::errc::timed_out);
    clock.advance(std::chrono::seconds(10) - std::chrono::milliseconds(1));
    EXPECT_FALSE(second.done());
    clock.advance(std::chrono::milliseconds(1));   // the second's
    ASSERT_TRUE(test_wait::eventually([&] { return second.done(); }));
    auto r2 = second.wait();
    ASSERT_FALSE(r2);
    EXPECT_EQ(r2.error().code(), std::errc::timed_out);
    clock.uninstall();
    b.let_go_held();
    ASSERT_TRUE(test_wait::eventually([&] { return b.held_released.load() == 1; }));
    EXPECT_TRUE(ch.publish("", "q", "3"));
    EXPECT_TRUE(c.close());
}

// With options::timeout 0 a confirmed publication waits for its ack alone:
// through a day of the test's clock, then confirmed once the ack is let go
TEST(AmqpClient, WithoutATimeoutAConfirmWaitsForItsAckAlone) {
    Broker b;
    async::manual_clock clock;
    amqp::client::options o;
    o.timeout = duration();
    o.heartbeat = duration();
    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    ASSERT_TRUE(ch.confirm());
    clock.install();
    b.hold_confirm = true;
    const long before = b.published.load();
    auto waiting = async::spawn(ch.async_publish("", "q", sgcl::string("held")));
    ASSERT_TRUE(test_wait::eventually([&] { return b.published.load() == before + 1; }));
    clock.advance(std::chrono::hours(24));
    EXPECT_FALSE(waiting.done());
    clock.uninstall();
    b.let_go_held();
    auto r = waiting.wait();
    EXPECT_TRUE(r) << str(r.error().message());
    EXPECT_TRUE(c.close());
}

namespace {
    // What a channel still waits for of its confirms, read under its lock
    struct Unconfirmed {
        size_t waiting = 0;
        uint64_t low = 0;
        uint64_t next = 0;
    };

    Unconfirmed unconfirmed_of(const amqp::channel& ch) {
        const auto& s = sgcl::detail::HandleWord::word(ch);
        std::lock_guard g(s->lock);
        return Unconfirmed{s->unconfirmed.size(), s->unconfirmed_low, s->next_seq};
    }
}

// DESIGN 1122, 1427: confirmed publications from 64 tasks at once, more
// than the machine's cores, over 8 channels of one connection and over 8
// connections, the watch of their deadlines running (a timeout of 60 s, a
// net no publication reaches): every one confirmed, the broker has them
// all, and no channel waits for anything after (each one's lowest waiting
// number at its next)
TEST(AmqpClient, ManyTasksPublishWithConfirmsAtOnce) {
    constexpr int Tasks = 64, Lanes = 8, Each = 100;
    for (bool connections : {false, true}) {
        Broker b;
        amqp::client::options o;
        o.timeout = std::chrono::seconds(60);
        o.heartbeat = duration();
        vector<amqp::client> clients;
        vector<amqp::channel> lanes;
        clients.push_back(amqp::client::connect(b.url(), o).value());
        for (int k = 0; k < Lanes; ++k) {
            if (connections && k > 0) {
                clients.push_back(amqp::client::connect(b.url(), o).value());
            }
            auto lane = open(clients.back());
            ASSERT_TRUE(lane.confirm());
            lanes.push_back(lane);
        }
        ASSERT_TRUE(lanes[0].declare_queue("q"));
        const long before = b.published.load();
        vector<async::task<int>> all;
        for (int k = 0; k < Tasks; ++k) {
            all.push_back(async::spawn([](amqp::channel lane, int k) -> async::task<int> {
                int good = 0;
                for (int i = 0; i < Each; ++i) {
                    auto r = co_await lane.async_publish(sgcl::string(), sgcl::string("q"), sgcl::string(std::to_string(k * Each + i)));
                    good += r ? 1 : 0;
                }
                co_return good;
            }(lanes[size_t(k % Lanes)], k)));
        }
        int good = 0;
        for (auto& t : all) {
            good += t.wait();
        }
        EXPECT_EQ(good, Tasks * Each) << connections;
        EXPECT_EQ(b.published.load() - before, long(Tasks * Each)) << connections;
        for (auto& lane : lanes) {
            auto u = unconfirmed_of(lane);
            EXPECT_EQ(u.waiting, 0u) << connections;
            EXPECT_EQ(u.low, u.next) << connections;
        }
        for (auto& cl : clients) {
            EXPECT_TRUE(cl.close());
        }
    }
}

// A get waiting for its answer when the program closes the connection: it
// ends with the connection's end (io::errc::closed), never waits for its
// timeout; the get after it fails at once
TEST(AmqpClient, CloseWhileAGetWaits) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    b.hold_get = true;
    auto waiting = async::spawn(ch.async_get("q"));
    ASSERT_TRUE(test_wait::eventually([&] { return b.gets.load() == 1; }));
    EXPECT_TRUE(c.close());
    auto r = waiting.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::closed);
    auto after = ch.get("q");
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), io::errc::closed);
}

// A get waiting for its answer when the connection drops (the broker's
// socket closed, no connection.close): it ends with the end of the stream,
// never waits for its timeout
TEST(AmqpClient, ADroppedConnectionEndsAWaitingGet) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    b.hold_get = true;
    auto waiting = async::spawn(ch.async_get("q"));
    ASSERT_TRUE(test_wait::eventually([&] { return b.gets.load() == 1; }));
    b.drop_all();
    auto r = waiting.wait();
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().code(), std::errc::timed_out);
    auto after = ch.get("q");
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), r.error().code());
}

// A get on a channel the program closed fails at once with io::errc::closed,
// both forms; the connection goes on
TEST(AmqpClient, GetOnAClosedChannel) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    ASSERT_TRUE(ch.close());
    auto r = ch.get("q");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::closed);
    auto t = async::spawn(ch.async_get(sgcl::string("q"))).wait();
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), io::errc::closed);
    EXPECT_TRUE(open(c).declare_queue("q"));
    EXPECT_TRUE(c.close());
}

// A get's body at both ends: 0 bytes (a content header and no body frame,
// 0-9-1 §4.2.6) and 1 MiB (eight body frames of the broker's frame_max,
// 131072 - 8 bytes each, and a ninth of the rest), byte for byte
TEST(AmqpClient, GetsBodiesOfZeroBytesAndOfOneMebibyte) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    std::string big(size_t(1) << 20, '\0');
    for (size_t i = 0; i < big.size(); ++i) {
        big[i] = char((i * 31 + i / 251) & 0xFF);
    }
    ASSERT_TRUE(ch.publish("", "q", ""));
    ASSERT_TRUE(ch.publish("", "q", sgcl::string(big)));
    auto empty = ch.get("q", true);
    ASSERT_TRUE(empty) << str(empty.error().message());
    ASSERT_TRUE(*empty);
    EXPECT_EQ((*empty)->body.size(), 0u);
    auto whole = ch.get("q", true);
    ASSERT_TRUE(whole) << str(whole.error().message());
    ASSERT_TRUE(*whole);
    EXPECT_EQ(str((*whole)->text()), big);
    EXPECT_EQ((*whole)->message_count, 0u);
    EXPECT_TRUE(c.close());
}

namespace {
    // A broker scripted by the test's thread over a socket pair whose buffers
    // are 4 KB (RULES §7 "Network writes", here the reading side): what the
    // test writes reaches the client a few kilobytes at a time, cut anywhere,
    // a frame's head, its payload and its end octet in different reads
    struct ScriptedBroker {
        net::connection client_end;
        int peer = -1;    // the broker's end: a blocking socket of the test's, its waits on the kernel's clock (the test's clock moves the library's)
        std::string in;   // read by the peer, not yet taken as frames

        ScriptedBroker() {
            int p[2];
            EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
            for (int fd : p) {
                int bytes = 4096;
                ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
                ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
            }
            net::detail::prepare_socket(p[0]);
            client_end = net::detail::ConnectionAccess::make(
                tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(p[0], false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
            peer = p[1];
            int one = 1;
            ::setsockopt(peer, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
            // a net (RULES, tests under load), not a measure: a read or a write of the peer that waits this long fails
            const auto net = std::chrono::duration_cast<std::chrono::seconds>(test_wait::hang_net());
            timeval tv{static_cast<decltype(tv.tv_sec)>(net.count()), 0};
            ::setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            ::setsockopt(peer, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        }

        ~ScriptedBroker() {
            close_peer();
        }

        void close_peer() {
            if (peer >= 0) {
                ::close(peer);
                peer = -1;
            }
        }

        bool fill(size_t n) {
            while (in.size() < n) {
                char b[4096];
                ssize_t r = ::recv(peer, b, sizeof(b), 0);
                if (r < 0 && errno == EINTR) {
                    continue;
                }
                if (r <= 0) {
                    return false;
                }
                in.append(b, size_t(r));
            }
            return true;
        }

        // The next frame's class and method (0 for a frame that is no method)
        uint32_t next_method(uint16_t* channel = nullptr) {
            if (!fill(7)) {
                return 0;
            }
            const size_t size = size_t(uint8_t(in[3])) << 24 | size_t(uint8_t(in[4])) << 16 | size_t(uint8_t(in[5])) << 8 | uint8_t(in[6]);
            if (!fill(7 + size + 1)) {
                return 0;
            }
            if (channel) {
                *channel = uint16_t(uint8_t(in[1]) << 8 | uint8_t(in[2]));
            }
            uint32_t m = in[0] == ad::FrameMethod && size >= 4 ? uint32_t(uint8_t(in[7])) << 24 | uint32_t(uint8_t(in[8])) << 16 | uint32_t(uint8_t(in[9])) << 8 | uint8_t(in[10]) : 0;
            in.erase(0, 7 + size + 1);
            return m;
        }

        // Frames read until the method m (on any channel): its channel
        bool expect(uint32_t m, uint16_t* channel = nullptr) {
            for (;;) {
                uint32_t got = next_method(channel);
                if (got == m) {
                    return true;
                }
                if (in.empty() && got == 0 && !fill(1)) {
                    return false;
                }
            }
        }

        // Frames read until n bytes of body frames came: a publication's whole body
        bool drain_body(size_t n) {
            size_t got = 0;
            while (got < n) {
                if (!fill(7)) {
                    return false;
                }
                const size_t size = size_t(uint8_t(in[3])) << 24 | size_t(uint8_t(in[4])) << 16 | size_t(uint8_t(in[5])) << 8 | uint8_t(in[6]);
                if (!fill(7 + size + 1)) {
                    return false;
                }
                if (in[0] == ad::FrameBody) {
                    got += size;
                }
                in.erase(0, 7 + size + 1);
            }
            return got == n;
        }

        // The bytes written in pieces of `piece` (each one send of the
        // pieces left, the rest of a short one sent next)
        bool send(const std::string& bytes, size_t piece = 4093) {
            size_t at = 0;
            while (at < bytes.size()) {
                ssize_t r = ::send(peer, bytes.data() + at, std::min(piece, bytes.size() - at), 0);
                if (r < 0 && errno == EINTR) {
                    continue;
                }
                if (r <= 0) {
                    return false;
                }
                at += size_t(r);
            }
            return true;
        }

        static std::string method(uint16_t channel, uint32_t m, const std::function<void(ad::AmqpWriter&)>& args = {}) {
            std::string out;
            size_t at = ad::amqp_method_begin(out, channel, m);
            ad::AmqpWriter w(out);
            if (args) {
                args(w);
            }
            w.finish();
            ad::amqp_frame_end(out, at);
            return out;
        }

        // get-ok of a message of `body` on the channel, its content in frames
        // of frame_max 131072
        static std::string get_ok(uint16_t channel, uint64_t tag, std::string_view body) {
            std::string out = method(channel, ad::m::basic_get_ok, [&](ad::AmqpWriter& w) {
                w.u64(tag);
                w.bit(false);
                w.shortstr("");
                w.shortstr("q");
                w.u32(0);
            });
            EXPECT_EQ(ad::amqp_content(out, channel, amqp::properties{}, body, 131072), ad::AmqpContent::ok);
            return out;
        }

        // The client connected over the pair (frame_max 131072, no heartbeat)
        // with channel 1 open
        std::pair<amqp::client, amqp::channel> connect(const amqp::client::options& o) {
            auto connecting = async::spawn(amqp::client::async_connect(client_end, sgcl::string("amqp://127.0.0.1/"), o));
            EXPECT_TRUE(fill(8));
            in.erase(0, 8);
            EXPECT_TRUE(send(method(0, ad::m::connection_start, [](ad::AmqpWriter& w) {
                w.u8(0);
                w.u8(9);
                w.table({});
                w.longstr("PLAIN");
                w.longstr("en_US");
            })));
            EXPECT_TRUE(expect(ad::m::connection_start_ok));
            EXPECT_TRUE(send(method(0, ad::m::connection_tune, [](ad::AmqpWriter& w) {
                w.u16(2047);
                w.u32(131072);
                w.u16(0);
            })));
            EXPECT_TRUE(expect(ad::m::connection_open));
            EXPECT_TRUE(send(method(0, ad::m::connection_open_ok, [](ad::AmqpWriter& w) { w.shortstr(""); })));
            auto c = connecting.wait().value();
            auto opening = async::spawn(c.async_open_channel());
            uint16_t id = 0;
            EXPECT_TRUE(expect(ad::m::channel_open, &id));
            EXPECT_TRUE(send(method(id, ad::m::channel_open_ok, [](ad::AmqpWriter& w) { w.longstr(""); })));
            return {c, opening.wait().value()};
        }

        // The client's close answered
        void close(const amqp::client& c) {
            auto closing = async::spawn(c.async_close());
            if (expect(ad::m::connection_close)) {
                (void)send(method(0, ad::m::connection_close_ok));
            }
            (void)closing.wait();
            close_peer();
        }
    };

    std::string patterned(size_t n) {
        std::string b(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            b[i] = char((i * 31 + i / 251) & 0xFF);
        }
        return b;
    }
}

// A get's body read straight into its message as it arrives (DESIGN 1048):
// over 4 KB socket buffers, the broker's answer written in pieces of 4093
// bytes, a body of 1 MiB (eight frames of 131064 bytes and a ninth of the
// rest), one of exactly one full frame, one of a frame and a byte, and one
// of 0 bytes, each the bytes sent; the gets in a row on one channel
TEST(AmqpClient, ABodyArrivingInPiecesIsReadIntoItsMessage) {
    ScriptedBroker b;
    amqp::client::options o;
    o.heartbeat = duration();
    auto [c, ch] = b.connect(o);
    uint64_t tag = 0;
    for (size_t n : {size_t(1) << 20, size_t(131064), size_t(131065), size_t(0)}) {
        SCOPED_TRACE(n);
        const std::string body = patterned(n);
        auto getting = async::spawn(ch.async_get(sgcl::string("q")));
        ASSERT_TRUE(b.expect(ad::m::basic_get));
        ASSERT_TRUE(b.send(ScriptedBroker::get_ok(ch.id(), ++tag, body)));
        auto d = getting.wait();
        ASSERT_TRUE(d) << str(d.error().message());
        ASSERT_TRUE(*d);
        EXPECT_EQ((*d)->delivery_tag, tag);
        EXPECT_TRUE((*d)->text().as_string_view() == body);
    }
    b.close(c);
}

// A channel whose get times out while its body is arriving (the test's
// clock): the get fails with ETIMEDOUT, the client closes the channel, and
// the body's rest, read straight into the message, is dropped at its end
// octet; the connection goes on: a channel opened after it gets
TEST(AmqpClient, AGetTimingOutInsideItsBodyDropsTheRest) {
    ScriptedBroker b;
    async::manual_clock clock;
    amqp::client::options o;
    o.heartbeat = duration();
    o.timeout = std::chrono::seconds(30);
    auto [c, ch] = b.connect(o);
    clock.install();
    const std::string body = patterned(300000);
    const std::string answer = ScriptedBroker::get_ok(ch.id(), 1, body);
    const size_t cut = answer.size() / 2;   // inside the second body frame
    auto getting = async::spawn(ch.async_get(sgcl::string("q")));
    ASSERT_TRUE(b.expect(ad::m::basic_get));
    ASSERT_TRUE(b.send(answer.substr(0, cut)));
    clock.advance(o.timeout);   // the get's deadline (its task waited before the time moved)
    auto r = getting.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::timed_out);
    clock.uninstall();
    uint16_t closed = 0;
    ASSERT_TRUE(b.expect(ad::m::channel_close, &closed));
    EXPECT_EQ(closed, ch.id());
    ASSERT_TRUE(b.send(answer.substr(cut)));   // the body's rest, late
    ASSERT_TRUE(b.send(ScriptedBroker::method(closed, ad::m::channel_close_ok)));
    auto opening = async::spawn(c.async_open_channel());
    uint16_t id = 0;
    ASSERT_TRUE(b.expect(ad::m::channel_open, &id));
    ASSERT_TRUE(b.send(ScriptedBroker::method(id, ad::m::channel_open_ok, [](ad::AmqpWriter& w) { w.longstr(""); })));
    auto other = opening.wait();
    ASSERT_TRUE(other) << str(other.error().message());
    auto getting2 = async::spawn(other->async_get(sgcl::string("q")));
    ASSERT_TRUE(b.expect(ad::m::basic_get));
    ASSERT_TRUE(b.send(ScriptedBroker::get_ok(id, 2, "after")));
    auto d = getting2.wait();
    ASSERT_TRUE(d) << str(d.error().message());
    ASSERT_TRUE(*d);
    EXPECT_EQ(str((*d)->text()), "after");
    b.close(c);
}

// A body frame read straight into its message whose end octet is not 0xCE
// (0-9-1 §4.2.3): frame_error, the connection ends, as for a frame gathered
// whole
TEST(AmqpClient, ADirectBodyWithoutItsEndOctetEndsTheConnection) {
    ScriptedBroker b;
    amqp::client::options o;
    o.heartbeat = duration();
    auto [c, ch] = b.connect(o);
    std::string answer = ScriptedBroker::get_ok(ch.id(), 1, patterned(100000));
    answer.back() = '\x00';   // the body frame's end octet
    auto getting = async::spawn(ch.async_get(sgcl::string("q")));
    ASSERT_TRUE(b.expect(ad::m::basic_get));
    ASSERT_TRUE(b.send(answer));
    auto r = getting.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), amqp::errc::frame_error);
    auto after = ch.get("q");
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), amqp::errc::frame_error);
    b.close_peer();
}

// A write deadline is given to a write that waits, and to it alone (DESIGN
// 1048: moved on every write, it woke the reader once a method). Under the
// test's clock and 4 KB socket buffers: a publication of 300 000 bytes the
// broker does not read waits 29 s and goes on once the broker reads it; 31 s
// later a small publication goes at once (a deadline left behind by the
// first would have passed); a second large one the broker does not read
// ends the connection at its deadline, ETIMEDOUT, the error of every call
// after it
TEST(AmqpClient, AWriteThatWaitsHasTheTimeoutAlone) {
    ScriptedBroker b;
    async::manual_clock clock;
    amqp::client::options o;
    o.heartbeat = duration();
    o.timeout = std::chrono::seconds(30);
    auto [c, ch] = b.connect(o);
    clock.install();
    const std::string big = patterned(300000);
    ASSERT_TRUE(ch.publish("", "q", sgcl::string(big)));   // queued: the flusher writes it, and waits
    clock.advance(std::chrono::seconds(29));
    ASSERT_TRUE(b.expect(ad::m::basic_publish));
    ASSERT_TRUE(b.drain_body(big.size()));   // the broker reads it now: the write ends
    clock.advance(std::chrono::seconds(31));
    ASSERT_TRUE(ch.publish("", "q", "small"));
    ASSERT_TRUE(b.expect(ad::m::basic_publish));
    ASSERT_TRUE(b.drain_body(5));   // written: no deadline of the first write's on it
    ASSERT_TRUE(ch.publish("", "q", sgcl::string(big)));
    ASSERT_TRUE(b.expect(ad::m::basic_publish));   // its first bytes taken, then nothing more read
    clock.advance(std::chrono::seconds(30));
    ASSERT_TRUE(test_wait::eventually([&] { return !ch.publish("", "q", "x"); }));
    auto r = ch.declare_queue("q");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::timed_out);
    clock.uninstall();
    b.close_peer();
}

// frame_max counts the frame's 7 bytes of head and its end octet (0-9-1
// §4.2.3, net-msg 21): a frame of frame_max bytes is taken, one byte more
// ends the connection with frame_error. The code before the fix compared
// the payload alone and took the larger one.
TEST(AmqpClient, FrameMaxCountsTheWholeFrame) {
    Broker b;
    b.frame_max = 4096;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    auto frame = [](uint32_t payload) {
        std::string f(7, '\0');
        f[0] = char(ad::FrameHeartbeat);
        f[3] = char(payload >> 24);
        f[4] = char(payload >> 16);
        f[5] = char(payload >> 8);
        f[6] = char(payload);
        f.append(payload, '\0');
        f += char(ad::FrameEnd);
        return f;
    };
    b.send_raw(frame(4096 - 8));   // exactly frame_max
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    ASSERT_TRUE(ch.declare_queue("still"));
    b.send_raw(frame(4096 - 7));   // one byte past it
    for (int i = 0; i < 100 && ch.declare_queue("gone"); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto r = ch.declare_queue("gone");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), amqp::errc::frame_error);
}

// A name, a key, a table's field name or a property past the 255 bytes of
// a shortstr (net-msg 22): refused with syntax_error before anything is
// sent, never cut to 255 bytes and sent; the connection goes on. 255 bytes
// is the boundary that still goes. The code before the fix cut them.
TEST(AmqpClient, ShortstrsPast255AreRefused) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = open(c);
    const std::string n255(255, 'q'), n256(256, 'q'), n300(300, 'q');
    int before = b.declares.load();
    auto r = ch.declare_queue(sgcl::string(n300));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.declare_queue(sgcl::string(n256)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(b.declares.load(), before);   // nothing reached the broker
    EXPECT_FALSE(b.has_queue(n255));        // no queue of the cut name
    // a table's field name past 255 in the arguments
    amqp::queue_options qo;
    qo.arguments = amqp::table{{sgcl::string(n300), amqp::field(int32_t(1))}};
    EXPECT_EQ(ch.declare_queue("args", qo).error().code(), amqp::errc::syntax_error);
    EXPECT_FALSE(b.has_queue("args"));
    // 255 bytes still go
    auto ok = ch.declare_queue(sgcl::string(n255));
    ASSERT_TRUE(ok) << str(ok.error().message());
    EXPECT_TRUE(b.has_queue(n255));
    // publish: a routing key and a property
    EXPECT_EQ(ch.publish("", sgcl::string(n300), "x").error().code(), amqp::errc::syntax_error);
    amqp::properties p;
    p.message_id = sgcl::string(n300);
    EXPECT_EQ(ch.publish("", sgcl::string(n255), "x", p).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(b.queue_depth(n255), 0u);
    p.message_id = sgcl::string(n255);
    ASSERT_TRUE(ch.publish("", sgcl::string(n255), "x", p));
    EXPECT_TRUE(test_wait::eventually([&] { return b.queue_depth(n255) != 0; }));
    EXPECT_EQ(b.queue_depth(n255), 1u);
    // the other methods that take names
    EXPECT_EQ(ch.declare_exchange(sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.bind_queue(sgcl::string(n255), "amq.direct", sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.purge_queue(sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.delete_queue(sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.get(sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.consume(sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.unbind_queue(sgcl::string(n255), "amq.direct", sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_EQ(ch.delete_exchange(sgcl::string(n300)).error().code(), amqp::errc::syntax_error);
    EXPECT_TRUE(ch.declare_queue("alive"));   // the channel and the connection go on
    // a vhost past 255 refused at connect
    auto v = amqp::client::connect(sgcl::string("amqp://guest:guest@127.0.0.1:" + std::to_string(b.port()) + "/" + n300));
    ASSERT_FALSE(v);
    EXPECT_EQ(v.error().code(), amqp::errc::syntax_error);
    EXPECT_TRUE(c.close());
}

// A frame of ours past the negotiated frame_max (net-msg 21, its sending
// side): a method's arguments table or a publication's headers too large
// for one frame is refused here with frame_error, before anything is sent,
// where the broker would end the whole connection for it; the channel and
// the connection go on. A broker's tune below 4096 (0-9-1 §4.2.3) is
// refused at connect: with frame_max 8 a body was cut into empty frames
// for ever
TEST(AmqpClient, FramesPastFrameMaxAreRefused) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();   // frame_max 131072
    auto ch = open(c);
    auto other = open(c);
    ASSERT_TRUE(other.declare_queue("q"));
    const int before = b.declares.load();
    amqp::queue_options big;
    big.arguments = amqp::table{{"x-blob", amqp::field(sgcl::string(std::string(200 << 10, 'a')))}};
    auto d = ch.declare_queue("big", big);
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().code(), amqp::errc::frame_error);
    EXPECT_EQ(b.declares.load(), before);   // nothing reached the broker
    EXPECT_FALSE(b.has_queue("big"));
    amqp::exchange_options xo;
    xo.arguments = big.arguments;
    EXPECT_EQ(ch.declare_exchange("bigx", xo).error().code(), amqp::errc::frame_error);
    EXPECT_EQ(ch.bind_queue("q", "amq.headers", "", big.arguments).error().code(), amqp::errc::frame_error);
    amqp::consume_options co;
    co.arguments = big.arguments;
    EXPECT_EQ(ch.consume("q", co).error().code(), amqp::errc::frame_error);
    amqp::properties p;
    p.headers = big.arguments;
    auto pub = ch.publish("", "q", "body", p);
    ASSERT_FALSE(pub);
    EXPECT_EQ(pub.error().code(), amqp::errc::frame_error);
    EXPECT_EQ(b.queue_depth("q"), 0u);
    // a body past frame_max is no such case: it goes in several frames
    ASSERT_TRUE(ch.publish("", "q", sgcl::string(std::string(300000, 'b'))));
    // the channel and the other one go on
    EXPECT_TRUE(ch.declare_queue("small"));
    ASSERT_TRUE(other.publish("", "q", "after"));
    auto got = other.get("q", true);
    ASSERT_TRUE(got);
    ASSERT_TRUE(*got);
    EXPECT_EQ((*got)->body.size(), 300000u);
    EXPECT_TRUE(c.close());
    // a broker whose tune asks frame_max 8
    Broker tiny;
    tiny.tune_frame_max = 8;
    auto t = amqp::client::connect(tiny.url());
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), amqp::errc::frame_error);
}

namespace {
    // The looks of one connection's watch of the methods' deadlines and the
    // channels they went through, read under the connection's lock: a
    // test's count is of its own connection, whatever other connections'
    // watches do in the process meanwhile (DESIGN 1085 D3, pitfall 18; a
    // count of the process mixed them in, so a watch of another test's
    // connection still alive broke these in a random order)
    struct Looks {
        uint64_t looks = 0;
        uint64_t channels = 0;
    };

    Looks looks_of(const amqp::client& c) {
        const auto& s = sgcl::detail::HandleWord::word(c);
        std::lock_guard g(s->lock);
        return Looks{s->looks, s->look_channels};
    }
}

// DESIGN 1082 C (T1): with options::timeout 0 there is no watch of the
// methods' deadlines and a method waits for its answer alone. A get whose
// answer the broker holds waits through a day of the test's clock and
// completes with its message once let go; a second one held is ended by
// close() (io::errc::closed), never by a time; no look of a watch is made
TEST(AmqpClient, WithoutATimeoutAMethodWaitsForItsAnswerAlone) {
    Broker b;
    async::manual_clock clock;   // declared after the broker: the steady clock again before the broker ends
    amqp::client::options o;
    o.timeout = duration();
    o.heartbeat = duration();
    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = open(c);
    ASSERT_TRUE(ch.declare_queue("q"));
    ASSERT_TRUE(ch.publish("", "q", "held"));
    clock.install();
    b.hold_get = true;
    auto waiting = async::spawn(ch.async_get("q"));
    ASSERT_TRUE(test_wait::eventually([&] { return b.gets.load() == 1; }));
    clock.advance(std::chrono::hours(24));
    EXPECT_FALSE(waiting.done());
    clock.uninstall();   // the steady clock again before the broker's connections end (Broker::serve sleeps)
    b.let_go_held();
    auto d = waiting.wait();
    ASSERT_TRUE(d) << str(d.error().message());
    ASSERT_TRUE(*d);
    EXPECT_EQ(str((*d)->text()), "held");
    b.hold_get = true;
    auto second = async::spawn(ch.async_get("q"));
    ASSERT_TRUE(test_wait::eventually([&] { return b.gets.load() == 2; }));
    EXPECT_TRUE(c.close());
    auto r = second.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::closed);
    EXPECT_EQ(looks_of(c).looks, 0u);   // this connection's own watch: none made (DESIGN 1085 D3)
}

// DESIGN 1082 C (T2): a method's own write that waits (amqp_send's direct
// path: a declare_queue whose frame of about 100 000 bytes does not fit the
// 4 KB socket buffers) has the write deadline while it waits, taken back
// when it ends (amqp_finish). Under the test's clock: the broker reads it
// 29 s on and answers; 31 s later (past the deadline that write had) a
// small publication is written; a second such declare the broker does not
// read ends the connection at its own deadline, ETIMEDOUT. With the take
// back left out (a mutation of amqp_finish) the small publication fails
TEST(AmqpClient, AMethodsWriteThatWaitsHasTheTimeoutAlone) {
    ScriptedBroker b;
    async::manual_clock clock;
    amqp::client::options o;
    o.heartbeat = duration();
    o.timeout = std::chrono::seconds(30);
    auto [c, ch] = b.connect(o);
    clock.install();
    amqp::queue_options big;
    big.arguments.push_back({string("x-big"), amqp::field(string(patterned(100000)))});
    auto declaring = async::spawn(ch.async_declare_queue(sgcl::string("q"), big));
    clock.advance(std::chrono::seconds(29));
    ASSERT_TRUE(b.expect(ad::m::queue_declare));   // the broker reads it now: the write ends
    ASSERT_TRUE(b.send(ScriptedBroker::method(ch.id(), ad::m::queue_declare_ok, [](ad::AmqpWriter& w) {
        w.shortstr("q");
        w.u32(0);
        w.u32(0);
    })));
    auto declared = declaring.wait();
    ASSERT_TRUE(declared) << str(declared.error().message());
    clock.advance(std::chrono::seconds(31));
    ASSERT_TRUE(ch.publish("", "q", "small"));
    ASSERT_TRUE(b.expect(ad::m::basic_publish));
    ASSERT_TRUE(b.drain_body(5));   // written: no deadline of the first write's on it
    auto again = async::spawn(ch.async_declare_queue(sgcl::string("q"), big));
    ASSERT_TRUE(b.fill(1));   // its first bytes sent, then nothing more read
    clock.advance(std::chrono::seconds(29));
    // its deadline, the timeout after the write began to wait: the clock
    // moved on a second at a time until it comes (the write's task may set
    // it after the test saw the first bytes)
    EXPECT_TRUE(test_wait::eventually([&] {
        clock.advance(std::chrono::seconds(1));
        return again.done();
    }));
    auto timed_out = again.wait();
    ASSERT_FALSE(timed_out);
    EXPECT_EQ(timed_out.error().code(), std::errc::timed_out);
    auto r = ch.declare_queue("q");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::timed_out);
    clock.uninstall();
    b.close_peer();
}

// DESIGN 1082 C (T3): close() from another thread while a body frame is
// read straight into its message (a get's answer cut inside its second body
// frame, the rest never sent). What the code guarantees, whatever the
// order the two threads take: close() returns, the get ends with an error
// (its message never given half), every later call answers the
// connection's end, and the connection's descriptor is closed
TEST(AmqpClient, CloseFromAnotherThreadWhileABodyIsReadIntoItsMessage) {
    ScriptedBroker b;
    amqp::client::options o;
    o.heartbeat = duration();
    auto [c, ch] = b.connect(o);
    const int fd = b.client_end.fd();
    ASSERT_GE(fd, 0);
    const std::string answer = ScriptedBroker::get_ok(ch.id(), 1, patterned(300000));
    auto getting = async::spawn(ch.async_get(sgcl::string("q")));
    ASSERT_TRUE(b.expect(ad::m::basic_get));
    ASSERT_TRUE(b.send(answer.substr(0, answer.size() / 2)));   // inside the second body frame
    std::atomic<bool> closed{false};
    std::thread closer([&] {
        (void)c.close();
        closed = true;
    });
    if (b.expect(ad::m::connection_close)) {
        b.close_peer();   // no close-ok: the read and the close end with the stream
    }
    closer.join();
    EXPECT_TRUE(closed.load());
    b.close_peer();
    auto r = getting.wait();
    ASSERT_FALSE(r) << "a message given before its body came";
    auto after = ch.get("q");
    ASSERT_FALSE(after);
    EXPECT_TRUE(test_wait::eventually([&] { return ::fcntl(fd, F_GETFD) == -1; })) << "the connection's descriptor still open";
}

// DESIGN 1082 C (O1): the watch of the methods' deadlines looks at every
// channel once a look, and looks once per ring after a look that found no
// method waiting and once per deadline it slept to. Counted (never timed)
// at 8 and at 32 open channels, the same 16 methods each way: back to back
// (the test's clock still: no deadline comes) and one at a time past the
// timeout (each rings, and its deadline is looked at once). The looks per
// method do not grow with the channels: at most one per method back to
// back, at most two one at a time, at both counts; each look goes through
// every open channel (the channels per look the open ones)
TEST(AmqpClient, TheWatchsLooksPerMethodDoNotGrowWithTheChannels) {
    Broker b;
    async::manual_clock clock;   // declared after the broker: the steady clock again before the broker ends
    amqp::client::options o;
    o.timeout = std::chrono::seconds(30);
    o.heartbeat = duration();
    constexpr int Methods = 16;
    struct Count {
        uint64_t looks = 0;
        uint64_t channels = 0;
    };
    auto measure = [&](int open_channels, bool spaced) -> Count {
        auto c = amqp::client::connect(b.url(), o).value();
        vector<amqp::channel> chs;
        for (int i = 0; i < open_channels; ++i) {
            chs.push_back(open(c));
        }
        EXPECT_TRUE(chs[0].declare_queue("q"));
        clock.install();
        clock.advance(o.timeout + std::chrono::seconds(1));   // every deadline seen so far past: the watch idle
        const Looks before = looks_of(c);   // this connection's own watch (DESIGN 1085 D3)
        for (int i = 0; i < Methods; ++i) {
            EXPECT_TRUE(chs[size_t(i) % chs.size()].declare_queue("q"));
            if (spaced) {
                clock.advance(o.timeout + std::chrono::seconds(1));   // past its deadline: the watch looks and goes idle
            }
        }
        const Looks after = looks_of(c);
        Count n{after.looks - before.looks, after.channels - before.channels};
        clock.uninstall();   // the steady clock again before the broker's connections end (Broker::serve sleeps)
        EXPECT_TRUE(c.close());
        return n;
    };
    for (bool spaced : {false, true}) {
        const Count small = measure(8, spaced), large = measure(32, spaced);
        const uint64_t most = spaced ? 2u * Methods : uint64_t(Methods);
        std::printf("watch looks for %d methods %s: %llu at 8 channels (%llu channels looked at), %llu at 32 (%llu)\n", Methods,
                    spaced ? "one at a time" : "back to back", (unsigned long long)small.looks, (unsigned long long)small.channels,
                    (unsigned long long)large.looks, (unsigned long long)large.channels);
        EXPECT_LE(small.looks, most) << spaced;
        EXPECT_LE(large.looks, most) << spaced;
        EXPECT_EQ(small.channels, small.looks * 8) << spaced;
        EXPECT_EQ(large.channels, large.looks * 32) << spaced;
    }
}
