//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the audit's repairs of net::ssh added (DESIGN 540, P8), at its
// boundaries: the read loop's mark (posted_bytes, the loop going on once
// the peer reads), the rekey by packets either way, a certificate's
// force-command reaching the session (server_session::forced_command),
// server::max_startups, the checks of a certificate (critical options,
// source-address lists, principals left to the callback), the names a
// ProxyCommand may take, the agent's channel once a session asked for it,
// known_hosts writing names in lower case.
#include <tests/net/ssh/audit_helpers.h>
#include <src/net/ssh/keys_state.h>
#include <src/net/ssh/server_state.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/detail/channel_io_state.h>
#include <src/net/ssh/client_state.h>

#include <filesystem>
#include <memory>
#include <mutex>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace sgcl_ssh_audit;
namespace d = sgcl::net::ssh::detail;

namespace {
    constexpr auto UserCert = net::ssh::certificate_type::user;
    constexpr auto HostCert = net::ssh::certificate_type::host;

    struct PacketProbe final : d::SshConn {
        explicit PacketProbe(const net::connection& c)
        : d::SshConn(c, true, d::ConnSettings()) {
        }

        // Whether a new exchange is due: the writing direction at `seq_out`
        // with its keys installed at `installed`, `in` packets read since
        // the last exchange
        bool due(uint32_t installed, uint32_t seq_out, uint64_t in) {
            std::lock_guard<std::mutex> g(_q);
            _have_session.store(true);
            t->seq_out_kex = installed;
            t->seq_out = seq_out;
            t->in_packets.store(in);
            _maybe_rekey_locked();
            return _kex_out;
        }
    };

    net::ssh::certificate cert_fields(const net::ssh::public_key& k) {
        auto c = k.certificate();
        EXPECT_TRUE(c);
        return c ? *c : net::ssh::certificate();
    }

    net::ip_address ip(const char* text) {
        return *net::ip_address::parse(sgcl::string(text));
    }

    // The server's version line read from a fresh connection to it within
    // `wait`: true; the connection closed (or silent) without one: false. The
    // default wait is a net (RULES, tests under load) for a line that
    // comes; a check that none comes passes its short window
    bool admitted(uint16_t port, std::chrono::milliseconds wait = std::chrono::milliseconds(30000)) {
        auto c = net::tcp::connect(net::endpoint(ip("127.0.0.1"), port));
        if (!c) {
            return false;
        }
        c->set_read_deadline(sgcl::clock::now() + wait);
        vector<byte> buf(256);
        auto n = c->read(buf.as_slice());
        (void)c->close();
        return n && *n > 0;
    }

    // A client's connection, tried again while a place of max_startups is
    // still held by a connection that ended a moment ago (until the hang net,
    // RULES tests under load)
    expected<net::ssh::client, io::error> connect_retrying(const sgcl::string& address) {
        auto c = net::ssh::client::connect(address, client_options());
        for (const auto end = std::chrono::steady_clock::now() + test_wait::hang_net(); !c && std::chrono::steady_clock::now() < end;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            c = net::ssh::client::connect(address, client_options());
        }
        return c;
    }
}

// --- the read loop's mark ------------------------------------------------------

// The read loop stops with what it posted at the mark (within one message
// of it), and goes on to the end of the input once the writes are taken
TEST(SshAuditApi, PostedBytesStopAtTheMarkAndDrain) {
    const std::string one = plain_packet(d::Bytes{200});
    std::string input;
    for (int i = 0; i < 100000; ++i) {
        input += one;
    }
    auto f = feed(input, true);
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    EXPECT_EQ(c->posted_bytes(), 0u);
    d::SshConn::start(tracked_ptr<d::SshConn>(c));
    // the writes are not taken (the peer does not read): the queue reaches
    // the mark however slowly the loop runs (TSan), then nothing more is read
    ASSERT_TRUE(eventually([&] { return c->posted_bytes() >= d::PostedHighWater; }, std::chrono::milliseconds(60000))) << c->posted_bytes();
    const size_t at_mark = f->taken();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(f->taken(), at_mark);
    EXPECT_LT(c->posted_bytes(), d::PostedHighWater + 2 * (d::PostedItemCost + 5));
    EXPECT_LT(f->taken(), input.size());
    EXPECT_FALSE(c->failed.load());
    // the peer reads: the flusher takes the queue down, the loop reads on
    // to the input's end, which ends the connection
    f->release();
    ASSERT_TRUE(eventually([&] { return c->failed.load(); }, std::chrono::milliseconds(30000)));   // a net, not a measure
    EXPECT_EQ(f->taken(), input.size());
    EXPECT_EQ(c->current_error().code(), net::errc::ssh_disconnected) << text(c->current_error().message());
    // the answers past the first mark written (the last few may be cut by the end)
    EXPECT_GT(count_of(messages_of(f->written()), d::MsgUnimplemented), 20000u);
}

// --- the rekey by packets ----------------------------------------------------------

TEST(SshAuditApi, ANewExchangeByPacketsEitherWay) {
    const uint32_t mark = uint32_t(1) << 31;
    auto probe = [] { return make_tracked<PacketProbe>(as_connection(feed())); };
    EXPECT_FALSE(probe()->due(0, 0, 0));
    EXPECT_FALSE(probe()->due(100, 100 + mark - 1, 0));
    EXPECT_TRUE(probe()->due(100, 100 + mark, 0));
    // the distance across the sequence number's wrap
    EXPECT_FALSE(probe()->due(0xFFFFFF00u, 0x10, 0));
    EXPECT_TRUE(probe()->due(0xFFFFFF00u, 0xFFFFFF00u + mark, 0));
    // the reading direction
    EXPECT_FALSE(probe()->due(0, 0, mark - 1));
    EXPECT_TRUE(probe()->due(0, 0, mark));
    EXPECT_EQ(d::RekeyPackets, uint64_t(1) << 31);
}

// --- a certificate's checks ------------------------------------------------------

TEST(SshAuditApi, CriticalOptionsKnown) {
    EXPECT_TRUE(d::critical_options_known(cert_fields(make_cert(UserCert, {"a"}))));
    EXPECT_TRUE(d::critical_options_known(cert_fields(make_cert(UserCert, {"a"}, {{"force-command", "x"}, {"source-address", "10.0.0.0/8"}}))));
    EXPECT_FALSE(d::critical_options_known(cert_fields(make_cert(UserCert, {"a"}, {{"verify-required", ""}}))));
    EXPECT_FALSE(d::critical_options_known(cert_fields(make_cert(UserCert, {"a"}, {{"force-command", "x"}, {"force-command", "x"}}))));
    EXPECT_TRUE(d::critical_options_known(cert_fields(make_cert(HostCert, {"h"}))));
    EXPECT_FALSE(d::critical_options_known(cert_fields(make_cert(HostCert, {"h"}, {{"force-command", "x"}}))));
    EXPECT_FALSE(d::critical_options_known(cert_fields(make_cert(HostCert, {"h"}, {{"source-address", "10.0.0.0/8"}}))));
}

TEST(SshAuditApi, SourceAddressLists) {
    using d::source_address_allows;
    EXPECT_TRUE(source_address_allows("192.0.2.0/24", ip("192.0.2.7")));
    EXPECT_TRUE(source_address_allows("192.0.2.0/24", ip("::ffff:192.0.2.7")));
    EXPECT_FALSE(source_address_allows("192.0.2.0/24", ip("192.0.3.1")));
    EXPECT_TRUE(source_address_allows("192.0.2.7", ip("192.0.2.7")));
    EXPECT_TRUE(source_address_allows("192.0.2.7", ip("::ffff:192.0.2.7")));
    EXPECT_FALSE(source_address_allows("::ffff:192.0.2.7", ip("192.0.2.7")));   // the list's entries as written, as sshd
    EXPECT_TRUE(source_address_allows("10.0.0.0/8,2001:db8::/32", ip("2001:db8::1")));
    EXPECT_FALSE(source_address_allows("2001:db8::1", ip("fe80::1")));
    EXPECT_FALSE(source_address_allows("fe80::1", ip("fe80::1%lo0")));   // a client of a link's zone: no entry, as sshd
    EXPECT_FALSE(source_address_allows("::/0", ip("fe80::1%lo0")));
    EXPECT_TRUE(source_address_allows("fe80::1", ip("fe80::1")));
    EXPECT_TRUE(source_address_allows("0.0.0.0/0", ip("203.0.113.9")));
    EXPECT_TRUE(source_address_allows("::/0", ip("2001:db8::9")));
    // a list that cannot be read wholly lets no one in
    EXPECT_FALSE(source_address_allows("", ip("10.0.0.1")));
    EXPECT_FALSE(source_address_allows("10.0.0.1,", ip("10.0.0.1")));
    EXPECT_FALSE(source_address_allows(",10.0.0.1", ip("10.0.0.1")));
    EXPECT_FALSE(source_address_allows("10.0.0.1,junk", ip("10.0.0.1")));
    EXPECT_FALSE(source_address_allows("10.0.0.0/33", ip("10.0.0.1")));
    EXPECT_FALSE(source_address_allows("10.0.0.0/8 ", ip("10.0.0.1")));
    EXPECT_FALSE(source_address_allows("fe80::1%en0", ip("fe80::1")));
    // no client address: no one
    EXPECT_FALSE(source_address_allows("0.0.0.0/0", net::ip_address()));
}

TEST(SshAuditApi, UserCertificateUsableAndItsForcedCommand) {
    const uint64_t now = 1700000000;
    const auto from = ip("127.0.0.1");
    EXPECT_TRUE(d::user_certificate_usable(cert_fields(make_cert(UserCert, {"a"})), now, from));
    EXPECT_FALSE(d::user_certificate_usable(cert_fields(make_cert(UserCert, {})), now, from));
    EXPECT_FALSE(d::user_certificate_usable(cert_fields(make_cert(HostCert, {"a"})), now, from));
    EXPECT_FALSE(d::user_certificate_usable(cert_fields(make_cert(UserCert, {"a"}, {{"source-address", "10.0.0.0/8"}})), now, from));
    EXPECT_TRUE(d::user_certificate_usable(cert_fields(make_cert(UserCert, {"a"}, {{"source-address", "127.0.0.0/8"}})), now, from));
    auto expired = cert_fields(make_cert(UserCert, {"a"}));
    expired.valid_before = now;
    EXPECT_FALSE(d::user_certificate_usable(expired, now, from));
    auto early = cert_fields(make_cert(UserCert, {"a"}));
    early.valid_after = now + 1;
    EXPECT_FALSE(d::user_certificate_usable(early, now, from));
    EXPECT_EQ(d::forced_command_of(cert_fields(make_cert(UserCert, {"a"}, {{"force-command", "/usr/bin/backup --all"}}))), "/usr/bin/backup --all");
    EXPECT_EQ(d::forced_command_of(cert_fields(make_cert(UserCert, {"a"}))), "");
}

// The server leaves a certificate's principals to the callback (decision
// 36): one that trusts the CA alone lets a certificate for "alice" in as
// "bob", as the program asked
TEST(SshAuditApi, PrincipalsAreTheCallbacks) {
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"alice"}), "bob", endpoint_of("127.0.0.1"), trusts_ca()));
    std::string asked;
    auto by_name = [&asked](const sgcl::string& user, const net::ssh::public_key& k) {
        asked = text(user);
        auto c = k.certificate();
        return c && c->principals.size() == 1 && c->principals[0] == user;
    };
    EXPECT_FALSE(cert_login(make_cert(UserCert, {"alice"}), "bob", endpoint_of("127.0.0.1"), by_name));
    EXPECT_EQ(asked, "bob");
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"alice"}), "alice", endpoint_of("127.0.0.1"), by_name));
}

// A direct-tcpip channel is the server's to confirm once its connect is
// made: until then a message of the client's naming its id (an open
// failure, a close) is a protocol error, not taken as the answer to an
// open of ours (which freed the slot and left the connect's task and
// socket with no channel)
TEST(SshAuditApi, NoMessageForADirectTcpipChannelBeforeItsConfirmation) {
    auto cfg = server_settings();
    cfg->allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
    for (uint8_t m : {uint8_t(d::MsgChannelOpenFailure), uint8_t(d::MsgChannelClose), uint8_t(d::MsgChannelOpenConfirmation)}) {
        SCOPED_TRACE(int(m));
        auto f = feed();
        tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), cfg);
        c->authenticated.store(true);
        d::Bytes open;
        d::Writer ow(open);
        ow.u8(d::MsgChannelOpen).string("direct-tcpip").u32(7).u32(1 << 20).u32(32768).string("192.0.2.1").u32(9).string("127.0.0.1").u32(40000);
        ASSERT_FALSE(c->dispatch(open.data(), open.size()));
        d::Bytes msg;
        d::Writer w(msg);
        w.u8(m).u32(0);   // the id the server's channel took
        if (m == d::MsgChannelOpenFailure) {
            w.u32(2).string("").string("");
        } else if (m == d::MsgChannelOpenConfirmation) {
            w.u32(9).u32(1 << 20).u32(32768);
        }
        auto e = c->dispatch(msg.data(), msg.size());
        ASSERT_TRUE(e);
        EXPECT_EQ(e->code(), net::errc::ssh_protocol) << text(e->message());
        c->fail_with(*e);
    }
}

// --- force-command reaches the session -------------------------------------------
// The server runs a certificate's force-command in place of what the client
// asked, as sshd does: command() the forced one, original_command() the
// client's (DESIGN 1490; before it the session was the client's command and
// the handler was left to apply forced_command())

TEST(SshAuditApi, ForcedCommandOfTheCertificate) {
    net::ssh::server srv = echo_server();
    auto ca = pub("ca.pub");
    srv.check_public_key = [ca](const sgcl::string&, const net::ssh::public_key& k) {
        auto c = k.certificate();
        return !k.is_certificate() || (c && c->signature_key == ca);
    };
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        co_await s.output().async_write(sgcl::string(text(s.forced_command()) + "|" + text(s.command()) + "|" + text(s.original_command())));
        co_await s.async_exit(0);
    });
    LocalServer server(srv);
    auto o = client_options();
    o.user = "alice";
    o.certificates = {make_cert(UserCert, {"alice"}, {{"force-command", "/usr/bin/backup"}})};
    auto c = net::ssh::client::connect(server.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    auto r = c->run(sgcl::string("ls"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(text(r->out), "/usr/bin/backup|/usr/bin/backup|ls");
    // the plain key: none
    o.certificates = {};
    auto p = net::ssh::client::connect(server.address(), o);
    ASSERT_TRUE(p) << text(p.error().message());
    auto pr = p->run(sgcl::string("ls"));
    ASSERT_TRUE(pr);
    EXPECT_EQ(text(pr->out), "|ls|");
}

// --- max_startups ----------------------------------------------------------------

TEST(SshAuditApi, MaxStartups) {
    EXPECT_EQ(net::ssh::server().max_startups, 64u);
    net::ssh::server srv = echo_server();
    srv.max_startups = 1;
    LocalServer s(srv);
    // one connection in its handshake holds the place: the next is closed at once
    auto first = net::tcp::connect(net::endpoint(ip("127.0.0.1"), s.port));
    ASSERT_TRUE(first);
    first->set_read_deadline(sgcl::clock::now() + 30 * second);   // a net (RULES, tests under load), not a measure
    vector<byte> buf(256);
    auto n = first->read(buf.as_slice());
    ASSERT_TRUE(n);
    EXPECT_GT(*n, 0u);   // its version line: let in
    EXPECT_FALSE(admitted(s.port, std::chrono::milliseconds(1000)));   // closed at once; a window of absence
    // its end gives the place back
    (void)first->close();
    EXPECT_TRUE(eventually([&] { return admitted(s.port); }));
    // an authenticated connection holds none
    auto c = connect_retrying(s.address());
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_TRUE(eventually([&] { return admitted(s.port); }));
    auto c2 = connect_retrying(s.address());
    ASSERT_TRUE(c2) << text(c2.error().message());
    EXPECT_TRUE(c->run(sgcl::string("x")));   // both served
    // zero: no limit
    net::ssh::server any = echo_server();
    any.max_startups = 0;
    LocalServer a(any);
    auto held = net::tcp::connect(net::endpoint(ip("127.0.0.1"), a.port));
    ASSERT_TRUE(held);
    EXPECT_TRUE(admitted(a.port));
    EXPECT_TRUE(admitted(a.port));
}

// --- the names a ProxyCommand may take ---------------------------------------------

TEST(SshAuditApi, ShellSafeNames) {
    using d::shell_safe_name;
    // OpenSSH 9.6's valid_ruser for a user; its valid_hostname and * ? ! # ~ for a host; no control character in either
    for (const char* good : {"host", "host.example", "a-b_c", "[::1]", "fe80::1%en0", "127.0.0.1", "", "x:22"}) {
        EXPECT_TRUE(shell_safe_name(good, false)) << good;
    }
    for (const char* bad : {"-x", "a b", "a\tb", "a\nb", "a;b", "a|b", "a&b", "a$b", "a`b", "a(b", "a)b", "a{b", "a}b", "a<b", "a>b", "a'b", "a\"b",
                            "a\\b", "a*b", "a?b", "a!b", "a#b", "a~b", "a\x7f"}) {
        EXPECT_FALSE(shell_safe_name(bad, false)) << bad;
    }
    for (const char* good : {"alice", "PC$", "CORP\\alice", "alice]", "first last", "a!b", "a#b", "", "in-the-middle"}) {
        EXPECT_TRUE(shell_safe_name(good, true)) << good;
    }
    for (const char* bad : {"-x", "a -o", "alice\\", "x$IFS-oX", "a$b", "a*b", "a?b", "al[ice]", "~root", "a~b", "a;b", "a|b", "a&b", "a`b", "a(b", "a)b", "a{b", "a}b", "a<b", "a>b", "a'b", "a\"b", "a\tb",
                            "a\nb", "a\x7f"}) {
        EXPECT_FALSE(shell_safe_name(bad, true)) << bad;
    }
    EXPECT_FALSE(shell_safe_name(std::string_view("a\0b", 3), false));
    EXPECT_FALSE(shell_safe_name(std::string_view("a\0b", 3), true));
    EXPECT_FALSE(d::check_shell_safe("user@host", "t"));
    EXPECT_FALSE(d::check_shell_safe("host", "t"));
    EXPECT_FALSE(d::check_shell_safe("a@b@host", "t"));   // the last '@' parts them: "a@b" is a user's name of no shell character
    EXPECT_FALSE(d::check_shell_safe("CORP\\alice@host", "t"));
    auto empty_host = d::check_shell_safe("user@", "t");
    ASSERT_TRUE(empty_host);
    EXPECT_EQ(empty_host->code(), net::errc::invalid_address);
    EXPECT_TRUE(d::check_shell_safe("", "t"));
    EXPECT_TRUE(d::check_shell_safe("-u@host", "t"));
    EXPECT_TRUE(d::check_shell_safe("user@h$x", "t"));
}

// --- the agent's channel, asked for --------------------------------------------------

TEST(SshAuditApi, AnAgentChannelOnceASessionAsked) {
    auto dir = temp_dir("agent_asked");
    const std::string path = (dir / "agent.sock").string();
    auto l = net::unix_domain::listen(sgcl::string(path));
    ASSERT_TRUE(l) << text(l.error().message());
    auto f = feed();
    tracked_ptr c = make_tracked<d::ClientConn>(as_connection(f), d::ConnSettings());
    c->forward_agent = true;
    c->agent_path = sgcl::string(path);
    c->authenticated.store(true);
    c->agent_asked.store(true);
    d::Bytes open;
    d::Writer w(open);
    w.u8(d::MsgChannelOpen).string("auth-agent@openssh.com").u32(5).u32(1 << 20).u32(32768);
    EXPECT_FALSE(c->dispatch(open.data(), open.size()));
    ASSERT_TRUE(eventually([&] {
        auto ms = messages_of(f->written());
        return count_of(ms, d::MsgChannelOpenConfirmation) + count_of(ms, d::MsgChannelOpenFailure) > 0;
    }));
    auto ms = messages_of(f->written());
    EXPECT_EQ(count_of(ms, d::MsgChannelOpenConfirmation), 1u);
    // forward_agent off: refused though asked
    auto g = feed();
    tracked_ptr off = make_tracked<d::ClientConn>(as_connection(g), d::ConnSettings());
    off->agent_path = sgcl::string(path);
    off->authenticated.store(true);
    off->agent_asked.store(true);
    EXPECT_FALSE(off->dispatch(open.data(), open.size()));
    ASSERT_TRUE(eventually([&] { return !g->written().empty(); }));
    EXPECT_EQ(count_of(messages_of(g->written()), d::MsgChannelOpenFailure), 1u);
    c->fail_with(io::error(io::errc::closed, "test"));
    off->fail_with(io::error(io::errc::closed, "test"));
    (void)l->close();
    std::filesystem::remove_all(dir);
}

// --- known_hosts writes names in lower case -----------------------------------------

TEST(SshAuditApi, KnownHostsAddsNamesInLowerCase) {
    auto dir = temp_dir("kh_lower");
    const std::string file = (dir / "known_hosts").string();
    auto kh = net::ssh::known_hosts::load(sgcl::string(file));
    ASSERT_TRUE(kh);
    auto key = pub("host.pub");
    ASSERT_TRUE(kh->add(sgcl::string("Mixed.Example:2222"), key));
    const std::string written = read_file(file);
    EXPECT_NE(written.find("[mixed.example]:2222 "), std::string::npos) << written;
    EXPECT_EQ(written.find("Mixed"), std::string::npos);
    auto again = net::ssh::known_hosts::load(sgcl::string(file));
    ASSERT_TRUE(again);
    EXPECT_TRUE(again->check(sgcl::string("MIXED.example:2222"), key));
    std::filesystem::remove_all(dir);
}

// --- the owner's decisions of 2026-10-11 -------------------------------------------

// check_key_login: the user, the key and the client's address in one fields
// struct, asked in check_public_key's place; the method offered when only it
// is set
TEST(SshAuditApi, KeyLoginGetsTheClientsAddress) {
    auto cfg = server_settings();
    std::string seen;
    cfg->check_key_login = [&seen](const net::ssh::key_login& l) {
        seen = text(l.user) + " " + text(l.remote.to_string()) + " " + text(l.key.type_name());
        return l.remote.address() == *net::ip_address::parse(sgcl::string("192.0.2.7"));
    };
    const d::Bytes sid(32, 7);
    auto plain = key("ed25519").public_key();
    EXPECT_TRUE(server_auth(cfg, {service_request(), publickey_request(sid, "alice", plain)}, endpoint_of("192.0.2.7", 40000)));
    EXPECT_EQ(seen, "alice 192.0.2.7:40000 ssh-ed25519");
    EXPECT_FALSE(server_auth(cfg, {service_request(), publickey_request(sid, "alice", plain)}, endpoint_of("192.0.2.8")));
    // both set: check_key_login decides
    cfg->check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return true; };
    EXPECT_FALSE(server_auth(cfg, {service_request(), publickey_request(sid, "alice", plain)}, endpoint_of("192.0.2.8")));
    // a certificate reaches it once the server's checks hold
    auto with_login = server_settings();
    with_login->check_key_login = [](const net::ssh::key_login& l) { return l.key.certified_for(l.user, pub("ca.pub")); };
    EXPECT_TRUE(server_auth(with_login, {service_request(), publickey_request(sid, "alice", make_cert(UserCert, {"alice"}))}));
    EXPECT_FALSE(server_auth(with_login, {service_request(), publickey_request(sid, "bob", make_cert(UserCert, {"alice"}))}));
}

// authorized_keys::allows(login): the line's from="…" held to the client's
// address (addresses with * and ?, CIDR blocks, '!' refusing); a line
// without it lets any address in
TEST(SshAuditApi, AuthorizedKeysFromHoldsTheAddress) {
    const std::string k = read_data("ed25519.pub");
    auto key_of = pub("ed25519.pub");
    auto login = [&](const char* address) { return net::ssh::key_login{sgcl::string("alice"), key_of, endpoint_of(address)}; };
    auto ak = net::ssh::authorized_keys::parse(sgcl::string("from=\"10.0.0.0/8,!10.1.2.3,192.0.2.*\" " + k));
    EXPECT_TRUE(ak.allows(login("10.9.9.9")));
    EXPECT_FALSE(ak.allows(login("10.1.2.3")));   // negated
    EXPECT_TRUE(ak.allows(login("192.0.2.77")));
    EXPECT_FALSE(ak.allows(login("198.51.100.1")));
    EXPECT_TRUE(ak.allows(login("::ffff:10.9.9.9")));   // the client's mapped address as its IPv4 one
    EXPECT_FALSE(ak.allows(sgcl::string("alice"), key_of));   // the form without an address cannot check from=: it lets no one in (DESIGN 547)
    auto v6 = net::ssh::authorized_keys::parse(sgcl::string("from=\"2001:db8::/32\" " + k));
    EXPECT_TRUE(v6.allows(login("2001:db8::1")));
    EXPECT_FALSE(v6.allows(login("10.9.9.9")));
    for (const char* bad : {"from=\"10.0.0.0/33\" ", "from=\"\" ", "from=\"10.0.0.1,,10.0.0.2\" ", "from=\"!\" "}) {
        SCOPED_TRACE(bad);
        auto b = net::ssh::authorized_keys::parse(sgcl::string(bad + k));
        EXPECT_FALSE(b.allows(login("10.0.0.1")));
    }
    auto none = net::ssh::authorized_keys::parse(sgcl::string(k));
    EXPECT_TRUE(none.allows(login("203.0.113.5")));
    EXPECT_FALSE(none.allows(net::ssh::key_login{sgcl::string("alice"), pub("p256.pub"), endpoint_of("10.0.0.1")}));   // not its key
    // a cert-authority line with from=
    auto ca = net::ssh::authorized_keys::parse(sgcl::string("cert-authority,from=\"127.0.0.1\" " + read_data("ca.pub")));
    auto cert = make_cert(UserCert, {"alice"});
    EXPECT_TRUE(ca.allows(net::ssh::key_login{sgcl::string("alice"), cert, endpoint_of("127.0.0.1")}));
    EXPECT_FALSE(ca.allows(net::ssh::key_login{sgcl::string("alice"), cert, endpoint_of("127.0.0.2")}));
}

// public_key::certified_for: the helper for a callback that trusts an
// authority: the user among the principals, of the user type, valid, signed
// by that authority, its critical options known
TEST(SshAuditApi, CertifiedFor) {
    auto ca = pub("ca.pub");
    EXPECT_TRUE(make_cert(UserCert, {"alice", "ops"}).certified_for(sgcl::string("alice"), ca));
    EXPECT_TRUE(make_cert(UserCert, {"alice", "ops"}).certified_for(sgcl::string("ops"), ca));
    EXPECT_FALSE(make_cert(UserCert, {"alice"}).certified_for(sgcl::string("root"), ca));
    EXPECT_FALSE(make_cert(UserCert, {}).certified_for(sgcl::string("root"), ca));
    EXPECT_FALSE(make_cert(UserCert, {"alice"}).certified_for(sgcl::string("alice"), pub("ed25519.pub")));   // another authority
    EXPECT_FALSE(make_cert(HostCert, {"alice"}).certified_for(sgcl::string("alice"), ca));
    EXPECT_FALSE(make_cert(UserCert, {"alice"}, {{"foo@example.com", ""}}).certified_for(sgcl::string("alice"), ca));
    EXPECT_TRUE(make_cert(UserCert, {"alice"}, {{"force-command", "x"}}).certified_for(sgcl::string("alice"), ca));
    EXPECT_FALSE(pub("ed25519.pub").certified_for(sgcl::string("alice"), ca));   // a plain key
    EXPECT_FALSE(net::ssh::public_key().certified_for(sgcl::string("alice"), ca));
    EXPECT_FALSE(make_cert(UserCert, {"alice"}).certified_for(sgcl::string(""), ca));
    EXPECT_TRUE(pub("ed25519-cert.pub").certified_for(sgcl::string("alice"), ca));   // ssh-keygen's
}

// A certificate's extensions held by the server as sshd holds them: no pty
// without permit-pty, no forwarding without permit-port-forwarding, no agent
// without permit-agent-forwarding; a plain key: everything
TEST(SshAuditApi, CertificateExtensionsAreEnforced) {
    EchoServer echo;
    net::ssh::server srv = echo_server();
    auto ca = pub("ca.pub");
    srv.check_public_key = [ca](const sgcl::string& user, const net::ssh::public_key& k) { return !k.is_certificate() || k.certified_for(user, ca); };
    srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        auto a = co_await s.async_agent();
        const bool refused = !a && a.error().code() == net::errc::ssh_request_refused;
        co_await s.output().async_write(sgcl::string(std::string(s.pty() ? "pty " : "no-pty ") + (refused ? "no-agent" : "agent-asked")));
        co_await s.async_exit(0);
    });
    LocalServer server(srv);
    auto attempt = [&](const std::vector<std::string>& extensions, bool certificate) {
        auto o = client_options();
        o.user = "alice";
        o.forward_agent = true;
        o.certificates = {};
        if (certificate) {
            o.certificates = {make_cert(UserCert, {"alice"}, {}, "ed25519", extensions)};
        }
        auto c = net::ssh::client::connect(server.address(), o);
        EXPECT_TRUE(c) << (c ? std::string() : text(c.error().message()));
        if (!c) {
            return std::string("connect");
        }
        auto sess = c->open_session();
        if (!sess) {
            return std::string("session");
        }
        std::string out = sess->request_pty() ? "pty-ok " : "pty-refused ";
        if (!sess->exec(sgcl::string("x"))) {
            return out + "exec";
        }
        (void)sess->close_input();
        auto text_out = sess->output().read_all_text();
        out += text_out ? text(*text_out) : std::string("?");
        auto d = c->dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
        out += d ? " dial-ok" : (d.error().code() == net::errc::ssh_channel_refused ? " dial-refused" : " dial-error");
        return out;
    };
    EXPECT_EQ(attempt({}, true), "pty-refused no-pty no-agent dial-refused");
    EXPECT_EQ(attempt({"permit-pty"}, true), "pty-ok pty no-agent dial-refused");
    EXPECT_EQ(attempt({"permit-port-forwarding"}, true), "pty-refused no-pty no-agent dial-ok");
    EXPECT_EQ(attempt({"permit-agent-forwarding"}, true), "pty-refused no-pty agent-asked dial-refused");
    EXPECT_EQ(attempt({"permit-X11-forwarding", "permit-agent-forwarding", "permit-port-forwarding", "permit-pty", "permit-user-rc"}, true),
              "pty-ok pty agent-asked dial-ok");
    EXPECT_EQ(attempt({}, false), "pty-ok pty agent-asked dial-ok");   // the plain key
}

// options::jump_options: each jump host's own credentials (a bastion that
// takes a password or two-factor prompts of its own), the target's kept
// from it; called with the hop's address, by options::jump and by the
// configuration's ProxyJump alike
TEST(SshAuditApi, JumpHostsWithTheirOwnCredentials) {
    struct Seen {
        std::mutex m;
        std::vector<std::string> what;
    };
    tracked_ptr seen = make_tracked<Seen>();   // shared with the server's callbacks: a managed object they hold
    net::ssh::server b = echo_server();
    b.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return false; };
    b.check_password = [seen](const sgcl::string& user, sgcl::string_view pw) {
        std::lock_guard g(seen->m);
        seen->what.push_back("password " + text(user) + " " + std::string(pw));
        return pw == "bastion-pw";
    };
    b.check_keyboard_interactive = [seen](const sgcl::string&, const vector<crypto::secret_text>& answers) {
        std::lock_guard g(seen->m);
        seen->what.push_back("otp " + (answers.empty() ? std::string() : std::string(answers[0].as_string_view())));
        return answers.size() == 1 && answers[0].as_string_view() == "123456";
    };
    b.prompts = {net::ssh::prompt{sgcl::string("OTP: "), false}};
    b.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
    LocalServer bastion(b);
    LocalServer target(echo_server());
    auto o = client_options();
    o.password = "secret";   // the target's: never the bastion's
    o.jump = {bastion.address()};
    o.timeout = 30 * second;   // a net (RULES, tests under load), not a measure
    std::string asked;
    o.jump_options = [&asked](const sgcl::string& address, net::ssh::client::options& hop) {
        asked = text(address);
        EXPECT_TRUE(hop.password.empty());
        EXPECT_FALSE(hop.forward_agent);
        hop.user = "jumper";
        hop.password = "bastion-pw";
    };
    auto c = net::ssh::client::connect(target.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(asked, text(bastion.address()));
    EXPECT_EQ(text(c->run(sgcl::string("through"))->out), "cmd=through sub= in=");
    {
        std::lock_guard g(seen->m);
        ASSERT_EQ(seen->what.size(), 1u);
        EXPECT_EQ(seen->what[0], "password jumper bastion-pw");
        seen->what.clear();
    }
    EXPECT_TRUE(c->close());
    // two-factor prompts of the bastion's
    o.jump_options = [](const sgcl::string&, net::ssh::client::options& hop) {
        hop.keyboard_interactive = [](const sgcl::string&, const sgcl::string&, const vector<net::ssh::prompt>& p) {
            vector<crypto::secret_text> answers;
            for (size_t i = 0; i < p.size(); ++i) {
                answers.push_back(crypto::secret_text("123456"));
            }
            return answers;
        };
    };
    auto k = net::ssh::client::connect(target.address(), o);
    ASSERT_TRUE(k) << text(k.error().message());
    EXPECT_TRUE(k->close());
    // through the configuration's ProxyJump
    auto cfg = net::ssh::config::parse(sgcl::string("Host target\n  HostName 127.0.0.1\n  Port " + std::to_string(target.port) +
                                                    "\n  ProxyJump bastion\nHost bastion\n  HostName 127.0.0.1\n  Port " + std::to_string(bastion.port) + "\n"));
    ASSERT_TRUE(cfg);
    o.jump = {};
    asked.clear();
    o.jump_options = [&asked](const sgcl::string& address, net::ssh::client::options& hop) {
        asked = text(address);
        hop.password = "bastion-pw";
    };
    auto byc = net::ssh::client::connect(sgcl::string("target"), *cfg, o);
    ASSERT_TRUE(byc) << text(byc.error().message());
    EXPECT_EQ(asked, "127.0.0.1:" + std::to_string(bastion.port));
    EXPECT_TRUE(byc->close());
    // unset: the bastion gets no password (as before)
    o.jump = {bastion.address()};
    o.jump_options = {};
    auto none = net::ssh::client::connect(target.address(), o);
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), net::errc::ssh_auth_failed);
}
