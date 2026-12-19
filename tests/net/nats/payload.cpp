//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// nats's payloads as bytes (DESIGN 1037) over the test's server: every kind
// of payload through every sending function (publish, request, respond and
// their asynchronous forms) arrives as its bytes, a message received has its
// data in a string of its own (text() that string); the asynchronous forms
// made from temporaries keep their payloads across collections; a
// vector<byte> is shared until the form ends, not a snapshot; the server's
// largest payload goes, one byte more is max_payload, in every form.
#include <sgcl/encoding/base64.h>
#include <tests/types.h>
#include <tests/net/nats/server.h>
#include <tests/net/payload_kinds.h>
#include <sgcl/core/array.h>

#include <cstdio>
#include <chrono>
#include <string>
#include <vector>

using namespace nats_test;

namespace {
    // The next message of the subscription, its data as a std::string;
    // text() the data's own string
    std::string next_bytes(const nats::subscription& sub, bool& shared) {
        auto m = sub.receive();
        if (!m) {
            return "<none: " + str(m.error().message()) + ">";
        }
        shared = m->data.empty() || m->text().data() == reinterpret_cast<const char*>(m->data.data());
        return sgcl_test::payload_chars(m->data);
    }

    // A responder on its own connection: each request's data back as the
    // reply, the data a member of the family (a slice of the request's string)
    async::task<> echo(nats::client rc, nats::subscription svc) {
        for (;;) {
            auto m = co_await svc.async_receive();
            if (!m) {
                co_return;
            }
            (void)co_await rc.async_respond(*m, m->data);
        }
    }
}

TEST(NatsPayload, EveryKindThroughEveryForm) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto rc = nats::client::connect(s.url()).value();
    auto sub = nc.subscribe("p.>").value();
    auto svc = rc.subscribe("svc").value();
    ASSERT_TRUE(nc.flush());
    ASSERT_TRUE(rc.flush());
    auto responder = async::spawn(echo(rc, svc));
    nats::message to;
    to.reply = sgcl::string("p.reply");
    sgcl_test::each_payload([&](const char* what, const auto& p, const std::string& want) {
        bool shared = false;
        ASSERT_TRUE(nc.publish("p.sync", p)) << what;
        EXPECT_EQ(next_bytes(sub, shared), want) << what;
        EXPECT_TRUE(shared) << what;
        ASSERT_TRUE(nc.async_publish("p.async", p).wait()) << what;
        EXPECT_EQ(next_bytes(sub, shared), want) << what;
        ASSERT_TRUE(nc.respond(to, p)) << what;
        EXPECT_EQ(next_bytes(sub, shared), want) << what;
        ASSERT_TRUE(nc.async_respond(to, p).wait()) << what;
        EXPECT_EQ(next_bytes(sub, shared), want) << what;
        auto r = nc.request("svc", p, std::chrono::seconds(30));   // a net under load, not a measure
        ASSERT_TRUE(r) << what << ": " << str(r.error().message());
        EXPECT_EQ(sgcl_test::payload_chars(r->data), want) << what;
        EXPECT_TRUE(r->data.empty() || r->text().data() == reinterpret_cast<const char*>(r->data.data())) << what;
        auto ar = nc.async_request("svc", p, std::chrono::seconds(30)).wait();
        ASSERT_TRUE(ar) << what;
        EXPECT_EQ(sgcl_test::payload_chars(ar->data), want) << what;
    });
    // the message forms: the same bytes as the payload forms
    ASSERT_TRUE(nc.publish(nats::message("p.m", sgcl_test::payload_bytes("as a message"))));
    bool shared = false;
    EXPECT_EQ(next_bytes(sub, shared), "as a message");
    rc.close();
    responder.wait();
    nc.close();
}

// The asynchronous forms made from temporaries, the memory they lay in
// reused and collected before the tasks run: every payload intact (the
// message is made at the call, holding its owner; a text's bytes copied)
TEST(NatsPayload, AsyncFormsOfTemporariesSurviveCollections) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto sub = nc.subscribe("t").value();
    ASSERT_TRUE(nc.flush());
    vector<async::task<expected<void, io::error>>> tasks;
    auto make = [&] {
        tasks.push_back(nc.async_publish("t", sgcl::string(std::string(1000, 'a'))));
        tasks.push_back(nc.async_publish("t", sgcl_test::payload_bytes(std::string(2000, 'b'))));
        tasks.push_back(nc.async_publish("t", std::string(3000, 'c')));   // a temporary std::string through the view: copied at the call
        tasks.push_back(nc.async_publish("t", sgcl::string(std::string(4000, 'd')).as_slice(1, 3998)));
        std::vector<std::byte> raw(5000, std::byte('e'));
        tasks.push_back(nc.async_publish("t", span<const byte>(raw.data(), raw.size())));
        raw.assign(raw.size(), std::byte('X'));   // the caller's memory changed before the task runs
    };
    make();
    for (int i = 0; i < 100; ++i) {
        (void)sgcl::string(std::string(4096, 'z'));   // the freed memory taken again
    }
    collector::force_collect(true);
    collector::force_collect(true);
    for (auto& t : tasks) {
        ASSERT_TRUE(t.wait());
    }
    const std::pair<char, size_t> want[] = {{'a', 1000}, {'b', 2000}, {'c', 3000}, {'d', 3998}, {'e', 5000}};
    for (auto [c, n] : want) {
        bool shared = false;
        EXPECT_EQ(next_bytes(sub, shared), std::string(n, c));
    }
    nc.close();
}

// A vector<byte> given to an asynchronous form is shared until the form
// ends, not a snapshot: a write after the call and before the task runs
// is sent
TEST(NatsPayload, AVectorIsSharedNotASnapshot) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto sub = nc.subscribe("v").value();
    ASSERT_TRUE(nc.flush());
    vector<byte> v = sgcl_test::payload_bytes("abc");
    auto t = nc.async_publish("v", v);
    v[0] = byte('z');
    ASSERT_TRUE(t.wait());
    bool shared = false;
    EXPECT_EQ(next_bytes(sub, shared), "zbc");
    nc.close();
}

// The server's largest payload (max_payload of INFO, 1 MiB here) goes in
// every form; one byte more is max_payload before anything is written
TEST(NatsPayload, TheLargestPayloadAndOnePast) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto sub = nc.subscribe("big").value();
    ASSERT_TRUE(nc.flush());
    const size_t n = nc.max_payload();
    ASSERT_EQ(n, size_t(1) << 20);
    const std::string at(n, 'm');
    const std::string past(n + 1, 'm');
    const sgcl::string at_string(at);
    const vector<byte> past_vector = sgcl_test::payload_bytes(past);
    bool shared = false;
    ASSERT_TRUE(nc.publish("big", at_string));
    EXPECT_EQ(next_bytes(sub, shared).size(), n);
    ASSERT_TRUE(nc.publish("big", sgcl_test::payload_bytes(at)));
    EXPECT_EQ(next_bytes(sub, shared), at);
    ASSERT_TRUE(nc.publish("big", at));
    EXPECT_EQ(next_bytes(sub, shared).size(), n);
    EXPECT_EQ(nc.publish("big", past).error().code(), nats::errc::max_payload);
    EXPECT_EQ(nc.publish("big", past_vector).error().code(), nats::errc::max_payload);
    EXPECT_EQ(nc.publish("big", span<const byte>(past_vector.data(), past_vector.size())).error().code(), nats::errc::max_payload);
    EXPECT_EQ(nc.async_publish("big", past_vector).wait().error().code(), nats::errc::max_payload);
    EXPECT_EQ(nc.request("big", past, std::chrono::seconds(30)).error().code(), nats::errc::max_payload);
    nats::message to;
    to.reply = sgcl::string("big");
    EXPECT_EQ(nc.respond(to, past_vector).error().code(), nats::errc::max_payload);
    ASSERT_TRUE(nc.flush());
    EXPECT_FALSE(sub.try_receive());   // nothing of the refused ones written
    nc.close();
}

// The synchronous form of a member without a slice of its own (a class with
// as_span() alone, an sgcl::array) lends its bytes to the frame as the span
// form does: no copy into managed memory (counted in Debug builds; before
// DESIGN 1022 round 1 the inline form made slice<const byte>(x), a copy of
// the whole payload, 16384 B and its header)
TEST(NatsPayload, SyncFormsLendAMemberWithoutASliceOfItsOwn) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto sub = nc.subscribe("lend").value();
    ASSERT_TRUE(nc.flush());
    sgcl_test::PayloadSpanOnly<16384> own;
    own.bytes.fill(byte('o'));
    sgcl::array<byte, 16384> arr;
    arr.fill(byte('a'));
    nats::message to;
    to.reply = sgcl::string("lend");
    bool shared = false;
    ASSERT_TRUE(nc.publish("lend", own));
    EXPECT_EQ(next_bytes(sub, shared), std::string(16384, 'o'));
    ASSERT_TRUE(nc.respond(to, arr));
    EXPECT_EQ(next_bytes(sub, shared), std::string(16384, 'a'));
    const size_t by_class = sgcl_test::managed_bytes_of([&] { ASSERT_TRUE(nc.publish("nowhere", own)); });
    const size_t by_array = sgcl_test::managed_bytes_of([&] { ASSERT_TRUE(nc.respond(to, arr)); });
    std::printf("nats synchronous forms, managed bytes on the caller's thread: a span-only class %zu, an array %zu\n", by_class, by_array);
    EXPECT_LT(by_class, 16384u);
    EXPECT_LT(by_array, 16384u);
    EXPECT_EQ(next_bytes(sub, shared), std::string(16384, 'a'));
    nc.close();
}

// An expected of a member passed whole (`nc.async_publish(s, io::read_file(p))`,
// DESIGN 1079) is taken as its value: the asynchronous forms share a
// vector<byte> until they end, as for the vector itself (before 1079 the
// expected converted to the span form and was copied at the call: a
// snapshot), the synchronous forms send its bytes, and a temporary expected
// keeps its value's buffer across collections until the task runs
TEST(NatsPayload, AnExpectedPassedWholeIsTakenAsItsValue) {
    using bytes_result = expected<vector<byte>, io::error>;
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto rc = nats::client::connect(s.url()).value();
    auto sub = nc.subscribe("e.>").value();
    auto svc = rc.subscribe("esvc").value();
    ASSERT_TRUE(nc.flush());
    ASSERT_TRUE(rc.flush());
    auto responder = async::spawn(echo(rc, svc));
    nats::message to;
    to.reply = sgcl::string("e.reply");
    bool shared = false;
    {
        bytes_result e = sgcl_test::payload_bytes("abc");
        auto t = nc.async_publish("e.async", e);
        (*e)[0] = byte('z');   // the value's own bytes, after the call and before the task runs
        ASSERT_TRUE(t.wait());
        EXPECT_EQ(next_bytes(sub, shared), "zbc");
    }
    {
        bytes_result e = sgcl_test::payload_bytes("abc");
        auto t = nc.async_respond(to, e);
        (*e)[0] = byte('y');   // the value's own bytes, after the call and before the task runs
        ASSERT_TRUE(t.wait());
        EXPECT_EQ(next_bytes(sub, shared), "ybc");
    }
    {
        bytes_result e = sgcl_test::payload_bytes("abc");
        auto t = nc.async_request("esvc", e, std::chrono::seconds(30));   // a net under load, not a measure
        (*e)[0] = byte('x');   // the value's own bytes, after the call and before the task runs
        auto r = t.wait();
        ASSERT_TRUE(r) << str(r.error().message());
        EXPECT_EQ(sgcl_test::payload_chars(r->data), "xbc");
    }
    ASSERT_TRUE(nc.publish("e.sync", bytes_result(sgcl_test::payload_bytes("sync"))));
    EXPECT_EQ(next_bytes(sub, shared), "sync");
    ASSERT_TRUE(nc.respond(to, bytes_result(sgcl_test::payload_bytes("respond"))));
    EXPECT_EQ(next_bytes(sub, shared), "respond");
    auto r = nc.request("esvc", bytes_result(sgcl_test::payload_bytes("request")), std::chrono::seconds(30));
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(sgcl_test::payload_chars(r->data), "request");
    // temporaries, collected before the task runs
    vector<async::task<expected<void, io::error>>> tasks;
    off_frame([&] {
        tasks.push_back(nc.async_publish("e.t", bytes_result(sgcl_test::payload_bytes(std::string(3000, 'a')))));
        tasks.push_back(nc.async_publish("e.t", expected<sgcl::string, io::error>(sgcl::string(std::string(2000, 'b')))));
    });
    collector::clear_stack();
    collector::force_collect(true);
    for (auto& t : tasks) {
        ASSERT_TRUE(t.wait());
    }
    EXPECT_EQ(next_bytes(sub, shared), std::string(3000, 'a'));
    EXPECT_EQ(next_bytes(sub, shared), std::string(2000, 'b'));
    rc.close();
    responder.wait();
    nc.close();
}
