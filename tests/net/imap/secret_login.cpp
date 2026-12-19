//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The passwords of net::imap's server and stores in the read form (DESIGN
// 772, RULES 3.17): check_password and check_token take the password as
// the client sent it, a string_view, through LOGIN (a quoted string and a
// literal), AUTHENTICATE PLAIN and LOGIN and XOAUTH2, with ':' and bytes
// outside ASCII in it and empty; memory_backend and maildir_backend keep
// the password in a crypto::secret_text (add_user from a literal and from
// a string, the second password of a user winning, a wrong one and an empty
// one refused, nothing of it on the maildir's disk); a program's backend
// gives authenticate(string_view, string_view) — the old form over
// const string& does not compile as a backend's authenticate (DESIGN 988;
// tests/net/compile_fail/imap_old_password.cpp). The session zeroes a password in its command's
// bytes once the command is answered, and when the session ends with a
// command never dispatched (a line past max_command, the connection ended
// inside it).
#include <tests/net/imap/helpers.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/socket.h>
#include <src/net/imap/detail/session.h>
#include <src/net/imap/detail/server_state_state.h>
#include <tests/managed_scan.h>

#include <concepts>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_test::imap;
namespace imap = sgcl::net::imap;

namespace {
    // The question imap::backend's table asks of a program's type (its
    // PasswordView: a string_view and nothing else)
    template<class B>
    concept ViewAuthenticate = requires(B& b, string_view s, imap::detail::PasswordView p) { { b.authenticate(s, p) } -> std::convertible_to<bool>; };

    // The plain question: before DESIGN 985 the old form answered it too
    // (string converted from a view by itself, a managed copy of the
    // password per call, the thing the view form is for); the constructor
    // from a view is explicit now, so only the view form does
    template<class B>
    concept PlainViewCall = requires(B& b, string_view s, string_view p) { { b.authenticate(s, p) } -> std::convertible_to<bool>; };

    // A program's store over a memory_backend, authenticate in the form the
    // server calls
    struct ViewStore {
        using families = sgcl::families<net::family::imap_backend>;   // DESIGN 783: a store of the program's declares the family
        imap::memory_backend inner;

        bool authenticate(string_view u, string_view p) { return inner.authenticate(u, p); }
        auto mailboxes(string_view u) { return inner.mailboxes(u); }
        auto create(string_view u, const string& n, const string& s) { return inner.create(u, n, s); }
        auto remove(string_view u, string_view n) { return inner.remove(u, n); }
        auto rename(string_view u, string_view f, const string& t) { return inner.rename(u, f, t); }
        auto subscribe(string_view u, const string& n, bool on) { return inner.subscribe(u, n, on); }
        auto open(string_view u, string_view n) { return inner.open(u, n); }
        auto read(string_view u, string_view n, uint32_t uid) { return inner.read(u, n, uid); }
        auto store(string_view u, string_view n, const vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
        auto expunge(string_view u, string_view n, const vector<uint32_t>& uids, uint32_t v) { return inner.expunge(u, n, uids, v); }
        auto append(string_view u, string_view n, const string& m, const vector<string>& f, const time::datetime& d) {
            return inner.append(u, n, m, f, d);
        }
    };

    // The same with the form of before DESIGN 772: not the view form (a
    // string is not made of a view by itself), and refused when a backend
    // is made of it (DESIGN 988)
    struct OldFormStore : ViewStore {
        bool authenticate(string_view u, const string& p) { return inner.authenticate(u, p.as_string_view()); }
    };

    static_assert(ViewAuthenticate<ViewStore>);
    static_assert(!ViewAuthenticate<OldFormStore>);
    static_assert(!PlainViewCall<OldFormStore>);   // no string is made of a view unseen (DESIGN 985): the copy of the password does not compile
    static_assert(PlainViewCall<ViewStore>);
    static_assert(ViewAuthenticate<imap::memory_backend>);
    static_assert(ViewAuthenticate<imap::maildir_backend>);
    static_assert(sgcl::req::declares<ViewStore, net::family::imap_backend>);
    static_assert(sgcl::req::declares<OldFormStore, net::family::imap_backend>);   // it declares the family (authenticate is optional, DESIGN 655) ...
    static_assert(imap::detail::OldAuthenticate<OldFormStore>);   // ... and its value's table refuses the old form (DESIGN 988)

    // add_user takes a view: a literal, a string, a std::string, a slice
    static_assert(requires(imap::memory_backend m, const string& s, std::string_view v) { m.add_user(s, "lit"); m.add_user(s, s); m.add_user(s, v); });
    static_assert(requires(imap::maildir_backend m, const string& s, std::string_view v) { m.add_user(s, "lit"); m.add_user(s, s); m.add_user(s, v); m.add_user(s); });

    // What the hooks saw: plain data in static storage (the test's Server
    // takes its setup as a function without captures), cleared by the test
    struct Seen {
        std::mutex m;
        std::vector<std::string> passwords;
        std::vector<std::string> tokens;

        std::vector<std::string> all() {
            std::lock_guard g(m);
            return passwords;
        }

        void clear() {
            std::lock_guard g(m);
            passwords.clear();
            tokens.clear();
        }
    };
    Seen seen;

    void recording(imap::server& srv) {
        srv.check_password = [](const string& user, string_view password) {
            std::lock_guard g(seen.m);
            seen.passwords.push_back(std::string(user.as_string_view()) + "/" + std::string(password));
            return !password.empty();
        };
        srv.check_token = [](const string& user, string_view token) {
            std::lock_guard g(seen.m);
            seen.tokens.push_back(std::string(user.as_string_view()) + "/" + std::string(token));
            return true;
        };
    }

    std::string b64(std::string_view s) {
        return std::string(encoding::base64::standard.encode(sgcl::string(s)).as_string_view());
    }

    // ':' and bytes outside ASCII (ö as UTF-8), as a client may send them
    const std::string odd_password("pa:ss\xC3\xB6rd", 9);
}

TEST(ImapSecretLogin, MemoryStoreKeepsThePasswordInASecret) {
    imap::memory_backend m;
    m.add_user("alice", "secret");            // a literal
    const string from_string("pa:ss\xC3\xB6rd");
    m.add_user("bob", from_string);           // a string
    m.add_user("carol", std::string_view(odd_password));
    EXPECT_TRUE(m.authenticate("alice", "secret"));
    EXPECT_TRUE(m.authenticate("bob", from_string));
    EXPECT_TRUE(m.authenticate("bob", std::string_view(odd_password)));
    EXPECT_TRUE(m.authenticate("carol", odd_password));
    EXPECT_FALSE(m.authenticate("alice", "secreT"));
    EXPECT_FALSE(m.authenticate("alice", "secre"));
    EXPECT_FALSE(m.authenticate("alice", "secrets"));
    EXPECT_FALSE(m.authenticate("alice", ""));
    EXPECT_FALSE(m.authenticate("nobody", "secret"));
    EXPECT_FALSE(m.authenticate("", ""));
    // added twice: the second password wins
    m.add_user("alice", "other");
    EXPECT_FALSE(m.authenticate("alice", "secret"));
    EXPECT_TRUE(m.authenticate("alice", "other"));
    // an empty password is one: kept and matched as the page says
    m.add_user("empty", "");
    EXPECT_TRUE(m.authenticate("empty", ""));
    EXPECT_FALSE(m.authenticate("empty", "x"));
    // a copy of the handle shares the store
    imap::memory_backend copy = m;
    EXPECT_TRUE(copy.authenticate("alice", "other"));
}

TEST(ImapSecretLogin, MaildirStoreKeepsThePasswordInASecretAndNotOnDisk) {
    const std::string dir = scratch_dir("secret-login");
    {
        imap::maildir_backend md{sgcl::string(dir)};
        ASSERT_TRUE(md.add_user("alice", "secret"));
        const string from_string(odd_password);
        ASSERT_TRUE(md.add_user("bob", from_string));
        ASSERT_TRUE(md.add_user("dave"));   // no password: never logs in through the store
        EXPECT_TRUE(md.authenticate("alice", "secret"));
        EXPECT_TRUE(md.authenticate("bob", odd_password));
        EXPECT_FALSE(md.authenticate("alice", "secreT"));
        EXPECT_FALSE(md.authenticate("alice", ""));
        EXPECT_FALSE(md.authenticate("dave", ""));
        EXPECT_FALSE(md.authenticate("nobody", "secret"));
        ASSERT_TRUE(md.add_user("alice", "other"));   // the second password wins
        EXPECT_FALSE(md.authenticate("alice", "secret"));
        EXPECT_TRUE(md.authenticate("alice", "other"));
        ASSERT_TRUE(md.add_user("alice"));   // added again without one: no password
        EXPECT_FALSE(md.authenticate("alice", "other"));
        EXPECT_FALSE(md.authenticate("alice", ""));
        // the passwords live in the handle alone: no file of the tree holds them
        for (const auto& e : std::filesystem::recursive_directory_iterator(dir)) {
            if (!e.is_regular_file()) {
                continue;
            }
            std::ifstream in(e.path(), std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            EXPECT_EQ(bytes.find("secret"), std::string::npos) << e.path();
            EXPECT_EQ(bytes.find(odd_password), std::string::npos) << e.path();
            EXPECT_EQ(bytes.find("other"), std::string::npos) << e.path();
        }
    }
    std::filesystem::remove_all(dir);
}

// Every login form hands the hook the password as the client sent it: a
// view equal to the bytes on the wire, ':' and UTF-8 kept, an empty one empty
TEST(ImapSecretLogin, TheHooksSeeThePasswordAsSent) {
    seen.clear();
    imap::memory_backend mail;
    mail.add_user("alice", "unused");
    Server again(mail, false, recording);
    {
        Raw c(again.port);
        c.line();
        // LOGIN with a quoted string holding ':' and a space
        c.send("a LOGIN alice \"pa:ss word\"\r\n");
        EXPECT_TRUE(contains(c.until("a"), "a OK"));
    }
    {
        Raw c(again.port);
        c.line();
        // LOGIN with a literal holding ':' and UTF-8
        c.send("b LOGIN alice {" + std::to_string(odd_password.size()) + "}\r\n");
        EXPECT_EQ(c.line().rfind("+ ", 0), 0u);
        c.send(odd_password + "\r\n");
        EXPECT_TRUE(contains(c.until("b"), "b OK"));
    }
    {
        Raw c(again.port);
        c.line();
        // an empty password reaches the hook empty (this hook refuses it)
        c.send("c LOGIN alice \"\"\r\n");
        EXPECT_TRUE(contains(c.until("c"), "c NO"));
    }
    {
        Raw c(again.port);
        c.line();
        // AUTHENTICATE PLAIN, the initial response on the line
        c.send("d AUTHENTICATE PLAIN " + b64(std::string("\0alice\0", 7) + odd_password) + "\r\n");
        EXPECT_TRUE(contains(c.until("d"), "d OK"));
    }
    {
        Raw c(again.port);
        c.line();
        // AUTHENTICATE PLAIN, the response after the continuation
        c.send("e AUTHENTICATE PLAIN\r\n");
        EXPECT_EQ(c.line().rfind("+ ", 0), 0u);
        c.send(b64(std::string("alice\0alice\0", 12) + "a:b") + "\r\n");
        EXPECT_TRUE(contains(c.until("e"), "e OK"));
    }
    {
        Raw c(again.port);
        c.line();
        // AUTHENTICATE LOGIN
        c.send("f AUTHENTICATE LOGIN\r\n");
        EXPECT_EQ(c.line(), "+ VXNlcm5hbWU6");
        c.send(b64("alice") + "\r\n");
        EXPECT_EQ(c.line(), "+ UGFzc3dvcmQ6");
        c.send(b64(odd_password) + "\r\n");
        EXPECT_TRUE(contains(c.until("f"), "f OK"));
    }
    {
        Raw c(again.port);
        c.line();
        // XOAUTH2: the token as sent
        c.send("g AUTHENTICATE XOAUTH2 " + b64(std::string("user=alice\x01" "auth=Bearer tok:en\xC3\xB6\x01\x01")) + "\r\n");
        EXPECT_TRUE(contains(c.until("g"), "g OK"));
    }
    std::vector<std::string> want = {"alice/pa:ss word", "alice/" + odd_password, "alice/", "alice/" + odd_password, "alice/a:b", "alice/" + odd_password};
    EXPECT_EQ(seen.all(), want);
    {
        std::lock_guard g(seen.m);
        EXPECT_EQ(seen.tokens, (std::vector<std::string>{"alice/tok:en\xC3\xB6"}));
    }
}

// Without a hook the store answers through the same view, with every form
TEST(ImapSecretLogin, TheStoreAnswersEveryLoginForm) {
    imap::memory_backend mail;
    mail.add_user("alice", odd_password);
    Server s(mail);
    Raw c(s.port);
    c.line();
    c.send("a LOGIN alice {" + std::to_string(odd_password.size()) + "}\r\n");
    EXPECT_EQ(c.line().rfind("+ ", 0), 0u);
    c.send(odd_password + "\r\n");
    EXPECT_TRUE(contains(c.until("a"), "a OK"));
    c.cmd("b", "LOGOUT");
    Raw d(s.port);
    d.line();
    d.send("a AUTHENTICATE PLAIN " + b64(std::string("\0alice\0", 7) + odd_password) + "\r\n");
    EXPECT_TRUE(contains(d.until("a"), "a OK"));
    d.cmd("b", "LOGOUT");
    Raw e(s.port);
    e.line();
    e.send("a AUTHENTICATE PLAIN " + b64(std::string("\0alice\0", 7) + "wrong") + "\r\n");
    EXPECT_TRUE(contains(e.until("a"), "a NO"));
}

// A program's backend: the view form is the one called (the old form does
// not compile as a backend since DESIGN 988)
TEST(ImapSecretLogin, AProgramsBackendInTheViewForm) {
    ViewStore view;
    view.inner.add_user("alice", "secret");
    imap::backend vb(std::move(view));
    EXPECT_TRUE(vb.has_authenticate());
    EXPECT_TRUE(vb.authenticate("alice", "secret"));
    EXPECT_FALSE(vb.authenticate("alice", "wrong"));
    {
        Server s(vb);
        Raw c(s.port);
        c.line();
        c.send("a LOGIN alice secret\r\n");
        EXPECT_TRUE(contains(c.until("a"), "a OK"));
    }
}

// The session's buffers after a command that carried a password (RULES
// 3.17): the command's bytes (cmd) and the scratch of a quoted string with
// escapes hold no byte of it once the command is answered — accepted, and
// refused before the hook: bytes after the password, LOGIN before STARTTLS
// (LOGINDISABLED), LOGIN once logged in, an initial response that is not
// base64, an AUTHENTICATE once logged in. White-box: the session's dispatch
// run over a command put in cmd by hand, as read_command leaves it
TEST(ImapSecretLogin, TheSessionZeroesThePasswordOnEveryAnswer) {
    namespace d = imap::detail;
    struct Case {
        const char* what;
        std::string command;
        std::string secret;      // what must not stay: the password, or the base64 that carries it
        bool login_disabled;     // STARTTLS offered, not done
        bool logged_in;
        const char* answer;
    };
    const std::string plain = b64(std::string("\0alice\0", 7) + "hunter2");
    const std::vector<Case> cases = {
        {"accepted", "a LOGIN alice \"hun\\\\ter2\"", "hun\\ter2", false, false, "a OK"},
        {"refused by the hook", "a LOGIN alice hunter2", "hunter2", false, false, "a NO [AUTHENTICATIONFAILED]"},
        {"bytes after the password", "a LOGIN alice hunter2 extra", "hunter2", false, false, "a BAD"},
        {"before STARTTLS", "a LOGIN alice hunter2", "hunter2", true, false, "a NO [PRIVACYREQUIRED]"},
        {"once logged in", "a LOGIN alice hunter2", "hunter2", false, true, "a BAD Already authenticated"},
        {"an initial response not base64", "a AUTHENTICATE PLAIN hunter2!", "hunter2", false, false, "a BAD Invalid initial response"},
        {"AUTHENTICATE once logged in", "a AUTHENTICATE PLAIN " + plain, plain, false, true, "a BAD Already authenticated"},
        {"AUTHENTICATE before STARTTLS", "a AUTHENTICATE PLAIN " + plain, plain, true, false, "a NO [PRIVACYREQUIRED]"},
    };
    for (const auto& c : cases) {
        imap::memory_backend mail;
        tracked_ptr cfg = make_tracked<d::ServerSettings>(imap::backend(mail));
        cfg->greeting = string("test");
        cfg->on_error = [](const string&) {};
        cfg->check_password = [](const string& u, string_view p) { return u == "alice" && p == "hun\\ter2"; };
        if (c.login_disabled) {
            cfg->tls = net::tls::config();
        }
        tracked_ptr impl = make_tracked<d::ServerImpl>();
        auto [client, server] = net::connection::in_memory();
        tracked_ptr s = make_tracked<d::Session>(impl, cfg, server, false);
        if (c.logged_in) {
            s->state = d::Session::State::authenticated;
            s->user = "alice";
        }
        s->cmd = c.command;
        s->tag = "a";
        s->dispatch().wait();
        EXPECT_NE(s->out.find(c.answer), std::string::npos) << c.what << ": " << s->out;
        EXPECT_EQ(s->cmd.find(c.secret), std::string::npos) << c.what << ": the password stayed in the command's bytes";
        EXPECT_EQ(std::string_view(s->cmd), std::string(c.command.size(), '\0')) << c.what;
        EXPECT_EQ(s->scratch.find(c.secret), std::string::npos) << c.what << ": the password stayed in the scratch";
        (void)client.close();
        (void)server.close();
    }
}

// A command that never reaches dispatch keeps no byte of a LOGIN's password
// in cmd once the session ends (RULES 3.17): the connection ended inside a
// LOGIN (no CRLF yet), and a LOGIN line past max_command (refused by
// read_command with BYE TOOBIG). The session's whole run over a loopback
// connection: the client sends the bytes and ends its writing half first,
// so the session reads them all before it sees the end (both sizes fit the
// loopback's socket buffers)
TEST(ImapSecretLogin, ACommandNeverDispatchedIsZeroedWhenTheSessionEnds) {
    namespace d = imap::detail;
    struct Case {
        const char* what;
        std::string bytes;
    };
    const std::vector<Case> cases = {
        {"the connection ended inside a LOGIN", "a LOGIN alice hunter2"},
        {"a LOGIN line past max_command", "a LOGIN alice hunter2 " + std::string(70000, 'x') + "\r\n"},
    };
    for (const auto& c : cases) {
        imap::memory_backend mail;
        tracked_ptr cfg = make_tracked<d::ServerSettings>(imap::backend(mail));
        cfg->greeting = string("test");
        cfg->on_error = [](const string&) {};
        cfg->check_password = [](const string&, string_view) { return false; };
        cfg->max_command = 65536;
        cfg->max_literal = 65536;
        tracked_ptr impl = make_tracked<d::ServerImpl>();
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto client = net::tcp::connect(l.local_endpoint().to_string()).value();
        auto server = l.accept().value();
        client.set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
        ASSERT_TRUE(client.write(string(c.bytes))) << c.what;
        ASSERT_TRUE(client.close_write()) << c.what;
        tracked_ptr s = make_tracked<d::Session>(impl, cfg, server, false);
        d::Session::run(s).wait();
        EXPECT_TRUE(s->ended) << c.what;
        ASSERT_GE(s->cmd.size(), std::string_view("a LOGIN alice hunter2").size()) << c.what << ": the command was not read";
        EXPECT_EQ(s->cmd.find("hunter2"), std::string::npos) << c.what << ": the password stayed in the command's bytes";
        EXPECT_EQ(std::string_view(s->cmd), std::string(s->cmd.size(), '\0')) << c.what;
        // the read block too (D2): the end of the session zeroes it whole
        const std::string_view block = s->in.block();
        EXPECT_EQ(block, std::string(block.size(), '\0')) << c.what << ": the read block kept bytes past the session";
        (void)client.close();
        (void)server.close();
        (void)l.close();
    }
}

// The read block a credential came through, while the session lives (the
// module review's D2): once the command or the answer that carried the
// password is taken and answered, the block holds none of its bytes, and
// the command behind it, read in the same read, is still there to be
// read. LOGIN accepted and refused, AUTHENTICATE PLAIN's answer after the
// continuation. The old code left the line in the block until a later read
// wrote over it, and freed the block unzeroed with the session
TEST(ImapSecretLogin, TheReadBlockKeepsNoCredentialOnceAnswered) {
    namespace d = imap::detail;
    const std::string plain = b64(std::string("\0alice\0", 7) + "hunter2");
    struct Case {
        const char* what;
        std::string bytes;
        std::string secret;
        const char* answer;
        bool refused = false;   // refused by the reader (a synchronizing literal past its cap): never dispatched
    };
    // The last two (the review's R2): a line ending in a synchronizing
    // literal past the cap is refused before dispatch, "Literal too big";
    // the line, password and all, was read into the block and into cmd
    const std::vector<Case> cases = {
        {"LOGIN accepted", "a LOGIN alice hunter2\r\nb NOOP\r\n", "hunter2", "a OK"},
        {"LOGIN refused", "a LOGIN alice hunter3\r\nb NOOP\r\n", "hunter3", "a NO"},
        {"AUTHENTICATE PLAIN's answer", "a AUTHENTICATE PLAIN\r\n" + plain + "\r\nb NOOP\r\n", plain, "a OK"},
        {"LOGIN with a literal past the cap", "a LOGIN alice hunter2 {99999999}\r\nb NOOP\r\n", "hunter2", "a BAD [TOOBIG]", true},
        {"AUTHENTICATE's initial response with a literal past the cap", "a AUTHENTICATE PLAIN " + plain + " {99999999}\r\nb NOOP\r\n", plain, "a BAD [TOOBIG]", true},
    };
    for (const auto& c : cases) {
        imap::memory_backend mail;
        tracked_ptr cfg = make_tracked<d::ServerSettings>(imap::backend(mail));
        cfg->greeting = string("test");
        cfg->on_error = [](const string&) {};
        cfg->check_password = [](const string& u, string_view p) { return u == "alice" && p == "hunter2"; };
        cfg->max_command = 65536;   // a server's settings (made by hand here: no limits of their own)
        cfg->max_literal = 65536;
        tracked_ptr impl = make_tracked<d::ServerImpl>();
        // a loopback connection: the bytes wait in its buffers for the
        // session's reads (an in-memory pair's write waits for its reader)
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto client = net::tcp::connect(l.local_endpoint().to_string()).value();
        auto server = l.accept().value();
        server.set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
        ASSERT_TRUE(client.write(string(c.bytes))) << c.what;
        tracked_ptr s = make_tracked<d::Session>(impl, cfg, server, false);
        auto got = s->read_command().wait();
        ASSERT_TRUE(got) << c.what << ": " << std::string(got.error().message().as_string_view());
        ASSERT_TRUE(*got) << c.what << ": the end of the stream before the command";
        if (c.refused) {
            // the reader answered and dropped the command: its answer went
            // out (flush), cmd is empty, nothing is dispatched
            EXPECT_TRUE(s->cmd.empty()) << c.what;
            client.set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net, not a measure
            std::byte answer[256];
            auto n = client.read(answer);
            ASSERT_TRUE(n) << c.what;
            const std::string said(reinterpret_cast<const char*>(answer), *n);
            EXPECT_NE(said.find(c.answer), std::string::npos) << c.what << ": " << said;
        } else {
            s->dispatch().wait();
            EXPECT_NE(s->out.find(c.answer), std::string::npos) << c.what << ": " << s->out;
        }
        const std::string_view block = s->in.block();
        EXPECT_EQ(block.find(c.secret), std::string_view::npos) << c.what << ": the credential stayed in the read block";
        EXPECT_EQ(block.find(c.secret.substr(0, 6)), std::string_view::npos) << c.what << ": a piece of it stayed";
        const std::string_view room(s->cmd.data(), s->cmd.capacity());   // the bytes cmd holds past its size too
        EXPECT_EQ(room.find(c.secret.substr(0, 6)), std::string_view::npos) << c.what << ": the credential stayed in cmd's room";
        // the next command kept as it came
        auto next = s->read_command().wait();
        ASSERT_TRUE(next && *next) << c.what;
        EXPECT_EQ(s->cmd.substr(0, 6), "b NOOP") << c.what;
        EXPECT_EQ(s->in.block().find(c.secret.substr(0, 6)), std::string_view::npos) << c.what << ": the credential in the block after the next command";
        const std::string_view next_room(s->cmd.data(), s->cmd.capacity());
        EXPECT_EQ(next_room.find(c.secret.substr(0, 6)), std::string_view::npos) << c.what << ": the credential in cmd's room after the next command";
        s->in.discard();   // as a STARTTLS does: the whole block zeroed
        EXPECT_EQ(s->in.block(), std::string(s->in.block().size(), '\0')) << c.what;
        (void)client.close();
        (void)server.close();
        (void)l.close();
    }
}

namespace {
    managed_scan::bytes_t bytes_of(std::string_view s) {
        return managed_scan::bytes_t(s.begin(), s.end());
    }

    // base64 written into plain memory (encode_to)
    std::string plain_b64(std::string_view s) {
        std::string text(encoding::base64::standard.encoded_size(s.size()), '\0');
        const size_t n = encoding::base64::standard.encode_to(span<char>(text.data(), text.size()), span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        text.resize(n);
        return text;
    }

    // SCRAM's client-first of the scans, and a client-final with a proof of
    // the test's own (wrong: the server refuses it) for the server-first
    // that came back: its base64 line, written from plain memory, and the
    // patterns of the scans (the proof as the decoded text holds it, the
    // line)
    const std::string ScramClientFirst = "n,,n=alice,r=Ab3dE5fG7hJ9kL1mN3pQ";

    std::string plain_unb64(std::string_view s) {
        auto d = encoding::base64::standard.decode(sgcl::string(s));
        return d ? std::string(reinterpret_cast<const char*>(d->data()), d->size()) : std::string();
    }

    struct WrongFinal {
        std::string line;
        std::vector<managed_scan::bytes_t> patterns;
    };

    WrongFinal wrong_final(const std::string& server_first) {
        const size_t r = server_first.find("r=");
        const size_t e = server_first.find(',', r);
        std::string proof(32, '\0');
        for (size_t i = 0; i < proof.size(); ++i) {
            proof[i] = char(0xA5 ^ (i * 53 + 17));
        }
        const std::string proof_text = ",p=" + plain_b64(proof);
        const std::string text = "c=biws," + server_first.substr(r, e - r) + proof_text;
        WrongFinal w;
        w.line = plain_b64(text);
        w.patterns = {bytes_of(proof_text), bytes_of(w.line)};
        return w;
    }

    void with_scram(imap::server& srv) {
        srv.scram_credentials = [](const string&, net::sasl::scram_hash h) -> optional<net::sasl::scram_credentials> {
            return net::sasl::scram_credentials::derive("Rz5Kq8Wm2Tn6Xp9Lb3Vd7Hc1Jf4Gs0Ya", h, vector<byte>(16, byte(7)), 4096);
        };
    }
}

// SCRAM's client-final (D8): the session decodes it into storage it zeroes
// (the old code into a managed string, srv.final's argument) and zeroes the
// line in its read block once answered, so that neither lies in managed
// memory while the session waits. The proof is the test's own: refused
TEST(ImapSecretLogin, AnAnsweredScramFinalLeavesNoBytesInManagedMemory) {
    imap::memory_backend mail;
    Server s(imap::backend(mail), false, with_scram);
    Raw c(s.port);
    c.line();
    c.send("a AUTHENTICATE SCRAM-SHA-256 " + plain_b64(ScramClientFirst) + "\r\n");
    const std::string sf = c.line();
    ASSERT_EQ(sf.substr(0, 2), "+ ") << sf;
    WrongFinal w = wrong_final(plain_unb64(sf.substr(2)));
    ASSERT_EQ(managed_scan::patterns_found(w.patterns), 0u) << "the client-final in managed memory before it was sent";
    c.send(w.line + "\r\n");
    EXPECT_EQ(c.line().substr(0, 4), "a NO");
    EXPECT_EQ(managed_scan::patterns_found(w.patterns), 0u) << "the client-final's bytes in managed memory after the answer";
    c.send("b LOGOUT\r\n");
}
