//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The options of an authorized_keys line held by ssh::server, against sshd(8)
// itself (package 1490): the same line as sshd's AuthorizedKeysFile and as
// the line authorized_keys::allows answers in the server's check_public_key,
// the same login of the module's client against both, and what each server
// gave the session compared. Under sshd the session runs a probe script
// (probe.sh, written below) that prints what it got: a terminal, the
// command it was started with (its first argument), SSH_ORIGINAL_COMMAND,
// the variable SGCL_TEST and an agent (SSH_AUTH_SOCK); under the module's
// server a handler prints the same from the session's observers, reading the
// script's first argument from the command it is given (and nothing for an
// empty command, as `sh -c ""` prints nothing). Then a connection dialled
// through the server (direct-tcpip) and a listener asked of it
// (tcpip-forward). The rows: each option alone, each widening flag after
// restrict, the order of options, the forced command over exec, shell and
// subsystem, the environment, permitopen and permitlisten at their edges
// (a wildcard host and port, IPv6 in brackets, port 0, a pattern), a
// certificate with a line (the certificate's extensions and force-command
// with the line's options) and every option at once. One deliberate
// difference, named in the subsystem rows: sshd gives a forced command of a
// subsystem request the subsystem's configured program as
// SSH_ORIGINAL_COMMAND, the module's server the subsystem's name (it runs
// no program of its own; DESIGN 1490). The client forwards an agent the
// test starts on a socket in its own directory, SSH_AUTH_SOCK set for the
// test and put back after it: the module's server reaches an agent only
// through the client's, so the rows rest neither on the runner's session
// nor on what an earlier test left in the environment.
#include <tests/net/ssh/audit_helpers.h>

#include <sgcl/async/timeout.h>
#include <sgcl/net/ssh/authorized_keys.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

namespace {
    enum class Start { exec, shell, subsystem };

    // A certificate of the tests' ed25519 key for principal alice, signed by
    // the tests' CA: its extensions and its force-command
    struct Cert {
        std::vector<std::string> extensions;
        std::string force;   // empty: none
    };

    const std::vector<std::string> AllExtensions = {"permit-X11-forwarding", "permit-agent-forwarding", "permit-port-forwarding", "permit-pty", "permit-user-rc"};

    struct Row {
        std::string options;          // in front of the key ({probe} the script's command, {echo}, {echo6}, {free} ports)
        std::string dial = "127.0.0.1:{echo}";
        std::string listen = "127.0.0.1:0";
        Start start = Start::exec;
        bool forward_first = false;   // dial and listen before the session
        bool certificate = false;
        Cert cert;
    };

    std::string replaced(std::string s, const std::string& what, const std::string& with) {
        for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + with.size())) {
            s.replace(at, what.size(), with);
        }
        return s;
    }

    // The ports and the probe's command of one row
    struct Places {
        std::string probe;
        uint16_t echo = 0;
        uint16_t echo6 = 0;
        uint16_t free = 0;

        std::string fill(const std::string& s) const {
            return replaced(replaced(replaced(replaced(s, "{probe}", probe), "{echo6}", std::to_string(echo6)), "{echo}", std::to_string(echo)), "{free}",
                            std::to_string(free));
        }
    };

    // A TCP echo server on ::1, when the machine has IPv6 on loopback
    struct EchoServer6 {
        net::listener l;
        uint16_t port = 0;

        EchoServer6() {
            auto made = net::tcp::listen("[::1]:0");
            if (made) {
                l = *made;
                port = l.local_endpoint().port();
                async::go(echo_loop(l));
            }
        }

        ~EchoServer6() {
            if (l) {
                (void)l.close();
            }
        }
    };

    // The module's server: the line through allows with the client's
    // address (a line's from= read), every forwarding its hooks are asked
    // for, and a session printing what the probe script prints under sshd
    ssh::server line_server(const ssh::authorized_keys& keys) {
        ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_key_login = [keys](const ssh::key_login& login) { return keys.allows(login); };
        srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        srv.allow_tcpip_forward = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        srv.handle([](ssh::server_session s) -> async::task<> {
            auto a = co_await s.async_agent();
            const std::string command = text(s.command());
            if (!command.empty()) {
                std::string variable = "unset";
                for (const auto& kv : s.env()) {
                    if (kv.first == "SGCL_TEST") {
                        variable = text(kv.second);
                    }
                }
                const std::string original = text(s.original_command());
                const std::string run = command.rfind("sh ", 0) == 0 ? command.substr(command.rfind(' ') + 1) : "?" + command;
                co_await s.output().async_write(sgcl::string(std::string(s.pty() ? "pty" : "no-pty") + " run=" + run + " orig=" + (original.empty() ? "unset" : original) +
                                                             " env=" + variable + (a ? " agent" : " no-agent")));
            }
            co_await s.async_exit(0);
        });
        return srv;
    }

    // The cap of each query to a server past its connection (the client's
    // timeout caps that): a session's start, read and end, a dial, a
    // listen. A net (RULES, tests under load), not a measure: a query past
    // it is reported as " timed-out:<what>", the connection closed, and the
    // row counted
    const duration QueryCap = 30 * second;

    // A task of the client waited for on this thread within the cap: its
    // result, or nullopt when the cap came first
    template<class T>
    optional<T> capped(async::task<T> t) {
        auto r = async::with_timeout(std::move(t), QueryCap).wait();
        if (!r) {
            return nullopt;
        }
        return optional<T>(std::move(*r));
    }

    // One login of the module's client: the session's report, the dial and
    // the listen; "refused" for a login either server refuses
    std::string attempt(const sgcl::string& address, const Row& r, const Places& at) {
        auto o = client_options();
        o.user = user_name();
        o.forward_agent = true;
        if (r.certificate) {
            std::vector<std::pair<std::string, std::string>> critical;
            if (!r.cert.force.empty()) {
                critical.emplace_back("force-command", at.fill(r.cert.force));
            }
            o.certificates = {sgcl_ssh_audit::make_cert(ssh::certificate_type::user, {"alice"}, critical, "ed25519", r.cert.extensions)};
        }
        auto c = ssh::client::connect(address, o);
        if (!c) {
            return "refused";
        }
        std::string out;
        auto timed_out = [&](const char* what) {
            (void)c->close();   // ends what still waits on the connection
            return out + " timed-out:" + what;
        };
        auto forward = [&]() -> bool {
            auto d = capped(c->async_dial(sgcl::string(at.fill(r.dial))));
            if (!d) {
                return false;
            }
            out += *d ? " dial-ok" : " dial-refused";
            if (*d) {
                (void)(*d)->close();
            }
            auto l = capped(c->async_listen(sgcl::string(at.fill(r.listen))));
            if (!l) {
                return false;
            }
            out += *l ? " listen-ok" : " listen-refused";
            if (*l) {
                (void)(*l)->close();
            }
            return true;
        };
        if (r.forward_first && !forward()) {
            return timed_out("forward");
        }
        auto sess = capped(c->async_open_session());
        if (!sess) {
            return timed_out("session");
        }
        if (!*sess) {
            return out + " session";
        }
        const ssh::session& s = **sess;
        auto pty = capped(s.async_request_pty());
        if (!pty) {
            return timed_out("pty");
        }
        out += *pty ? " pty-ok" : " pty-refused";
        if (!capped(s.async_set_env("SGCL_TEST", "client"))) {
            return timed_out("env");
        }
        auto started = capped(r.start == Start::exec ? s.async_exec(at.fill("{probe} client")) : r.start == Start::shell ? s.async_shell() : s.async_subsystem("sftp"));
        if (!started) {
            return timed_out("start");
        }
        if (!*started) {
            return out + " start-refused";
        }
        if (!capped(s.async_close_input())) {
            return timed_out("close-input");
        }
        auto said = capped(s.output().async_read_all_text());
        if (!said) {
            return timed_out("read");
        }
        out += " [" + (*said ? text(**said) : std::string("?")) + "]";
        if (!capped(s.async_wait())) {
            return timed_out("wait");
        }
        if (!r.forward_first && !forward()) {
            return timed_out("forward");
        }
        (void)c->close();
        return out;
    }
}

TEST(SshAuthorizedLineSshd, TheServerHoldsTheLineAsSshdDoes) {
    if (!have("/usr/sbin/sshd") || !have("/usr/bin/ssh") || !have("/usr/bin/ssh-agent")) {
        GTEST_SKIP() << "no OpenSSH";
    }
    const std::string who = user_name();
    if (who.empty() || who == "alice") {
        GTEST_SKIP() << "the running user is unknown or one the tests' certificate names";
    }
    SshAgent agent("authline-agent");   // the client's agent, ended with the test
    ASSERT_TRUE(agent.running) << "ssh-agent did not listen on " << agent.sock;
    Env env;
    env.set("SSH_AUTH_SOCK", agent.sock);
    Sshd sshd("PerSourcePenalties no\nPermitUserEnvironment yes\n");
    ASSERT_TRUE(sshd.running);
    {
        std::ofstream f(sshd.dir / "probe.sh");
        f << "if [ -t 1 ]; then t=pty; else t=no-pty; fi\n"
             "if [ -n \"$SSH_AUTH_SOCK\" ]; then a=agent; else a=no-agent; fi\n"
             "printf '%s run=%s orig=%s env=%s %s' \"$t\" \"$1\" \"${SSH_ORIGINAL_COMMAND-unset}\" \"${SGCL_TEST-unset}\" \"$a\"\n";
    }
    EchoServer echo;
    EchoServer6 echo6;
    Places at;
    at.probe = "sh " + (sshd.dir / "probe.sh").string();
    at.echo = echo.port;
    at.echo6 = echo6.port;

    const std::string forced = "command=\"{probe} forced\"";
    std::vector<Row> rows = {
        {""},
        {"no-pty"},
        {"no-port-forwarding"},
        {"no-agent-forwarding"},
        {"no-X11-forwarding"},
        {"no-user-rc"},
        {"restrict"},
        // each widening flag after restrict
        {"restrict,pty"},
        {"restrict,port-forwarding"},
        {"restrict,agent-forwarding"},
        {"restrict,X11-forwarding"},
        {"restrict,user-rc"},
        // the order: a later option over an earlier one
        {"pty,restrict"},
        {"no-pty,pty"},
        {"pty,no-pty"},
        {"port-forwarding,no-port-forwarding"},
        {"no-agent-forwarding,agent-forwarding"},
        {"restrict,pty,restrict"},
        // the forced command over exec, shell and subsystem
        {forced},
        {forced, "127.0.0.1:{echo}", "127.0.0.1:0", Start::shell},
        {forced, "127.0.0.1:{echo}", "127.0.0.1:0", Start::subsystem},
        {"command=\"\""},   // a forced empty command: nothing runs
        {"restrict," + forced},
        // the environment: the line's over the client's, the first of a name
        {"environment=\"SGCL_TEST=line\""},
        {"environment=\"SGCL_TEST=one\",environment=\"SGCL_TEST=two\""},
        {"environment=\"OTHER=x\""},
        {"environment=\"SGCL_TEST=line\"," + forced},
        // permitopen
        {"permitopen=\"127.0.0.1:{echo}\""},
        {"permitopen=\"127.0.0.1:1\""},
        {"permitopen=\"*:{echo}\""},
        {"permitopen=\"127.0.0.1:*\""},
        {"permitopen=\"*:*\""},
        {"permitopen=\"localhost:{echo}\""},   // compared as written: not 127.0.0.1
        // permitopen's case kept on both sides: no lowercasing of the dial
        {"permitopen=\"localhost:{echo}\"", "LOCALHOST:{echo}"},
        {"permitopen=\"LOCALHOST:{echo}\"", "localhost:{echo}"},
        {"permitopen=\"LocalHost:{echo}\"", "LocalHost:{echo}"},
        {"permitopen=\"127.0.0.?:{echo}\""},   // no pattern
        {"permitopen=\"127.0.0.1:1\",permitopen=\"127.0.0.1:{echo}\""},
        {"restrict,permitopen=\"127.0.0.1:{echo}\""},
        {"restrict,port-forwarding,permitopen=\"127.0.0.1:{echo}\""},
        {"no-port-forwarding,permitopen=\"127.0.0.1:{echo}\""},
        {"permitlisten=\"1\",permitopen=\"127.0.0.1:{echo}\""},   // a listen list leaves dials to permitopen
        // permitlisten
        {"permitlisten=\"{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},
        {"permitlisten=\"{free}\"", "127.0.0.1:{echo}", "localhost:{free}"},
        {"permitlisten=\"127.0.0.1:{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},
        {"permitlisten=\"127.0.0.1:{free}\"", "127.0.0.1:{echo}", "localhost:{free}"},
        {"permitlisten=\"localhost:{free}\"", "127.0.0.1:{echo}", "localhost:{free}"},
        {"permitlisten=\"local*:{free}\"", "127.0.0.1:{echo}", "localhost:{free}"},
        {"permitlisten=\"LOCALHOST:{free}\"", "127.0.0.1:{echo}", "localhost:{free}"},
        // the requested host lowercased by sshd, the pattern's case kept
        // (package 1490's review, defect 1: each of these four differed)
        {"permitlisten=\"LOCAL*:{free}\"", "127.0.0.1:{echo}", "LOCALHOST:{free}"},
        {"permitlisten=\"localhost:{free}\"", "127.0.0.1:{echo}", "LOCALHOST:{free}"},
        {"permitlisten=\"localhost:{free}\"", "127.0.0.1:{echo}", "LocalHost:{free}"},
        {"permitlisten=\"local*:{free}\"", "127.0.0.1:{echo}", "LOCALHOST:{free}"},
        {"permitlisten=\"127.0.0.?:{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},
        {"permitlisten=\"*:{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},
        {"permitlisten=\"localhost:*\"", "127.0.0.1:{echo}", "localhost:{free}"},
        {"permitlisten=\"localhost:*\"", "127.0.0.1:{echo}", "localhost:0"},
        {"permitlisten=\"{free}\"", "127.0.0.1:{echo}", "127.0.0.1:0"},   // port 0 only by *
        {"permitlisten=\"*\"", "127.0.0.1:{echo}", "127.0.0.1:0"},
        {"permitlisten=\"1\",permitlisten=\"{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},
        {"permitopen=\"127.0.0.1:1\",permitlisten=\"{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},   // a dial list leaves listens to permitlisten
        {"restrict,port-forwarding,permitlisten=\"{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},
        // forwarding before any session
        {"no-port-forwarding", "127.0.0.1:{echo}", "127.0.0.1:0", Start::exec, true},
        {"permitopen=\"127.0.0.1:1\"", "127.0.0.1:{echo}", "127.0.0.1:0", Start::exec, true},
        {"permitlisten=\"{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}", Start::exec, true},
        // every option at once
        {"no-pty,no-port-forwarding,no-agent-forwarding,no-X11-forwarding,no-user-rc,environment=\"SGCL_TEST=line\",permitopen=\"127.0.0.1:{echo}\","
         "permitlisten=\"{free}\",tunnel=\"1\",from=\"127.0.0.1\",expiry-time=\"20991231\"," + forced,
         "127.0.0.1:{echo}", "127.0.0.1:{free}"},
        {"restrict,pty,port-forwarding,agent-forwarding,X11-forwarding,user-rc,environment=\"SGCL_TEST=line\",permitopen=\"127.0.0.1:{echo}\","
         "permitlisten=\"{free}\",tunnel=\"1\",from=\"127.0.0.1\",expiry-time=\"20991231Z\"," + forced,
         "127.0.0.1:{echo}", "127.0.0.1:{free}"},
    };
    // the IPv6 rows, run only with an IPv6 loopback, counted when left out
    const std::vector<Row> rows6 = {
        {"permitopen=\"[::1]:{echo6}\"", "[::1]:{echo6}"},
        {"permitopen=\"[::1]:*\"", "[::1]:{echo6}"},
        {"permitopen=\"::1:{echo6}\"", "[::1]:{echo6}"},   // without brackets the line does not read
        {"permitopen=\"127.0.0.1:{echo}\"", "[::1]:{echo6}"},
        {"permitlisten=\"[::1]:{free}\"", "127.0.0.1:{echo}", "[::1]:{free}"},
        {"permitlisten=\"[::1]:{free}\"", "127.0.0.1:{echo}", "127.0.0.1:{free}"},
    };
    const size_t left_out = echo6.port ? 0 : rows6.size();
    if (echo6.port) {
        rows.insert(rows.end(), rows6.begin(), rows6.end());
    }
    // a certificate with a line: the extensions and the line's options, the
    // most restrictive of the two; one forced command of either, two that
    // differ refuse
    const std::string authority = "cert-authority,principals=\"alice\"";
    auto cert_row = [&](const std::string& options, Cert cert, Start start = Start::exec, std::string dial = "127.0.0.1:{echo}", std::string listen = "127.0.0.1:0") {
        Row r{authority + (options.empty() ? std::string() : "," + options), std::move(dial), std::move(listen), start};
        r.certificate = true;
        r.cert = std::move(cert);
        rows.push_back(r);
    };
    cert_row("", Cert{AllExtensions, ""});
    cert_row("", Cert{{}, ""});   // no extension: nothing permitted
    cert_row("", Cert{{"permit-pty"}, ""});
    cert_row("no-pty", Cert{AllExtensions, ""});
    cert_row("restrict", Cert{AllExtensions, ""});
    cert_row("restrict,pty", Cert{AllExtensions, ""});
    cert_row("restrict,port-forwarding", Cert{{"permit-pty"}, ""});   // the line widens nothing the certificate does not give
    cert_row("pty", Cert{{"permit-port-forwarding"}, ""});
    cert_row("no-agent-forwarding", Cert{AllExtensions, ""});
    cert_row("permitopen=\"127.0.0.1:{echo}\"", Cert{AllExtensions, ""});
    cert_row("permitopen=\"127.0.0.1:1\"", Cert{AllExtensions, ""});
    cert_row("permitopen=\"127.0.0.1:{echo}\"", Cert{{"permit-pty"}, ""});
    cert_row("permitlisten=\"{free}\"", Cert{AllExtensions, ""}, Start::exec, "127.0.0.1:{echo}", "127.0.0.1:{free}");
    cert_row("environment=\"SGCL_TEST=line\"", Cert{AllExtensions, ""});
    cert_row("", Cert{AllExtensions, "{probe} cert"});
    cert_row("", Cert{AllExtensions, "{probe} cert"}, Start::shell);
    cert_row("", Cert{AllExtensions, "{probe} cert"}, Start::subsystem);
    cert_row("command=\"{probe} cert\"", Cert{AllExtensions, "{probe} cert"});   // the same command of both
    cert_row("command=\"{probe} line\"", Cert{AllExtensions, "{probe} cert"});   // two that differ
    cert_row("command=\"{probe} line\"", Cert{AllExtensions, ""});
    cert_row("command=\"\"", Cert{AllExtensions, "{probe} cert"});
    cert_row("restrict,command=\"{probe} line\"", Cert{AllExtensions, ""});

    std::string refused;   // the rows sshd refuses the login of
    size_t refusals = 0;
    size_t dropped = 0;    // rows a query of which passed its cap (on either server)
    std::string dropped_rows;
    for (const Row& r : rows) {
        at.free = free_port();
        const std::string line = at.fill(r.options.empty() ? std::string() : r.options + " ") + read_data(r.certificate ? "ca.pub" : "ed25519.pub");
        {
            std::ofstream f(sshd.dir / "authorized_keys");
            f << line;
        }
        const std::string by_sshd = attempt(sshd.address(), r, at);
        LocalServer server(line_server(ssh::authorized_keys::parse(sgcl::string(line))));
        const std::string by_server = attempt(server.address(), r, at);
        // the one deliberate difference: a subsystem's original command
        const std::string expected = r.start == Start::subsystem ? replaced(by_sshd, "orig=/usr/libexec/sftp-server", "orig=sftp") : by_sshd;
        EXPECT_EQ(by_server, expected) << at.fill(r.options);
        // sshd's answer is a login's, never a failure of the harness
        EXPECT_EQ(by_sshd.find(" session"), std::string::npos) << at.fill(r.options) << ": " << by_sshd;
        if (by_sshd == "refused") {
            ++refusals;
            refused += at.fill(r.options) + "\n";
        }
        if (by_sshd.find(" timed-out:") != std::string::npos || by_server.find(" timed-out:") != std::string::npos) {
            ++dropped;
            dropped_rows += at.fill(r.options) + ": sshd" + by_sshd + " | server" + by_server + "\n";
        }
    }
    std::printf("sshd differential: %zu rows run, %zu left out (no IPv6 loopback), %zu past a query's cap\n", rows.size(), left_out, dropped);
    EXPECT_EQ(dropped, 0u) << dropped_rows;
    // sshd let every row in but those it must refuse, so the rows compare
    // logins, not two refusals: a permitopen without brackets around IPv6
    // (the line does not read), and a certificate whose force-command
    // differs from its line's command (two rows)
    EXPECT_EQ(refusals, echo6.port ? 3u : 2u) << refused;
}
