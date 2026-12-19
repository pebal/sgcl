//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The forms of package 1490 (DESIGN 1490): what a check of a key answers
// (net::ssh::authorization), what a session is given of the line it came in
// by (a forced command in place of what the client asked, the line's
// environment, the key), a program's own line, every path a request takes,
// and the places of permitopen and permitlisten as sshd matches them. The
// behaviour against sshd itself: authorized_line_options.cpp and
// authorized_line_sshd.cpp.
#include <tests/net/ssh/audit_helpers.h>
#include <tests/common/memory_meter.h>

#include <sgcl/net/ssh/authorized_keys.h>
#include <src/net/ssh/authorized_keys_state.h>
#include <src/net/ssh/client_state.h>

#include <concepts>
#include <mutex>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

// ---------------------------------------------------------------------------
// authorization: what a check answers (DESIGN 1490). Its test is explicit and
// && and || with it are deleted, so no spelling drops the line silently; a
// hook that answered bool compiles as before; nothing but exactly bool, the
// line or another authorization makes one.
namespace {
    using KeyHook = sgcl::function<ssh::authorization(const sgcl::string&, const ssh::public_key&)>;

    const auto answers_bool = [](const sgcl::string& user, const ssh::public_key&) { return user == "git"; };
    const auto answers_allows = [](const sgcl::string& user, const ssh::public_key& k) { return ssh::authorized_keys().allows(user, k); };
    const auto answers_either = [](const sgcl::string& user, const ssh::public_key& k) { return user == "git" ? ssh::authorized_keys().allows(user, k) : false; };
    const auto answers_text = [](const sgcl::string&, const ssh::public_key&) { return "yes"; };
    const auto answers_int = [](const sgcl::string&, const ssh::public_key&) { return 1; };
    const auto answers_null = [](const sgcl::string&, const ssh::public_key&) { return nullptr; };

    template<class F>
    concept ServerTakes = requires(ssh::server s, F f) { s.check_public_key = f; };
    template<class A, class B>
    concept Ands = requires(const A& a, const B& b) { a && b; };
    template<class A, class B>
    concept Ors = requires(const A& a, const B& b) { a || b; };

    // compiles
    static_assert(ServerTakes<decltype(answers_bool)>);
    static_assert(ServerTakes<decltype(answers_allows)>);
    static_assert(ServerTakes<decltype(answers_either)>);
    static_assert(ServerTakes<sgcl::function<bool(const sgcl::string&, const ssh::public_key&)>>);
    static_assert(std::same_as<decltype(true ? std::declval<ssh::authorization>() : false), ssh::authorization>);
    static_assert(std::is_convertible_v<bool, ssh::authorization>);
    static_assert(std::is_constructible_v<bool, ssh::authorization>);   // if (a), bool(a)
    static_assert(std::is_constructible_v<ssh::authorization, const ssh::authorized_keys::entry&>);
    static_assert(std::is_nothrow_default_constructible_v<ssh::authorization>);
    static_assert(std::is_nothrow_move_constructible_v<ssh::authorization> && std::is_nothrow_move_assignable_v<ssh::authorization>);
    static_assert(Ands<bool, bool> && Ors<bool, bool>);   // the concepts' control
    // does not compile
    static_assert(!Ands<ssh::authorization, bool> && !Ands<bool, ssh::authorization> && !Ands<ssh::authorization, ssh::authorization>);
    static_assert(!Ands<ssh::authorization, int> && !Ands<const char*, ssh::authorization>);
    static_assert(!Ors<ssh::authorization, bool> && !Ors<bool, ssh::authorization> && !Ors<ssh::authorization, ssh::authorization>);
    static_assert(!Ors<ssh::authorization, int> && !Ors<const char*, ssh::authorization>);
    static_assert(!std::is_convertible_v<ssh::authorization, bool>);   // `bool x = a;`, a hook `-> bool` returning allows
    static_assert(!std::is_convertible_v<const ssh::authorized_keys::entry&, ssh::authorization>);
    static_assert(!std::is_constructible_v<ssh::authorization, const char*>);
    static_assert(!std::is_constructible_v<ssh::authorization, int>);
    static_assert(!std::is_constructible_v<ssh::authorization, std::nullptr_t>);
    static_assert(!std::is_constructible_v<ssh::authorization, double>);
    static_assert(!ServerTakes<decltype(answers_text)>);
    static_assert(!ServerTakes<decltype(answers_int)>);
    static_assert(!ServerTakes<decltype(answers_null)>);
    static_assert(!std::is_convertible_v<sgcl::function<int(const sgcl::string&, const ssh::public_key&)>, KeyHook>);

    ssh::authorized_keys::entry entry_of(std::vector<std::pair<std::string, std::string>> options) {
        ssh::authorized_keys::entry e;
        e.key = pub("ed25519.pub");
        for (const auto& [name, value] : options) {
            e.options.push_back(pair<sgcl::string, sgcl::string>(sgcl::string(name), sgcl::string(value)));
        }
        return e;
    }
}

TEST(SshAuthorizedLineApi, AnAuthorizationAtItsBoundaries) {
    const ssh::authorization none;
    EXPECT_FALSE(none);
    EXPECT_FALSE(none.line().has_value());
    const ssh::authorization yes = true;
    EXPECT_TRUE(yes);
    EXPECT_FALSE(yes.line().has_value());
    const ssh::authorization no = false;
    EXPECT_FALSE(no);
    EXPECT_FALSE(no.line().has_value());
    // from a line: in, its line kept as given (a line sshd refuses too: the server refuses it)
    const auto e = entry_of({{"no-pty", ""}, {"frobnicate", ""}});
    const ssh::authorization by_line(e);
    EXPECT_TRUE(by_line);
    ASSERT_TRUE(by_line.line().has_value());
    EXPECT_EQ(by_line.line()->key, e.key);
    ASSERT_EQ(by_line.line()->options.size(), 2u);
    EXPECT_EQ(text(by_line.line()->options[1].first), "frobnicate");
    // a copy decides as the original; a moved-from one refuses, as a default one
    ssh::authorization copy = by_line;
    EXPECT_TRUE(copy);
    EXPECT_TRUE(copy.line().has_value());
    ssh::authorization moved = std::move(copy);
    EXPECT_TRUE(moved);
    EXPECT_TRUE(moved.line().has_value());
    EXPECT_FALSE(copy);   // NOLINT(bugprone-use-after-move): the page's moved-from state
    EXPECT_FALSE(copy.line().has_value());
    ssh::authorization assigned;
    assigned = std::move(moved);
    EXPECT_TRUE(assigned);
    EXPECT_FALSE(moved);   // NOLINT(bugprone-use-after-move)
    assigned = assigned;   // self-assignment by copy
    EXPECT_TRUE(assigned.line().has_value());
    assigned = ssh::authorization(false);
    EXPECT_FALSE(assigned);
    EXPECT_FALSE(assigned.line().has_value());
    // the forms that keep the line
    auto keys = ssh::authorized_keys::parse(sgcl::string("no-pty " + read_data("ed25519.pub")));
    const auto key = pub("ed25519.pub");
    auto chosen = [&](const sgcl::string& user) -> ssh::authorization {
        if (user != "git") {
            return false;
        }
        return keys.allows(user, key);
    };
    EXPECT_FALSE(chosen(sgcl::string("root")));
    EXPECT_TRUE(chosen(sgcl::string("git")).line().has_value());
    auto a = keys.allows("nobody", pub("p256.pub"));
    auto either = a ? a : keys.allows("git", key);
    EXPECT_TRUE(either.line().has_value());
}

// allows' answer carries the line find() gives for the key: every form,
// a plain key and a certificate by its authority's line
TEST(SshAuthorizedLineApi, AllowsCarriesTheLineFindGives) {
    const auto key = pub("ed25519.pub");
    auto keys = ssh::authorized_keys::parse(sgcl::string("no-pty,permitopen=\"h:1\" " + read_data("p256.pub") + "\n" + "restrict,command=\"x\" " + read_data("ed25519.pub") +
                                                         "\ncert-authority,no-pty " + read_data("ca.pub")));
    const auto a = keys.allows("u", key);
    ASSERT_TRUE(a);
    ASSERT_TRUE(a.line().has_value());
    const auto found = keys.find(key);
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(a.line()->key, found->key);
    ASSERT_EQ(a.line()->options.size(), found->options.size());
    EXPECT_EQ(text(a.line()->option("command")), "x");
    const ssh::key_login login{sgcl::string("u"), key, sgcl_ssh_audit::endpoint_of("127.0.0.1")};
    EXPECT_EQ(keys.allows(login).line()->key, key);
    const auto cert = pub("ed25519-cert.pub");
    const auto by_cert = keys.allows("alice", cert);
    ASSERT_TRUE(by_cert);
    EXPECT_EQ(by_cert.line()->key, pub("ca.pub"));
    EXPECT_TRUE(by_cert.line()->has("no-pty"));
    // refused: no line
    const auto refused = keys.allows("mallory", cert);   // not of the certificate's principals
    EXPECT_FALSE(refused);
    EXPECT_FALSE(refused.line().has_value());
    EXPECT_FALSE(ssh::authorized_keys().allows("u", key).line().has_value());
}

namespace {
    enum class Start { exec, shell, subsystem };

    // A server whose check answers `check`, a session printing what its
    // observers say: the kind, the command, the subsystem, the original
    // and the forced command, the terminal, the key (the tests' plain key,
    // a certificate, none) and the environment
    ssh::server observing_server(KeyHook check) {
        ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_public_key = std::move(check);
        srv.check_password = [](const sgcl::string& user, sgcl::string_view pw) { return user == "user" && pw == "secret"; };
        srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        srv.allow_tcpip_forward = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        const ssh::public_key plain = pub("ed25519.pub").with_comment(sgcl::string());
        srv.handle([plain](ssh::server_session s) -> async::task<> {
            if (s.command() == "cat") {
                (void)co_await s.input().async_copy_to(s.output());
                co_await s.async_exit(0);
                co_return;
            }
            const char* kinds[] = {"exec", "shell", "subsystem"};
            const ssh::public_key k = s.key();
            std::string out = std::string("kind=") + kinds[int(s.kind())] + " cmd=" + text(s.command()) + " sub=" + text(s.subsystem()) + " orig=" + text(s.original_command()) +
                              " forced=" + text(s.forced_command()) + (s.pty() ? " pty" : " no-pty") + " key=" +
                              (!k ? "none" : k.is_certificate() ? "certificate" : k.with_comment(sgcl::string()) == plain ? "plain" : "other") + " env=";
            for (const auto& kv : s.env()) {
                out += text(kv.first) + "=" + text(kv.second) + ";";
            }
            co_await s.output().async_write(sgcl::string(out));
            co_await s.async_exit(0);
        });
        return srv;
    }

    KeyHook by_lines(const std::string& text_of_lines) {
        auto keys = ssh::authorized_keys::parse(sgcl::string(text_of_lines));
        return [keys](const sgcl::string& user, const ssh::public_key& k) { return keys.allows(user, k); };
    }

    // One session of a login: what its handler printed
    std::string session_of(const ssh::client& c, Start start, const std::vector<std::pair<std::string, std::string>>& env = {}, bool pty = false) {
        auto sess = c.open_session();
        if (!sess) {
            return "session";
        }
        if (pty) {
            (void)sess->request_pty();
        }
        for (const auto& [name, value] : env) {
            (void)sess->set_env(name, value);
        }
        auto started = start == Start::exec ? sess->exec("client") : start == Start::shell ? sess->shell() : sess->subsystem("sftp");
        if (!started) {
            return "start-refused";
        }
        (void)sess->close_input();
        auto said = sess->output().read_all_text();
        (void)sess->wait();
        return said ? text(*said) : std::string("?");
    }

    std::string login_and_run(const ssh::server& srv, Start start, const vector<ssh::public_key>& certificates = {}) {
        LocalServer server(srv);
        auto o = client_options();
        o.certificates = certificates;
        if (!certificates.empty()) {
            o.user = "alice";
        }
        auto c = ssh::client::connect(server.address(), o);
        if (!c) {
            return "refused";
        }
        std::string out = session_of(*c, start);
        (void)c->close();
        return out;
    }
}

namespace {
    const std::vector<std::string> AllExtensions = {"permit-X11-forwarding", "permit-agent-forwarding", "permit-port-forwarding", "permit-pty", "permit-user-rc"};

    ssh::public_key cert_forcing(const std::string& command) {
        std::vector<std::pair<std::string, std::string>> critical;
        if (!command.empty()) {
            critical.emplace_back("force-command", command);
        }
        return sgcl_ssh_audit::make_cert(ssh::certificate_type::user, {"alice"}, critical, "ed25519", AllExtensions);
    }

    KeyHook lets_in() {
        return [](const sgcl::string&, const ssh::public_key&) { return true; };
    }
}

// A forced command, a line's command= or a certificate's force-command, runs
// in place of an exec, a shell and a subsystem, as sshd runs it (sshd run:
// tests/net/ssh/authorized_line_sshd.cpp): kind() exec, command() the forced
// text, subsystem() empty, original_command() what the client asked (an
// exec's command, a subsystem's name, empty for a shell), forced_command()
// the forced text. On 9a9a6e170 the session was what the client asked, the
// forced command only told (a certificate's too)
TEST(SshAuthorizedLineApi, AForcedCommandRunsInPlaceOfWhatTheClientAsked) {
    const std::string plain = read_data("ed25519.pub");
    // a server per login: a LocalServer closes its server when it ends
    auto forced = [&] { return observing_server(by_lines("command=\"backup --daily\" " + plain)); };
    EXPECT_EQ(login_and_run(forced(), Start::exec), "kind=exec cmd=backup --daily sub= orig=client forced=backup --daily no-pty key=plain env=");
    EXPECT_EQ(login_and_run(forced(), Start::shell), "kind=exec cmd=backup --daily sub= orig= forced=backup --daily no-pty key=plain env=");
    EXPECT_EQ(login_and_run(forced(), Start::subsystem), "kind=exec cmd=backup --daily sub= orig=sftp forced=backup --daily no-pty key=plain env=");
    // command="": a forced empty command
    auto empty = [&] { return observing_server(by_lines("command=\"\" " + plain)); };
    EXPECT_EQ(login_and_run(empty(), Start::exec), "kind=exec cmd= sub= orig=client forced= no-pty key=plain env=");
    EXPECT_EQ(login_and_run(empty(), Start::subsystem), "kind=exec cmd= sub= orig=sftp forced= no-pty key=plain env=");
    // nothing forced: what the client asked, no original command
    auto none = [&] { return observing_server(by_lines(plain)); };
    EXPECT_EQ(login_and_run(none(), Start::exec), "kind=exec cmd=client sub= orig= forced= no-pty key=plain env=");
    EXPECT_EQ(login_and_run(none(), Start::shell), "kind=shell cmd= sub= orig= forced= no-pty key=plain env=");
    EXPECT_EQ(login_and_run(none(), Start::subsystem), "kind=subsystem cmd= sub=sftp orig= forced= no-pty key=plain env=");
    // a certificate's force-command, the program's check answering bool (no line)
    const auto cert = cert_forcing("backup");
    auto by_cert = [&] { return observing_server(lets_in()); };
    EXPECT_EQ(login_and_run(by_cert(), Start::exec, {cert}), "kind=exec cmd=backup sub= orig=client forced=backup no-pty key=certificate env=");
    EXPECT_EQ(login_and_run(by_cert(), Start::shell, {cert}), "kind=exec cmd=backup sub= orig= forced=backup no-pty key=certificate env=");
    EXPECT_EQ(login_and_run(by_cert(), Start::subsystem, {cert}), "kind=exec cmd=backup sub= orig=sftp forced=backup no-pty key=certificate env=");
    // a certificate and its authority's line forcing one command; two that differ refuse
    const std::string authority = read_data("ca.pub");
    EXPECT_EQ(login_and_run(observing_server(by_lines("cert-authority,principals=\"alice\",command=\"backup\" " + authority)), Start::exec, {cert}),
              "kind=exec cmd=backup sub= orig=client forced=backup no-pty key=certificate env=");
    EXPECT_EQ(login_and_run(observing_server(by_lines("cert-authority,principals=\"alice\",command=\"other\" " + authority)), Start::exec, {cert}), "refused");
    EXPECT_EQ(login_and_run(observing_server(by_lines("cert-authority,principals=\"alice\",command=\"\" " + authority)), Start::exec, {cert}), "refused");
    EXPECT_EQ(login_and_run(observing_server(by_lines("cert-authority,principals=\"alice\",command=\"other\" " + authority)), Start::exec, {cert_forcing("")}),
              "kind=exec cmd=other sub= orig=client forced=other no-pty key=certificate env=");
}

// The line's environment in env(): the line's over the client's variable of
// the same name, the first of the line's of a name (sshd run with
// PermitUserEnvironment yes; its default, no, sets none of them)
TEST(SshAuthorizedLineApi, TheLinesEnvironmentOverTheClients) {
    LocalServer server(observing_server(by_lines("environment=\"A=line\",environment=\"A=two\",environment=\"B=b\" " + read_data("ed25519.pub"))));
    auto c = ssh::client::connect(server.address(), client_options());
    ASSERT_TRUE(c);
    EXPECT_EQ(session_of(*c, Start::exec, {{"A", "client"}, {"C", "c"}, {"B", "x"}}), "kind=exec cmd=client sub= orig= forced= no-pty key=plain env=C=c;A=line;B=b;");
    EXPECT_EQ(session_of(*c, Start::exec), "kind=exec cmd=client sub= orig= forced= no-pty key=plain env=A=line;B=b;");
    (void)c->close();
    // no line: the client's alone, as before
    LocalServer plain(observing_server(lets_in()));
    auto p = ssh::client::connect(plain.address(), client_options());
    ASSERT_TRUE(p);
    EXPECT_EQ(session_of(*p, Start::exec, {{"A", "client"}}), "kind=exec cmd=client sub= orig= forced= no-pty key=plain env=A=client;");
    (void)p->close();
}

// key(): the key the user came in by, a certificate as offered, none for a
// password; key() and original_command() of an empty handle throw
TEST(SshAuthorizedLineApi, TheKeyTheUserCameInBy) {
    EXPECT_EQ(login_and_run(observing_server(lets_in()), Start::exec), "kind=exec cmd=client sub= orig= forced= no-pty key=plain env=");
    EXPECT_EQ(login_and_run(observing_server(lets_in()), Start::exec, {cert_forcing("")}), "kind=exec cmd=client sub= orig= forced= no-pty key=certificate env=");
    LocalServer server(observing_server(nullptr));
    auto o = client_options();
    o.keys = {};
    o.password = crypto::secret_text(sgcl::string_view("secret"));
    auto c = ssh::client::connect(server.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(session_of(*c, Start::exec), "kind=exec cmd=client sub= orig= forced= no-pty key=none env=");
    (void)c->close();
    const ssh::server_session empty;
    EXPECT_THROW((void)empty.key(), std::logic_error);
    EXPECT_THROW((void)empty.original_command(), std::logic_error);
}

// A line the program makes that sshd's parser refuses lets no one in, and
// the program is told by on_error once for the key offered; one that reads
// holds the login as a file's line does
TEST(SshAuthorizedLineApi, AProgramsLineSshdRefusesLetsNoOneIn) {
    struct Told {
        std::mutex m;
        std::vector<std::string> lines;
    };
    tracked_ptr<Told> t = make_tracked<Told>();
    auto on_error = [t](const sgcl::string& what) {
        std::lock_guard<std::mutex> g(t->m);
        t->lines.push_back(text(what));
    };
    auto by_key = observing_server([](const sgcl::string&, const ssh::public_key&) { return ssh::authorization(entry_of({{"frobnicate", ""}})); });
    by_key.on_error = on_error;
    EXPECT_EQ(login_and_run(by_key, Start::exec), "refused");
    auto by_login = observing_server(nullptr);
    by_login.check_key_login = [](const ssh::key_login&) { return ssh::authorization(entry_of({{"no-pty", "x"}})); };
    by_login.on_error = on_error;
    EXPECT_EQ(login_and_run(by_login, Start::exec), "refused");
    {
        std::lock_guard<std::mutex> g(t->m);
        ASSERT_EQ(t->lines.size(), 2u);
        EXPECT_NE(t->lines[0].find("check_public_key: the line of its authorization is one sshd(8) refuses"), std::string::npos) << t->lines[0];
        EXPECT_NE(t->lines[1].find("check_key_login: the line of its authorization is one sshd(8) refuses"), std::string::npos) << t->lines[1];
    }
    // a line that reads: held
    auto reads = observing_server([](const sgcl::string&, const ssh::public_key&) { return ssh::authorization(entry_of({{"No-Pty", ""}, {"command", "run"}})); });
    LocalServer server(reads);
    auto c = ssh::client::connect(server.address(), client_options());
    ASSERT_TRUE(c);
    EXPECT_EQ(session_of(*c, Start::exec, {}, true), "kind=exec cmd=run sub= orig=client forced=run no-pty key=plain env=");
    (void)c->close();
}

// The line holds on every path a request takes: forwarding before any
// session, a terminal asked of a first and a second session, the agent
// asked after the start (the handler's), and all of it after rekeys
TEST(SshAuthorizedLineApi, TheLineHoldsOnEveryPath) {
    EchoServer echo;
    auto srv = observing_server(by_lines("no-pty,no-agent-forwarding,permitopen=\"127.0.0.1:1\" " + read_data("ed25519.pub")));
    srv.rekey_bytes = 64 * 1024;
    srv.handle([](ssh::server_session s) -> async::task<> {
        if (s.command() == "cat") {
            (void)co_await s.input().async_copy_to(s.output());
            co_await s.async_exit(0);
            co_return;
        }
        auto a = co_await s.async_agent();   // after the session started
        co_await s.output().async_write(sgcl::string(std::string(s.pty() ? "pty" : "no-pty") + (a ? " agent" : " no-agent")));
        co_await s.async_exit(0);
    });
    LocalServer server(srv);
    auto o = client_options();
    o.forward_agent = true;
    o.rekey_bytes = 50 * 1000;
    auto c = ssh::client::connect(server.address(), o);
    ASSERT_TRUE(c);
    auto dials = [&] {
        auto d = c->dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
        if (d) {
            (void)d->close();
        }
        return bool(d);
    };
    EXPECT_FALSE(dials());   // before any session
    EXPECT_EQ(session_of(*c, Start::exec, {}, true), "no-pty no-agent");
    EXPECT_EQ(session_of(*c, Start::exec, {}, true), "no-pty no-agent");   // a second channel
    // rekeys: 1 MB through a session, a key exchange every 50 kB
    {
        auto sess = c->open_session();
        ASSERT_TRUE(sess);
        ASSERT_TRUE(sess->exec("cat"));
        vector<byte> data(1024 * 1024);
        std::string got;
        thread reader([&] {
            auto r = sess->output().read_all_text();
            got = r ? text(*r) : std::string();
        });
        ASSERT_TRUE(sess->input().write(data.as_slice()));
        ASSERT_TRUE(sess->close_input());
        reader.join();
        EXPECT_EQ(got.size(), data.size());
        EXPECT_GE(sgcl::net::ssh::detail::ClientAccess::conn(*c)->kex_count(), 4u);
    }
    EXPECT_EQ(session_of(*c, Start::exec, {}, true), "no-pty no-agent");
    EXPECT_FALSE(dials());
    (void)c->close();
}

// A check answering bool: no line, the login as before (the certificate's
// limits alone hold a certificate)
TEST(SshAuthorizedLineApi, AChecksBoolHoldsNothing) {
    EchoServer echo;
    for (bool by_login : {false, true}) {
        ssh::server srv = observing_server(by_login ? KeyHook() : lets_in());
        if (by_login) {
            srv.check_key_login = [](const ssh::key_login& l) { return l.user == "user"; };
        }
        LocalServer server(srv);
        auto o = client_options();
        o.forward_agent = true;
        auto c = ssh::client::connect(server.address(), o);
        ASSERT_TRUE(c);
        EXPECT_EQ(session_of(*c, Start::exec, {{"A", "b"}}, true), "kind=exec cmd=client sub= orig= forced= pty key=plain env=A=b;");
        auto d = c->dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
        EXPECT_TRUE(d);
        if (d) {
            (void)d->close();
        }
        auto l = c->listen(sgcl::string("127.0.0.1:0"));
        EXPECT_TRUE(l);
        if (l) {
            (void)l->close();
        }
        (void)c->close();
    }
}

// What a login keeps of its line grows with the line's entries and no
// faster: a permitopen entry adds a ForwardPermit (32 bytes: its host a
// slice of the option's value, three words, no text copied; the port and
// the flag) to a vector reserved exactly, one block, rounded up to its size
// class (1.33 to 2 times apart up to 65 520 bytes) or to whole 64 KiB pages
// past it (RULES 3.6 f): at n = 600, 19 200 bytes in a block of 21 840; at
// 4n, 76 800 bytes in two pages, 131 072, so 61 bytes an added entry and a
// ratio of 6. Bound: 80 bytes an entry, peak and allocated, a ratio of 8
// for the pages' step. Without the reserve a doubling growth left 128 an
// entry (its blocks kept until a sweep). Debug only (managed memory is
// counted there)
TEST(SshAuthorizedLineApi, ALinesLimitsGrowWithItsEntries) {
    auto gen = [](size_t n) {
        ssh::authorized_keys::entry e;
        e.key = pub("ed25519.pub");
        for (size_t i = 0; i < n; ++i) {
            e.options.push_back(pair<sgcl::string, sgcl::string>(sgcl::string("permitopen"), sgcl::string("host" + std::to_string(i) + ".example:" + std::to_string(1 + i % 60000))));
        }
        return e;
    };
    auto f = [](const ssh::authorized_keys::entry& e) {
        static_assert(sizeof(sgcl::net::ssh::detail::ForwardPermit) == 32);
        auto l = sgcl::net::ssh::detail::line_limits(e);
        return l.open.size();
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 600, .max_ratio = 8, .peak_per_unit = 80, .allocated_per_unit = 80});
}

// sshd's caps of one line, run as the oracle: 4097 entries of a forwarding
// list and 1025 names of the environment read, one more refuses the line
// (duplicates of a name are not counted: sshd keeps the first)
TEST(SshAuthorizedLineApi, ALinesListsAtSshdsCaps) {
    auto line = [](const std::string& option, size_t n, bool distinct) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += (i ? "," : "") + option + "=\"" + (option == "environment" ? "A" + (distinct ? std::to_string(i) : std::string()) + "=b" : option == "permitopen" ? "h:1" : "1") + "\"";
        }
        return s + " " + read_data("ed25519.pub");
    };
    const auto key = pub("ed25519.pub");
    for (const char* list : {"permitopen", "permitlisten"}) {
        EXPECT_TRUE(ssh::authorized_keys::parse(sgcl::string(line(list, 4097, false))).allows("u", key)) << list;
        EXPECT_FALSE(ssh::authorized_keys::parse(sgcl::string(line(list, 4098, false))).allows("u", key)) << list;
    }
    EXPECT_TRUE(ssh::authorized_keys::parse(sgcl::string(line("environment", 1025, true))).allows("u", key));
    EXPECT_FALSE(ssh::authorized_keys::parse(sgcl::string(line("environment", 1026, true))).allows("u", key));
    EXPECT_TRUE(ssh::authorized_keys::parse(sgcl::string(line("environment", 4098, false))).allows("u", key));
    // a program's line over the cap: refused by the server (sgcl::net::ssh::detail::line_reads)
    auto e = ssh::authorized_keys::parse(sgcl::string(line("permitopen", 4098, false))).find(key);
    ASSERT_TRUE(e.has_value());
    EXPECT_FALSE(sgcl::net::ssh::detail::line_reads(*e));
    auto at_cap = ssh::authorized_keys::parse(sgcl::string(line("permitopen", 4097, false))).find(key);
    ASSERT_TRUE(at_cap.has_value());
    EXPECT_TRUE(sgcl::net::ssh::detail::line_reads(*at_cap));
    EXPECT_EQ(sgcl::net::ssh::detail::line_limits(*at_cap).open.size(), 4097u);
}

// The places of permitopen and permitlisten as sshd matches them (run:
// the sketch's section 11 and authorized_line_sshd.cpp): permitopen's host
// "*" or as written, its port "*" or equal; permitlisten's without a host
// any host, its host a pattern of * and ? with its case against the
// requested host lowercased (sshd lowercases what the client asks: run,
// "LOCAL*" lets no LOCALHOST through, "localhost" lets LocalHost through),
// its port "*" (the only match of port 0) or equal; IPv6 in brackets
TEST(SshAuthorizedLineApi, ThePlacesAsSshdMatchesThem) {
    namespace sd = sgcl::net::ssh::detail;
    auto places = [](std::vector<std::string> values) {
        ssh::authorized_keys::entry e;
        for (const auto& v : values) {
            e.options.push_back(pair<sgcl::string, sgcl::string>(sgcl::string("permitopen"), sgcl::string(v)));
        }
        return sd::line_limits(e).open;
    };
    EXPECT_TRUE(sd::open_permitted(places({"127.0.0.1:22"}), "127.0.0.1", 22));
    EXPECT_FALSE(sd::open_permitted(places({"127.0.0.1:22"}), "127.0.0.1", 23));
    EXPECT_FALSE(sd::open_permitted(places({"127.0.0.1:22"}), "localhost", 22));
    EXPECT_FALSE(sd::open_permitted(places({"localhost:22"}), "LOCALHOST", 22));
    EXPECT_FALSE(sd::open_permitted(places({"127.0.0.?:22"}), "127.0.0.1", 22));
    EXPECT_TRUE(sd::open_permitted(places({"*:22"}), "anything", 22));
    EXPECT_TRUE(sd::open_permitted(places({"h:*"}), "h", 65535));
    EXPECT_TRUE(sd::open_permitted(places({"[::1]:22"}), "::1", 22));
    EXPECT_FALSE(sd::open_permitted(places({"[::1]:22"}), "[::1]", 22));
    EXPECT_TRUE(sd::open_permitted(places({":22"}), "", 22));
    EXPECT_TRUE(sd::open_permitted(places({"a:1", "b:2"}), "b", 2));
    EXPECT_FALSE(sd::open_permitted(places({}), "b", 2));
    auto listens = [](std::vector<std::string> values) {
        ssh::authorized_keys::entry e;
        for (const auto& v : values) {
            e.options.push_back(pair<sgcl::string, sgcl::string>(sgcl::string("permitlisten"), sgcl::string(v)));
        }
        return sd::line_limits(e).listen;
    };
    for (const char* host : {"localhost", "127.0.0.1", "0.0.0.0", "", "*", "::1"}) {
        EXPECT_TRUE(sd::listen_permitted(listens({"2222"}), host, 2222)) << host;
    }
    EXPECT_FALSE(sd::listen_permitted(listens({"2222"}), "localhost", 0));
    EXPECT_TRUE(sd::listen_permitted(listens({"*"}), "localhost", 0));
    EXPECT_TRUE(sd::listen_permitted(listens({"local*:2222"}), "localhost", 2222));
    EXPECT_FALSE(sd::listen_permitted(listens({"LOCALHOST:2222"}), "localhost", 2222));
    EXPECT_FALSE(sd::listen_permitted(listens({"LOCAL*:2222"}), "LOCALHOST", 2222));    // the request lowercased, the pattern's capital matches nothing
    EXPECT_TRUE(sd::listen_permitted(listens({"localhost:2222"}), "LocalHost", 2222));
    EXPECT_TRUE(sd::listen_permitted(listens({"localhost:2222"}), "LOCALHOST", 2222));
    EXPECT_TRUE(sd::listen_permitted(listens({"local*:2222"}), "LOCALHOST", 2222));
    EXPECT_TRUE(sd::listen_permitted(listens({"127.0.0.?:2222"}), "127.0.0.1", 2222));
    EXPECT_TRUE(sd::listen_permitted(listens({"*:2222"}), "", 2222));
    EXPECT_TRUE(sd::listen_permitted(listens({"[::1]:2222"}), "::1", 2222));
    EXPECT_TRUE(sd::listen_permitted(listens({"a*b*c:1"}), "aXbYbZc", 1));
    EXPECT_FALSE(sd::listen_permitted(listens({"a*b*c:1"}), "aXbYbZ", 1));
    EXPECT_TRUE(sd::listen_permitted(listens({"h*:1"}), std::string(255, 'h'), 1));
    EXPECT_TRUE(sd::listen_permitted(listens({"h*:1"}), std::string(255, 'H'), 1));
    EXPECT_FALSE(sd::listen_permitted(listens({"h*:1"}), std::string(256, 'h'), 1));   // a host past 255 bytes (no DNS name's length) is tried against no pattern
    EXPECT_TRUE(sd::listen_permitted(listens({"*:1"}), std::string(256, 'h'), 1));   // but "*" lets it through
    EXPECT_TRUE(sd::listen_permitted(listens({"1"}), std::string(256, 'h'), 1));     // and a list without a host: any
}
