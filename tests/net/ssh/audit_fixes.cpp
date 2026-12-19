//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The audit's findings of net::ssh (DESIGN 540, P8: net-ssh 1-4, 6-11, 15,
// 17-19), each by what the unchanged module did wrong. Only what the module
// had before the repairs is used here, so that this file built against the
// old headers shows every case failing; audit_api.cpp holds the cases of
// the API the repairs added.
//   - 1: a peer that sends and does not read stops the read loop at the
//     mark; past it during a key exchange it is ended;
//   - 2, 6: a user certificate's critical options (source-address held to
//     the client's address, an unknown or repeated option refused) and its
//     principals (none: refused);
//   - 10: authorized_keys' principals="…" works under the server;
//   - 3: a jump host gets neither the password nor keyboard-interactive's
//     answers, and an agent channel nobody asked for is refused;
//   - 4: a host, a user or a jump host with a shell's character is
//     refused before a ProxyCommand runs;
//   - 7, 8, 15: known_hosts and host certificates;
//   - 9: the peer's wrong guess dropped in the first exchange;
//   - 11: a new exchange after 2^31 packets;
//   - 17: keyboard-interactive given up for another request;
//   - 18: direct-tcpip past max_channels makes no socket;
//   - 19: EXT_INFO after the authentication passed over.
#include <tests/net/ssh/audit_helpers.h>
#include <src/net/ssh/server_state.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/detail/channel_io_state.h>
#include <src/net/ssh/client_state.h>
#include <tests/net/late_link.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace sgcl_ssh_audit;
namespace d = sgcl::net::ssh::detail;

namespace {
    constexpr auto UserCert = net::ssh::certificate_type::user;
    constexpr auto HostCert = net::ssh::certificate_type::host;

    std::string repeated(const std::string& packet, size_t times) {
        std::string s;
        s.reserve(packet.size() * times);
        for (size_t i = 0; i < times; ++i) {
            s += packet;
        }
        return s;
    }

    async::task<> accept_all(net::listener l, tracked_ptr<std::atomic<int>> accepted) {
        vector<net::connection> held;   // kept open while the test looks, closed at the listener's end
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                for (auto& h : held) {
                    (void)h.close();
                }
                co_return;
            }
            held.push_back(*c);
            accepted->fetch_add(1);
        }
    }

    // A connection whose rekey check is driven by the test
    struct RekeyProbe final : d::SshConn {
        explicit RekeyProbe(const net::connection& c)
        : d::SshConn(c, false, d::ConnSettings()) {
        }

        // Whether a new exchange is due once the writing direction has sealed
        // `seq_out` packets under its keys (no byte or time limit reached)
        bool due_at(uint32_t seq_out) {
            std::lock_guard<std::mutex> g(_q);
            _have_session.store(true);
            t->seq_out = seq_out;
            _maybe_rekey_locked();
            return _kex_out;
        }
    };
}

// --- 1: what the read loop posts ------------------------------------------

// 200,000 packets of an unknown number (each answered by UNIMPLEMENTED) from
// a peer that never reads: the read loop stops at the mark (about 15,000 of
// them), the connection waits rather than reading the rest into the queue
// A connection accepted before close() whose task adds it to the list only
// after close() has collected it: refused and closed, no version line. The
// old code added it, sent its version line and began its key exchange: a
// closed server spoke (and served on, close() never reached it). The hooks
// fix the order (tests/net/late_link.h)
TEST(SshAuditFixes, ALateLinkIsNeverGreeted) {
    namespace late = sgcl_test::late_link;
    late::reset();
    LocalServer server(echo_server());
    net::ssh::detail::server_link_test_hook.store(&late::hold);
    auto c = *net::tcp::connect(server.address());
    ASSERT_TRUE(late::wait_held());   // accepted, its task at the link
    net::ssh::detail::server_close_test_hook.store(&late::release);
    server.srv.close();
    net::ssh::detail::server_close_test_hook.store(nullptr);
    net::ssh::detail::server_link_test_hook.store(nullptr);
    auto end = late::read_to_end(c);
    EXPECT_EQ(end.bytes, "");
    EXPECT_TRUE(end.ended);
    (void)c.close();
}

TEST(SshAuditFixes, APeerThatDoesNotReadStopsTheReadLoop) {
    const std::string input = repeated(plain_packet(d::Bytes{200}), 200000);
    auto f = feed(input, true);
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    d::SshConn::start(tracked_ptr<d::SshConn>(c));
    const size_t taken = settled([&] { return f->taken(); });
    EXPECT_LT(taken, input.size() / 2) << "the read loop took " << taken << " of " << input.size() << " bytes";
    EXPECT_FALSE(c->failed.load());   // waiting for the flusher, not ended
    c->fail_with(io::error(io::errc::closed, "test"));
    EXPECT_TRUE(eventually([&] { return f->is_closed(); }));
}

// The peer's KEXINIT, then 200,000 packets of number 40: during the exchange
// nothing of the normal queue goes out, so a peer past the mark is ended
// (a protocol error) without reading the rest
TEST(SshAuditFixes, APeerPastTheMarkDuringAKeyExchangeIsEnded) {
    const std::string input = plain_packet(d::make_kexinit(d::default_preferences(), true, false)) + repeated(plain_packet(d::Bytes{40}), 200000);
    auto f = feed(input, false);
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    d::SshConn::start(tracked_ptr<d::SshConn>(c));
    ASSERT_TRUE(eventually([&] { return c->failed.load(); }));
    EXPECT_EQ(c->current_error().code(), net::errc::ssh_protocol) << text(c->current_error().message());
    EXPECT_LT(f->taken(), input.size() / 2);
}

// --- 2, 6: user certificates ------------------------------------------------

// source-address holds the client's address: a CIDR block, a list, an
// IPv4-mapped address, IPv6; a list that cannot be read lets no one in
TEST(SshAuditFixes, ACertificatesSourceAddressHoldsTheClient) {
    auto block = make_cert(UserCert, {"alice"}, {{"source-address", "192.0.2.0/24"}});
    EXPECT_FALSE(cert_login(block, "alice", endpoint_of("127.0.0.1"), trusts_ca()));
    EXPECT_TRUE(cert_login(block, "alice", endpoint_of("192.0.2.7"), trusts_ca()));
    EXPECT_TRUE(cert_login(block, "alice", endpoint_of("::ffff:192.0.2.7"), trusts_ca()));
    auto list = make_cert(UserCert, {"alice"}, {{"source-address", "10.0.0.0/8,192.0.2.7"}});
    EXPECT_TRUE(cert_login(list, "alice", endpoint_of("192.0.2.7"), trusts_ca()));
    EXPECT_TRUE(cert_login(list, "alice", endpoint_of("10.9.8.7"), trusts_ca()));
    EXPECT_FALSE(cert_login(list, "alice", endpoint_of("192.0.2.8"), trusts_ca()));
    auto v6 = make_cert(UserCert, {"alice"}, {{"source-address", "2001:db8::/32"}});
    EXPECT_TRUE(cert_login(v6, "alice", endpoint_of("2001:db8::5"), trusts_ca()));
    EXPECT_FALSE(cert_login(v6, "alice", endpoint_of("127.0.0.1"), trusts_ca()));
    auto broken = make_cert(UserCert, {"alice"}, {{"source-address", "10.0.0.0/8,not-an-address"}});
    EXPECT_FALSE(cert_login(broken, "alice", endpoint_of("10.1.2.3"), trusts_ca()));
    auto empty = make_cert(UserCert, {"alice"}, {{"source-address", ""}});
    EXPECT_FALSE(cert_login(empty, "alice", endpoint_of("127.0.0.1"), trusts_ca()));
    // without the option the address does not matter
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"alice"}), "alice", endpoint_of("127.0.0.1"), trusts_ca()));
}

// PROTOCOL.certkeys: a critical option the verifier does not know refuses
// the certificate; force-command and source-address are known, each once
TEST(SshAuditFixes, UnknownAndRepeatedCriticalOptionsAreRefused) {
    EXPECT_FALSE(cert_login(make_cert(UserCert, {"alice"}, {{"foo@example.com", ""}}), "alice", endpoint_of("127.0.0.1"), trusts_ca()));
    EXPECT_FALSE(cert_login(make_cert(UserCert, {"alice"}, {{"no-such-option", "x"}}), "alice", endpoint_of("127.0.0.1"), trusts_ca()));
    EXPECT_FALSE(cert_login(make_cert(UserCert, {"alice"}, {{"force-command", "/bin/true"}, {"force-command", "/bin/sh"}}), "alice", endpoint_of("127.0.0.1"),
                            trusts_ca()));
    EXPECT_FALSE(cert_login(make_cert(UserCert, {"alice"}, {{"source-address", "0.0.0.0/0"}, {"source-address", "127.0.0.1"}}), "alice", endpoint_of("127.0.0.1"),
                            trusts_ca()));
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"alice"}, {{"force-command", "/usr/bin/backup"}}), "alice", endpoint_of("127.0.0.1"), trusts_ca()));
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"alice"}, {{"force-command", "/usr/bin/backup"}, {"source-address", "127.0.0.1/32"}}), "alice",
                           endpoint_of("127.0.0.1"), trusts_ca()));
    // a host certificate is no user's
    EXPECT_FALSE(cert_login(make_cert(HostCert, {"alice"}), "alice", endpoint_of("127.0.0.1"), trusts_ca()));
}

// sshd refuses a user certificate without principals (a forgotten -n would
// make it every user's, root's too); a callback that trusts the CA does not
// let it in either
TEST(SshAuditFixes, AUserCertificateWithoutPrincipalsIsRefused) {
    auto none = make_cert(UserCert, {});
    EXPECT_FALSE(cert_login(none, "root", endpoint_of("127.0.0.1"), trusts_ca()));
    EXPECT_FALSE(cert_login(none, "alice", endpoint_of("127.0.0.1"), trusts_ca()));
    auto ak = net::ssh::authorized_keys::parse(sgcl::string("cert-authority " + read_data("ca.pub")));
    EXPECT_FALSE(ak.allows(sgcl::string("root"), none));
}

// --- 10: authorized_keys' principals="…" ---------------------------------

// A cert-authority line with principals="admins" lets a certificate for
// "admins" in as "deploy" (sshd's AuthorizedPrincipals in the line); the
// server leaves the principals to the callback
TEST(SshAuditFixes, PrincipalsOfAnAuthorizedKeysLine) {
    auto with = net::ssh::authorized_keys::parse(sgcl::string("cert-authority,principals=\"admins,ops\" " + read_data("ca.pub")));
    auto by_line = [with](const sgcl::string& u, const net::ssh::public_key& k) { return with.allows(u, k); };
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"admins"}), "deploy", endpoint_of("127.0.0.1"), by_line));
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"x", "ops"}), "deploy", endpoint_of("127.0.0.1"), by_line));
    EXPECT_FALSE(cert_login(make_cert(UserCert, {"deploy"}), "deploy", endpoint_of("127.0.0.1"), by_line));   // the line's principals, not the user
    // a line without principals= holds the user to the certificate's
    auto plain = net::ssh::authorized_keys::parse(sgcl::string("cert-authority " + read_data("ca.pub")));
    auto by_plain = [plain](const sgcl::string& u, const net::ssh::public_key& k) { return plain.allows(u, k); };
    EXPECT_TRUE(cert_login(make_cert(UserCert, {"alice"}), "alice", endpoint_of("127.0.0.1"), by_plain));
    EXPECT_FALSE(cert_login(make_cert(UserCert, {"alice"}), "mallory", endpoint_of("127.0.0.1"), by_plain));
    // allows() refuses an unknown critical option as the server does
    EXPECT_FALSE(plain.allows(sgcl::string("alice"), make_cert(UserCert, {"alice"}, {{"foo@example.com", ""}})));
    EXPECT_TRUE(plain.allows(sgcl::string("alice"), make_cert(UserCert, {"alice"}, {{"force-command", "/bin/true"}})));
}

// --- 17: keyboard-interactive given up ----------------------------------------

// RFC 4256 §3: the client may answer INFO_REQUEST with a new request; the
// server serves it (a failure counted for the method given up)
TEST(SshAuditFixes, KeyboardInteractiveGivenUpForAPassword) {
    auto cfg = server_settings();
    cfg->check_password = [](const sgcl::string& u, sgcl::string_view pw) { return u == "u" && pw == "secret"; };
    cfg->check_keyboard_interactive = [](const sgcl::string&, const vector<crypto::secret_text>&) { return false; };
    auto r = server_auth(cfg, {service_request(), kbd_request("u"), password_request("u", "secret")});
    EXPECT_TRUE(r) << (r ? std::string() : text(r.error().message()));
    // given up twice, then the password, within three tries
    cfg->max_auth_tries = 3;
    auto twice = server_auth(cfg, {service_request(), kbd_request("u"), kbd_request("u"), password_request("u", "secret")});
    EXPECT_TRUE(twice) << (twice ? std::string() : text(twice.error().message()));
}

TEST(SshAuditFixes, KeyboardInteractiveGivenUpCountsAFailure) {
    auto cfg = server_settings();
    cfg->check_password = [](const sgcl::string& u, sgcl::string_view pw) { return u == "u" && pw == "secret"; };
    cfg->check_keyboard_interactive = [](const sgcl::string&, const vector<crypto::secret_text>&) { return false; };
    cfg->max_auth_tries = 2;
    auto r = server_auth(cfg, {service_request(), kbd_request("u"), kbd_request("u"), password_request("u", "secret")});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::ssh_auth_failed) << text(r.error().message());
}

// --- 3: jump hosts and the agent ------------------------------------------------

// The bastion takes passwords and keyboard-interactive only: it never sees
// the target's password or answers, and the client fails to authenticate
// to it rather than hand them over
TEST(SshAuditFixes, JumpHostsGetNoPassword) {
    struct Seen {
        std::mutex m;
        std::vector<std::string> what;
    };
    tracked_ptr seen = make_tracked<Seen>();   // the callbacks may outlive the test's frame: a managed object they hold
    net::ssh::server b = echo_server();
    b.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return false; };
    b.check_password = [seen](const sgcl::string&, sgcl::string_view pw) {
        std::lock_guard g(seen->m);
        seen->what.push_back("password " + std::string(pw));
        return true;
    };
    b.check_keyboard_interactive = [seen](const sgcl::string&, const vector<crypto::secret_text>&) {
        std::lock_guard g(seen->m);
        seen->what.push_back("keyboard-interactive");
        return true;
    };
    b.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
    LocalServer bastion(b);
    LocalServer target(echo_server());
    auto o = client_options();
    o.password = "secret";
    o.keyboard_interactive = [](const sgcl::string&, const sgcl::string&, const vector<net::ssh::prompt>& p) {
        vector<crypto::secret_text> answers;
        for (size_t i = 0; i < p.size(); ++i) {
            answers.push_back(crypto::secret_text("secret"));
        }
        return answers;
    };
    o.jump = {bastion.address()};
    o.timeout = 30 * second;   // a net (RULES, tests under load), not a measure
    auto c = net::ssh::client::connect(target.address(), o);
    {
        std::lock_guard g(seen->m);
        EXPECT_TRUE(seen->what.empty()) << seen->what.front();
    }
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), net::errc::ssh_auth_failed) << text(c.error().message());
}

// A server that opens auth-agent@openssh.com on a connection with
// forward_agent set, no session of which asked for the agent (a jump host,
// whose connection opens no session): OPEN_FAILURE, the agent's socket
// never connected
TEST(SshAuditFixes, AnAgentChannelNobodyAskedForIsRefused) {
    auto dir = temp_dir("agent");
    const std::string path = (dir / "agent.sock").string();
    auto l = net::unix_domain::listen(sgcl::string(path));
    ASSERT_TRUE(l) << text(l.error().message());
    auto f = feed();
    tracked_ptr c = make_tracked<d::ClientConn>(as_connection(f), d::ConnSettings());
    c->forward_agent = true;
    c->agent_path = sgcl::string(path);
    c->authenticated.store(true);
    d::Bytes open;
    d::Writer w(open);
    w.u8(d::MsgChannelOpen).string("auth-agent@openssh.com").u32(5).u32(1 << 20).u32(32768);
    EXPECT_FALSE(c->dispatch(open.data(), open.size()));
    ASSERT_TRUE(eventually([&] {
        auto ms = messages_of(f->written());
        return count_of(ms, d::MsgChannelOpenConfirmation) + count_of(ms, d::MsgChannelOpenFailure) > 0;
    }));
    auto ms = messages_of(f->written());
    EXPECT_EQ(count_of(ms, d::MsgChannelOpenFailure), 1u);
    EXPECT_EQ(count_of(ms, d::MsgChannelOpenConfirmation), 0u);
    c->fail_with(io::error(io::errc::closed, "test"));
    (void)l->close();
    std::filesystem::remove_all(dir);
}

// --- 4: names a ProxyCommand puts into a shell's line --------------------------

TEST(SshAuditFixes, ShellCharactersInNamesForAProxyCommand) {
    auto dir = temp_dir("shell");
    auto cfg = net::ssh::config::parse(sgcl::string("Host *\n  ProxyCommand /bin/echo %h %r %n\n"));
    ASSERT_TRUE(cfg);
    auto o = client_options();
    o.user = sgcl::string();   // the name's own
    o.timeout = 5 * second;
    auto touch = [&](const std::string& file) { return "$(touch${IFS}" + (dir / file).string() + ")"; };
    struct Case {
        std::string host;
        std::string jump;
        std::string file;
    };
    const std::vector<Case> cases = {
        {"h" + touch("host"), "", "host"},
        {"u" + touch("user") + "@h", "", "user"},
        {"h", "j" + touch("jump"), "jump"},
        {"h", "u" + touch("jump_user") + "@j", "jump_user"},
        {"h`touch${IFS}" + (dir / "tick").string() + "`", "", "tick"},
        {"h;touch${IFS}" + (dir / "semi").string(), "", "semi"},
        {"-oProxyCommand=touch${IFS}" + (dir / "dash").string(), "", "dash"},
        {"h|touch", "", "-"},
        {"h a", "", "-"},
        {"h\tx", "", "-"},
        {"u'x@h", "", "-"},
        {"h", "-j", "-"},
        {"x$IFS-oX@h", "", "-"},
        {"a*@h", "", "-"},
    };
    for (const auto& k : cases) {
        SCOPED_TRACE(k.host + " jump " + k.jump);
        auto x = o;
        if (!k.jump.empty()) {
            x.jump = {sgcl::string(k.jump)};
        }
        auto r = net::ssh::client::connect(sgcl::string(k.host), *cfg, x);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::invalid_address) << text(r.error().message());
        EXPECT_FALSE(std::filesystem::exists(dir / k.file));
    }
    // a name of the usual forms is not refused for it
    auto refused_by_false = net::ssh::config::parse(sgcl::string("Host *\n  ProxyCommand /usr/bin/false\n"));
    ASSERT_TRUE(refused_by_false);
    for (const char* name : {"[::1]", "user@host.example", "host_1.example", "a.b-c", "127.0.0.1", "PC$@host", "CORP\\alice@host"}) {
        SCOPED_TRACE(name);
        auto r = net::ssh::client::connect(sgcl::string(name), *refused_by_false, o);
        ASSERT_FALSE(r);
        EXPECT_NE(r.error().code(), net::errc::invalid_address) << text(r.error().message());
    }
    std::filesystem::remove_all(dir);
}

// --- a waited session's window (found by the review of the repairs) -------------

// A session whose output filled the whole window unread, then waited for:
// what waits is dropped and its window given back, and the window counted
// again on our side, so that what the server sends next is taken (it was
// refused as past the window, which ended the connection)
TEST(SshAuditFixes, WaitAfterTheWindowFilled) {
    tracked_ptr written = make_tracked<std::atomic<int>>(0);   // shared with the handler's frame
    net::ssh::server srv = echo_server();
    srv.handle([written](net::ssh::server_session s) -> async::task<> {
        vector<byte> block(65536);
        for (int i = 0; i < 100; ++i) {   // 6.5 MB: past any window
            if (!co_await s.output().async_write(block.as_slice())) {
                break;
            }
            written->fetch_add(1);
        }
        co_await s.async_exit(5);
    });
    LocalServer s(srv);
    auto c = net::ssh::client::connect(s.address(), client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    auto sess = c->open_session();
    ASSERT_TRUE(sess) << text(sess.error().message());
    ASSERT_TRUE(sess->exec(sgcl::string("flood")));
    // the window filled, nothing read: the server's writes stop (about 32 blocks of the 2 MB window)
    (void)settled([&] { return written->load(); });
    auto st = sess->wait();
    ASSERT_TRUE(st) << text(st.error().message());
    EXPECT_EQ(st->code, 5);
    EXPECT_FALSE(c->is_closed());
}

// --- 7, 8, 15: known_hosts ----------------------------------------------------

TEST(SshAuditFixes, KnownHostsCertificatesAndCase) {
    const std::string ca(pub("ca.pub").to_string().as_string_view());
    // 7: a host certificate with a critical option is refused
    auto kh = net::ssh::known_hosts::parse(sgcl::string("@cert-authority localhost " + ca + "\n")).value();
    EXPECT_TRUE(kh.check(sgcl::string("localhost"), make_cert(HostCert, {"localhost"})));
    auto opt = kh.check(sgcl::string("localhost"), make_cert(HostCert, {"localhost"}, {{"force-command", "x"}}));
    ASSERT_FALSE(opt);
    EXPECT_EQ(opt.error().code(), net::errc::ssh_host_key_unknown);
    // 8: a certificate of a key known plainly is that key
    auto plain = net::ssh::known_hosts::parse(sgcl::string("localhost " + read_data("host.pub"))).value();
    auto cert = pub("host-cert.pub");
    auto r = plain.check(sgcl::string("localhost"), cert);
    EXPECT_TRUE(r) << (r ? std::string() : text(r.error().message()));
    EXPECT_TRUE(plain.check(sgcl::string("localhost"), pub("host.pub")));
    // 15: wildcard principals of a host certificate
    auto wild = make_cert(HostCert, {"*.example.com"});
    auto kw = net::ssh::known_hosts::parse(sgcl::string("@cert-authority *.example.com " + ca + "\n")).value();
    EXPECT_TRUE(kw.check(sgcl::string("a.example.com"), wild));
    EXPECT_TRUE(kw.check(sgcl::string("b.example.com:22"), wild));
    auto q = make_cert(HostCert, {"web?.example.com"});
    EXPECT_TRUE(kw.check(sgcl::string("web1.example.com"), q));
    auto no = kw.check(sgcl::string("web12.example.com"), q);
    ASSERT_FALSE(no);
    EXPECT_EQ(no.error().code(), net::errc::ssh_host_key_unknown);
    // 15: a hashed line matches the name in any case, ssh-keygen's as ours
    auto dir = temp_dir("kh_case");
    const std::string file = (dir / "known_hosts").string();
    auto loaded = net::ssh::known_hosts::load(sgcl::string(file));
    ASSERT_TRUE(loaded);
    auto key = pub("host.pub");
    ASSERT_TRUE(loaded->add(sgcl::string("Example.COM:22"), key, true));
    auto again = net::ssh::known_hosts::load(sgcl::string(file));
    ASSERT_TRUE(again);
    EXPECT_TRUE(again->check(sgcl::string("example.com"), key));
    EXPECT_TRUE(again->check(sgcl::string("EXAMPLE.com:22"), key));
    if (have("/usr/bin/ssh-keygen")) {
        EXPECT_NE(shell("/usr/bin/ssh-keygen -F example.com -f '" + file + "' 2>/dev/null").find("|1|"), std::string::npos);
        std::ofstream(dir / "h") << "example.org " << read_data("host.pub");
        shell("/usr/bin/ssh-keygen -H -f '" + (dir / "h").string() + "' >/dev/null 2>&1");
        ASSERT_NE(read_file((dir / "h").string()).find("|1|"), std::string::npos);
        auto hashed = net::ssh::known_hosts::load(sgcl::string((dir / "h").string()));
        ASSERT_TRUE(hashed);
        EXPECT_TRUE(hashed->check(sgcl::string("Example.ORG"), key));
    }
    std::filesystem::remove_all(dir);
}

// --- 9: the peer's wrong guess ------------------------------------------------

// RFC 4253 §7: a KEXINIT with first_kex_packet_follows whose first method is
// not the server's: the guessed packet that follows is dropped, the next one
// taken; the server's KEX_REPLY comes
TEST(SshAuditFixes, AWrongGuessIsDroppedInTheFirstExchange) {
    net::ssh::server srv = echo_server();
    srv.kex = {sgcl::string("mlkem768x25519-sha256"), sgcl::string("curve25519-sha256")};
    LocalServer s(srv);
    auto prefs = d::default_preferences();
    prefs.kex = {"curve25519-sha256"};
    d::Bytes kexinit = d::make_kexinit(prefs, true, false);
    kexinit[kexinit.size() - 5] = 1;   // first_kex_packet_follows
    const d::Bytes guess = {d::MsgKexInit, 0, 0, 0, 1, 0x42};
    d::KexExchange x(*d::find_kex("curve25519-sha256"));
    const d::Bytes init = x.client_init();
    auto connected = net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), s.port));
    ASSERT_TRUE(connected);
    auto c = *connected;
    ASSERT_TRUE(c.write(sgcl::string("SSH-2.0-test\r\n" + plain_packet(kexinit) + plain_packet(guess) + plain_packet(init))));
    c.set_read_deadline(sgcl::clock::now() + 30 * second);   // a net (RULES, tests under load), not a measure
    std::string got;
    vector<byte> buf(65536);
    bool replied = false;
    while (!replied) {
        auto n = c.read(buf.as_slice());
        if (!n || *n == 0) {
            break;
        }
        got.append(reinterpret_cast<const char*>(buf.data()), *n);
        const size_t eol = got.find('\n');
        replied = eol != std::string::npos && count_of(messages_of(got, eol + 1), d::MsgKexReply) > 0;
    }
    EXPECT_TRUE(replied);
    (void)c.close();
}

// --- 11: a new exchange by packets ----------------------------------------------

TEST(SshAuditFixes, ANewExchangeAfter2To31Packets) {
    tracked_ptr below = make_tracked<RekeyProbe>(as_connection(feed()));
    EXPECT_FALSE(below->due_at((uint32_t(1) << 31) - 1));
    tracked_ptr at = make_tracked<RekeyProbe>(as_connection(feed()));
    EXPECT_TRUE(at->due_at(uint32_t(1) << 31));
    tracked_ptr near_wrap = make_tracked<RekeyProbe>(as_connection(feed()));
    EXPECT_TRUE(near_wrap->due_at(UINT32_MAX));
}

// --- 18: direct-tcpip's channels -------------------------------------------------

// 100 direct-tcpip opens at once on one connection: the channels' room
// (64) taken before each connect, so at most 64 sockets reach the target;
// every open answered
TEST(SshAuditFixes, DirectTcpipPastMaxChannelsMakesNoSocket) {
    auto listening = net::tcp::listen(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(listening);
    auto target = *listening;
    const uint16_t port = target.local_endpoint().port();
    tracked_ptr accepted = make_tracked<std::atomic<int>>(0);   // shared with the accepting task's frame
    async::go(accept_all(target, accepted));
    auto cfg = server_settings();
    cfg->allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
    auto f = feed();
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), cfg);
    c->authenticated.store(true);
    for (uint32_t i = 0; i < 100; ++i) {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgChannelOpen).string("direct-tcpip").u32(i).u32(1 << 20).u32(32768).string("127.0.0.1").u32(port).string("127.0.0.1").u32(40000);
        EXPECT_FALSE(c->dispatch(b.data(), b.size()));
    }
    EXPECT_TRUE(eventually([&] {
        auto ms = messages_of(f->written());
        return count_of(ms, d::MsgChannelOpenConfirmation) + count_of(ms, d::MsgChannelOpenFailure) == 100;
    }));
    // each confirmed open's socket reached the target (waited for: the
    // target's accepts may come after the answers), then a window of
    // absence for a socket past them (a refused open that connected all
    // the same); a count that stopped at the first quiet gap read short
    // under load (RULES, tests under load)
    auto ms = messages_of(f->written());
    const size_t confirmed = count_of(ms, d::MsgChannelOpenConfirmation);
    EXPECT_LE(confirmed, 64u);
    EXPECT_GE(confirmed, 1u);
    EXPECT_TRUE(eventually([&] { return size_t(accepted->load()) >= confirmed; })) << accepted->load() << " of " << confirmed;
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const int n = accepted->load();
    EXPECT_LE(n, 64);
    EXPECT_EQ(size_t(n), confirmed);
    c->fail_with(io::error(io::errc::closed, "test"));
    (void)target.close();
}

// --- 18: handshakes in progress ------------------------------------------------------

// 64 connections in their handshake (the server's version line read, nothing
// sent back) hold every place of the default limit: the 65th is closed as it
// is accepted, no version line, no key exchange for it
TEST(SshAuditFixes, HandshakesInProgressAreLimited) {
    net::ssh::server srv = echo_server();
    srv.max_startups_per_address = 0;   // every connection here comes from 127.0.0.1: max_startups alone is tested
    LocalServer s(srv);
    const auto at = net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), s.port);
    // the wait: a net (RULES, tests under load) for a line that
    // comes, a window of absence for the one past the limit
    auto version_line = [](net::connection& c, sgcl::duration wait) {
        c.set_read_deadline(sgcl::clock::now() + wait);
        vector<byte> buf(256);
        auto n = c.read(buf.as_slice());
        return n && *n > 0;
    };
    vector<net::connection> held;
    for (int i = 0; i < 64; ++i) {
        auto c = net::tcp::connect(at);
        ASSERT_TRUE(c);
        ASSERT_TRUE(version_line(*c, 30 * second)) << i;
        held.push_back(*c);
    }
    auto past = net::tcp::connect(at);
    ASSERT_TRUE(past);
    EXPECT_FALSE(version_line(*past, 2 * second));
    (void)past->close();
    for (auto& c : held) {
        (void)c.close();
    }
}

// --- 19: EXT_INFO ------------------------------------------------------------------

TEST(SshAuditFixes, ExtInfoAfterTheAuthenticationIsPassedOver) {
    tracked_ptr c = make_tracked<d::ClientConn>(as_connection(feed()), d::ConnSettings());
    auto ext = [](const char* algs) {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgExtInfo).u32(1).string("server-sig-algs").string(algs);
        return b;
    };
    const d::Bytes first = ext("ssh-ed25519,rsa-sha2-512");
    EXPECT_FALSE(c->dispatch(first.data(), first.size()));
    ASSERT_EQ(c->server_sig_algs.size(), 2u);
    c->authenticated.store(true);
    const d::Bytes late = ext("rsa-sha2-256");
    EXPECT_FALSE(c->dispatch(late.data(), late.size()));
    ASSERT_EQ(c->server_sig_algs.size(), 2u);
    EXPECT_EQ(c->server_sig_algs[0], "ssh-ed25519");
    c->fail_with(io::error(io::errc::closed, "test"));
}
