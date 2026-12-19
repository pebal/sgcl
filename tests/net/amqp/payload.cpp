//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// amqp's bodies as bytes (DESIGN 1037) over the test's broker: every kind of
// body through publish and async_publish arrives as its bytes, a delivery's
// and a returned message's body a string of its own (text() that string); a
// bytes field of a header table goes and comes back as its bytes; the
// asynchronous form made from temporaries keeps its bodies across
// collections; a vector<byte> is shared until the form ends; the client's
// max_body goes, one byte more is content_too_large, in every form.
#include <tests/types.h>
#include <tests/net/amqp/server.h>
#include <tests/net/payload_kinds.h>
#include <sgcl/core/array.h>

#include <cstdio>
#include <string>
#include <vector>

using namespace amqp_test;

namespace {
    std::string got(const amqp::channel& ch, const char* queue, bool& shared) {
        auto d = ch.get(queue, true);
        if (!d || !*d) {
            return "<none>";
        }
        shared = (*d)->body.empty() || (*d)->text().data() == reinterpret_cast<const char*>((*d)->body.data());
        return sgcl_test::payload_chars((*d)->body);
    }
}

TEST(AmqpPayload, EveryKindThroughEveryForm) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("q"));
    sgcl_test::each_payload([&](const char* what, const auto& p, const std::string& want) {
        bool shared = false;
        ASSERT_TRUE(ch.publish("", "q", p)) << what;
        EXPECT_EQ(got(ch, "q", shared), want) << what;
        EXPECT_TRUE(shared) << what;
        ASSERT_TRUE(ch.async_publish("", "q", p, amqp::properties(), amqp::publish_options()).wait()) << what;
        EXPECT_EQ(got(ch, "q", shared), want) << what;
        // a mandatory body no queue takes comes back as its bytes
        ASSERT_TRUE(ch.publish("", "nowhere", p, {}, {.mandatory = true})) << what;
        auto r = ch.receive_returned();
        ASSERT_TRUE(r) << what;
        EXPECT_EQ(sgcl_test::payload_chars(r->body), want) << what;
        EXPECT_TRUE(r->body.empty() || r->text().data() == reinterpret_cast<const char*>(r->body.data())) << what;
        // a bytes field of the headers ('x'): the same bytes back
        amqp::properties props;
        props.headers = {{"raw", amqp::field::bytes(p)}};
        ASSERT_TRUE(ch.publish("", "q", "h", props)) << what;
        auto d = ch.get("q", true);
        ASSERT_TRUE(d && *d) << what;
        auto f = amqp::find((*d)->properties.headers, "raw");
        ASSERT_TRUE(f) << what;
        EXPECT_EQ(f->type(), amqp::field::kind::bytes) << what;
        ASSERT_TRUE(f->as_bytes()) << what;
        EXPECT_EQ(sgcl_test::payload_chars(*f->as_bytes()), want) << what;
    });
    EXPECT_TRUE(c.close());
}

// The asynchronous form made from temporaries, the memory reused and
// collected before the tasks run: every body intact
TEST(AmqpPayload, AsyncFormsOfTemporariesSurviveCollections) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("t"));
    vector<async::task<expected<void, io::error>>> tasks;
    auto make = [&] {
        tasks.push_back(ch.async_publish(sgcl::string(""), sgcl::string("t"), sgcl::string(std::string(1000, 'a'))));
        tasks.push_back(ch.async_publish("", "t", sgcl_test::payload_bytes(std::string(200000, 'b'))));   // several frames
        tasks.push_back(ch.async_publish("", "t", std::string(3000, 'c')));
        std::vector<std::byte> raw(5000, std::byte('e'));
        tasks.push_back(ch.async_publish("", "t", span<const byte>(raw.data(), raw.size())));
        raw.assign(raw.size(), std::byte('X'));
    };
    make();
    for (int i = 0; i < 100; ++i) {
        (void)sgcl::string(std::string(4096, 'z'));
    }
    collector::force_collect(true);
    collector::force_collect(true);
    for (auto& t : tasks) {
        ASSERT_TRUE(t.wait());
    }
    const std::pair<char, size_t> want[] = {{'a', 1000}, {'b', 200000}, {'c', 3000}, {'e', 5000}};
    for (auto [x, n] : want) {
        bool shared = false;
        EXPECT_EQ(got(ch, "t", shared), std::string(n, x));
    }
    EXPECT_TRUE(c.close());
}

// A vector<byte> given to the asynchronous form is shared, not a snapshot
TEST(AmqpPayload, AVectorIsSharedNotASnapshot) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("v"));
    vector<byte> v = sgcl_test::payload_bytes("abc");
    auto t = ch.async_publish("", "v", v);
    v[0] = byte('z');
    ASSERT_TRUE(t.wait());
    bool shared = false;
    EXPECT_EQ(got(ch, "v", shared), "zbc");
    EXPECT_TRUE(c.close());
}

// The client's max_body (here 1000, the default 128 MiB named in
// AmqpOptions.PublishRefusesPastMaxBody) goes in every form; one byte more
// is content_too_large before anything is written
TEST(AmqpPayload, TheLargestBodyAndOnePast) {
    Broker b;
    amqp::client::options o;
    o.max_body = 1000;
    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("q"));
    const long published = b.published.load();
    const vector<byte> at = sgcl_test::payload_bytes(std::string(1000, 'a'));
    const vector<byte> past = sgcl_test::payload_bytes(std::string(1001, 'b'));
    const std::string past_text(1001, 'c');
    ASSERT_TRUE(ch.publish("", "q", at));
    ASSERT_TRUE(ch.publish("", "q", span<const byte>(at.data(), at.size())));
    ASSERT_TRUE(ch.publish("", "q", std::string(1000, 'a')));
    EXPECT_EQ(ch.publish("", "q", past).error().code(), amqp::errc::content_too_large);
    EXPECT_EQ(ch.publish("", "q", span<const byte>(past.data(), past.size())).error().code(), amqp::errc::content_too_large);
    EXPECT_EQ(ch.publish("", "q", past_text).error().code(), amqp::errc::content_too_large);
    EXPECT_EQ(ch.async_publish("", "q", past).wait().error().code(), amqp::errc::content_too_large);
    EXPECT_EQ(ch.async_publish("", "q", past_text).wait().error().code(), amqp::errc::content_too_large);
    ASSERT_TRUE(ch.publish("", "q", "after"));   // the channel serves on
    EXPECT_EQ(ch.declare_queue("q", {.passive = true})->messages, 4u);
    EXPECT_EQ(b.published.load(), published + 4);
    bool shared = false;
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(got(ch, "q", shared), std::string(1000, 'a'));
    }
    EXPECT_EQ(got(ch, "q", shared), "after");
    EXPECT_TRUE(c.close());
}

// A nacked publication names its routing key, in the synchronous form as in
// the asynchronous one (DESIGN 1022 round 1: the synchronous form, which
// builds its frames at the call, named none)
TEST(AmqpPayload, ANackNamesTheRoutingKeyInEveryForm) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("q"));
    ASSERT_TRUE(ch.confirm());
    b.nack_publications = true;
    auto sync = ch.publish("", "q", "refused");
    ASSERT_FALSE(sync);
    EXPECT_EQ(sync.error().code(), amqp::errc::nacked);
    EXPECT_EQ(std::string(sync.error().path().as_string_view()), "q");
    auto by_member = ch.publish("", "q", sgcl_test::payload_bytes("refused"));
    ASSERT_FALSE(by_member);
    EXPECT_EQ(std::string(by_member.error().path().as_string_view()), "q");
    auto async = ch.async_publish("", "q", "refused").wait();
    ASSERT_FALSE(async);
    EXPECT_EQ(std::string(async.error().path().as_string_view()), "q");
    EXPECT_EQ(std::string(sync.error().message().as_string_view()), std::string(async.error().message().as_string_view()));
    b.nack_publications = false;
    EXPECT_TRUE(c.close());
}

// The synchronous form of a member without a slice of its own (a class with
// as_span() alone, an sgcl::array) lends its bytes to the frame as the span
// form does: no copy into managed memory (counted in Debug builds; before
// DESIGN 1022 round 1 the inline form made slice<const byte>(x), a copy of
// the whole payload, 16384 B and its header)
TEST(AmqpPayload, SyncFormsLendAMemberWithoutASliceOfItsOwn) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("q"));
    sgcl_test::PayloadSpanOnly<16384> own;
    own.bytes.fill(byte('o'));
    sgcl::array<byte, 16384> arr;
    arr.fill(byte('a'));
    bool shared = false;
    ASSERT_TRUE(ch.publish("", "q", own));
    EXPECT_EQ(got(ch, "q", shared), std::string(16384, 'o'));
    ASSERT_TRUE(ch.publish("", "q", arr));
    EXPECT_EQ(got(ch, "q", shared), std::string(16384, 'a'));
    const size_t by_class = sgcl_test::managed_bytes_of([&] { ASSERT_TRUE(ch.publish("", "nowhere", own)); });
    const size_t by_array = sgcl_test::managed_bytes_of([&] { ASSERT_TRUE(ch.publish("", "nowhere", arr)); });
    std::printf("amqp synchronous publish, managed bytes on the caller's thread: a span-only class %zu, an array %zu\n", by_class, by_array);
    EXPECT_LT(by_class, 16384u);
    EXPECT_LT(by_array, 16384u);
    EXPECT_TRUE(c.close());
}

// An expected of a member passed whole (`ch.async_publish(x, k, io::read_file(p))`,
// DESIGN 1079) is taken as its value: async_publish shares a vector<byte>
// until it ends, as for the vector itself (before 1079 the expected
// converted to the span form and was copied at the call: a snapshot),
// publish sends its bytes, and a temporary expected keeps its value's buffer
// across collections until the task runs
TEST(AmqpPayload, AnExpectedPassedWholeIsTakenAsItsValue) {
    using bytes_result = expected<vector<byte>, io::error>;
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("e"));
    bool shared = false;
    {
        bytes_result e = sgcl_test::payload_bytes("abc");
        auto t = ch.async_publish("", "e", e);
        (*e)[0] = byte('z');   // the value's own bytes, after the call and before the task runs
        ASSERT_TRUE(t.wait());
        EXPECT_EQ(got(ch, "e", shared), "zbc");
    }
    ASSERT_TRUE(ch.publish("", "e", bytes_result(sgcl_test::payload_bytes("sync"))));
    EXPECT_EQ(got(ch, "e", shared), "sync");
    vector<async::task<expected<void, io::error>>> tasks;
    off_frame([&] {
        tasks.push_back(ch.async_publish("", "e", bytes_result(sgcl_test::payload_bytes(std::string(3000, 'a')))));
        tasks.push_back(ch.async_publish("", "e", expected<sgcl::string, io::error>(sgcl::string(std::string(2000, 'b')))));
    });
    collector::clear_stack();
    collector::force_collect(true);
    for (auto& t : tasks) {
        ASSERT_TRUE(t.wait());
    }
    EXPECT_EQ(got(ch, "e", shared), std::string(3000, 'a'));
    EXPECT_EQ(got(ch, "e", shared), std::string(2000, 'b'));
    EXPECT_TRUE(c.close());
}
