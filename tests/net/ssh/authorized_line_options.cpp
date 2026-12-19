//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The options of the authorized_keys line a user came in by, held by
// ssh::server (package 1490). A server whose check_public_key answers
// authorized_keys::allows, the form its pages show, logs a key in by its
// line; what the line forbids must then be refused, as sshd(8) refuses it
// ("AUTHORIZED_KEYS FILE FORMAT": no-pty, no-port-forwarding,
// no-agent-forwarding, restrict and the flags that widen it again,
// permitopen, permitlisten, command; a cert-authority line's options with
// the certificate's extensions, "the most restrictive union of the two").
// On 9a9a6e170 the server applies none of them: a key gets a terminal, every
// forwarding its hooks give the user, the agent and the command its client
// asks for, whatever its line says. The expected answers are sshd's:
// OpenSSH_10.2p1 /usr/sbin/sshd run with the same line (no-pty, restrict
// and restrict,pty against `ssh -tt`; permitopen against `ssh -W`, a host
// compared as written, `*` any port; permitlisten against `ssh -R`, a
// request for port 0 refused by a list without `*`; command= run in place
// of the client's), the rest from the manual's sentences.
#include <tests/net/ssh/helpers.h>

#include <sgcl/net/ssh/authorized_keys.h>

#include <string>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

namespace {
    // A server that lets a key in by its authorized_keys line, as the pages
    // show it, and gives every forwarding its hooks are asked for: what the
    // line forbids is the line's alone to refuse
    ssh::server line_server(const ssh::authorized_keys& keys) {
        ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_public_key = [keys](const sgcl::string& user, const ssh::public_key& k) { return keys.allows(user, k); };
        srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        srv.allow_tcpip_forward = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        srv.handle([](ssh::server_session s) -> async::task<> {
            auto a = co_await s.async_agent();
            const bool agent_refused = !a && a.error().code() == net::errc::ssh_request_refused;
            // the command the handler runs, as the page of forced_command
            // shows it: the forced one first, the client's when none is
            const std::string run = text(s.forced_command().empty() ? s.command() : s.forced_command());
            co_await s.output().async_write(sgcl::string(std::string(s.pty() ? "pty" : "no-pty") + " run=" + run + (agent_refused ? " no-agent" : " agent")));
            co_await s.async_exit(0);
        });
        return srv;
    }

    // One login by the line's key (its certificate for a cert-authority
    // line): a terminal asked for, the agent forwarded, a command run, a
    // connection dialled through the server (direct-tcpip) and a listener
    // asked of it (tcpip-forward) for port 0
    std::string attempt(const std::string& line, bool certificate) {
        EchoServer echo;
        LocalServer server(line_server(ssh::authorized_keys::parse(sgcl::string(line))));
        auto o = client_options();
        o.forward_agent = true;
        if (certificate) {
            o.user = "alice";   // a principal of the tests' certificate
            o.certificates = {pub("ed25519-cert.pub")};
        }
        auto c = ssh::client::connect(server.address(), o);
        if (!c) {
            return "connect: " + text(c.error().message());
        }
        auto sess = c->open_session();
        if (!sess) {
            return "session";
        }
        std::string out = sess->request_pty() ? "pty-ok " : "pty-refused ";
        if (!sess->exec("client")) {
            return out + "exec";
        }
        (void)sess->close_input();
        auto said = sess->output().read_all_text();
        out += said ? text(*said) : std::string("?");
        auto d = c->dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
        out += d ? " dial-ok" : " dial-refused";
        if (d) {
            (void)d->close();
        }
        auto l = c->listen(sgcl::string("127.0.0.1:0"));
        out += l ? " listen-ok" : " listen-refused";
        if (l) {
            (void)l->close();
        }
        (void)c->close();
        return out;
    }

    struct Row {
        const char* options;     // in front of the key
        const char* expected;    // what sshd gives the same login
        bool certificate = false;   // a cert-authority line of the tests' CA, the login by its certificate
    };
}

TEST(SshAuthorizedLineOptions, TheLinesOptionsHoldTheLoginByItsKey) {
    const std::vector<Row> rows = {
        // no option: everything (passes on the old code, a control)
        {"", "pty-ok pty run=client agent dial-ok listen-ok"},
        {"no-pty", "pty-refused no-pty run=client agent dial-ok listen-ok"},
        {"no-port-forwarding", "pty-ok pty run=client agent dial-refused listen-refused"},
        {"no-agent-forwarding", "pty-ok pty run=client no-agent dial-ok listen-ok"},
        {"restrict", "pty-refused no-pty run=client no-agent dial-refused listen-refused"},
        {"restrict,pty", "pty-ok pty run=client no-agent dial-refused listen-refused"},
        {"command=\"backup\"", "pty-ok pty run=backup agent dial-ok listen-ok"},
        {"restrict,command=\"backup\"", "pty-refused no-pty run=backup no-agent dial-refused listen-refused"},
        {"permitopen=\"127.0.0.1:1\"", "pty-ok pty run=client agent dial-refused listen-ok"},
        {"permitlisten=\"1\"", "pty-ok pty run=client agent dial-ok listen-refused"},
        // a certificate permitting everything, by a line that restricts it
        {"cert-authority,principals=\"alice\"", "pty-ok pty run=client agent dial-ok listen-ok", true},
        {"cert-authority,principals=\"alice\",restrict", "pty-refused no-pty run=client no-agent dial-refused listen-refused", true},
    };
    for (const Row& r : rows) {
        const std::string line = (r.options[0] ? std::string(r.options) + " " : std::string()) + read_data(r.certificate ? "ca.pub" : "ed25519.pub");
        EXPECT_EQ(attempt(line, r.certificate), r.expected) << r.options;
    }
}
