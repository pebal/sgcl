//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of ssh (DESIGN 962, 974): what only reads its text takes a
// string_view — a public key's line and its literal constructor, a user a
// certificate or an authorized_keys line is asked about, a key file's path
// read (load) or written (save, the path copied beside the open), the
// comment a key is made or remade with (copied into its unmanaged block), a
// set's text and the address a known_hosts set checks or adds, a
// configuration's text, its name, the path read and the host resolved, the
// keyword a host_config is asked for, and a session's requests (set_env,
// exec, subsystem, signal, exit_signal: each copied into its request before
// the task starts) — so every text a caller holds passes as it is, and a
// text built per call (a document node, a class with as_string() alone)
// passes through its as_string(), spelled at the call. What keeps its text
// takes const string&: a public key's new comment (kept in the value), a
// known_hosts set's file (add() appends to it), the address or host a
// client connects to and every command or address the client hands to its
// coroutine (run, dial, listen, serve_socks5), an agent's path and a
// server's address. public_key's literal constructor refuses a null pointer
// and a literal 0, and reads a char array to its first NUL or its end.
#include <tests/net/ssh/helpers.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/encoding/json.h>
#include <tests/expected_access.h>

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
    using namespace sgcl;
    using namespace sgcl_ssh_test;
    namespace ssh = sgcl::net::ssh;

    struct Viewed : sgcl::mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<sgcl::family::text>;
        char chars[16] = "github.com";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : sgcl::mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const { return string("github.com"); }
    };

    // What reads its text, in every class of the module that has such a form
    template<class A>
    concept ReadForms = requires(const A& a, const ssh::public_key& pk, const ssh::private_key& k, const ssh::authorized_keys& ak,
                                 const ssh::known_hosts& kh, const ssh::config& c, const ssh::host_config& h, const ssh::session& s,
                                 const ssh::server_session& ss, const crypto::ed25519::private_key& ek) {
        ssh::public_key::parse(a); pk.certified_for(a, pk);
        ssh::private_key::load(a); ssh::private_key::load(a, a); ssh::private_key::from_key(ek, a); k.with_comment(a); k.save(a); k.save(a, a);
        ssh::authorized_keys::load(a); ssh::authorized_keys::parse(a); ak.allows(a, pk);
        ssh::known_hosts::parse(a); ssh::known_hosts::parse(a, a); kh.check(a, pk); kh.add(a, pk); kh.add(a, pk, true);
        ssh::config::load(a); ssh::config::parse(a); ssh::config::parse(a, a); c.resolve(a); h.value(a);
        s.set_env(a, a); s.async_set_env(a, a); s.exec(a); s.async_exec(a); s.subsystem(a); s.async_subsystem(a); s.signal(a); s.async_signal(a);
        ss.exit_signal(a); ss.exit_signal(a, true, a); ss.async_exit_signal(a, true, a);
    };

    // What keeps its text, or hands it to a coroutine that keeps it
    template<class A>
    concept KeptForms = requires(const A& a, const ssh::public_key& pk, const ssh::client& c, const ssh::server& srv, const ssh::config& cfg,
                                 const ssh::client::options& o) {
        pk.with_comment(a); ssh::known_hosts::load(a);
        ssh::client::connect(a); ssh::client::connect(a, o); ssh::client::connect(a, cfg); ssh::client::connect(a, cfg, o);
        c.run(a); c.async_run(a); c.dial(a); c.async_dial(a); c.listen(a); c.async_listen(a); c.serve_socks5(a);
        ssh::agent::connect(a); srv.async_serve(a);
    };

    template<class A> struct RF { static constexpr bool value = ReadForms<A>; };
    template<class A> struct KF { static constexpr bool value = KeptForms<A>; };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, which DESIGN 985 makes explicit
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class T>
    concept FromNull = requires { T(nullptr); };

    template<class T>
    concept FromZero = requires { T(0); };

    template<class D>
    concept NodeChecks = requires(const D& j, const ssh::known_hosts& kh, const ssh::public_key& pk) { kh.check(j, pk); };

    // The kinds of a text made at run time: a pointer, a mutable pointer, a
    // std::string, a string, a piece of a string, a view
    template<class F>
    auto each_run_time_text(const string& text, F&& f) {
        using R = decltype(f(text));
        vector<R> out;
        std::string std_text(text.data(), text.size());
        std::string mutable_copy = std_text;
        const string wrapped = string::concat("<<", text, ">>");
        const string_slice piece = wrapped.substr(2, text.size());
        out.push_back(f(std_text.c_str()));
        out.push_back(f(mutable_copy.data()));
        out.push_back(f(std_text));
        out.push_back(f(text));
        out.push_back(f(piece));
        out.push_back(f(std::string_view(std_text)));
        return out;
    }

    template<class R>
    void all_alike(const vector<R>& answers) {
        ASSERT_EQ(answers.size(), 6u);
        for (size_t i = 0; i < answers.size(); ++i) {
            EXPECT_EQ(answers[i], answers[3]) << "kind " << i;
        }
    }
}

TEST(SshStringForms, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<RF>);
    static_assert(!ReadForms<Built> && !ReadForms<int*> && !ReadForms<double>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!NodeChecks<encoding::json>);
    static_assert(requires(const encoding::json& j, const ssh::known_hosts& kh, const ssh::public_key& pk) { kh.check(j.as_string(), pk); });
}

TEST(SshStringForms, KeptFormsStayStrings) {
    static_assert(kept_text<KF> && KeptForms<Built>);
    // a std::string_view reaches them through string(sv), a copy spelled at
    // the call: string converts from a view only explicitly (DESIGN 985)
    static_assert(!KeptForms<std::string_view> && !std::is_convertible_v<std::string_view, string>);
    static_assert(requires(std::string_view sv) { requires KeptForms<decltype(string(sv))>; });
    static_assert(!KeptForms<std::nullptr_t>);
}

// public_key's literal constructor: explicit, from every text, never from a
// null pointer or a literal 0 (a view would take them and read address 0)
TEST(SshStringForms, PublicKeyLiteralConstructor) {
    static_assert(std::is_constructible_v<ssh::public_key, const char*> && std::is_constructible_v<ssh::public_key, std::string_view>
                  && std::is_constructible_v<ssh::public_key, string> && std::is_constructible_v<ssh::public_key, string_slice>
                  && std::is_constructible_v<ssh::public_key, std::string> && std::is_constructible_v<ssh::public_key, const char (&)[8]>);
    static_assert(!std::is_convertible_v<const char*, ssh::public_key> && !std::is_convertible_v<std::string_view, ssh::public_key>
                  && !std::is_convertible_v<const char (&)[8], ssh::public_key>);
    static_assert(!FromNull<ssh::public_key> && !FromZero<ssh::public_key>);
    static_assert(!std::is_constructible_v<ssh::public_key, std::nullptr_t>);
    const ssh::public_key key = ssh::private_key::generate().public_key();
    const string line = key.to_string();   // "ssh-ed25519 AAAA…", no comment
    all_alike(each_run_time_text(line, [](const auto& t) { return ssh::public_key(t); }));
    EXPECT_EQ(ssh::public_key(line), key);
    // a char array filled to its end, no NUL: read to its end, never past
    // into what follows it (a strlen would read " junk" as the comment)
    struct {
        char text[80];
        char after[8];
    } brim = {};
    ASSERT_EQ(line.size(), sizeof brim.text);
    std::memcpy(brim.text, line.data(), line.size());
    std::memcpy(brim.after, " junk\0", 6);
    const ssh::public_key from_brim(brim.text);
    EXPECT_EQ(from_brim, key);
    EXPECT_EQ(from_brim.comment(), string());
    // an array with a NUL inside: read to the NUL
    char with_nul[96] = {};
    std::memcpy(with_nul, line.data(), line.size());
    std::memcpy(with_nul + line.size() + 1, "x y z", 5);
    EXPECT_EQ(ssh::public_key(with_nul).comment(), string());
    // a view's own length, not a C string's
    std::string longer(line.data(), line.size());
    longer += " comment";
    EXPECT_EQ(ssh::public_key(std::string_view(longer).substr(0, line.size())).comment(), string());
    EXPECT_EQ(ssh::public_key(std::string_view(longer)).comment(), string("comment"));
    EXPECT_THROW(ssh::public_key("not a key"), std::invalid_argument);
    EXPECT_THROW((void)ssh::public_key(string_view{}), std::invalid_argument);
}

// The sets read every kind of text alike; the address an error names is
// copied on the failure path, the view's own length taken
TEST(SshStringForms, EveryKindReadsAlike) {
    const ssh::public_key key = ssh::private_key::generate().public_key();
    const ssh::public_key other = ssh::private_key::generate().public_key();
    const string text = string::concat("github.com ", key.to_string(), "\n[git.example.org]:2222 ", other.to_string(), "\n");
    all_alike(each_run_time_text(text, [](const auto& t) { return ssh::known_hosts::parse(t).value().size(); }));
    const auto kh = ssh::known_hosts::parse(text).value();
    ASSERT_EQ(kh.size(), 2u);
    all_alike(each_run_time_text(string("github.com"), [&](const auto& a) { return kh.check(a, key).has_value(); }));
    all_alike(each_run_time_text(string("GitHub.com:22"), [&](const auto& a) { return kh.check(a, key).has_value(); }));
    all_alike(each_run_time_text(string("[git.example.org]:2222"), [&](const auto& a) { return error_of(kh.check(a, key)).code(); }));
    EXPECT_TRUE(kh.check(std::string_view("github.com:22-and-more", 13), key).has_value());   // the view's length
    EXPECT_EQ(error_of(kh.check("bad:address:x", key)).code(), net::errc::invalid_address);
    EXPECT_EQ(error_of(kh.check("bad:address:x", key)).path(), string("bad:address:x"));
    EXPECT_EQ(error_of(kh.check("nowhere.example", key)).code(), net::errc::ssh_host_key_unknown);
    EXPECT_NE(error_of(kh.check("nowhere.example", key)).message().as_string_view().find("nowhere.example"), std::string_view::npos);
    EXPECT_EQ(error_of(kh.check(string_view(), key)).code(), net::errc::invalid_address);   // an empty view is no address
    // add() from a view: the line of a set of no file
    auto empty = ssh::known_hosts::parse(string_view()).value();
    ASSERT_TRUE(empty.add(std::string_view("Example.ORG:2200"), key).has_value());
    EXPECT_TRUE(empty.check("example.org:2200", key).has_value());
    // public_key::parse and authorized_keys
    all_alike(each_run_time_text(key.to_string(), [](const auto& t) { return value_of(ssh::public_key::parse(t)).fingerprint(); }));
    const string auth_text = string::concat("principals=\"alice\" ", key.to_string(), "\n", other.to_string(), " bob@host\n");
    all_alike(each_run_time_text(auth_text, [&](const auto& t) { return bool(ssh::authorized_keys::parse(t).allows("alice", other)); }));
    const auto ak = ssh::authorized_keys::parse(auth_text);
    all_alike(each_run_time_text(string("alice"), [&](const auto& u) { return bool(ak.allows(u, other)); }));
    EXPECT_TRUE(ak.allows("anyone", other));
    // a key's comment from every kind, copied into the key's block
    const auto k = ssh::private_key::generate();
    all_alike(each_run_time_text(string("me@host"), [&](const auto& c) { return k.with_comment(c).comment(); }));
    const crypto::ed25519::private_key ek = crypto::ed25519::private_key::generate();
    all_alike(each_run_time_text(string("from a key"), [&](const auto& c) { return ssh::private_key::from_key(ek, c).comment(); }));
    EXPECT_EQ(ssh::private_key::from_key(ek).comment(), string());
    // the public key's with_comment keeps the string itself
    const string kept("kept comment");
    EXPECT_EQ(key.with_comment(kept).comment().data(), kept.data());
}

// A key file's path, read and written, from every kind; the error of a file
// that is not there names the path
TEST(SshStringForms, KeyFilePaths) {
    const auto dir = temp_dir("string_forms");
    const auto k = ssh::private_key::generate();
    const string path(std::string_view((dir / "id_test").string()));
    ASSERT_TRUE(k.save(std::string_view(path), "pw").has_value());
    all_alike(each_run_time_text(path, [&](const auto& p) { return value_of(ssh::private_key::load(p, "pw")).public_key().fingerprint(); }));
    all_alike(each_run_time_text(path, [&](const auto& p) { return error_of(ssh::private_key::load(p, "px")).code(); }));
    EXPECT_EQ(text(error_of(ssh::private_key::load(path, "px")).path()), text(path) + ": encrypted: no passphrase, or a wrong one");   // a refusal names the file it read
    const string missing(std::string_view((dir / "missing").string()));
    EXPECT_TRUE(error_of(ssh::private_key::load(std::string_view(missing))).is_not_found());
    // authorized_keys and a configuration from a file named by a view
    std::ofstream(std::string(std::string_view(path)) + ".auth") << std::string(std::string_view(k.public_key().to_string())) << "\n";
    std::ofstream(std::string(std::string_view(path)) + ".cfg") << "Host box\n  HostName box.example\n  Port 2222\n";
    const std::string auth_path = std::string(std::string_view(path)) + ".auth";
    const std::string cfg_path = std::string(std::string_view(path)) + ".cfg";
    EXPECT_TRUE(value_of(ssh::authorized_keys::load(std::string_view(auth_path))).allows("u", k.public_key()));
    const auto cfg = value_of(ssh::config::load(std::string_view(cfg_path)));
    EXPECT_EQ(value_of(cfg.resolve(std::string_view("box"))).port, 2222);
    std::filesystem::remove_all(dir);
}

// A configuration's text, its name and a host from every kind; the keyword
// a host_config is asked for too
TEST(SshStringForms, ConfigurationReadsEveryKind) {
    const string text("Host box\n  HostName Box.Example\n  Port 2222\n  ServerAliveInterval 30\n");
    all_alike(each_run_time_text(text, [](const auto& t) { return value_of(value_of(ssh::config::parse(t)).resolve("box")).host_name; }));
    all_alike(each_run_time_text(string("cfg"), [](const auto& n) { return error_of(ssh::config::parse("Port x\n", n)).message(); }));
    EXPECT_NE(error_of(ssh::config::parse("Port x\n", std::string_view("named-file:junk", 10))).message().as_string_view().find("named-file:1:"), std::string_view::npos);
    const auto c = value_of(ssh::config::parse(text));
    all_alike(each_run_time_text(string("alice@box"), [&](const auto& h) { return value_of(c.resolve(h)).user; }));
    const auto h = value_of(c.resolve("box"));
    all_alike(each_run_time_text(string("ServerAliveInterval"), [&](const auto& k) { return h.value(k).value_or(string()); }));
    EXPECT_EQ(h.value(std::string_view("serveraliveinterval")), optional<string>(string("30")));
    EXPECT_FALSE(h.value(string_view()).has_value());
}

// A session's requests from every kind: each copied into its request before
// the task starts, so a temporary's view needs nothing kept
TEST(SshStringForms, SessionRequestsReadEveryKind) {
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.check_public_key = [](const string&, const ssh::public_key&) { return true; };
    srv.handle([](ssh::server_session s) -> async::task<> {
        std::string out = "cmd=" + text(s.command()) + " sub=" + text(s.subsystem());
        for (auto& [n, v] : s.env()) {
            out += " " + text(n) + "=" + text(v);
        }
        co_await s.output().async_write(string(std::string_view(out)));
        if (s.command() == "signal") {
            co_await s.async_exit_signal(std::string_view("TERMINATE").substr(0, 4), false, std::string(30, 'm'));
        } else {
            co_await s.async_exit(0);
        }
    });
    LocalServer server(srv);
    auto c = ssh::client::connect(server.address(), client_options());
    ASSERT_TRUE(c.has_value());
    auto exec_answer = [&](const auto& command) {
        auto s = c->open_session();
        EXPECT_TRUE(s.has_value());
        EXPECT_TRUE(s->set_env(std::string_view("LANG=x", 4), command).has_value());
        EXPECT_TRUE(s->exec(command).has_value());
        auto out = s->output().read_all();
        (void)s->wait();
        return out ? string(*out) : string("?");
    };
    all_alike(each_run_time_text(string("echo hi"), exec_answer));
    EXPECT_EQ(exec_answer(string("echo hi")), string("cmd=echo hi sub= LANG=echo hi"));
    // a temporary std::string's view: copied before the task starts
    auto s = c->open_session();
    ASSERT_TRUE(s.has_value());
    auto started = s->async_subsystem(std::string_view(std::string("subsystem-name").substr(0, 9)));
    collector::force_collect(true);
    ASSERT_TRUE(started.wait().has_value());
    EXPECT_EQ(value_of(s->output().read_all()).size(), string("cmd= sub=subsystem").size());
    (void)s->wait();
    // exit_signal's name and message, views read where they lie
    auto sig = c->open_session();
    ASSERT_TRUE(sig.has_value());
    ASSERT_TRUE(sig->exec(std::string_view("signal")).has_value());
    (void)sig->output().read_all();
    auto st = sig->wait();
    ASSERT_TRUE(st.has_value());
    EXPECT_EQ(st->signal, string("TERM"));
    EXPECT_EQ(st->message, string(std::string(30, 'm')));
    (void)c->close();
}
