//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rows of the rules lint's G2 in ssh (package 1213, DESIGN 545, 1213),
// loops now: a configuration's Include read and evaluated through the files
// open, 16 Includes deep as ssh's READCONF_MAX_DEPTH, on a thread of exactly
// 128 KB (tests/common/small_stack.h), and refused one past them; ProxyJump's
// chain through the hops' own configuration, followed 8 hops past the first,
// the hops in their order, and a chain past them refused before anything is
// dialled (DESIGN 1485).
#include <tests/net/ssh/helpers.h>
#include <tests/common/small_stack.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

// c1 includes c2 ... c17: the Include of c16 is the 16th below the text and
// reads c17; an Include in c17 is refused. Each file's Include stands first,
// its Host block after it, so that resolving h17 evaluates all 17 files
TEST(SshRecursionRows, IncludesAtTheLimitOnASmallStack) {
    auto dir = temp_dir("include_rows");
    auto chain = [&](bool past) {
        for (int k = 1; k <= 17; ++k) {
            std::ofstream f(dir / ("c" + std::to_string(k) + ".conf"));
            if (k < 17 || past) {
                f << "Include " << (dir / ("c" + std::to_string(k + 1) + ".conf")).string() << "\n";
            }
            f << "Host h" << k << "\n  Port " << (1000 + k) << "\n";
        }
        std::ofstream(dir / "c18.conf") << "Host h18\n  Port 1018\n";
    };
    const std::string text16 = "Include " + (dir / "c1.conf").string() + "\nHost top\n  Port 999\n";
    int port17 = 0, port1 = 0, top = 0;
    bool ok = false, refused_ok = true;
    std::string why;
    chain(false);
    small_stack::on_stack([&] {
        auto c = ssh::config::parse(sgcl::string(text16));
        ok = bool(c);
        if (c) {
            port17 = c->resolve(sgcl::string("h17")).value().port;
            port1 = c->resolve(sgcl::string("h1")).value().port;
            top = c->resolve(sgcl::string("top")).value().port;
        }
    }, 128 * 1024);
    chain(true);
    small_stack::on_stack([&] {
        auto c = ssh::config::parse(sgcl::string(text16));
        refused_ok = bool(c);
        if (!c) {
            why = text(c.error().message());
        }
    }, 128 * 1024);
    EXPECT_TRUE(ok);
    EXPECT_EQ(port17, 1017);
    EXPECT_EQ(port1, 1001);
    EXPECT_EQ(top, 999);
    EXPECT_FALSE(refused_ok);
    EXPECT_NE(why.find((dir / "c17.conf").string() + ":1: Include nested too deep"), std::string::npos) << why;
    std::filesystem::remove_all(dir);
}

// An Include inside a Host block that does not apply is not evaluated,
// whatever its files hold; one in a block that applies is, in its place
TEST(SshRecursionRows, IncludesEvaluatedWhereTheyStand) {
    auto dir = temp_dir("include_rows_where");
    std::ofstream(dir / "inner.conf") << "Host *\n  User from-inner\n";
    std::ofstream(dir / "outer.conf") << "Include " << (dir / "inner.conf").string() << "\nUser from-outer\n";
    auto c = ssh::config::parse(sgcl::string("Host a\n  Include " + (dir / "outer.conf").string() + "\nHost *\n  User last\n"));
    ASSERT_TRUE(c);
    EXPECT_EQ(c->resolve(sgcl::string("a")).value().user, "from-inner");
    EXPECT_EQ(c->resolve(sgcl::string("b")).value().user, "last");
    std::filesystem::remove_all(dir);
}

// target ProxyJumps h0, h(k) ProxyJumps h(k + 1) up to h8, which names none,
// each hop the same jump server: h0 to h8 are followed (8 hops past the
// first). The connection goes through h8 first, then h7 ... h0, the target
// last: nine channels asked of the jump server, eight to the jump server
// itself, the last to the target
TEST(SshRecursionRows, ProxyJumpChainFollowedEightHops) {
    std::vector<std::string> asked;
    std::mutex m;
    net::ssh::server js = echo_server();
    js.allow_direct_tcpip = [&](const sgcl::string&, const sgcl::string& host, uint16_t port) {
        std::lock_guard g(m);
        asked.push_back(text(host) + ":" + std::to_string(port));
        return true;
    };
    LocalServer j(js);
    LocalServer target(echo_server());
    std::string text_ = "Host target\n  HostName 127.0.0.1\n  Port " + std::to_string(target.port) + "\n  ProxyJump h0\n";
    for (int k = 0; k <= 8; ++k) {
        text_ += "Host h" + std::to_string(k) + "\n  HostName 127.0.0.1\n  Port " + std::to_string(j.port) + "\n";
        if (k < 8) {
            text_ += "  ProxyJump h" + std::to_string(k + 1) + "\n";
        }
    }
    text_ += "Host *\n  User user\n";
    auto cfg = ssh::config::parse(sgcl::string(text_));
    ASSERT_TRUE(cfg);
    auto o = client_options();
    o.user = sgcl::string();
    o.timeout = 60 * second;   // a net (RULES, tests under load), not a measure
    auto c = net::ssh::client::connect(sgcl::string("target"), *cfg, o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(text(c->run(sgcl::string("through nine"))->out), "cmd=through nine sub= in=");
    EXPECT_TRUE(c->close());
    std::lock_guard g(m);
    ASSERT_EQ(asked.size(), 9u);
    for (size_t i = 0; i < 8; ++i) {
        EXPECT_EQ(asked[i], "127.0.0.1:" + std::to_string(j.port)) << i;
    }
    EXPECT_EQ(asked[8], "127.0.0.1:" + std::to_string(target.port));
}

// The same chain with h8 naming a further ProxyJump (h9): past the limit,
// the attempt ends with invalid_ssh_config naming h8 and the chain's limit,
// and nothing is dialled: no login and no channel on the jump server, none on
// h8's own server (the 9th hop's address, which a dropped ProxyJump would
// have dialled from this host, the configuration reaching it only through h9),
// none on the target
TEST(SshRecursionRows, ProxyJumpChainPastEightHopsDialsNothing) {
    std::atomic<int> jump_logins{0}, jump_channels{0}, ninth_logins{0}, target_logins{0};
    auto counting = [](std::atomic<int>& n) {
        net::ssh::server s = echo_server();
        s.check_public_key = [&n](const sgcl::string&, const net::ssh::public_key&) {
            ++n;
            return true;
        };
        return s;
    };
    net::ssh::server js = counting(jump_logins);
    js.allow_direct_tcpip = [&](const sgcl::string&, const sgcl::string&, uint16_t) {
        ++jump_channels;
        return true;
    };
    LocalServer j(js);
    LocalServer ninth(counting(ninth_logins));
    LocalServer target(counting(target_logins));
    std::string text_ = "Host target\n  HostName 127.0.0.1\n  Port " + std::to_string(target.port) + "\n  ProxyJump h0\n";
    for (int k = 0; k <= 9; ++k) {
        text_ += "Host h" + std::to_string(k) + "\n  HostName 127.0.0.1\n  Port " + std::to_string(k == 8 ? ninth.port : j.port) + "\n  ProxyJump h" + std::to_string(k + 1) + "\n";
    }
    text_ += "Host *\n  User user\n";
    auto cfg = ssh::config::parse(sgcl::string(text_));
    ASSERT_TRUE(cfg);
    auto o = client_options();
    o.user = sgcl::string();
    o.timeout = 60 * second;   // a net (RULES, tests under load), not a measure
    auto c = net::ssh::client::connect(sgcl::string("target"), *cfg, o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), net::errc::invalid_ssh_config);
    const std::string why = text(c.error().message());
    EXPECT_NE(why.find("h8: hop 9 of the chain names a further ProxyJump"), std::string::npos) << why;
    EXPECT_NE(why.find("9 hops in all"), std::string::npos) << why;
    EXPECT_EQ(jump_logins.load(), 0);
    EXPECT_EQ(jump_channels.load(), 0);
    EXPECT_EQ(ninth_logins.load(), 0);
    EXPECT_EQ(target_logins.load(), 0);
}
