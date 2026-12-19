//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A URL in an error message has its userinfo left out (RULES 4 "Errors": no
// secret in a message; DESIGN 1002, 1017 C2): the one helper,
// net::detail::url_in_message, at its boundaries, and every error of amqp,
// nats, mqtt, ldap and net::url::parse that quotes the program's URL. On
// b47e0c8d2 each client's message carried the URL as given, "u:s3cret@"
// included (the module review's probe P4). The same for http::client and
// what is built on it (jsonrpc::client, grpc's channel, webdav, s3: review
// R3): on 16af6c4e0 "POST http://u:s3cret@127.0.0.1:1/rpc: Connection
// refused". A URL that parsed loses exactly the userinfo its parse found
// (the module review's round 2 docs finding): on 1c6c541c2 an '@' of its
// path, query or fragment cut the text through it: a get of
// "http://u:s3cret@127.0.0.1:1/rpc?to=a@b.c" failed as "GET http://b.c:
// Connection refused", a host the request never went to.
#include <sgcl/net/amqp/client.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/jsonrpc/client.h>
#include <sgcl/net/ldap/client.h>
#include <sgcl/net/mqtt/client.h>
#include <sgcl/net/nats/client.h>
#include <sgcl/net/url.h>
#include <src/net/detail/url_text.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

using namespace sgcl;

namespace {
    // The form for a text that did not parse
    std::string shown(const char* text) {
        return std::string(net::detail::unparsed_url_in_message(string(text)).as_string_view());
    }

    // The form for a URL that parsed
    std::string shown_parsed(const char* text) {
        const auto u = net::url::parse(text);
        return u ? std::string(net::detail::url_in_message(*u).as_string_view()) : std::string("(no parse)");
    }

    // The form for a program's text a site holds without its parse
    std::string shown_text(const char* text) {
        return std::string(net::detail::url_in_message(string(text)).as_string_view());
    }

    // The message of a failed connect: the code wanted, no password in it
    template<class R>
    void expect_quoted_without_secret(const R& r, net::errc code, const char* rest) {
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), code);
        const std::string m(r.error().message().as_string_view());
        EXPECT_EQ(m.find("s3cret"), std::string::npos) << m;
        EXPECT_EQ(m.find("u:"), std::string::npos) << m;
        EXPECT_NE(m.find(rest), std::string::npos) << m;   // the rest of the URL still names what failed
    }
}

TEST(NetUrlInMessage_Tests, UserinfoLeftOutThroughTheLastAt) {
    EXPECT_EQ(shown("amqp://u:s3cret@host:5672/vh"), "amqp://host:5672/vh");
    EXPECT_EQ(shown("amqp://u:@host/"), "amqp://host/");        // an empty password
    EXPECT_EQ(shown("amqp://u@host/"), "amqp://host/");         // a user alone (nats's token)
    EXPECT_EQ(shown("amqp://u:p@ss@host/"), "amqp://host/");    // an '@' in the password: through the last
    EXPECT_EQ(shown("u:s3cret@host:4222"), "host:4222");        // no scheme: from the start
    EXPECT_EQ(shown("@host"), "host");
    // a "://" inside a password is no scheme (RFC 3986 3.1: a letter, then
    // letters, digits, '+', '-', '.')
    EXPECT_EQ(shown("u:a://b@host"), "host");
    EXPECT_EQ(shown("://u:s3cret@host"), "host");               // no scheme before "://"
    EXPECT_EQ(shown("1x://u:s3cret@host"), "host");             // a scheme starts with a letter
    EXPECT_EQ(shown("a+b-c.d://u:s3cret@host"), "a+b-c.d://host");
    // a failed URL's authority has no known end: an '@' of a path is taken
    // as the userinfo's, which costs the message the path's start, never a
    // password (url_text.h)
    EXPECT_EQ(shown("http://host/a@b"), "http://b");
    EXPECT_EQ(shown("http://u:p/q?r#s@host/"), "http://host/");  // '/', '?', '#' in a password
}

TEST(NetUrlInMessage_Tests, NoUserinfoIsTheSameString) {
    for (const char* text : {"amqp://host:5672/", "host:4222", "", "://", "mailto:a", "https://example.com/?to=a@b.c"}) {
        const string url(text);
        const string out = net::detail::url_in_message(url);
        EXPECT_EQ(out, url);
        EXPECT_EQ(out.as_string_view().data(), url.as_string_view().data()) << text;   // no copy
    }
    for (const char* text : {"amqp://host:5672/", "host:4222", "", "://", "mailto:a"}) {
        const string url(text);
        const string out = net::detail::unparsed_url_in_message(url);
        EXPECT_EQ(out.as_string_view().data(), url.as_string_view().data()) << text;
    }
    // a parsed URL without userinfo: its own text, an '@' of its path,
    // query or fragment kept, no copy
    for (const char* text : {"https://example.com/?to=a@b.c", "https://example.com/a@b", "https://example.com/#a@b", "file:///a@b", "mailto:a"}) {
        const net::url u(text);
        const string out = net::detail::url_in_message(u);
        EXPECT_EQ(out, u.to_string());
        EXPECT_EQ(out.as_string_view().data(), u.to_string().as_string_view().data()) << text;
    }
    // "a@b" is no scheme ('@' is none of its characters): the text has no
    // scheme, and "a@" is cut as a userinfo
    EXPECT_EQ(shown("a@b://host/"), "b://host/");
}

// A URL that parsed: exactly the userinfo its parse found, between "://"
// and the '@' that ends the authority; an '@' after it stays with its part
TEST(NetUrlInMessage_Tests, ParsedUrlLosesOnlyItsUserinfo) {
    EXPECT_EQ(shown_parsed("https://u:s3cret@example.com/?to=a@b.c"), "https://example.com/?to=a@b.c");
    EXPECT_EQ(shown_parsed("https://u:s3cret@example.com/a@b/c?q=1"), "https://example.com/a@b/c?q=1");
    EXPECT_EQ(shown_parsed("https://u:s3cret@example.com/x#a@b"), "https://example.com/x#a@b");
    EXPECT_EQ(shown_parsed("https://u:s3cret@example.com:8443/p@q?r=s@t#u@v"), "https://example.com:8443/p@q?r=s@t#u@v");
    EXPECT_EQ(shown_parsed("https://u@example.com/?a@b"), "https://example.com/?a@b");      // a user alone
    EXPECT_EQ(shown_parsed("https://:s3cret@example.com/?a@b"), "https://example.com/?a@b");   // a password alone
    EXPECT_EQ(shown_parsed("https://u:p%40ss@example.com/"), "https://example.com/");         // an '@' of the password, escaped
    EXPECT_EQ(shown_parsed("https://u:p@ss@example.com/?a@b"), "https://example.com/?a@b");   // written raw: the parse escapes it
    EXPECT_EQ(shown_parsed("amqp://u:s3cret@host:5672/v@h?x=a@b"), "amqp://host:5672/v@h?x=a@b");   // a scheme not special
    EXPECT_EQ(shown_parsed("http://u:s3cret@[::1]:8080/a@b"), "http://[::1]:8080/a@b");
    // a URL without a host has no userinfo, yet a site wanting a host may
    // hold one with a password in it: shown as a text that did not parse
    EXPECT_EQ(shown_parsed("amqp:u:s3cret@host"), "host");
    EXPECT_EQ(shown_parsed("mailto:a@b"), "b");
    // the program's text a site holds: as the parse reads it where it
    // parses with a host, the rule of a text that did not parse otherwise
    EXPECT_EQ(shown_text("https://u:s3cret@example.com/?to=a@b.c"), "https://example.com/?to=a@b.c");
    EXPECT_EQ(shown_text("ws://u:s3cret@example.com/a@b"), "ws://example.com/a@b");
    EXPECT_EQ(shown_text("u:s3cret@host:4222"), "host:4222");      // a scheme "u" with an opaque path: no host
    EXPECT_EQ(shown_text("http://u:s3cret@[::1/a@b"), "http://b");   // no parse
}

TEST(NetUrlInMessage_Tests, UrlParseErrorLeavesOutTheUserinfo) {
    auto u = net::url::parse("http://u:s3cret@[::1/x");
    expect_quoted_without_secret(u, net::errc::invalid_url, "[::1/x");
}

TEST(NetUrlInMessage_Tests, AmqpConnectErrorsLeaveOutThePassword) {
    expect_quoted_without_secret(net::amqp::client::connect("foo://u:s3cret@127.0.0.1:1/"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1/");
    expect_quoted_without_secret(net::amqp::client::connect("amqp://u:s3cret@[::1/"), net::errc::invalid_url, "amqp://[::1/");
}

TEST(NetUrlInMessage_Tests, NatsConnectErrorsLeaveOutThePassword) {
    expect_quoted_without_secret(net::nats::client::connect("foo://u:s3cret@127.0.0.1:1"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1");
    expect_quoted_without_secret(net::nats::client::connect("nats://u:s3cret@[::1"), net::errc::invalid_url, "nats://[::1");
    // "host:port" without a scheme is read as nats://: its text quoted alike
    expect_quoted_without_secret(net::nats::client::connect("u:s3cret@[::1"), net::errc::invalid_url, "[::1");
}

TEST(NetUrlInMessage_Tests, MqttConnectErrorsLeaveOutThePassword) {
    expect_quoted_without_secret(net::mqtt::client::connect("foo://u:s3cret@127.0.0.1:1"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1");
    expect_quoted_without_secret(net::mqtt::client::connect("mqtt://u:s3cret@[::1"), net::errc::invalid_url, "mqtt://[::1");
}

TEST(NetUrlInMessage_Tests, LdapConnectErrorsLeaveOutThePassword) {
    expect_quoted_without_secret(net::ldap::client::connect("foo://u:s3cret@127.0.0.1:1"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1");
    expect_quoted_without_secret(net::ldap::client::connect("ldap://u:s3cret@[::1"), net::errc::invalid_url, "ldap://[::1");
    // a userinfo without a scheme is no address, never dialed
    expect_quoted_without_secret(net::ldap::client::connect("u:s3cret@127.0.0.1:1"), net::errc::invalid_address,
                                 "127.0.0.1:1");
}

// http::client's errors: a refused connection, a URL that does not parse,
// a scheme it does not speak; none shows the password
TEST(NetUrlInMessage_Tests, HttpClientErrorsLeaveOutThePassword) {
    const net::http::client c;
    auto refused = c.get("http://u:s3cret@127.0.0.1:1/rpc");
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::connection_refused);
    const std::string m(refused.error().message().as_string_view());
    EXPECT_EQ(m.find("s3cret"), std::string::npos) << m;
    EXPECT_NE(m.find("http://127.0.0.1:1/rpc"), std::string::npos) << m;
    expect_quoted_without_secret(c.get("http://u:s3cret@[::1/rpc"), net::errc::invalid_url, "http://[::1/rpc");
    expect_quoted_without_secret(c.get("htp://u:s3cret@127.0.0.1:1/rpc"), net::errc::unsupported_scheme, "htp://127.0.0.1:1/rpc");
}

// A URL with userinfo and an '@' in its path, query or fragment: the
// message names the host the request went to and the whole path and
// query, never the password; without userinfo the URL as it is
TEST(NetUrlInMessage_Tests, HttpClientErrorsKeepAnAtAfterTheAuthority) {
    const net::http::client c;
    for (const char* text : {"http://u:s3cret@127.0.0.1:1/rpc?to=a@b.c", "http://u:s3cret@127.0.0.1:1/a@b/rpc?q=1",
                             "http://u:s3cret@127.0.0.1:1/rpc?q=1#f@g", "http://127.0.0.1:1/rpc?to=a@b.c"}) {
        auto refused = c.get(text);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), std::errc::connection_refused);
        const std::string m(refused.error().message().as_string_view());
        EXPECT_EQ(m.find("s3cret"), std::string::npos) << m;
        std::string want(text);
        if (const size_t at = want.find("u:s3cret@"); at != std::string::npos) {
            want.erase(at, 9);
        }
        want.erase(std::min(want.find('#'), want.size()));   // the fragment, if the message keeps it, after
        EXPECT_NE(m.find("GET " + want), std::string::npos) << m;
    }
}

// The same through a messaging client's connect, its URL parsed
TEST(NetUrlInMessage_Tests, MessagingConnectErrorsKeepAnAtAfterTheAuthority) {
    expect_quoted_without_secret(net::amqp::client::connect("foo://u:s3cret@127.0.0.1:1/v@h?x=a@b#c@d"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1/v@h?x=a@b#c@d");
    expect_quoted_without_secret(net::nats::client::connect("foo://u:s3cret@127.0.0.1:1/v@h?x=a@b"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1/v@h?x=a@b");
    expect_quoted_without_secret(net::mqtt::client::connect("foo://u:s3cret@127.0.0.1:1/v@h?x=a@b"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1/v@h?x=a@b");
    expect_quoted_without_secret(net::ldap::client::connect("foo://u:s3cret@127.0.0.1:1/v@h?x=a@b"), net::errc::unsupported_scheme,
                                 "foo://127.0.0.1:1/v@h?x=a@b");
    // a URL without a host (an opaque path): no userinfo by the parse, the
    // password the program meant left out all the same
    expect_quoted_without_secret(net::amqp::client::connect("amqp:u:s3cret@127.0.0.1"), net::errc::invalid_url, "127.0.0.1");
    // without userinfo: the URL whole
    auto r = net::amqp::client::connect("foo://127.0.0.1:1/v?x=a@b");
    ASSERT_FALSE(r);
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("foo://127.0.0.1:1/v?x=a@b"), std::string::npos)
        << r.error().message().as_string_view();
}

// The review's three calls through jsonrpc::client (a POST of http::client)
TEST(NetUrlInMessage_Tests, JsonrpcClientErrorsLeaveOutThePassword) {
    auto refused = net::jsonrpc::client(string("http://u:s3cret@127.0.0.1:1/rpc")).call(string("m"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::connection_refused);
    const std::string m(refused.error().message().as_string_view());
    EXPECT_EQ(m.find("s3cret"), std::string::npos) << m;
    EXPECT_NE(m.find("POST http://127.0.0.1:1/rpc"), std::string::npos) << m;
    expect_quoted_without_secret(net::jsonrpc::client(string("http://u:s3cret@[::1/rpc")).call(string("m")), net::errc::invalid_url,
                                 "http://[::1/rpc");
    expect_quoted_without_secret(net::jsonrpc::client(string("htp://u:s3cret@127.0.0.1:1/rpc")).call(string("m")),
                                 net::errc::unsupported_scheme, "htp://127.0.0.1:1/rpc");
}

// A text that reaches the system (a host) with an embedded NUL or a
// separator (RULES 7 "Boundaries", DESIGN 1040): refused by the parse, never
// dialed with the text cut at the NUL; the message carries no password
TEST(NetUrlInMessage_Tests, ANulOrASeparatorInTheHostIsRefusedBeforeADial) {
    const std::string nul("amqp://u:s3cret@127.0.0.1\0evil:5672/", 36);
    const auto with_nul = [&](const char* scheme) {
        std::string s = nul;
        s.replace(0, 4, scheme);
        return sgcl::string(s);
    };
    auto a = net::amqp::client::connect(with_nul("amqp"));
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().code(), net::errc::invalid_url);
    EXPECT_EQ(std::string(a.error().message().as_string_view()).find("s3cret"), std::string::npos);
    auto n = net::nats::client::connect(with_nul("nats"));
    ASSERT_FALSE(n);
    EXPECT_EQ(n.error().code(), net::errc::invalid_url);
    auto m = net::mqtt::client::connect(with_nul("mqtt"));
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), net::errc::invalid_url);
    auto l = net::ldap::client::connect(with_nul("ldap"));
    ASSERT_FALSE(l);
    EXPECT_EQ(l.error().code(), net::errc::invalid_url);
    // a separator in the host of a URL: a path starts there, the host stays
    // what comes before it (RFC 3986 3.2.2); in ldap's "host:port" form, no address
    auto sep = net::ldap::client::connect(sgcl::string(std::string("127.0.0.1\0x:389", 15)));
    ASSERT_FALSE(sep);
    EXPECT_EQ(sep.error().code(), net::errc::invalid_address);
    auto slash = net::ldap::client::connect("127.0.0.1/x:389");
    ASSERT_FALSE(slash);
    EXPECT_EQ(slash.error().code(), net::errc::invalid_address);
}
