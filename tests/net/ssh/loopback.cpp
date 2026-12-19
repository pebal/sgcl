//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ssh's client against its server on the loopback: every key
// exchange, cipher, MAC and host key algorithm (certificates included),
// every authentication method and its failures, sessions (exec, shell,
// subsystem, a terminal and its size, the environment, signals, an exit by
// a signal, streams of megabytes both ways, many at once), forwarding both
// ways, rekeying forced by a small limit, compression, keepalive, the
// host key's checks, the limits of the server, strict KEX against packets
// injected into the first exchange, a corrupted stream, timeouts, stops
// and closes.
#include <tests/net/ssh/helpers.h>
#include <sgcl/crypto/rsa.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/detail/channel_io_state.h>
#include <src/net/ssh/client_state.h>
#include <tests/common/text_bytes.h>
#include <tests/expected_access.h>
#include <tests/net/hook_throw.h>

#include <sgcl/core/thread.h>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include <sys/socket.h>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace d = sgcl::net::ssh::detail;

namespace {
    std::string run_echo(const net::ssh::client& c, const std::string& cmd = "hello") {
        auto r = c.run(sgcl::string(cmd));
        if (!r) {
            return "error: " + text(r.error().message());
        }
        return text(r->out) + "|" + text(r->err) + "|" + std::to_string(r->status.code);
    }

    uint64_t kexes(const net::ssh::client& c) {
        return d::ClientAccess::conn(c)->kex_count();
    }
}

TEST(SshLoopback, RunOneLine) {
    LocalServer s(echo_server());
    auto c = net::ssh::client::connect(s.address(), client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0");
    EXPECT_EQ(run_echo(*c, "exit 42"), "cmd=exit 42 sub= in=|err|42");
    EXPECT_EQ(c->user(), "user");
    EXPECT_EQ(text(c->server_version()), std::string(d::SoftwareVersion));
    EXPECT_EQ(c->host_key(), key("ed25519").public_key());
    EXPECT_FALSE(c->is_closed());
    EXPECT_TRUE(c->close());
    EXPECT_TRUE(c->is_closed());
    EXPECT_FALSE(c->run(sgcl::string("x")));
}

TEST(SshLoopback, EveryKexCipherMacAndHostKey) {
    net::ssh::server srv = echo_server();
    srv.host_keys = {key("ed25519"), key("p256"), key("p384_enc", "correct horse"), key("p521"), key("rsa")};
    srv.kex = {};
    for (const auto& k : d::kex_table) {
        srv.kex.push_back(sgcl::string(k.name));
    }
    LocalServer s(srv);
    for (const auto& k : d::kex_table) {
        auto o = client_options();
        o.kex = {sgcl::string(k.name)};
        auto c = net::ssh::client::connect(s.address(), o);
        ASSERT_TRUE(c) << k.name << ": " << text(c.error().message());
        EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0") << k.name;
    }
    for (const auto& ci : d::cipher_table) {
        for (const auto& m : d::mac_table) {
            auto o = client_options();
            o.ciphers = {sgcl::string(ci.name)};
            o.macs = {sgcl::string(m.name)};
            auto c = net::ssh::client::connect(s.address(), o);
            ASSERT_TRUE(c) << ci.name << " " << m.name << ": " << text(c.error().message());
            EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0") << ci.name << " " << m.name;
            if (ci.aead) {
                break;
            }
        }
    }
    for (const char* hk : {"ssh-ed25519", "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521", "rsa-sha2-512", "rsa-sha2-256"}) {
        auto o = client_options();
        o.host_key_algorithms = {sgcl::string(hk)};
        auto c = net::ssh::client::connect(s.address(), o);
        ASSERT_TRUE(c) << hk << ": " << text(c.error().message());
        EXPECT_EQ(text(c->host_key().type_name()), std::string(std::string_view(hk).substr(0, 4) == "rsa-" ? "ssh-rsa" : hk));
        EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0") << hk;
    }
}

TEST(SshLoopback, ClientKeysOfEveryKind) {
    LocalServer s(echo_server());
    for (const char* k : {"ed25519", "p256", "p521", "rsa", "rsa_pkcs8.pem", "p256_sec1.pem", "p521_pkcs8.pem", "ed25519_pkcs8.pem"}) {
        auto o = client_options();
        o.keys = {key(k)};
        auto c = net::ssh::client::connect(s.address(), o);
        ASSERT_TRUE(c) << k << ": " << text(c.error().message());
        EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0") << k;
    }
}

// DESIGN 923: an RSA key that faults (dP changed after its checks, crypto's
// test hook) signs nothing, and the connection ends with an error instead
// of an exception out of its task. The client's authentication: refused
// with ssh_auth_failed naming the fault; the server serves the next client
// (on 50add1a81 crypto's std::runtime_error came out of client::connect)
TEST(SshLoopback, AnRsaFaultEndsTheClientsAuthentication) {
    auto rsa = crypto::rsa::private_key::generate(2048);
    crypto::detail::RsaAccess::break_dp(rsa, 100);
    LocalServer s(echo_server());
    auto o = client_options();
    o.keys = {net::ssh::private_key::from_key(rsa)};
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), net::errc::ssh_auth_failed);
    EXPECT_NE(text(c.error().message()).find("a fault in the computation"), std::string::npos) << text(c.error().message());
    auto good = net::ssh::client::connect(s.address(), client_options());
    ASSERT_TRUE(good) << text(good.error().message());
    EXPECT_EQ(run_echo(*good), "cmd=hello sub= in=|err|0");
}

// The server's host key: the handshake ends with an error the client gets
// at once (no time runs out), and the server takes the next connection
TEST(SshLoopback, AnRsaFaultEndsTheServersHandshake) {
    auto rsa = crypto::rsa::private_key::generate(2048);
    crypto::detail::RsaAccess::break_dp(rsa, 100);
    net::ssh::server srv = echo_server();
    srv.host_keys = {net::ssh::private_key::from_key(rsa)};
    LocalServer s(srv);
    for (int i = 0; i < 2; ++i) {
        auto o = client_options();
        o.host_key_algorithms = {sgcl::string("rsa-sha2-512")};
        auto c = net::ssh::client::connect(s.address(), o);   // client_options' 30 s net: a handshake left waiting is a timeout
        ASSERT_FALSE(c) << i;
        EXPECT_FALSE(c.error().is_timeout()) << i << " " << text(c.error().message());
        if (i == 0) {
            std::printf("AnRsaFaultEndsTheServersHandshake: the client's error: %s\n", text(c.error().message()).c_str());
        }
    }
}

TEST(SshLoopback, AuthenticationMethodsAndFailures) {
    net::ssh::server srv = echo_server();
    srv.check_public_key = [](const sgcl::string& user, const net::ssh::public_key& k) {
        return user == "user" && k == net::ssh::public_key::parse(sgcl::string(read_data("p256.pub")))->with_comment(sgcl::string());
    };
    srv.check_keyboard_interactive = [](const sgcl::string& user, const vector<crypto::secret_text>& answers) {
        return user == "kbd" && answers.size() == 2 && answers[0].as_string_view() == "one" && answers[1].as_string_view() == "two";
    };
    srv.prompts = {net::ssh::prompt{sgcl::string("First: "), true}, net::ssh::prompt{sgcl::string("Second: "), false}};
    srv.max_auth_tries = 3;
    LocalServer s(srv);
    // a key the server takes, after one it does not
    auto o = client_options();
    o.keys = {key("ed25519"), key("p256")};
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    // a password
    o = client_options();
    o.keys = {};
    o.password = "secret";
    ASSERT_TRUE(net::ssh::client::connect(s.address(), o));
    // keyboard-interactive: the prompts as the server sent them
    o = client_options();
    o.keys = {};
    o.user = "kbd";
    std::string seen;
    o.keyboard_interactive = [&seen](const sgcl::string&, const sgcl::string&, const vector<net::ssh::prompt>& p) {
        for (auto& x : p) {
            seen += text(x.text) + (x.echo ? "+" : "-");
        }
        vector<crypto::secret_text> answers;
        answers.push_back(crypto::secret_text("one"));
        answers.push_back(crypto::secret_text("two"));
        return answers;
    };
    ASSERT_TRUE(net::ssh::client::connect(s.address(), o));
    EXPECT_EQ(seen, "First: +Second: -");
    // failures: what was tried and what the server takes
    o = client_options();
    o.password = "wrong";
    auto f = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().code(), net::errc::ssh_auth_failed);
    EXPECT_NE(text(f.error().message()).find("publickey, password"), std::string::npos) << text(f.error().message());
    EXPECT_NE(text(f.error().message()).find("keyboard-interactive"), std::string::npos);
    // nothing to try
    o = client_options();
    o.keys = {};
    auto n = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(n);
    EXPECT_EQ(n.error().code(), net::errc::ssh_auth_failed);
}

TEST(SshLoopback, TooManyFailuresEndTheConnection) {
    net::ssh::server srv = echo_server();
    srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return false; };
    srv.max_auth_tries = 2;
    LocalServer s(srv);
    auto o = client_options();
    o.keys = {key("ed25519"), key("p256"), key("rsa")};
    o.password = "secret";   // never reached: the server ends it after two failures
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), net::errc::ssh_auth_failed) << text(c.error().message());
}

TEST(SshLoopback, NoClientAuth) {
    net::ssh::server srv = echo_server();
    srv.no_client_auth = true;
    srv.check_public_key = nullptr;
    srv.check_password = nullptr;
    LocalServer s(srv);
    auto o = client_options();
    o.keys = {};
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0");
}

TEST(SshLoopback, UserCertificates) {
    net::ssh::server srv = echo_server();
    auto keys = net::ssh::authorized_keys::parse(sgcl::string("cert-authority " + read_data("ca.pub")));
    srv.check_public_key = [keys](const sgcl::string& user, const net::ssh::public_key& k) { return keys.allows(user, k); };
    LocalServer s(srv);
    auto o = client_options();
    o.user = "alice";
    o.certificates = {pub("ed25519-cert.pub")};
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    // a user the certificate is not for: the certificate is refused, the plain key too
    o.user = "mallory";
    EXPECT_FALSE(net::ssh::client::connect(s.address(), o));
    // without the certificate the plain key is not in authorized_keys
    o.user = "alice";
    o.certificates = {};
    EXPECT_FALSE(net::ssh::client::connect(s.address(), o));
}

TEST(SshLoopback, HostKeyChecks) {
    net::ssh::server srv = echo_server();
    srv.host_keys = {key("p256")};
    LocalServer s(srv);
    auto o = client_options();
    o.insecure_ignore_host_key = false;
    o.known_hosts = net::ssh::known_hosts::parse(sgcl::string("[127.0.0.1]:" + std::to_string(s.port) + " " + read_data("p256.pub"))).value();
    EXPECT_TRUE(net::ssh::client::connect(s.address(), o));
    o.known_hosts = net::ssh::known_hosts::parse(sgcl::string("[127.0.0.1]:" + std::to_string(s.port) + " " + read_data("host.pub"))).value();
    auto m = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), net::errc::ssh_host_key_mismatch);
    o.known_hosts = net::ssh::known_hosts();
    auto u = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(u);
    EXPECT_EQ(u.error().code(), net::errc::ssh_host_key_unknown);
    // the callback decides, with the address and the key
    std::string asked;
    o.host_key_callback = [&asked](const sgcl::string& address, const net::ssh::public_key& k) -> expected<void, io::error> {
        asked = text(address) + " " + text(k.type_name());
        return {};
    };
    EXPECT_TRUE(net::ssh::client::connect(s.address(), o));
    EXPECT_EQ(asked, "127.0.0.1:" + std::to_string(s.port) + " ecdsa-sha2-nistp256");
    o.host_key_callback = [](const sgcl::string&, const net::ssh::public_key&) -> expected<void, io::error> {
        return unexpected(io::error(net::errc::ssh_host_key_unknown, "test"));
    };
    EXPECT_EQ(net::ssh::client::connect(s.address(), o).error().code(), net::errc::ssh_host_key_unknown);
}

// A host_key_callback that throws refuses the key (DESIGN 1244, round 1):
// the connect fails with the client's error for a key not accepted, its
// message the callable's text, and the process goes on (before, the throw
// left the first key exchange's noexcept and ended the program); the next
// connect, its callback answering, is made. Both kinds of exception
TEST(SshLoopback, AThrowingHostKeyCallbackRefusesTheKey) {
    hook_throw::CountUnhandled unhandled;
    net::ssh::server srv = echo_server();
    srv.host_keys = {key("p256")};
    LocalServer s(srv);
    auto o = client_options();
    o.insecure_ignore_host_key = false;
    for (auto k : hook_throw::kinds) {
        o.host_key_callback = [k](const sgcl::string&, const net::ssh::public_key&) -> expected<void, io::error> {
            hook_throw::raise(k);
        };
        auto c = net::ssh::client::connect(s.address(), o);
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), net::errc::ssh_host_key_unknown);
        const std::string m = text(c.error().message());
        EXPECT_NE(m.find("the host key was not accepted"), std::string::npos) << m;
        EXPECT_NE(m.find("host_key_callback threw"), std::string::npos) << m;
        EXPECT_EQ(m.find(hook_throw::what_text) != std::string::npos, k == hook_throw::kind::standard) << m;
    }
    o.host_key_callback = [](const sgcl::string&, const net::ssh::public_key&) -> expected<void, io::error> {
        return {};
    };
    EXPECT_TRUE(net::ssh::client::connect(s.address(), o));
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

TEST(SshLoopback, HostCertificates) {
    net::ssh::server srv = echo_server();
    srv.host_keys = {key("host")};
    srv.host_certificates = {pub("host-cert.pub")};
    LocalServer s(srv);
    auto o = client_options();
    o.insecure_ignore_host_key = false;
    o.known_hosts = net::ssh::known_hosts::parse(sgcl::string("@cert-authority [127.0.0.1]:* " + read_data("ca.pub"))).value();
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_TRUE(c->host_key().is_certificate());
    // the plain key offered alone is not known
    o.host_key_algorithms = {sgcl::string("ecdsa-sha2-nistp256")};
    EXPECT_EQ(net::ssh::client::connect(s.address(), o).error().code(), net::errc::ssh_host_key_unknown);
}

TEST(SshLoopback, SessionRequestsAndStreams) {
    net::ssh::server srv = echo_server();
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        std::string info = std::to_string(int(s.kind())) + " " + text(s.command()) + text(s.subsystem());
        if (auto p = s.pty()) {
            info += " pty " + text(p->term) + " " + std::to_string(p->columns) + "x" + std::to_string(p->rows) + " modes " + std::to_string(p->modes.size());
        }
        for (auto& e : s.env()) {
            info += " " + text(e.first) + "=" + text(e.second);
        }
        co_await s.output().async_write(sgcl::string(info + "\n"));
        // the input echoed line by line until its end; a window change and a
        // signal reported as they come
        vector<byte> buf(4096);
        auto in = s.input();
        for (;;) {
            auto n = co_await in.async_read(buf.as_slice());
            if (!n || *n == 0) {
                break;
            }
            std::string got(reinterpret_cast<const char*>(buf.data()), *n);
            if (got.find("size?") != std::string::npos) {
                auto p = s.pty();
                got = std::to_string(p->columns) + "x" + std::to_string(p->rows) + "\n";
            } else if (got.find("signal?") != std::string::npos) {
                got = text(s.last_signal()) + "\n";
            }
            co_await s.output().async_write(kept_bytes(got));
        }
        if (s.kind() == net::ssh::session_kind::shell) {
            co_await s.async_exit_signal(sgcl::string("TERM"), true, sgcl::string("stopped"));
        }
    });
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto sess = c.open_session();
    ASSERT_TRUE(sess);
    net::ssh::pty p;
    p.term = "vt100";
    p.columns = 132;
    p.rows = 43;
    p.modes = {{53, 0}, {50, 1}};
    ASSERT_TRUE(sess->request_pty(p));
    ASSERT_TRUE(sess->set_env(sgcl::string("LANG"), sgcl::string("C")));
    ASSERT_TRUE(sess->shell());
    EXPECT_FALSE(sess->exec(sgcl::string("again")));   // a second start refused
    auto out = io::buffered_reader(sess->output());
    auto line = out.read_line();
    ASSERT_TRUE(line && *line);
    EXPECT_EQ(std::string(**line), "1  pty vt100 132x43 modes 2 LANG=C");
    // the requests are not answered: the session is asked until it reports
    // them (a sleep gave them time to arrive, too short under load;
    // RULES, tests under load), within the hang net
    auto ask = [&](const char* question, const std::string& wanted) {
        std::string got;
        for (const auto end = std::chrono::steady_clock::now() + test_wait::hang_net(); got != wanted && std::chrono::steady_clock::now() < end;) {
            if (!sess->input().write(sgcl::string(question))) {
                break;
            }
            auto l = out.read_line();
            if (!l || !*l) {
                break;
            }
            got = std::string(**l);
            if (got != wanted) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        return got;
    };
    ASSERT_TRUE(sess->window_change(200, 50));
    EXPECT_EQ(ask("size?", "200x50"), "200x50");
    ASSERT_TRUE(sess->signal(sgcl::string("INT")));
    EXPECT_EQ(ask("signal?", "INT"), "INT");
    ASSERT_TRUE(sess->close_input());
    auto st = sess->wait();
    ASSERT_TRUE(st);
    EXPECT_EQ(st->code, -1);
    EXPECT_EQ(st->signal, "TERM");
    EXPECT_TRUE(st->core_dumped);
    EXPECT_EQ(st->message, "stopped");
    // a subsystem
    auto sub = c.open_session();
    ASSERT_TRUE(sub->subsystem(sgcl::string("sftp")));
    ASSERT_TRUE(sub->close_input());
    auto all = sub->output().read_all_text();
    EXPECT_EQ(text(*all), "2 sftp\n");
    EXPECT_EQ(sub->wait()->code, 0);
}

TEST(SshLoopback, MegabytesBothWaysAtOnce) {
    net::ssh::server srv = echo_server();
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        // what comes in goes out on both streams, as it comes
        vector<byte> buf(65536);
        auto in = s.input();
        auto out = s.output();
        auto err = s.error_output();
        for (;;) {
            auto n = co_await in.async_read(buf.as_slice());
            if (!n || *n == 0) {
                break;
            }
            co_await out.async_write(buf.as_slice().subslice(0, *n));
            co_await err.async_write(buf.as_slice().subslice(0, *n));
        }
    });
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto sess = *c.open_session();
    ASSERT_TRUE(sess.exec(sgcl::string("cat")));
    const size_t size = 8 * 1024 * 1024;
    vector<byte> data(size);
    for (size_t i = 0; i < size; ++i) {
        data[i] = byte(uint8_t(i * 131 + (i >> 13)));
    }
    std::atomic<size_t> out_bytes{0}, err_bytes{0};
    std::atomic<bool> out_ok{true}, err_ok{true};
    auto reader = [&](io::reader r, std::atomic<size_t>& count, std::atomic<bool>& ok) {
        vector<byte> buf(100000);
        size_t at = 0;
        for (;;) {
            auto n = r.read(buf.as_slice());
            if (!n || *n == 0) {
                break;
            }
            for (size_t i = 0; i < *n; ++i) {
                if (buf[i] != data[at + i]) {
                    ok = false;
                }
            }
            at += *n;
        }
        count = at;
    };
    thread t1([&] { reader(sess.output(), out_bytes, out_ok); });
    thread t2([&] { reader(sess.error_output(), err_bytes, err_ok); });
    ASSERT_TRUE(sess.input().write(data.as_slice()));
    ASSERT_TRUE(sess.close_input());
    t1.join();
    t2.join();
    EXPECT_EQ(out_bytes.load(), size);
    EXPECT_EQ(err_bytes.load(), size);
    EXPECT_TRUE(out_ok.load());
    EXPECT_TRUE(err_ok.load());
    EXPECT_EQ(sess.wait()->code, 0);
}

// A channel's streams on the caller's memory (DESIGN 833, 834): the
// synchronous read and write of the session's input and output take a span,
// on both sides. The server's handler, synchronous, reads into a stack array
// of 1000 and writes back from it; the client writes 1 MiB from a
// std::vector in one write, far past the channel's window (the write waits
// for the peer's window adjustments, the reader slow), and reads the echo
// into a stack array of 4096 on another thread. An empty span reads and
// writes 0, nothing sent.
TEST(SshLoopback, StreamsReadAndWriteTheCallersMemory) {
    net::ssh::server srv = echo_server();
    srv.handle([](net::ssh::server_session s) {
        auto in = s.input();
        auto out = s.output();
        byte none[1];
        if (value_of(in.read(span<byte>(none).first(0))) != 0 || value_of(out.write(span<const byte>(none).first(0))) != 0) {
            return;   // the client sees a short echo
        }
        byte stack[1000];
        for (;;) {
            auto n = in.read(span<byte>(stack));
            if (!n || *n == 0) {
                break;
            }
            if (!out.write(span<const byte>(stack).first(*n))) {
                break;
            }
        }
    });
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto sess = *c.open_session();
    ASSERT_TRUE(sess.exec(sgcl::string("cat")));
    constexpr size_t Total = size_t(1) << 20;
    std::vector<byte> data(Total);
    for (size_t i = 0; i < Total; ++i) {
        data[i] = byte(uint8_t(i * 131 + 7 + (i >> 12)));
    }
    size_t got = 0;
    bool same = true;
    thread t([&] {
        io::reader r = sess.output();
        byte stack[4096];
        for (;;) {
            auto n = r.read(span<byte>(stack));
            if (!n || *n == 0) {
                break;
            }
            for (size_t i = 0; i < *n; ++i) {
                same = same && got + i < Total && stack[i] == data[got + i];
            }
            got += *n;
            if (got % 65536 < 4096) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    });
    io::writer w = sess.input();
    byte none[1];
    EXPECT_EQ(value_of(w.write(span<const byte>(none).first(0))), 0u);
    auto n = w.write(span<const byte>(data));
    ASSERT_TRUE(n) << text(n.error().message());
    EXPECT_EQ(*n, Total);
    ASSERT_TRUE(sess.close_input());
    t.join();
    EXPECT_EQ(got, Total);
    EXPECT_TRUE(same);
    EXPECT_EQ(sess.wait()->code, 0);
}

TEST(SshLoopback, WaitDropsWhatIsNotRead) {
    net::ssh::server srv = echo_server();
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        vector<byte> block(65536);
        for (int i = 0; i < 100; ++i) {   // 6.5 MB: past any window
            if (!co_await s.output().async_write(block.as_slice())) {
                break;
            }
        }
        co_await s.async_exit(5);
    });
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto sess = *c.open_session();
    ASSERT_TRUE(sess.exec(sgcl::string("flood")));
    auto st = sess.wait();
    ASSERT_TRUE(st);
    EXPECT_EQ(st->code, 5);
}

TEST(SshLoopback, ManySessionsAndTheLimit) {
    net::ssh::server srv = echo_server();
    srv.max_sessions = 4;
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        (void)co_await s.input().async_read_all();
        co_await s.output().async_write(s.command());
    });
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    // four held open, the fifth refused
    vector<net::ssh::session> held;
    for (int i = 0; i < 4; ++i) {
        held.push_back(*c.open_session());
        ASSERT_TRUE(held.back().exec(sgcl::string(std::to_string(i))));
    }
    auto fifth = c.open_session();
    ASSERT_FALSE(fifth);
    EXPECT_EQ(fifth.error().code(), net::errc::ssh_channel_refused);
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(held[i].close_input());
        EXPECT_EQ(text(*held[i].output().read_all_text()), std::to_string(i));
        EXPECT_EQ(held[i].wait()->code, 0);
    }
    // in tasks, many after one another and side by side
    std::atomic<int> good{0};
    std::mutex m;
    std::string first_error;
    vector<thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.push_back(thread([&, t] {
            for (int i = 0; i < 10; ++i) {
                auto r = c.run(sgcl::string("t" + std::to_string(t) + "-" + std::to_string(i)));
                if (r && text(r->out) == "t" + std::to_string(t) + "-" + std::to_string(i)) {
                    ++good;
                } else if (!r) {
                    std::lock_guard<std::mutex> g(m);
                    first_error = text(r.error().message());
                }
            }
        }));
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(good.load(), 40) << first_error;
}

TEST(SshLoopback, DirectTcpip) {
    EchoServer echo;
    net::ssh::server srv = echo_server();
    std::string asked;
    srv.allow_direct_tcpip = [&asked](const sgcl::string& user, const sgcl::string& host, uint16_t port) {
        asked = text(user) + "@" + text(host) + ":" + std::to_string(port);
        return port != 1;
    };
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto conn = c.dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
    ASSERT_TRUE(conn) << text(conn.error().message());
    EXPECT_EQ(asked, "user@127.0.0.1:" + std::to_string(echo.port));
    EXPECT_EQ(round_trip(*conn, "ping through the server"), "ping through the server");
    EXPECT_EQ(conn->remote_endpoint().port(), echo.port);
    // a deadline (nothing comes: a window of absence)
    conn->set_read_deadline(sgcl::clock::now() + 50 * millisecond);
    vector<byte> one(1);
    auto r = conn->read(one.as_slice());
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
    conn->set_read_deadline(time_point());
    // close_write: the echo ends, its end reaches us
    ASSERT_TRUE(conn->write(sgcl::string("last")));
    ASSERT_TRUE(conn->close_write());
    EXPECT_EQ(text(*conn->read_all_text()), "last");
    EXPECT_TRUE(conn->close());
    // refused by the callback, and a port nobody listens on
    auto refused = c.dial(sgcl::string("127.0.0.1:1"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::ssh_channel_refused);
    auto bad = c.dial(sgcl::string("no port"));
    EXPECT_EQ(bad.error().code(), net::errc::invalid_address);
    // without the callback nothing is forwarded
    LocalServer plain(echo_server());
    auto c2 = *net::ssh::client::connect(plain.address(), client_options());
    EXPECT_EQ(c2.dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port))).error().code(), net::errc::ssh_channel_refused);
}

TEST(SshLoopback, TcpipForward) {
    net::ssh::server srv = echo_server();
    srv.allow_tcpip_forward = [](const sgcl::string&, const sgcl::string& host, uint16_t) { return host == "127.0.0.1"; };
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto l = c.listen(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(l) << text(l.error().message());
    uint16_t port = l->local_endpoint().port();
    ASSERT_NE(port, 0);
    // a connection to the server's port comes here
    thread t([port] {
        auto conn = net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), port));
        if (conn) {
            (void)round_trip(*conn, "");
            (void)conn->write(sgcl::string("hello from outside"));
            (void)conn->close_write();
            (void)conn->read_all();
            (void)conn->close();
        }
    });
    auto in = l->accept();
    ASSERT_TRUE(in) << text(in.error().message());
    vector<byte> buf(18);
    ASSERT_TRUE(in->read_full(buf.as_slice()));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf.data()), 18), "hello from outside");
    ASSERT_TRUE(in->write(sgcl::string("bye")));
    (void)in->close();
    t.join();
    // closed: the port is given back (the server's listener closed after
    // the cancel reaches it: asked until then, within the hang net; a sleep
    // of 100 ms was too short under load, RULES tests under load)
    ASSERT_TRUE(l->close());
    EXPECT_TRUE(test_wait::eventually([port] {
        auto again = net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), port));
        if (!again) {
            return true;
        }
        (void)again->close();
        return false;
    }));
    // refused by the callback
    auto refused = c.listen(sgcl::string("0.0.0.0:0"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::ssh_request_refused);
}

TEST(SshLoopback, RekeyingByBytesBothSides) {
    net::ssh::server srv = echo_server();
    srv.rekey_bytes = 64 * 1024;
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        vector<byte> buf(32768);
        for (;;) {
            auto n = co_await s.input().async_read(buf.as_slice());
            if (!n || *n == 0) {
                break;
            }
            co_await s.output().async_write(buf.as_slice().subslice(0, *n));
        }
    });
    LocalServer s(srv);
    for (int side = 0; side < 2; ++side) {
        auto o = client_options();
        if (side == 1) {
            o.rekey_bytes = 50 * 1000;   // the client starts some of them
        }
        auto c = *net::ssh::client::connect(s.address(), o);
        auto sess = *c.open_session();
        ASSERT_TRUE(sess.exec(sgcl::string("cat")));
        // 8 MB each way: an exchange takes in at most the channel's 2 MB window
        // (its window adjusts wait for it), so whatever the timing at least
        // three exchanges follow the first (2 MB took them all in one run)
        const size_t size = 8 * 1024 * 1024;
        vector<byte> data(size);
        for (size_t i = 0; i < size; ++i) {
            data[i] = byte(uint8_t(i % 251));
        }
        size_t got = 0;
        bool same = true;
        thread t([&] {
            vector<byte> buf(65536);
            auto out = sess.output();
            for (;;) {
                auto n = out.read(buf.as_slice());
                if (!n || *n == 0) {
                    break;
                }
                for (size_t i = 0; i < *n; ++i) {
                    same &= buf[i] == data[got + i];
                }
                got += *n;
            }
        });
        ASSERT_TRUE(sess.input().write(data.as_slice()));
        ASSERT_TRUE(sess.close_input());
        t.join();
        EXPECT_EQ(got, size);
        EXPECT_TRUE(same);
        EXPECT_GE(kexes(c), 4u) << side;
    }
}

TEST(SshLoopback, Compression) {
    net::ssh::server srv = echo_server();
    srv.compression = true;
    LocalServer s(srv);
    auto o = client_options();
    o.compression = true;
    auto c = *net::ssh::client::connect(s.address(), o);
    std::string big(200000, 'z');
    auto r = c.run(sgcl::string(big));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(text(r->out), "cmd=" + big + " sub= in=");
    EXPECT_EQ(run_echo(c), "cmd=hello sub= in=|err|0");
    // with key exchanges every 64 KB: the streams start again at each one
    net::ssh::server rs = echo_server();
    rs.compression = true;
    rs.rekey_bytes = 64 * 1024;
    rs.handle([](net::ssh::server_session s) -> async::task<> {
        auto all = co_await s.input().async_read_all();
        co_await s.output().async_write(all->as_slice());
    });
    LocalServer rekeying(rs);
    auto c3 = *net::ssh::client::connect(rekeying.address(), o);
    auto sess = *c3.open_session();
    ASSERT_TRUE(sess.exec(sgcl::string("cat")));
    vector<byte> data(1 << 20);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = byte(uint8_t((i * 7) ^ (i >> 9)));
    }
    thread writer([&] {
        (void)sess.input().write(data.as_slice());
        (void)sess.close_input();
    });
    auto back = sess.output().read_all();
    writer.join();
    ASSERT_TRUE(back);
    EXPECT_TRUE(*back == data);
    EXPECT_GT(kexes(c3), 2u);
    // offered by one side alone: none
    auto o2 = client_options();
    o2.compression = true;
    LocalServer plain(echo_server());
    auto c2 = *net::ssh::client::connect(plain.address(), o2);
    EXPECT_EQ(run_echo(c2), "cmd=hello sub= in=|err|0");
}

TEST(SshLoopback, KeepaliveAndWait) {
    net::ssh::server srv = echo_server();
    srv.keepalive_interval = 50 * millisecond;
    LocalServer s(srv);
    auto o = client_options();
    o.keepalive_interval = 50 * millisecond;
    auto c = *net::ssh::client::connect(s.address(), o);
    EXPECT_TRUE(c.keepalive());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));   // keepalives both ways while idle
    EXPECT_EQ(run_echo(c), "cmd=hello sub= in=|err|0");
    thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        s.srv.close();
    });
    auto w = c.wait();
    t.join();
    EXPECT_FALSE(w);
    EXPECT_TRUE(c.is_closed());
}

TEST(SshLoopback, LoginGraceAndSilentPeers) {
    net::ssh::server srv = echo_server();
    srv.login_grace_time = 200 * millisecond;
    LocalServer s(srv);
    // a client that says nothing is dropped
    auto conn = *net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), s.port));
    auto start = std::chrono::steady_clock::now();
    auto all = conn.read_all();
    auto took = std::chrono::steady_clock::now() - start;
    // the 200 ms given, not the default 120 s: the bound of 30 s between
    // them (RULES, tests under load; it was 3 s)
    EXPECT_LT(took, std::chrono::seconds(30));
    // a server that says nothing: the client's timeout
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto o = client_options();
    o.timeout = 200 * millisecond;
    auto c = net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(l.local_endpoint().port())), o);
    ASSERT_FALSE(c);
    EXPECT_TRUE(c.error().is_timeout()) << text(c.error().message());
    (void)l.close();
}

TEST(SshLoopback, StopsAndCloses) {
    LocalServer s(echo_server());
    // a stop requested before
    auto o = client_options();
    async::stop_source stop;
    stop.request_stop();
    o.stop = stop.token();
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), std::errc::operation_canceled);
    // a stop during the handshake of a server that never answers
    auto l = *net::tcp::listen("127.0.0.1:0");
    async::stop_source later;
    auto o2 = client_options();
    o2.stop = later.token();
    thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        later.request_stop();
    });
    auto c2 = net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(l.local_endpoint().port())), o2);
    t.join();
    ASSERT_FALSE(c2);
    EXPECT_EQ(c2.error().code(), std::errc::operation_canceled) << text(c2.error().message());
    (void)l.close();
    // a session in progress ends when the client closes
    auto c3 = *net::ssh::client::connect(s.address(), client_options());
    auto sess = *c3.open_session();
    ASSERT_TRUE(sess.exec(sgcl::string("x")));
    (void)c3.close();
    vector<byte> buf(10);
    EXPECT_FALSE(sess.output().read(buf.as_slice()));
    EXPECT_FALSE(sess.wait());
    // the server's close ends its connections
    auto c4 = *net::ssh::client::connect(s.address(), client_options());
    s.srv.close();
    EXPECT_FALSE(c4.wait());
    EXPECT_FALSE(net::ssh::client::connect(s.address(), client_options()));
}

TEST(SshLoopback, ShutdownWaitsForConnections) {
    net::ssh::server srv = echo_server();
    auto l = *net::tcp::listen("127.0.0.1:0");
    uint16_t port = l.local_endpoint().port();
    async::go(serve_task(srv, l));
    auto c = *net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), client_options());
    std::atomic<bool> done{false};
    thread t([&] {
        srv.shutdown();
        done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_FALSE(done.load());   // the connection holds it
    EXPECT_EQ(run_echo(c), "cmd=hello sub= in=|err|0");
    (void)c.close();
    t.join();
    EXPECT_TRUE(done.load());
}

TEST(SshLoopback, ServerWithoutHostKeysRefusesToServe) {
    net::ssh::server srv;
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto r = srv.serve(l);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::invalid_argument);
}

TEST(SshLoopback, OverAConnectionInMemory) {
    auto [a, b] = net::connection::in_memory();
    net::ssh::server srv = echo_server();
    auto l = *net::tcp::listen("127.0.0.1:0");
    LocalServer s(srv);
    // the transport handed over: through a TCP connection the program made
    auto t = *net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), s.port));
    auto c = net::ssh::client::connect(t, client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0");
    // a dial function of the program's
    auto o = client_options();
    std::string dialed;
    o.dial = [&dialed](const sgcl::string& address, async::stop_token) -> async::task<expected<net::connection, io::error>> {
        dialed = text(address);
        return net::tcp::async_connect(address);
    };
    auto c2 = net::ssh::client::connect(s.address(), o);
    ASSERT_TRUE(c2);
    EXPECT_EQ(dialed, text(s.address()));
    (void)l.close();
    (void)a.close();
    (void)b.close();
}

namespace {
    // A plaintext packet of the first exchange
    std::string packet(const d::Bytes& payload) {
        d::PacketKeys none;
        d::Bytes out;
        none.seal(0, payload.data(), payload.size(), out);
        return std::string(reinterpret_cast<const char*>(out.data()), out.size());
    }

    // Whether the server ends a connection that sent `bytes` after its
    // version line, within `wait`: a net (RULES, tests under load) for
    // an end that comes; a check that the server waits passes its short
    // window of absence
    bool server_drops(uint16_t port, const std::string& bytes, sgcl::duration wait = 30 * second) {
        auto c = *net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), port));
        (void)c.write(sgcl::string("SSH-2.0-test\r\n" + bytes));
        c.set_read_deadline(sgcl::clock::now() + wait);
        vector<byte> buf(65536);
        for (;;) {
            auto n = c.read(buf.as_slice());
            if (!n) {
                return !n.error().is_timeout();
            }
            if (*n == 0) {
                return true;
            }
        }
    }
}

TEST(SshLoopback, StrictKexRefusesInjectedPackets) {
    LocalServer s(echo_server());
    auto prefs = d::default_preferences();
    d::Bytes ignore = {d::MsgIgnore, 0, 0, 0, 0};
    // a packet before the KEXINIT, with strict KEX offered
    EXPECT_TRUE(server_drops(s.port, packet(ignore) + packet(d::make_kexinit(prefs, true, true))));
    // a packet after the KEXINIT, before NEWKEYS
    EXPECT_TRUE(server_drops(s.port, packet(d::make_kexinit(prefs, true, true)) + packet(ignore)));
    // without strict KEX the same IGNORE is passed over: the server waits
    // for the exchange to go on
    EXPECT_FALSE(server_drops(s.port, packet(d::make_kexinit(prefs, true, false)) + packet(ignore), second));
    // garbage and versions the server does not speak
    EXPECT_TRUE(server_drops(s.port, std::string(64, '\xff')));
    auto c = *net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), s.port));
    (void)c.write(sgcl::string("SSH-1.5-old\r\n"));
    c.set_read_deadline(sgcl::clock::now() + 30 * second);   // a net (RULES, tests under load), not a measure
    auto all = c.read_all();
    EXPECT_TRUE(all);   // the server's version line, then the end
}

namespace {
    // A proxy that flips a byte of the client's stream after `after` bytes
    async::task<> corrupt_one(net::connection from, net::connection to, size_t after) {
        vector<byte> buf(4096);
        size_t seen = 0;
        for (;;) {
            auto n = co_await from.async_read(buf.as_slice());
            if (!n || *n == 0) {
                break;
            }
            if (seen <= after && seen + *n > after) {
                buf[after - seen] = byte(uint8_t(buf[after - seen]) ^ 0x40);
            }
            seen += *n;
            if (!co_await to.async_write(buf.as_slice().subslice(0, *n))) {
                break;
            }
        }
        (void)to.close();
        (void)from.close();
    }

    async::task<> corrupting_proxy(net::listener l, uint16_t target, size_t after) {
        auto in = co_await l.async_accept();
        if (!in) {
            co_return;
        }
        auto out = co_await net::tcp::async_connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), target));
        if (!out) {
            co_return;
        }
        async::go(corrupt_one(*out, *in, SIZE_MAX));
        co_await corrupt_one(*in, *out, after);
    }
}

TEST(SshLoopback, ACorruptedStreamIsAProtocolError) {
    net::ssh::server srv = echo_server();
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        (void)co_await s.input().async_read_all();
    });
    LocalServer s(srv);
    auto l = *net::tcp::listen("127.0.0.1:0");
    async::go(corrupting_proxy(l, s.port, 20000));
    auto c = net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(l.local_endpoint().port())), client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    auto sess = *c->open_session();
    ASSERT_TRUE(sess.exec(sgcl::string("sink")));
    vector<byte> block(30000);
    (void)sess.input().write(block.as_slice());   // the server reads a broken MAC and disconnects
    auto w = c->wait();
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().code() == net::errc::ssh_disconnected || w.error().code() == net::errc::ssh_protocol) << text(w.error().message());
    (void)l.close();
}

TEST(SshLoopback, AsyncFormsInATask) {
    LocalServer s(echo_server());
    auto work = [](sgcl::string address) -> async::task<std::string> {
        auto c = co_await net::ssh::client::async_connect(address, client_options());
        if (!c) {
            co_return "connect";
        }
        auto r = co_await c->async_run(sgcl::string("async"));
        if (!r) {
            co_return "run";
        }
        auto sess = co_await c->async_open_session();
        co_await sess->async_exec(sgcl::string("exit 9"));
        co_await sess->async_close_input();
        auto st = co_await sess->async_wait();
        co_await c->async_keepalive();
        co_return text(r->out) + " " + std::to_string(st->code);
    };
    EXPECT_EQ(async::spawn(work(s.address())).wait(), "cmd=async sub= in= 9");
}

TEST(SshLoopback, BannerAndAgentNotForwarded) {
    net::ssh::server srv = echo_server();
    srv.banner = "welcome\n";
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        auto a = co_await s.async_agent();
        co_await s.output().async_write(a ? sgcl::string("agent") : sgcl::string(std::to_string(int(a.error().code() == net::errc::ssh_request_refused))));
    });
    LocalServer s(srv);
    auto o = client_options();
    std::string banner;
    o.banner = [&banner](const sgcl::string& t) { banner = text(t); };
    auto c = *net::ssh::client::connect(s.address(), o);
    EXPECT_EQ(banner, "welcome\n");
    auto r = c.run(sgcl::string("x"));
    EXPECT_EQ(text(r->out), "1");
}

TEST(SshLoopback, EveryCombinationOfAlgorithms) {
    // the whole product: every key exchange x every cipher (x every MAC for
    // the ciphers that take one) x every host key algorithm
    net::ssh::server srv = echo_server();
    srv.host_keys = {key("ed25519"), key("p256"), key("p384_enc", "correct horse"), key("p521"), key("rsa")};
    for (const auto& k : d::kex_table) {
        srv.kex.push_back(sgcl::string(k.name));
    }
    LocalServer s(srv);
    int done = 0;
    for (const auto& k : d::kex_table) {
        for (const auto& ci : d::cipher_table) {
            for (const auto& m : d::mac_table) {
                for (const char* hk : {"ssh-ed25519", "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521", "rsa-sha2-512", "rsa-sha2-256"}) {
                    auto o = client_options();
                    o.kex = {sgcl::string(k.name)};
                    o.ciphers = {sgcl::string(ci.name)};
                    o.macs = {sgcl::string(m.name)};
                    o.host_key_algorithms = {sgcl::string(hk)};
                    auto c = net::ssh::client::connect(s.address(), o);
                    ASSERT_TRUE(c) << k.name << " " << ci.name << " " << m.name << " " << hk << ": " << text(c.error().message());
                    auto r = c->run(sgcl::string("x"));
                    ASSERT_TRUE(r) << k.name << " " << ci.name << " " << m.name << " " << hk;
                    EXPECT_EQ(text(r->out), "cmd=x sub= in=");
                    (void)c->close();
                    ++done;
                }
                if (ci.aead) {
                    break;
                }
            }
        }
    }
    EXPECT_EQ(done, 8 * (3 + 3 * 4) * 6);
}

// options::password is a crypto::secret_text (DESIGN 770): a literal as
// before, a string by name; the server's check_password sees the bytes sent
// (a colon and non-ASCII bytes among them) and refuses a wrong, an empty and
// a moved-from one. The password moves into the authentication's own
// state, zeroed once its packet is written or when the authentication ends
TEST(SshLoopback, SecretTextPasswordForms) {
    net::ssh::server srv = echo_server();
    srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return false; };
    srv.check_password = [](const sgcl::string& user, sgcl::string_view pw) { return user == "user" && pw == "p:\xC3\xA4$s"; };
    LocalServer s(srv);
    const sgcl::string typed("p:\xC3\xA4$s");
    auto o = client_options();
    o.keys = {};
    o.password = crypto::secret_text(typed);
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_TRUE(c->close());
    net::ssh::client::options copy = o;   // the options copy their secret with themselves
    EXPECT_TRUE(copy.password == o.password);
    ASSERT_TRUE(net::ssh::client::connect(s.address(), copy));
    o.password = "p:\xC3\xA4$";
    auto wrong = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), net::errc::ssh_auth_failed);
    o.password = crypto::secret_text();   // nothing to try
    auto empty = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code(), net::errc::ssh_auth_failed);
    crypto::secret_text once(typed);
    o.password = std::move(once);
    ASSERT_TRUE(net::ssh::client::connect(s.address(), o));
    o.password = std::move(once);   // moved-from: an empty secret
    EXPECT_TRUE(o.password.empty());
    EXPECT_EQ(net::ssh::client::connect(s.address(), o).error().code(), net::errc::ssh_auth_failed);
    static_assert(std::is_same_v<decltype(net::ssh::client::options::password), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(d::ClientAuth::password), crypto::secret_text>);
}

// A blocking write is sealed and written on the caller's thread when the
// locks are free and the window holds it (DESIGN 1056: no hop to a worker),
// what the socket does not take at once waited for there; else the task
// writes it. Forced partial writes: the client's send buffer 4 KiB (each
// 16 KiB packet goes in parts), a server that reads slowly, two threads
// writing records to one session at once (the inline path and the task's,
// both under the channel's write lock): every record arrives whole and in
// its writer's order, 8 MiB in all
TEST(SshLoopback, BlockingWritesOverASmallSendBufferArriveWhole) {
    constexpr size_t Record = 16 * 1024;
    constexpr int PerWriter = 256;
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return true; };
    srv.handle([](net::ssh::server_session s) {
        // a plain handler, the slow reader: a millisecond's pause every 32 records
        std::vector<byte> rec(Record);
        int next[2] = {0, 0};
        bool whole = true;
        auto in = s.input();
        for (int n = 0;; ++n) {
            auto r = in.read_full(span<byte>(rec.data(), rec.size()));
            if (!r || *r != Record) {
                whole = whole && r && *r == 0;
                break;
            }
            const uint8_t writer = uint8_t(rec[0]) >> 7;
            const uint8_t mark = uint8_t((writer << 7) | (next[writer] & 0x7f));
            for (byte b : rec) {
                whole = whole && uint8_t(b) == mark;
            }
            ++next[writer];
            if (n % 32 == 31) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        const std::string out = std::string(whole ? "whole" : "broken") + " " + std::to_string(next[0]) + " " + std::to_string(next[1]);
        (void)s.output().write(span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
        (void)s.exit(0);
    });
    LocalServer ls(srv);
    auto transport = net::tcp::connect(ls.address());
    ASSERT_TRUE(transport);
    int small = 4096;
    ASSERT_EQ(::setsockopt(transport->fd(), SOL_SOCKET, SO_SNDBUF, &small, sizeof small), 0);
    int got = 0;
    socklen_t len = sizeof got;
    ASSERT_EQ(::getsockopt(transport->fd(), SOL_SOCKET, SO_SNDBUF, &got, &len), 0);
    ASSERT_LT(size_t(got), Record) << "the send buffer must not hold a record whole";
    auto c = net::ssh::client::connect(*transport, client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    auto s = c->open_session();
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->exec(sgcl::string("records")));
    auto in = s->input();
    std::atomic<int> failed{0};
    auto writer = [&](uint8_t id) {
        std::vector<byte> rec(Record);
        for (int i = 0; i < PerWriter; ++i) {
            std::fill(rec.begin(), rec.end(), byte((id << 7) | (i & 0x7f)));
            auto w = in.write(span<const byte>(rec.data(), rec.size()));
            if (!w || *w != Record) {
                failed.fetch_add(1);
            }
        }
    };
    {
        sgcl::thread other(writer, uint8_t(1));
        writer(0);
        other.join();
    }
    EXPECT_EQ(failed.load(), 0);
    ASSERT_TRUE(s->close_input());
    std::string answer;
    std::array<char, 64> buf{};
    auto out = s->output();
    for (;;) {
        auto r = out.read(span<byte>(reinterpret_cast<byte*>(buf.data()), buf.size()));
        if (!r || *r == 0) {
            break;
        }
        answer.append(buf.data(), *r);
    }
    auto st = s->wait();
    ASSERT_TRUE(st);
    EXPECT_EQ(answer, "whole " + std::to_string(PerWriter) + " " + std::to_string(PerWriter));
    EXPECT_TRUE(c->close());
}

// ssh::private_key::close() (DESIGN 1101, RULES 3.17): the end of the
// key's work, for every copy of the handle (a moved-from one is the same
// handle): sign(), to_openssh() and with_comment() throw
// std::logic_error, save() answers io::errc::closed (nothing written); the
// public key, its type and comment, operator bool answer as before; the private half is destroyed at once. A client whose
// login key is closed fails its next connection with io::errc::closed; a
// server whose host key is closed fails its next key exchange (the client
// sees the connection end), while a session made before goes on. A
// second close() and the close() of an empty key do nothing. On 347bf2d48
// there was no close() (a compile failure)
TEST(SshLoopback, CloseEndsAKeysWork) {
    auto k = key("ed25519");
    const net::ssh::private_key copy = k;
    net::ssh::private_key moved_from = k;
    const net::ssh::private_key moved = std::move(moved_from);
    const auto pub = k.public_key();
    const std::string comment = text(k.comment());
    EXPECT_FALSE(k.sign(text_bytes("before")).empty());
    LocalServer s(echo_server());
    auto o = client_options();
    o.keys = {copy};
    {
        auto c = net::ssh::client::connect(s.address(), o);
        ASSERT_TRUE(c) << text(c.error().message());
        EXPECT_EQ(run_echo(*c), "cmd=hello sub= in=|err|0");
    }
    moved_from.close();   // NOLINT(bugprone-use-after-move): the moved-from handle is the same handle
    k.close();            // a second call does nothing
    EXPECT_FALSE(d::PrivateKeyAccess::key(k).ed25519.has_value()) << "the private half destroyed at close()";
    const auto dir = temp_dir("closed-key");
    for (const net::ssh::private_key* h : {static_cast<const net::ssh::private_key*>(&k), &copy, &moved}) {
        EXPECT_THROW((void)h->sign(text_bytes("after")), std::logic_error);
        EXPECT_THROW((void)h->to_openssh(), std::logic_error);
        EXPECT_THROW((void)h->with_comment("other"), std::logic_error);
        auto saved = h->save(sgcl::string((dir / "id").string()));
        ASSERT_FALSE(saved);
        EXPECT_EQ(saved.error().code(), sgcl::io::errc::closed);
        EXPECT_TRUE(h->public_key() == pub);
        EXPECT_EQ(h->type(), net::ssh::key_type::ed25519);
        EXPECT_EQ(text(h->comment()), comment);
        EXPECT_TRUE(bool(*h));
    }
    EXPECT_FALSE(std::filesystem::exists(dir / "id")) << "nothing written";
    std::filesystem::remove_all(dir);
    // the client's next login by it
    auto refused = net::ssh::client::connect(s.address(), o);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), sgcl::io::errc::closed) << text(refused.error().message());
    // the server's host key closed: the session made before goes on, the next key exchange fails
    auto host = key("ed25519");
    net::ssh::server srv = echo_server();
    srv.host_keys = {host};
    LocalServer hs(srv);
    auto before = net::ssh::client::connect(hs.address(), client_options());
    ASSERT_TRUE(before) << text(before.error().message());
    host.close();
    EXPECT_EQ(run_echo(*before), "cmd=hello sub= in=|err|0");
    auto after = net::ssh::client::connect(hs.address(), client_options());
    EXPECT_FALSE(after);
    EXPECT_EQ(run_echo(*before), "cmd=hello sub= in=|err|0");
    // an empty key
    net::ssh::private_key none;
    none.close();
    EXPECT_FALSE(bool(none));
}
