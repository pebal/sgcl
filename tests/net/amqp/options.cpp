//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::amqp::client::options' login and body bound (DESIGN 1017 D1, D5): the
// user and the password (a crypto::secret_text) taken over the URL's, as
// mqtt's options are; a delivery body declared past max_body (128 MiB by
// default, RabbitMQ's own) refused with content_too_large before a byte of
// it is read. On b47e0c8d2 the options had neither: the password lived in
// the URL's plain string, and a body up to 4 GB was taken.
#include <tests/types.h>
#include <tests/net/amqp/server.h>

using namespace amqp_test;

namespace {
    amqp::client::options login(const char* user, const char* password) {
        amqp::client::options o;
        o.user = sgcl::string(user);
        o.password = crypto::secret_text(std::string_view(password));
        return o;
    }
}

TEST(AmqpOptions, TheDefaults) {
    const amqp::client::options o{};
    EXPECT_TRUE(o.user.empty());
    EXPECT_TRUE(o.password.empty());
    EXPECT_EQ(o.max_body, size_t(128) * 1024 * 1024);
}

// The options alone, the URL alone, both (the options' user and password
// win, the URL's ignored, as mqtt's), an empty password (a user given: no
// guest password in its place)
TEST(AmqpOptions, UserAndPassword) {
    Broker b;
    b.user = "alice";
    b.password = "pw";
    auto alone = amqp::client::connect(b.url(""), login("alice", "pw"));
    ASSERT_TRUE(alone) << str(alone.error().message());
    EXPECT_TRUE(alone->close());
    auto in_url = amqp::client::connect(b.url("alice:pw@"));
    ASSERT_TRUE(in_url) << str(in_url.error().message());
    EXPECT_TRUE(in_url->close());
    auto both = amqp::client::connect(b.url("alice:wrong@"), login("alice", "pw"));
    ASSERT_TRUE(both) << str(both.error().message());
    EXPECT_TRUE(both->close());
    auto both_wrong = amqp::client::connect(b.url("alice:pw@"), login("alice", "wrong"));
    ASSERT_FALSE(both_wrong);
    EXPECT_EQ(both_wrong.error().code(), amqp::errc::access_refused);
    // the user of the options with the URL's password
    auto user_only = amqp::client::connect(b.url("bob:pw@"), login("alice", ""));
    ASSERT_TRUE(user_only) << str(user_only.error().message());
    EXPECT_TRUE(user_only->close());
    // nothing given: guest:guest, which this broker refuses
    auto guest = amqp::client::connect(b.url(""));
    ASSERT_FALSE(guest);
    EXPECT_EQ(guest.error().code(), amqp::errc::access_refused);

    b.password = "";
    auto empty = amqp::client::connect(b.url(""), login("alice", ""));
    ASSERT_TRUE(empty) << str(empty.error().message());
    EXPECT_TRUE(empty->close());
    auto empty_url = amqp::client::connect(b.url("alice@"));
    ASSERT_TRUE(empty_url) << str(empty_url.error().message());
    EXPECT_TRUE(empty_url->close());
}

// A broker sending a body of max_body + 1: content_too_large, the
// connection ended; max_body itself is taken
TEST(AmqpOptions, MaxBody) {
    Broker b;
    auto publisher = amqp::client::connect(b.url()).value();
    auto pch = publisher.open_channel().value();
    ASSERT_TRUE(pch.declare_queue("q"));
    ASSERT_TRUE(pch.publish("", "q", sgcl::string(std::string(1000, 'a'))));
    ASSERT_TRUE(pch.publish("", "q", sgcl::string(std::string(1001, 'b'))));
    amqp::client::options o;
    o.max_body = 1000;
    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = c.open_channel().value();
    auto at = ch.get("q", true);
    ASSERT_TRUE(at) << str(at.error().message());
    ASSERT_TRUE(*at);
    EXPECT_EQ((*at)->body.size(), 1000u);
    auto past = ch.get("q", true);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), amqp::errc::content_too_large);
    EXPECT_FALSE(ch.publish("", "q", "x"));   // the connection ended
    (void)c.close();
    EXPECT_TRUE(publisher.close());
}

// The library's own writer under its own reader's limit (DESIGN 1017, 1040):
// publish refuses a body past the client's max_body with content_too_large
// before a byte is written, so what a client of the default options
// publishes, a client of the default options reads back. A small max_body on
// both sides keeps the test cheap; the default is named in its assertion.
// At the limit a body of exactly max_body is sent and read back; one byte
// more is refused, nothing reaches the broker (its count of publications
// stays, and the next publication on the channel is read back whole: no
// method frame of the refused one was left on the wire), and the channel
// serves on. On b47e0c8d2 publish had no cap: a body the receiving client
// refused (content_too_large, its connection ended) went out
TEST(AmqpOptions, PublishRefusesPastMaxBody) {
    EXPECT_EQ(amqp::client::options{}.max_body, size_t(128) * 1024 * 1024);   // the default both sides share
    Broker b;
    amqp::client::options o;
    o.max_body = 1000;
    auto publisher = amqp::client::connect(b.url(), o).value();
    auto pch = publisher.open_channel().value();
    ASSERT_TRUE(pch.declare_queue("q"));
    const long published = b.published.load();
    ASSERT_TRUE(pch.publish("", "q", sgcl::string(std::string(1000, 'a'))));   // at the limit
    auto past = pch.publish("", "q", sgcl::string(std::string(1001, 'b')));
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), amqp::errc::content_too_large);
    auto async_past = pch.async_publish(sgcl::string(""), sgcl::string("q"), sgcl::string(std::string(1001, 'c'))).wait();
    ASSERT_FALSE(async_past);
    EXPECT_EQ(async_past.error().code(), amqp::errc::content_too_large);
    ASSERT_TRUE(pch.publish("", "q", "after"));   // the channel serves on

    auto c = amqp::client::connect(b.url(), o).value();
    auto ch = c.open_channel().value();
    auto at = ch.get("q", true);
    ASSERT_TRUE(at) << str(at.error().message());
    ASSERT_TRUE(*at);
    EXPECT_EQ((*at)->body.size(), 1000u);   // read back under the same limit
    auto next = ch.get("q", true);
    ASSERT_TRUE(next) << str(next.error().message());
    ASSERT_TRUE(*next);
    EXPECT_EQ((*next)->text(), "after");
    EXPECT_EQ(b.published.load(), published + 2);   // both read back: the refused ones never reached the broker
    EXPECT_TRUE(c.close());
    EXPECT_TRUE(publisher.close());
}
