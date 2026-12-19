//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ssh::config (ssh_config(5)) and the connections it describes: the
// parse and its refusals, Host and Match blocks, the first value winning,
// patterns, Include, the tokens; every resolution checked against the
// system's `ssh -G -F file host` (skipped without /usr/bin/ssh); jumps
// (options::jump and ProxyJump, two hops, a refused hop, a bad one) and
// ProxyCommand (/usr/bin/nc) to the module's own servers on the loopback.
#include <tests/net/ssh/helpers.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

namespace {
    ssh::config parsed(const std::string& text) {
        auto c = ssh::config::parse(sgcl::string(text));
        EXPECT_TRUE(c) << (c ? std::string() : sgcl_ssh_test::text(c.error().message()));
        return c ? *c : ssh::config();
    }

    io::error refused(const std::string& text) {
        auto c = ssh::config::parse(sgcl::string(text), sgcl::string("t"));
        EXPECT_FALSE(c) << text;
        return c ? io::error() : c.error();
    }

    std::string joined(const vector<sgcl::string>& v) {
        std::string out;
        for (auto& s : v) {
            if (!out.empty()) {
                out += ',';
            }
            out += text(s);
        }
        return out;
    }

    std::string home() {
        const char* h = std::getenv("HOME");
        return h ? h : "";
    }

    // `ssh -G -F file host`: keyword -> the values in order
    std::map<std::string, std::vector<std::string>> ssh_g(const std::string& file, const std::string& host) {
        std::map<std::string, std::vector<std::string>> out;
        std::string all = shell("/usr/bin/ssh -G -F '" + file + "' '" + host + "' </dev/null 2>/dev/null");
        size_t at = 0;
        while (at < all.size()) {
            size_t end = all.find('\n', at);
            if (end == std::string::npos) {
                end = all.size();
            }
            std::string line = all.substr(at, end - at);
            at = end + 1;
            size_t sp = line.find(' ');
            if (sp != std::string::npos) {
                out[line.substr(0, sp)].push_back(line.substr(sp + 1));
            }
        }
        return out;
    }
}

// No lines: the name as asked for, port 22, the local user, nothing else
TEST(SshConfig, Empty) {
    for (const ssh::config& c : {ssh::config(), parsed(""), parsed("\n\n# only a comment\n   \n")}) {
        auto h = c.resolve(sgcl::string("example.com")).value();
        EXPECT_EQ(h.host, "example.com");
        EXPECT_EQ(h.host_name, "example.com");
        EXPECT_EQ(h.port, 22);
        EXPECT_EQ(text(h.user), user_name());
        EXPECT_TRUE(h.identity_files.empty());
        EXPECT_TRUE(h.proxy_jump.empty());
        EXPECT_TRUE(h.proxy_command.empty());
        EXPECT_TRUE(h.values.empty());
        EXPECT_FALSE(h.value(sgcl::string("Port")));
    }
    // an empty name resolves to itself
    auto e = ssh::config().resolve(sgcl::string("")).value();
    EXPECT_EQ(e.host_name, "");
    // a copy shares the lines read
    ssh::config a = parsed("Host x\n  Port 7\n");
    ssh::config b = a;
    EXPECT_EQ(b.resolve(sgcl::string("x")).value().port, 7);
    ssh::config moved = std::move(a);
    EXPECT_EQ(moved.resolve(sgcl::string("x")).value().port, 7);
}

// The first value obtained wins; Host patterns, negation, comma lists,
// case; IdentityFile gathers every one
TEST(SshConfig, HostBlocksAndTheFirstValue) {
    auto c = parsed("# top\n"
                    "Port 2000\n"
                    "Host web? !web9 db.example.COM cache-*\n"
                    "  HostName %h.internal\n"
                    "  User alice\n"
                    "  Port 2222\n"
                    "  IdentityFile ~/.ssh/a\n"
                    "Host *\n"
                    "  User nobody\n"
                    "  IdentityFile /keys/b_%r\n"
                    "  ServerAliveInterval 30\n"
                    "  serveraliveinterval 99\n");
    auto w = c.resolve(sgcl::string("web1")).value();
    EXPECT_EQ(w.host, "web1");
    EXPECT_EQ(w.host_name, "web1.internal");
    EXPECT_EQ(w.user, "alice");
    EXPECT_EQ(w.port, 2000);   // the top line came first
    ASSERT_EQ(w.identity_files.size(), 2u);
    EXPECT_EQ(text(w.identity_files[0]), home() + "/.ssh/a");
    EXPECT_EQ(w.identity_files[1], "/keys/b_alice");
    EXPECT_EQ(w.value(sgcl::string("ServerAliveInterval")), "30");
    EXPECT_EQ(w.value(sgcl::string("serveraliveinterval")), "30");
    EXPECT_EQ(w.value(sgcl::string("port")), "2000");
    EXPECT_FALSE(w.value(sgcl::string("Ciphers")));
    // negated: none of the block
    auto n = c.resolve(sgcl::string("web9")).value();
    EXPECT_EQ(n.host_name, "web9");
    EXPECT_EQ(n.user, "nobody");
    // a Host pattern counts case, against the name as given (ssh's match_pattern); the HostName comes out in lower case
    EXPECT_EQ(c.resolve(sgcl::string("db.example.COM")).value().user, "alice");
    EXPECT_EQ(c.resolve(sgcl::string("DB.example.com")).value().user, "nobody");
    EXPECT_EQ(c.resolve(sgcl::string("Web1")).value().host_name, "web1");
    EXPECT_EQ(c.resolve(sgcl::string("WEB1")).value().host, "WEB1");
    EXPECT_EQ(c.resolve(sgcl::string("cache-eu-1")).value().user, "alice");
    // a comma in a Host line is part of its pattern (a Match argument is a list)
    auto commas = parsed("Host a,b\n  Port 1\nMatch host c,d\n  Port 2\n");
    EXPECT_EQ(commas.resolve(sgcl::string("a")).value().port, 22);
    EXPECT_EQ(commas.resolve(sgcl::string("a,b")).value().port, 1);
    EXPECT_EQ(commas.resolve(sgcl::string("d")).value().port, 2);
    EXPECT_EQ(c.resolve(sgcl::string("web10")).value().user, "nobody");   // ? is one character
    // user@host names the user, over User
    auto u = c.resolve(sgcl::string("root@web1")).value();
    EXPECT_EQ(u.user, "root");
    EXPECT_EQ(u.host, "web1");
    EXPECT_EQ(u.identity_files[1], "/keys/b_root");
    auto at = c.resolve(sgcl::string("a@b@web1")).value();   // the last @ splits
    EXPECT_EQ(at.user, "a@b");
    EXPECT_EQ(at.host, "web1");
}

// '=' between the keyword and the value, quotes, escapes, CRLF, tabs,
// trailing comments, a keyword ssh does not know
TEST(SshConfig, LineForms) {
    auto c = parsed("Host=quoted\r\n"
                    "\tHostName = \"name with space\"\r\n"
                    "\tUser=\"a\\\"b\"\r\n"
                    "\tProxyCommand  sh -c \"nc %h %p\"   \r\n"
                    "\tSomethingNew  one two # comment\r\n"
                    "\tIdentityFile \"/a b/k\" \r\n");
    auto h = c.resolve(sgcl::string("quoted")).value();
    EXPECT_EQ(h.host_name, "name with space");
    EXPECT_EQ(h.user, "a\"b");
    EXPECT_EQ(h.proxy_command, "sh -c \"nc name with space 22\"");
    EXPECT_EQ(h.value(sgcl::string("somethingnew")), "one two # comment");
    ASSERT_EQ(h.identity_files.size(), 1u);
    EXPECT_EQ(h.identity_files[0], "/a b/k");
    // the values as written, in order of their first appearance
    ASSERT_EQ(h.values.size(), 5u);
    EXPECT_EQ(h.values[0].first, "hostname");
    EXPECT_EQ(h.values[0].second, "\"name with space\"");
}

// Every refusal names the file and the line
TEST(SshConfig, Refusals) {
    struct Case {
        const char* text;
        const char* where;
    };
    for (Case k : {Case{"Host\n", "t:1"}, Case{"\n\nMatch\n", "t:3"}, Case{"Match bogus x\n", "t:1"}, Case{"Match host\n", "t:1"},
                   Case{"Match all user\n", "t:1"}, Case{"Port\n", "t:1"}, Case{"Port 0\n", "t:1"}, Case{"Port 65536\n", "t:1"},
                   Case{"Port 22a\n", "t:1"}, Case{"Port 123456\n", "t:1"}, Case{"Port -1\n", "t:1"}, Case{"User \"open\n", "t:1"},
                   Case{"Include\n", "t:1"}, Case{"# fine\nHostName\n", "t:2"}}) {
        SCOPED_TRACE(k.text);
        auto e = refused(k.text);
        EXPECT_EQ(e.code(), net::errc::invalid_ssh_config);
        EXPECT_NE(text(e.message()).find(k.where), std::string::npos) << text(e.message());
    }
    // the accepted edges
    EXPECT_EQ(parsed("Port 65535\n").resolve(sgcl::string("x")).value().port, 65535);
    EXPECT_EQ(parsed("Port 1\n").resolve(sgcl::string("x")).value().port, 1);
    EXPECT_TRUE(ssh::config::parse(sgcl::string("Match all\nMatch !all\nMatch canonical final\nMatch exec \"true\"\n")));
}

// Match: all, host (after HostName), originalhost, user, localuser,
// negation, canonical and exec never matching, final
TEST(SshConfig, Match) {
    const std::string me = user_name();
    auto c = parsed("Host short\n"
                    "  HostName long.example.com\n"
                    "Match host *.example.com\n"
                    "  Port 1001\n"
                    "Match originalhost short\n"
                    "  User from-original\n"
                    "Match user root\n"
                    "  IdentityFile /root-key\n"
                    "Match localuser " +
                    me +
                    " !host nothing\n"
                    "  ServerAliveInterval 7\n"
                    "Match exec true\n"
                    "  ConnectTimeout 1\n"
                    "Match canonical\n"
                    "  ConnectTimeout 2\n"
                    "Match !canonical final\n"
                    "  ConnectTimeout 3\n"
                    "Match all\n"
                    "  Compression yes\n");
    auto h = c.resolve(sgcl::string("short")).value();
    EXPECT_EQ(h.host_name, "long.example.com");
    EXPECT_EQ(h.port, 1001);
    EXPECT_EQ(h.user, "from-original");
    EXPECT_TRUE(h.identity_files.empty());
    EXPECT_EQ(h.value(sgcl::string("ServerAliveInterval")), "7");
    EXPECT_EQ(h.value(sgcl::string("ConnectTimeout")), "3");
    EXPECT_EQ(h.value(sgcl::string("compression")), "yes");
    auto r = c.resolve(sgcl::string("root@other")).value();
    EXPECT_EQ(r.port, 22);
    ASSERT_EQ(r.identity_files.size(), 1u);
    EXPECT_EQ(r.identity_files[0], "/root-key");
}

// ProxyJump: the hops in order, ssh:// dropped, none; the first of
// ProxyJump and ProxyCommand wins; the tokens of ProxyCommand
TEST(SshConfig, ProxyJumpAndProxyCommand) {
    auto c = parsed("Host a\n"
                    "  ProxyJump bob@bastion:2200,ssh://j2,[::1]:22\n"
                    "  ProxyCommand nc x 1\n"
                    "Host b\n"
                    "  ProxyCommand nc %h %p %r %n %%\n"
                    "  ProxyJump j\n"
                    "  User u\n"
                    "  Port 99\n"
                    "Host c\n"
                    "  ProxyJump none\n"
                    "Host *\n"
                    "  ProxyJump late\n");
    auto a = c.resolve(sgcl::string("a")).value();
    EXPECT_EQ(joined(a.proxy_jump), "bob@bastion:2200,j2,[::1]:22");
    EXPECT_TRUE(a.proxy_command.empty());
    auto b = c.resolve(sgcl::string("b")).value();
    EXPECT_TRUE(b.proxy_jump.empty());
    EXPECT_EQ(b.proxy_command, "nc b 99 u b %");
    auto n = c.resolve(sgcl::string("c")).value();
    EXPECT_TRUE(n.proxy_jump.empty());
    EXPECT_TRUE(n.proxy_command.empty());
    EXPECT_EQ(joined(c.resolve(sgcl::string("d")).value().proxy_jump), "late");
}

// Include: absolute paths, globbed in order, applied where it stands (in
// a Host block only when the block applies), its own Host lines; a file
// including itself refused past 16 levels; no match includes nothing
TEST(SshConfig, Include) {
    auto dir = temp_dir("config_include");
    std::ofstream(dir / "10-a.conf") << "Host inc\n  User from-a\n";
    std::ofstream(dir / "20-b.conf") << "Host inc\n  User from-b\n  Port 2020\n";
    std::ofstream(dir / "guarded.conf") << "Port 3030\n";
    std::ofstream(dir / "self.conf") << "Include " << (dir / "self.conf").string() << "\n";
    auto c = parsed("Include " + (dir / "*-?.conf").string() + "\n"
                    "Host guarded\n"
                    "  Include " + (dir / "guarded.conf").string() + "\n"
                    "Include " + (dir / "nothing-*.conf").string() + "\n");
    auto i = c.resolve(sgcl::string("inc")).value();
    EXPECT_EQ(i.user, "from-a");
    EXPECT_EQ(i.port, 2020);
    EXPECT_EQ(c.resolve(sgcl::string("guarded")).value().port, 3030);
    EXPECT_EQ(c.resolve(sgcl::string("other")).value().port, 22);
    auto deep = ssh::config::parse(sgcl::string("Include " + (dir / "self.conf").string() + "\n"));
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().code(), net::errc::invalid_ssh_config);
    EXPECT_NE(text(deep.error().message()).find("too deep"), std::string::npos);
    // load(path): the file; an error when it cannot be read
    std::ofstream(dir / "main") << "Host m\n  Port 4040\n";
    auto l = ssh::config::load(sgcl::string((dir / "main").string()));
    ASSERT_TRUE(l);
    EXPECT_EQ(l->resolve(sgcl::string("m")).value().port, 4040);
    auto missing = ssh::config::load(sgcl::string((dir / "missing").string()));
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), std::errc::no_such_file_or_directory);
    // the user's: a configuration (empty when there is none); it parses or reports
    auto mine = ssh::config::load();
    if (mine) {
        (void)mine->resolve(sgcl::string("example.com")).value();
    }
    std::filesystem::remove_all(dir);
}

// The tokens of IdentityFile: %d %u %r %h %n %p %%, ~ at the start only
TEST(SshConfig, Tokens) {
    auto c = parsed("Host t\n"
                    "  HostName real.example\n"
                    "  User remote\n"
                    "  Port 2022\n"
                    "  IdentityFile %d/k_%u_%r_%h_%n_%p_%%_%z\n"
                    "  IdentityFile /x/~/y\n"
                    "  IdentityFile k%\n");
    auto h = c.resolve(sgcl::string("t")).value();
    ASSERT_EQ(h.identity_files.size(), 3u);
    EXPECT_EQ(text(h.identity_files[0]), home() + "/k_" + user_name() + "_remote_real.example_t_2022_%_%z");
    EXPECT_EQ(h.identity_files[1], "/x/~/y");
    EXPECT_EQ(h.identity_files[2], "k%");
}

// The resolutions of several configurations against `ssh -G`
TEST(SshConfig, SameAsSshG) {
    if (!have("/usr/bin/ssh")) {
        GTEST_SKIP() << "no /usr/bin/ssh";
    }
    auto dir = temp_dir("config_g");
    const std::string me = user_name();
    struct Case {
        std::string text;
        std::vector<std::string> hosts;
    };
    std::vector<Case> cases = {
        {"Host web*\n  HostName %h.example.com\n  User alice\n  Port 2222\n  ProxyJump bob@bastion:2200,ssh://j2\nHost *\n  User nobody\n  ProxyCommand nc %h %p\n",
         {"web1", "other", "carol@web2", "WEB3"}},
        {"Port 2000\nHost a !ab a*\n  User x\nHost ab\n  HostName ab.internal\nMatch host *.internal\n  Port 3000\n  User internal\n",
         {"a", "ab", "abc", "zz"}},
        {"Host short\n  HostName long.example.com\nMatch originalhost short\n  User orig\nMatch host long.*\n  Port 1001\nMatch user orig\n  ProxyJump j9\n",
         {"short", "long.example.com", "orig@x"}},
        {"Match localuser " + me + "\n  User lu\nMatch !localuser " + me + "\n  User notlu\nMatch all\n  Port 4\n", {"h"}},
        {"Host=eq\n  HostName=\"eq.example\"\n  Port = 23\nHost c1,c2\n  ProxyJump none\n  ProxyCommand nc 1 2\nHost *\n  ProxyJump j\n", {"eq", "c1", "c3"}},
    };
    for (size_t i = 0; i < cases.size(); ++i) {
        const std::string file = (dir / ("c" + std::to_string(i))).string();
        std::ofstream(file) << cases[i].text;
        auto c = ssh::config::load(sgcl::string(file));
        ASSERT_TRUE(c) << text(c.error().message());
        for (auto& host : cases[i].hosts) {
            SCOPED_TRACE(cases[i].text + " / " + host);
            auto g = ssh_g(file, host);
            ASSERT_FALSE(g.empty());
            auto h = c->resolve(sgcl::string(host)).value();
            EXPECT_EQ(text(h.host_name), g["hostname"].at(0));
            EXPECT_EQ(text(h.user), g["user"].at(0));
            EXPECT_EQ(std::to_string(h.port), g["port"].at(0));
            EXPECT_EQ(joined(h.proxy_jump), g.count("proxyjump") ? g["proxyjump"][0] : "");
            if (g.count("proxycommand")) {
                // ssh -G prints it before the tokens: compare with ours expanded the same way
                std::string raw = g["proxycommand"][0];
                std::string want;
                for (size_t k = 0; k < raw.size(); ++k) {
                    if (raw[k] == '%' && k + 1 < raw.size() && raw[k + 1] == 'h') {
                        want += text(h.host_name);
                        ++k;
                    } else if (raw[k] == '%' && k + 1 < raw.size() && raw[k + 1] == 'p') {
                        want += std::to_string(h.port);
                        ++k;
                    } else {
                        want += raw[k];
                    }
                }
                EXPECT_EQ(text(h.proxy_command), want);
            } else {
                EXPECT_TRUE(h.proxy_command.empty());
            }
        }
    }
    std::filesystem::remove_all(dir);
}

// options::jump: the target reached through one hop and through two, each
// hop asked for the next by direct-tcpip; the hops closed with the client
TEST(SshJump, OptionsJump) {
    std::mutex m;
    std::vector<std::string> asked;
    auto jump_server = [&]() {
        net::ssh::server srv = echo_server();
        srv.allow_direct_tcpip = [&](const sgcl::string& user, const sgcl::string& host, uint16_t port) {
            std::lock_guard g(m);
            asked.push_back(text(user) + "@" + text(host) + ":" + std::to_string(port));
            return true;
        };
        return srv;
    };
    LocalServer j1(jump_server());
    LocalServer j2(jump_server());
    LocalServer target(echo_server());
    auto o = client_options();
    o.jump = {j1.address()};
    auto c = net::ssh::client::connect(target.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    auto r = c->run(sgcl::string("through one"));
    ASSERT_TRUE(r);
    EXPECT_EQ(text(r->out), "cmd=through one sub= in=");
    ASSERT_EQ(asked.size(), 1u);
    EXPECT_EQ(asked[0], "user@127.0.0.1:" + std::to_string(target.port));
    EXPECT_TRUE(c->close());
    asked.clear();
    // two hops, the second with its own user
    o.jump = {j1.address(), sgcl::string("user@127.0.0.1:" + std::to_string(j2.port))};
    auto c2 = net::ssh::client::connect(target.address(), o);
    ASSERT_TRUE(c2) << text(c2.error().message());
    EXPECT_EQ(text(c2->run(sgcl::string("two"))->out), "cmd=two sub= in=");
    ASSERT_EQ(asked.size(), 2u);
    EXPECT_EQ(asked[0], "user@127.0.0.1:" + std::to_string(j2.port));
    EXPECT_EQ(asked[1], "user@127.0.0.1:" + std::to_string(target.port));
    EXPECT_TRUE(c2->close());
    EXPECT_TRUE(c2->is_closed());
    // the task form
    o.jump = {j1.address()};
    auto t = async::spawn(net::ssh::client::async_connect(target.address(), o));
    auto c3 = t.wait();
    ASSERT_TRUE(c3) << text(c3.error().message());
    EXPECT_TRUE(c3->close());
}

// A hop that refuses, a hop nobody listens on, a hop that cannot be parsed
TEST(SshJump, Failures) {
    net::ssh::server no_forwarding = echo_server();   // allow_direct_tcpip not set: refused
    LocalServer j(no_forwarding);
    LocalServer target(echo_server());
    auto o = client_options();
    o.timeout = 30 * second;   // a net (RULES, tests under load), not a measure
    o.jump = {j.address()};
    auto c = net::ssh::client::connect(target.address(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), net::errc::ssh_channel_refused);
    o.jump = {sgcl::string("127.0.0.1:" + std::to_string(free_port()))};
    EXPECT_FALSE(net::ssh::client::connect(target.address(), o));
    for (const char* bad : {"", "user@", "h:0", "h:65536", "h:x", "::1", "[::1", "[::1]x", "h:123456"}) {
        SCOPED_TRACE(bad);
        o.jump = {sgcl::string(bad)};
        auto b = net::ssh::client::connect(target.address(), o);
        ASSERT_FALSE(b);
        EXPECT_EQ(b.error().code(), net::errc::invalid_address);
    }
}

// connect(host, config): HostName, Port, User and ProxyJump from the
// configuration, each hop resolved by it too; ProxyCommand through nc
TEST(SshJump, ConnectByConfig) {
    std::vector<std::string> asked;
    std::mutex m;
    net::ssh::server js = echo_server();
    js.allow_direct_tcpip = [&](const sgcl::string& user, const sgcl::string& host, uint16_t port) {
        std::lock_guard g(m);
        asked.push_back(text(user) + "@" + text(host) + ":" + std::to_string(port));
        return true;
    };
    LocalServer j(js);
    LocalServer target(echo_server());
    auto cfg = parsed("Host target\n"
                      "  HostName 127.0.0.1\n"
                      "  Port " + std::to_string(target.port) + "\n"
                      "  ProxyJump bastion\n"
                      "Host bastion\n"
                      "  HostName 127.0.0.1\n"
                      "  Port " + std::to_string(j.port) + "\n"
                      "Host direct\n"
                      "  HostName 127.0.0.1\n"
                      "  Port " + std::to_string(target.port) + "\n"
                      "Host piped\n"
                      "  HostName 127.0.0.1\n"
                      "  Port " + std::to_string(target.port) + "\n"
                      "  ProxyCommand /usr/bin/nc %h %p\n"
                      "Host chained\n"
                      "  HostName 127.0.0.1\n"
                      "  Port " + std::to_string(target.port) + "\n"
                      "  ProxyJump hop2\n"
                      "Host hop2\n"
                      "  HostName 127.0.0.1\n"
                      "  Port " + std::to_string(j.port) + "\n"
                      "  ProxyJump bastion\n"
                      "Host *\n"
                      "  User user\n");
    auto o = client_options();
    o.user = sgcl::string();   // the configuration's
    auto d = net::ssh::client::connect(sgcl::string("direct"), cfg, o);
    ASSERT_TRUE(d) << text(d.error().message());
    EXPECT_EQ(d->user(), "user");
    EXPECT_TRUE(d->close());
    auto c = net::ssh::client::connect(sgcl::string("target"), cfg, o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(text(c->run(sgcl::string("by config"))->out), "cmd=by config sub= in=");
    ASSERT_EQ(asked.size(), 1u);
    EXPECT_EQ(asked[0], "user@127.0.0.1:" + std::to_string(target.port));
    EXPECT_TRUE(c->close());
    // the first hop's own ProxyJump honoured: bastion, then hop2, then the target
    asked.clear();
    auto ch = net::ssh::client::connect(sgcl::string("chained"), cfg, o);
    ASSERT_TRUE(ch) << text(ch.error().message());
    ASSERT_EQ(asked.size(), 2u);
    EXPECT_EQ(asked[0], "user@127.0.0.1:" + std::to_string(j.port));
    EXPECT_EQ(asked[1], "user@127.0.0.1:" + std::to_string(target.port));
    EXPECT_TRUE(ch->close());
    // options::jump overrides the configuration's
    asked.clear();
    o.jump = {sgcl::string("bastion")};
    auto ov = net::ssh::client::connect(sgcl::string("direct"), cfg, o);
    ASSERT_TRUE(ov) << text(ov.error().message());
    EXPECT_EQ(asked.size(), 1u);
    EXPECT_TRUE(ov->close());
    o.jump.clear();
    // ProxyCommand
    if (have("/usr/bin/nc")) {
        auto p = net::ssh::client::connect(sgcl::string("piped"), cfg, o);
        ASSERT_TRUE(p) << text(p.error().message());
        EXPECT_EQ(text(p->run(sgcl::string("piped"))->out), "cmd=piped sub= in=");
        EXPECT_TRUE(p->close());
    }
    // a ProxyCommand that exits at once: the handshake fails, nothing hangs
    auto bad = parsed("Host x\n  ProxyCommand /usr/bin/false\n");
    o.timeout = 30 * second;   // a net (RULES, tests under load), not a measure
    EXPECT_FALSE(net::ssh::client::connect(sgcl::string("x"), bad, o));
    // options::user wins over user@host and the configuration's, as ssh -l over user@
    o.user = sgcl::string("someone");
    auto named = net::ssh::client::connect(sgcl::string("user@direct"), cfg, o);
    ASSERT_TRUE(named) << text(named.error().message());
    EXPECT_EQ(named->user(), "someone");
    EXPECT_TRUE(named->close());
}

// fix-ssh-pattern: a Host or Match pattern against a name as it was matched
// before, a backtracking to the last '*' at each failure (src/net/ssh/config.cpp
// at 194ce00a0), the model of the tests below
namespace {
bool model_glob_match(std::string_view s, std::string_view p, bool fold) {
        size_t si = 0, pi = 0, star = std::string_view::npos, back = 0;
        auto eq = [fold](char a, char b) {
            return fold ? std::tolower(uint8_t(a)) == std::tolower(uint8_t(b)) : a == b;
        };
        while (si < s.size()) {
            if (pi < p.size() && (p[pi] == '?' || (p[pi] != '*' && eq(p[pi], s[si])))) {
                ++si;
                ++pi;
            } else if (pi < p.size() && p[pi] == '*') {
                star = pi++;
                back = si;
            } else if (star != std::string_view::npos) {
                pi = star + 1;
                si = ++back;
            } else {
                return false;
            }
        }
        while (pi < p.size() && p[pi] == '*') {
            ++pi;
        }
        return pi == p.size();
    }

}

// fix-ssh-pattern (the DoS found by fix-glob-dos): "*" + "a" x k + "b"
// against a name of n "a" was tried from each byte of the name to the "b":
// k x n steps. Past 4 steps a byte of the two that the backtracking goes over
// again, the parts between the '*' are matched in place: linear, counted as
// the processor's instructions with the pattern and the name growing
// together (the old ratio at 4n: 16); a '?' in the part looked for (two
// blocks), and case not counted
TEST(SshConfig, PatternAgainstALongNameIsLinear) {
    struct Input {
        std::string name, pattern;
    };
    auto gen = [](const char* front, const char* back) {
        return [=](size_t n) { return Input{std::string(n, 'a'), front + std::string(n / 4, 'a') + back}; };
    };
    auto counted = [](const Input& in) { return ssh::detail::glob_match(in.name, in.pattern, false); };
    auto folded = [](const Input& in) { return ssh::detail::glob_match(in.name, in.pattern, true); };
    const linearity::Options o{.n = 2000, .max_n = 1u << 20};
    EXPECT_LINEAR(gen("*", "b"), counted, o);
    EXPECT_LINEAR(gen("*a?", "b*"), counted, o);
    EXPECT_LINEAR(gen("*A", "B*A"), folded, o);
    // the answers: the part found, and not
    const std::string k(1000, 'a'), a3(3000, 'a');
    EXPECT_TRUE(ssh::detail::glob_match(a3 + "b", "*" + k + "b", false));
    EXPECT_FALSE(ssh::detail::glob_match(a3, "*" + k + "b", false));
    EXPECT_TRUE(ssh::detail::glob_match(a3 + "b", "*a?" + k + "b*", false));    // 'a', any byte, 1000 "a", 'b'
    EXPECT_FALSE(ssh::detail::glob_match(a3 + "xb", "*a?" + k + "b*", false));  // the 'x' before the 'b'

    EXPECT_TRUE(ssh::detail::glob_match(a3 + "B", "*" + std::string(1000, 'A') + "b", true));
    EXPECT_FALSE(ssh::detail::glob_match(a3 + "B", "*" + std::string(1000, 'A') + "b", false));
    // through config::resolve: a Host line's pattern, the name as given (within the 1025 bytes a name may have)
    const std::string k5(500, 'a'), a1(1000, 'a');
    auto c = ssh::config::parse(string("Host *" + k5 + "b\n  Port 2222\n"), string("f"));
    ASSERT_TRUE(c);
    EXPECT_EQ(c->resolve(string(a1)).value().port, 22);
    EXPECT_EQ(c->resolve(string(a1 + "b")).value().port, 2222);
}

// fix-ssh-pattern: glob_match (the backtracking, then the parts in place past
// its share) and glob_match_linear answer as the model, over patterns of
// "a", "b", "A", '?' and '*' (and parts of more than 64 blocks between '?',
// the shift-and's) against names of "a", "b", "A", "B", case counted or not;
// mostly "a" in some rounds, so that the backtracking passes its share
TEST(SshConfig, PatternAnswersAsTheBacktracking) {
    // (review: '[', ']', '\\', ',' and '!' literal; a byte of a two-byte character)
    const char* atoms[] = {"a", "b", "A", "?", "*", "**", "?a", "a?b", "[", "]", "\\", ",", "!", "\xC3"};
    constexpr uint64_t atom_count = sizeof atoms / sizeof atoms[0];
    const char* chars[] = {"a", "b", "A", "B", "[", "]", "\\", ",", "!", "\xC3", "\xC3\xA9"};
    constexpr uint64_t char_count = sizeof chars / sizeof chars[0];
    uint64_t state = 0x6A09E667F3BCC909ull;
    auto next = [&](uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    };
    size_t matched = 0, total = 0;
    for (int round = 0; round < 20000; ++round) {
        const uint64_t other = uint64_t(1) << next(6);
        std::string p, s;
        const bool many = next(10) == 0;   // a part of 65 to 80 blocks between '?'
        if (many) {
            p = "*";
            const size_t blocks = 65 + next(16);
            for (size_t i = 0; i < blocks; ++i) {
                p += next(other) == 0 ? "b?" : "a?";
            }
            p += next(2) ? "*" : "*a";
        } else {
            const size_t pn = 1 + next(40);
            for (size_t i = 0; i < pn; ++i) {
                p += next(other) == 0 || next(4) == 0 ? atoms[next(atom_count)] : "a";
            }
        }
        const size_t sn = next(many ? 400 : 160);
        for (size_t i = 0; i < sn; ++i) {
            s += next(other) == 0 ? chars[next(char_count)] : "a";
        }
        for (bool fold : {false, true}) {
            const bool want = model_glob_match(s, p, fold);
            EXPECT_EQ(ssh::detail::glob_match(s, p, fold), want) << p << " " << s << " fold " << fold;
            EXPECT_EQ(ssh::detail::glob_match_linear(s, p, fold), want) << p << " " << s << " fold " << fold;
            matched += want;
            ++total;
        }
    }
    std::printf("fix-ssh-pattern: %zu of %zu matched\n", matched, total);
    EXPECT_GT(matched, 300u);   // 542 of this sequence: both answers seen
    EXPECT_LT(matched, total - 1000);
}

// fix-ssh-pattern (coordinator's decision): a name past 1025 bytes
// (MaxPatternName, NI_MAXHOST) is no host or user: it matches no pattern but
// "*", so that catch-all blocks still apply; at 1025 it is matched as any other
TEST(SshConfig, NamesPastTheCapMatchOnlyTheCatchAll) {
    static_assert(ssh::detail::MaxPatternName == 1025);
    const std::string at_cap(1025, 'a'), past(1026, 'a');
    auto list = [](const char* p) { return vector<string>{string(p)}; };
    EXPECT_TRUE(ssh::detail::list_match(at_cap, list("a*"), false));
    EXPECT_TRUE(ssh::detail::list_match(at_cap, list("*a"), true));
    EXPECT_FALSE(ssh::detail::list_match(past, list("a*"), false));
    EXPECT_FALSE(ssh::detail::list_match(past, list("**"), false));
    EXPECT_TRUE(ssh::detail::list_match(past, list("*"), false));
    EXPECT_FALSE(ssh::detail::list_match(past, vector<string>{string("*"), string("!*")}, false));
    EXPECT_TRUE(ssh::detail::list_match(past, list("b,*"), false, true));   // a Match comma list
    auto c = ssh::config::parse(string("Host a*\n  Port 2222\nHost *\n  User x\n"), string("f"));
    ASSERT_TRUE(c);
    auto inside = c->resolve(string(at_cap)).value();
    EXPECT_EQ(inside.port, 2222);
    EXPECT_EQ(inside.user, string("x"));
    auto outside = c->resolve(string(past));   // no host name: refused (resolve's own error since DESIGN 604)
    ASSERT_FALSE(outside);
    EXPECT_EQ(outside.error().code(), make_error_code(net::errc::invalid_ssh_config));
}

// fix-ssh-pattern: what a pattern costs against the longest name, 1025 "a",
// the worst shapes of up to 4 KB of pattern, counted as instructions
// (Release): a part of 512 blocks between '?' (the shift-and, 17 words of
// bits), a part of 1000 "a" and a "b" after a '*' (the work share, then the
// blocks), 2000 parts "a" between '*' and a last "b". The bound sits about a
// quarter above the largest count printed here (Release, arm64)
TEST(SshConfig, PatternAgainstTheLongestNameIsBounded) {
#ifndef NDEBUG
    GTEST_SKIP() << "the instruction bound is stated for a Release build";
#else
    const linearity::WorkMeter meter;
    if (!meter.counts_instructions()) {
        GTEST_SKIP() << "no instruction counter: the bound is stated in instructions";
    }
    const std::string name(ssh::detail::MaxPatternName, 'a');
    std::string shift = "*";
    for (int i = 0; i < 512; ++i) {
        shift += "a?";
    }
    shift += "b*";
    std::string stars;
    for (int i = 0; i < 2000; ++i) {
        stars += "*a";
    }
    stars += "*b";
    const std::string shapes[] = {shift, "*" + std::string(1000, 'a') + "b", stars, "*" + std::string(4000, 'a') + "*"};
    double most = 0;
    for (const std::string& p : shapes) {
        EXPECT_FALSE(ssh::detail::glob_match(name, p, true));   // warmed up
        const double start = meter.read();
        const bool m = ssh::detail::glob_match(name, p, true);
        const double stop = meter.read();
        EXPECT_FALSE(m);
        const double work = meter.delta(start, stop) * linearity::WorkMeter::nominal_rate;
        std::printf("fix-ssh-pattern: %zu-byte pattern against 1025 bytes: %.3g instructions\n", p.size(), work);
        most = std::max(most, work);
    }
    EXPECT_LE(most, 7.2e5 * sanitizer::work_factor);   // 5.75e5 printed, the "*" + 1000 "a" + "b" shape (Release, arm64); 7.12e5 under -fsanitize=undefined
#endif
}

// fix-ssh-pattern review: '[', '\', ',' and '!' are bytes like any other in
// a pattern (ssh's match_pattern has no classes nor escapes; ',' and '!'
// are list_match's, not the pattern's), and '?' is one byte, not one
// character
TEST(SshConfig, PatternBytesAreLiteralAndQuestionIsOneByte) {
    for (bool fold : {false, true}) {
        EXPECT_FALSE(ssh::detail::glob_match("\xC3\xA9", "?", fold));   // two bytes
        EXPECT_TRUE(ssh::detail::glob_match("\xC3\xA9", "??", fold));
        EXPECT_TRUE(ssh::detail::glob_match("x\xC3\xA9y", "x?\xA9y", fold));
        EXPECT_TRUE(ssh::detail::glob_match("[a]", "[a]", fold));
        EXPECT_FALSE(ssh::detail::glob_match("a", "[a]", fold));
        EXPECT_TRUE(ssh::detail::glob_match("a\\x", "a\\*", fold));
        EXPECT_FALSE(ssh::detail::glob_match("a*", "a\\*", fold));
        EXPECT_TRUE(ssh::detail::glob_match("a,b", "a,b", fold));      // one pattern (a Host word)
        EXPECT_TRUE(ssh::detail::glob_match("!a", "!*", fold));        // '!' only list_match reads
    }
    EXPECT_TRUE(ssh::detail::list_match("b", vector<string>{string("a,b")}, false, true));    // a Match comma list
    EXPECT_FALSE(ssh::detail::list_match("b", vector<string>{string("a,b")}, false, false));  // a Host word
}

// fix-ssh-pattern review (a DoS before this package): every Match host line
// expanded HostName's %h again, a HostName of k "%h" making k x |name| bytes
// a line. HostName is expanded once a resolve now, and stops past 1025 bytes
// (MaxPatternName): the bytes a resolve allocates are flat in the Match host
// lines (a unit one line; unmanaged, counted in Release too). Each line's own
// copies are the keyword's and its argument's: within std::string's room in
// the object (no allocation) here; bound 64 a line
TEST(SshConfig, MatchHostLinesDoNotExpandHostNameAgain) {
    std::string hn = "HostName ";
    for (int i = 0; i < 512; ++i) {
        hn += "%h";
    }
    auto gen = [&](size_t n) {
        std::string text = hn + "\n";
        for (size_t i = 0; i < n; ++i) {
            text += "Match host x\n  Port 2222\n";
        }
        return *ssh::config::parse(string(text), string("f"));
    };
    const string name(std::string(2, 'a'));
    const auto r = memory_linearity::measure(gen, [&](const ssh::config& c) { return c.resolve(name).value().port; },
                                             memory_linearity::Options{.n = 200, .peak_per_unit = 64, .allocated_per_unit = 64,
                                                                       .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("fix-ssh-pattern review: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

namespace {
    // resolve's refusal: invalid_ssh_config, its message naming what passed
    // its limit
    void expect_refused(const expected<ssh::host_config, io::error>& r, const char* what) {
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), make_error_code(net::errc::invalid_ssh_config));
        EXPECT_NE(r.error().message().as_string_view().find(what), std::string_view::npos) << text(r.error().message());
        EXPECT_LT(r.error().message().size(), 200u);   // a long name is not quoted whole
    }
}

// DESIGN 604 (fix-ssh-pattern re-review): a host name past 1025 bytes, as
// asked for or as HostName's %h makes it, is refused by resolve with its own
// error; at 1025 it is a host name as any other
TEST(SshConfig, HostNamesPastTheCapAreRefused) {
    auto c = ssh::config::parse(string("Host *\n  HostName %h.%h\n  ProxyCommand nc %h %n\n"), string("f"));
    ASSERT_TRUE(c);
    const std::string at(512, 'a');   // "%h.%h": 1025 bytes
    auto inside = c->resolve(string(at));
    ASSERT_TRUE(inside);
    EXPECT_EQ(inside->host_name.size(), 1025u);
    EXPECT_EQ(inside->proxy_command, string("nc " + at + "." + at + " " + at));
    expect_refused(c->resolve(string(at + "a")), "the host name is longer than 1025 bytes");   // 1027 expanded
    auto plain = ssh::config::parse(string("Port 2222\n"), string("f"));
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->resolve(string(std::string(1025, 'b'))).value().host_name.size(), 1025u);
    expect_refused(plain->resolve(string(std::string(1026, 'b'))), "the host name is longer than 1025 bytes");
    // Match host against the expansion past the cap: only "*", then refused
    auto m = ssh::config::parse(string("HostName %h%h%h\nMatch host a*\n  Port 1\nMatch host *\n  User u\n"), string("f"));
    ASSERT_TRUE(m);
    expect_refused(m->resolve(string(std::string(400, 'a'))), "the host name is longer than 1025 bytes");
    // an empty name is a name: resolve takes it (connect refuses it, below)
    EXPECT_EQ(ssh::config().resolve(string("")).value().host_name, string(""));
}

// DESIGN 604: a user past 1025 bytes, from User, from "user@" or from $USER,
// is refused; at 1025 it is taken
TEST(SshConfig, UsersPastTheCapAreRefused) {
    auto c = ssh::config::parse(string("Host u\n  User " + std::string(1026, 'x') + "\nHost v\n  User " + std::string(1025, 'x') + "\n"),
                                string("f"));
    ASSERT_TRUE(c);
    expect_refused(c->resolve(string("u")), "the user is longer than 1025 bytes");
    EXPECT_EQ(c->resolve(string("v")).value().user.size(), 1025u);
    expect_refused(ssh::config().resolve(string(std::string(1026, 'r') + "@host")), "the user is longer than 1025 bytes");
}

// DESIGN 604 (fix-ssh-pattern re-review, a DoS before it): the tokens of
// IdentityFile and ProxyCommand were expanded without a bound: k "%r" of a
// User of u bytes made k x u bytes (a 1 MB configuration about 1e11). Each
// expansion stops a byte past its room now (IdentityFile 4096, ProxyCommand
// 16384, all of a resolve together 65536) and is refused there: the bytes a
// resolve allocates are flat in the tokens (a unit one "%r"; unmanaged,
// counted in Release too: the expansion's buffer, at most 4097 bytes, at any
// size), and flat in the IdentityFile lines past the total. Bound 64 a unit
// (each line's own copies within std::string's room in the object)
TEST(SshConfig, TokenExpansionsAreBounded) {
    const std::string user(1000, 'u');
    auto per_token = [&](size_t n) {
        std::string text = "User " + user + "\nIdentityFile ";
        for (size_t i = 0; i < n; ++i) {
            text += "%r";
        }
        return *ssh::config::parse(string(text + "\n"), string("f"));
    };
    auto per_line = [&](size_t n) {
        std::string text;
        for (size_t i = 0; i < n; ++i) {
            text += "IdentityFile %h\n";
        }
        return *ssh::config::parse(string(text), string("f"));
    };
    const string name(std::string(1000, 'h'));
    for (auto gen : {std::function<ssh::config(size_t)>(per_token), std::function<ssh::config(size_t)>(per_line)}) {
        const auto r = memory_linearity::measure(gen, [&](const ssh::config& c) { return bool(c.resolve(name)); },
                                                 memory_linearity::Options{.n = 200, .peak_per_unit = 64, .allocated_per_unit = 64,
                                                                           .which = memory_linearity::memory::unmanaged});
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        std::printf("DESIGN 604: %s\n", r.describe().c_str());
        EXPECT_TRUE(r.ok) << r.describe();
    }
    // the refusals, each value at its room and a byte past it
    auto at = [&](const char* keyword, size_t bytes) {
        return *ssh::config::parse(string(std::string(keyword) + " " + std::string(bytes, 'p') + "\n"), string("f"));
    };
    EXPECT_TRUE(at("IdentityFile", 4096).resolve(string("h")));
    expect_refused(at("IdentityFile", 4097).resolve(string("h")), "an IdentityFile expands past 4096 bytes");
    EXPECT_TRUE(at("ProxyCommand", 16384).resolve(string("h")));
    expect_refused(at("ProxyCommand", 16385).resolve(string("h")), "the ProxyCommand expands past 16384 bytes");
    expect_refused(per_line(66).resolve(name), "the expanded values pass 65536 bytes together");   // 66 x 1000
    EXPECT_TRUE(per_line(65).resolve(name));
    // the tokens as before: %% %h %n %r %p, "~/" first
    auto t = ssh::config::parse(string("User bob\nPort 2200\nIdentityFile ~/k_%h_%n_%r_%p_%%\n"), string("f"));
    ASSERT_TRUE(t);
    auto hc = t->resolve(string("Srv"));
    ASSERT_TRUE(hc);
    ASSERT_EQ(hc->identity_files.size(), 1u);
    EXPECT_TRUE(hc->identity_files[0].as_string_view().ends_with("/k_srv_Srv_bob_2200_%")) << text(hc->identity_files[0]);
    // "~/" is a file name's (IdentityFile): ProxyCommand keeps it for the shell, as ssh -G (re-review 2)
    auto p = ssh::config::parse(string("ProxyCommand ~/bin/p %h\nIdentityFile ~/id\n"), string("f"));
    ASSERT_TRUE(p);
    auto ph = p->resolve(string("Srv"));
    ASSERT_TRUE(ph);
    EXPECT_EQ(ph->proxy_command, string("~/bin/p srv"));
    EXPECT_FALSE(ph->identity_files[0].as_string_view().starts_with("~"));
}

// DESIGN 604: connect by a configuration and each ProxyJump hop refuse with
// resolve's error, before any dial (no server needed); an empty host name
// ("" asked for, HostName "") is invalid_address
TEST(SshConfig, ConnectRefusesWhatResolveRefuses) {
    const std::string long_name(1026, 'n');
    auto none = ssh::config::parse(string("Port 22\n"), string("f"));
    ASSERT_TRUE(none);
    auto direct = net::ssh::client::connect(string(long_name), *none);
    ASSERT_FALSE(direct);
    EXPECT_EQ(direct.error().code(), make_error_code(net::errc::invalid_ssh_config));
    auto big = ssh::config::parse(string("Host target\n  ProxyJump " + std::string(200, 'f') + "\nHost f*\n  HostName %h%h%h%h%h%h\n"), string("f"));
    ASSERT_TRUE(big);
    auto refused = net::ssh::client::connect(string("target"), *big);   // the hop's HostName: 1200 bytes
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), make_error_code(net::errc::invalid_ssh_config));
    auto empty = net::ssh::client::connect(string(""), *none);
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code(), make_error_code(net::errc::invalid_address));
    auto blank = ssh::config::parse(string("HostName \"\"\n"), string("f"));
    ASSERT_TRUE(blank);
    auto empty_name = net::ssh::client::connect(string("x"), *blank);
    ASSERT_FALSE(empty_name);
    EXPECT_EQ(empty_name.error().code(), make_error_code(net::errc::invalid_address));
}
