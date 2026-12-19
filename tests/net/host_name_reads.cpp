//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The seven reads of the host name in net, outside a simulated run (DESIGN
// 1461): each reads it through net::detail::run_hostname, which is the
// system's gethostname there with the caller's own buffer, so each gives what
// it gave before the reads were routed. The expected value is the system's
// call, made here with the site's buffer, and the site's own cut and
// fallback: the label of an mDNS responder (its first label, the characters
// a host name takes kept, "sgcl" for none), the EHLO an SMTP client sends (the
// name when it holds a dot, else the address literal), the greetings of the
// SMTP and the POP3 server (APOP's timestamp) with "localhost" for none, an
// SNMP agent's sysName, %l and %L of an ssh configuration (the name, its first
// label), and the resolver's host name, whose domain is the search list a
// resolv.conf without one takes. The same reads inside a run give the run's
// machine's name: tests/sim/host_name.cpp.
#include <tests/net/smtp_common.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net/ssh.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/mdns_state.h>

#include <string>
#include <string_view>
#include <unistd.h>

using namespace smtp_test;

namespace {
    // The system's name as a site with a buffer of 256 bytes, of which it
    // gives gethostname 255, reads it; "" when the call fails
    std::string system_name() {
        char name[256] = {};
        return ::gethostname(name, sizeof name - 1) == 0 ? std::string(name) : std::string();
    }

    // The resolver's read: the whole buffer, its last byte made a NUL
    std::string system_name_whole() {
        char name[256];
        if (::gethostname(name, sizeof name) != 0) {
            return std::string();
        }
        name[sizeof name - 1] = 0;
        return std::string(name);
    }

    std::string first_label(const std::string& name) {
        return name.substr(0, name.find('.'));
    }
}

// The responder's label: the first label of the name, a character a host name
// does not take made '-', at most 63 bytes, "sgcl" for an empty one (RFC 6762
// section 16 lets a .local name be any UTF-8; the module keeps a host name's
// letters, mdns-options.md says so)
TEST(NetHostNameReads_Tests, TheResponderLabelIsTheSystemsName) {
    const std::string name = system_name();
    std::string label;
    for (char c : first_label(name)) {
        label += (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ? c : '-';
    }
    if (label.empty()) {
        label = "sgcl";
    }
    if (label.size() > 63) {
        label.resize(63);
    }
    EXPECT_EQ(net::detail::mdns_machine_label(), label);
}

// The client's EHLO without options::hostname: the name when it is a domain
// (holds a dot), else the connection's address as a literal (RFC 5321 4.1.4)
TEST(NetHostNameReads_Tests, TheClientsEhloIsTheSystemsName) {
    Running r;
    r.start();
    encoding::email m("a@example.com", {"b@example.com"}, "ehlo", "x\n");
    auto sent = smtp::send(r.url(), m);
    ASSERT_TRUE(sent) << str(sent.error().message());
    ASSERT_EQ(r.taken->size(), 1u);
    const std::string name = system_name();
    const std::string want = name.find('.') != std::string::npos ? name : std::string("[127.0.0.1]");
    EXPECT_EQ(str(r.taken->envelope(0).helo), want);
    r.stop();
}

// The server's greeting without server::hostname: the system's name, or
// "localhost" when the call fails or gives none
TEST(NetHostNameReads_Tests, TheSmtpGreetingIsTheSystemsName) {
    Running r;
    r.start();
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c) << str(c.error().message());
    const std::string name = system_name();
    EXPECT_EQ(str(c->greeting()), (name.empty() ? std::string("localhost") : name) + " ESMTP ready");
    EXPECT_TRUE(c->quit());
    r.stop();
}

// APOP's timestamp, <pid.n.ms@host>, the host the system's name or
// "localhost" (RFC 1939 section 7)
TEST(NetHostNameReads_Tests, TheApopBannerIsTheSystemsName) {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::pop3::server srv;
    srv.backend = mail;
    srv.apop_secret = [](const sgcl::string&) -> optional<sgcl::string> {
        return sgcl::string("secret");
    };
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    auto serving = async::spawn(srv.async_serve(*l));
    net::pop3::client::options o;
    o.security = net::pop3::security::none;
    auto c = net::pop3::client::connect(l->local_endpoint().to_string(), o);
    ASSERT_TRUE(c) << str(c.error().message());
    const std::string name = system_name();
    const std::string greeting = str(c->greeting());
    const std::string tail = "@" + (name.empty() ? std::string("localhost") : name) + ">";
    EXPECT_TRUE(greeting.size() >= tail.size() && greeting.compare(greeting.size() - tail.size(), tail.size(), tail) == 0) << greeting;
    EXPECT_TRUE(c->close());
    srv.close();
    (void)serving.wait();
}

// sysName (RFC 3418): the system's name, empty when the call fails
TEST(NetHostNameReads_Tests, TheAgentsSysNameIsTheSystemsName) {
    net::snmp::agent agent;
    agent.users = {net::snmp::user{.name = "noauth"}};
    auto bound = net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(bound);
    const std::string at = "127.0.0.1:" + std::to_string(bound->local_endpoint().port());
    auto served = async::spawn(agent.async_serve(*bound));
    net::snmp::options o;
    o.user = net::snmp::user{.name = "noauth"};
    o.timeout = 10 * second;   // a net under load, never the measure
    auto c = net::snmp::client::connect(sgcl::string(at), o);
    ASSERT_TRUE(c) << str(c.error().message());
    auto v = c->get(net::snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_TRUE(v) << str(v.error().message());
    ASSERT_TRUE(v->as_text());
    EXPECT_EQ(std::string(v->as_text()->as_string_view()), system_name());
    agent.close();
    (void)served.wait();
}

// %l and %L (ssh_config(5), TOKENS): the local host name and its first label
TEST(NetHostNameReads_Tests, TheSshTokensAreTheSystemsName) {
    auto cfg = net::ssh::config::parse("Host h\n  IdentityFile /keys/%l/%L\n");
    ASSERT_TRUE(cfg) << str(cfg.error().message());
    auto h = cfg->resolve("h");
    ASSERT_TRUE(h) << str(h.error().message());
    ASSERT_EQ(h->identity_files.size(), 1u);
    const std::string name = system_name();
    EXPECT_EQ(str(h->identity_files[0]), "/keys/" + name + "/" + first_label(name));
}

// The resolver's host name, the whole buffer of 256 bytes; a resolv.conf
// without a search line takes its domain as the search list (resolv.conf(5))
TEST(NetHostNameReads_Tests, TheResolversHostNameIsTheSystemsName) {
    const std::string name = system_name_whole();
    EXPECT_EQ(net::detail::host_name(), name);
    const auto conf = net::detail::parse_resolv_conf("nameserver 127.0.0.1\n", net::detail::host_name());
    const size_t dot = name.find('.');
    if (dot != std::string::npos && dot + 1 < name.size() && name.substr(dot + 1) != ".") {
        ASSERT_EQ(conf.search.size(), 1u);
        EXPECT_EQ(conf.search[0], net::detail::resolv_rooted(name.substr(dot + 1)));
    } else {
        EXPECT_TRUE(conf.search.empty());
    }
}
