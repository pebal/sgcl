//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The password of net::pop3's server in the read form (DESIGN 772, RULES
// 3.17): check_password takes it as the client sent it, a string_view,
// through PASS (':', a space and bytes outside ASCII in it, and empty) and
// AUTH PLAIN in both forms; without the hook the store answers the same
// view.
#include <tests/net/pop3/helpers.h>
#include <sgcl/encoding/base64.h>
#include <src/net/pop3/detail/wire.h>
#include <src/net/pop3/detail/session.h>
#include <src/net/pop3/server_state.h>
#include <tests/managed_scan.h>

#include <mutex>
#include <string>
#include <vector>

using namespace pop3_test;

namespace {
    // What the hook saw: plain data in static storage (the setup of the
    // test's Server is a function without captures), cleared by each test
    struct Seen {
        std::mutex m;
        std::vector<std::string> passwords;
    };
    Seen seen;

    std::vector<std::string> seen_passwords() {
        std::lock_guard g(seen.m);
        return seen.passwords;
    }

    void recording(pop3::server& srv) {
        srv.check_password = [](const sgcl::string& user, sgcl::string_view password) {
            std::lock_guard g(seen.m);
            seen.passwords.push_back(std::string(user.as_string_view()) + "/" + std::string(password));
            return !password.empty();
        };
    }

    std::string b64(std::string_view s) {
        return std::string(encoding::base64::standard.encode(sgcl::string(s)).as_string_view());
    }

    const std::string odd_password("pa:ss w\xC3\xB6rd", 11);
}

TEST(Pop3SecretLogin, TheHookSeesThePasswordAsSent) {
    {
        std::lock_guard g(seen.m);
        seen.passwords.clear();
    }
    Server s(recording);
    {
        Talk t(s.address());
        t.line();
        t.ask("USER alice");
        EXPECT_EQ(t.ask("PASS " + odd_password).substr(0, 3), "+OK");
        t.ask("QUIT");
    }
    {
        Talk t(s.address());
        t.line();
        t.ask("USER alice");
        EXPECT_EQ(t.ask("PASS"), "-ERR [AUTH] Authentication failed");   // an empty password reaches the hook empty; this hook refuses it
    }
    {
        Talk t(s.address());
        t.line();
        // AUTH PLAIN with the initial response
        EXPECT_EQ(t.ask("AUTH PLAIN " + b64(std::string("\0alice\0", 7) + odd_password)).substr(0, 3), "+OK");
        t.ask("QUIT");
    }
    {
        Talk t(s.address());
        t.line();
        // AUTH PLAIN with the response after the continuation
        EXPECT_EQ(t.ask("AUTH PLAIN"), "+ ");
        EXPECT_EQ(t.ask(b64(std::string("alice\0alice\0", 12) + "a:b")).substr(0, 3), "+OK");
        t.ask("QUIT");
    }
    std::vector<std::string> want = {"alice/" + odd_password, "alice/", "alice/" + odd_password, "alice/a:b"};
    EXPECT_EQ(seen_passwords(), want);
}

TEST(Pop3SecretLogin, TheStoreAnswersThroughTheSameView) {
    Server s;
    s.mail.add_user("odd", odd_password);
    {
        Talk t(s.address());
        t.line();
        t.ask("USER odd");
        EXPECT_EQ(t.ask("PASS " + odd_password).substr(0, 3), "+OK");
        t.ask("QUIT");
    }
    {
        Talk t(s.address());
        t.line();
        EXPECT_EQ(t.ask("AUTH PLAIN " + b64(std::string("\0odd\0", 5) + odd_password)).substr(0, 3), "+OK");
        t.ask("QUIT");
    }
    {
        Talk t(s.address());
        t.line();
        t.ask("USER odd");
        EXPECT_EQ(t.ask("PASS pa:ss word"), "-ERR [AUTH] Authentication failed");
        t.ask("USER alice");
        EXPECT_EQ(t.ask("PASS secret").substr(0, 3), "+OK");   // the standard user, as before
    }
}

// The line after a command that carried a password (RULES 3.17): no byte
// of it stays once the line is answered, as the connection's loop answers
// it (pop3_answer) — accepted, and refused before the check: PASS before
// USER, PASS and AUTH PLAIN before STLS, PASS and AUTH PLAIN in the
// TRANSACTION state, an AUTH PLAIN answer not base64. White-box: the
// session fed its lines by hand
TEST(Pop3SecretLogin, TheLineIsZeroedOnEveryAnswer) {
    namespace pd = net::pop3::detail;
    struct Case {
        const char* what;
        std::vector<std::string> before;   // lines answered first
        std::string line;
        std::string secret;
        bool tls_offered;                  // STLS offered, not done
        const char* answer;
    };
    const std::string plain = b64(std::string("\0alice\0", 7) + "hunter2");
    const std::vector<Case> cases = {
        {"accepted", {"USER alice"}, "PASS hunter2", "hunter2", false, "+OK Maildrop"},
        {"refused by the store", {"USER alice"}, "PASS hunter3", "hunter3", false, "-ERR [AUTH] Authentication failed"},
        {"PASS before USER", {}, "PASS hunter2", "hunter2", false, "-ERR USER first"},
        {"PASS before STLS", {"USER alice"}, "PASS hunter2", "hunter2", true, "-ERR [AUTH] Credentials only over TLS"},
        {"AUTH PLAIN before STLS", {}, "AUTH PLAIN " + plain, plain, true, "-ERR [AUTH] Credentials only over TLS"},
        {"AUTH PLAIN accepted", {}, "AUTH PLAIN " + plain, plain, false, "+OK Maildrop"},
        {"PASS once logged in", {"USER alice", "PASS hunter2"}, "PASS hunter2", "hunter2", false, "-ERR Not in this state"},
        {"AUTH once logged in", {"USER alice", "PASS hunter2"}, "AUTH PLAIN " + plain, plain, false, "-ERR Not in this state"},
        {"an answer not base64", {"AUTH PLAIN"}, "hunter2!", "hunter2", false, "-ERR Invalid base64"},
    };
    for (const auto& c : cases) {
        net::imap::memory_backend mail;
        mail.add_user("alice", "hunter2");
        tracked_ptr cfg = make_tracked<pd::Pop3ServerSettings>(net::imap::backend(mail));
        cfg->greeting = "ready";
        cfg->hostname = "test.example";
        cfg->on_error = [](const string&) {};
        if (c.tls_offered) {
            cfg->tls = net::tls::config();
        }
        tracked_ptr server = make_tracked<pd::Pop3ServerImpl>();
        tracked_ptr s = make_tracked<pd::Pop3Session>(cfg, server, false);
        for (const auto& l : c.before) {
            std::string first = l;
            (void)pd::pop3_answer(*s, first);
        }
        s->out.clear();
        std::string line = c.line;
        (void)pd::pop3_answer(*s, line);
        EXPECT_EQ(s->out.rfind(c.answer, 0), 0u) << c.what << ": " << s->out;
        EXPECT_EQ(line.find(c.secret), std::string::npos) << c.what << ": the password stayed in the line";
        EXPECT_EQ(line, std::string(c.line.size(), '\0')) << c.what;
        EXPECT_FALSE(s->wipe_line) << c.what;
        s->release();
    }
}

namespace {
    // A password of 32 characters found nowhere else in the process, for
    // the scans; the hook compares the view with it and keeps nothing
    constexpr std::string_view WirePassword = "Wq7zv9Kd2Lp5Rt8Ym3Hc6Nb1Jx4Fg0Su";

    void comparing(pop3::server& srv) {
        srv.check_password = [](const sgcl::string&, sgcl::string_view password) { return password == WirePassword; };
    }

    // The line written from plain memory: no managed copy of it on the
    // client's side (Talk::send makes one)
    void send_plain(Talk& t, const std::string& line) {
        const std::string text = line + "\r\n";
        ASSERT_TRUE(t.c.write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size())));
    }

    managed_scan::bytes_t bytes_of(std::string_view s) {
        return managed_scan::bytes_t(s.begin(), s.end());
    }

    // base64 written into plain memory (encode_to): no managed copy of a
    // password, which the scan would find
    std::string plain_b64(std::string_view s) {
        std::string text(encoding::base64::standard.encoded_size(s.size()), '\0');
        const size_t n = encoding::base64::standard.encode_to(span<char>(text.data(), text.size()), span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        text.resize(n);
        return text;
    }
}

namespace {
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

    void comparing_with_scram(pop3::server& srv) {
        comparing(srv);
        srv.scram_credentials = [](const sgcl::string&, net::sasl::scram_hash h) -> optional<net::sasl::scram_credentials> {
            return net::sasl::scram_credentials::derive(WirePassword, h, vector<byte>(16, byte(7)), 4096);
        };
    }
}

// A PASS or AUTH PLAIN line answered leaves none of its bytes in the
// session's buffers (RULES 3.17): the 16 KB read block, managed, holds the
// bytes of the last reads until it is read into again, so the scan of the
// managed heap, made while the session lives and waits for its next
// command, finds them there unless the answer zeroed them. Accepted,
// refused by the hook, refused before USER, refused once logged in
TEST(Pop3SecretLogin, AnAnsweredPasswordLeavesNoBytesInManagedMemory) {
    const std::string plain = plain_b64(std::string("\0alice\0", 7) + std::string(WirePassword));
    const std::vector<managed_scan::bytes_t> patterns = {bytes_of(WirePassword), bytes_of(plain)};
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the sessions";
    Server s(comparing);
    struct Case {
        const char* what;
        std::vector<std::string> before;
        std::string line;
        const char* answer;
    };
    const std::vector<Case> cases = {
        {"PASS accepted", {"USER alice"}, "PASS " + std::string(WirePassword), "+OK"},
        {"PASS refused", {"USER alice"}, "PASS " + std::string(WirePassword.substr(1)) + "x", "-ERR"},
        {"PASS before USER", {}, "PASS " + std::string(WirePassword), "-ERR"},
        {"AUTH PLAIN accepted", {}, "AUTH PLAIN " + plain, "+OK"},
        {"PASS once logged in", {"USER alice", "PASS " + std::string(WirePassword)}, "PASS " + std::string(WirePassword), "-ERR"},
    };
    for (const auto& c : cases) {
        Talk t(s.address());
        t.line();
        for (const auto& l : c.before) {
            send_plain(t, l);
            t.line();
        }
        send_plain(t, c.line);
        EXPECT_EQ(t.line().rfind(c.answer, 0), 0u) << c.what;
        // the session lives, its block and buffer as the answer left them
        EXPECT_EQ(managed_scan::patterns_found(patterns), 0u) << c.what << ": the password's bytes in managed memory after the answer";
        send_plain(t, "QUIT");
        t.line();
    }
}

// The wire the line came through (white-box): its buffer and its read
// block hold none of a credential line's bytes once the line is answered,
// and the bytes after it (a command pipelined behind it) are kept as they
// came
TEST(Pop3SecretLogin, TheWireIsZeroedOnEveryAnswer) {
    namespace pd = net::pop3::detail;
    const std::string plain = b64(std::string("\0alice\0", 7) + "hunter2");
    struct Case {
        const char* what;
        std::string line;
        std::string secret;
    };
    const std::vector<Case> cases = {
        {"PASS before USER", "PASS hunter2", "hunter2"},
        {"AUTH PLAIN", "AUTH PLAIN " + plain, plain},
    };
    for (const auto& c : cases) {
        net::imap::memory_backend mail;
        mail.add_user("alice", "hunter2");
        tracked_ptr cfg = make_tracked<pd::Pop3ServerSettings>(net::imap::backend(mail));
        cfg->greeting = "ready";
        cfg->hostname = "test.example";
        cfg->on_error = [](const string&) {};
        tracked_ptr server = make_tracked<pd::Pop3ServerImpl>();
        tracked_ptr s = make_tracked<pd::Pop3Session>(cfg, server, false);
        tracked_ptr w = make_tracked<pd::Pop3Wire>(net::connection());
        const std::string came = c.line + "\r\nNOO";   // a command behind it, not whole yet
        // as a read puts them: into the block, then appended to the buffer
        std::copy(came.begin(), came.end(), reinterpret_cast<char*>(w->block->data()));
        w->took(came.size());
        std::string line;
        bool too_long = false;
        ASSERT_TRUE(w->take_line(line, 4096, too_long)) << c.what;
        (void)pd::pop3_answer(*s, line, &*w);
        const std::string_view held(w->buf);
        EXPECT_EQ(held.find(c.secret), std::string_view::npos) << c.what << ": the password stayed in the wire's buffer";
        EXPECT_EQ(held.substr(w->at), "NOO") << c.what << ": what came after the line";
        const std::string_view block(reinterpret_cast<const char*>(w->block->data()), w->block->size());
        EXPECT_EQ(block.find(c.secret), std::string_view::npos) << c.what << ": the password stayed in the read block";
        EXPECT_EQ(line.find(c.secret), std::string::npos) << c.what;
        s->release();
    }
}

// SCRAM's client-final (D8): the server decodes it into storage it zeroes
// and zeroes the line once answered (the old code decoded it into a
// managed string and left the line in its buffers). The proof is the
// test's own: refused
TEST(Pop3SecretLogin, AnAnsweredScramFinalLeavesNoBytesInManagedMemory) {
    Server s(comparing_with_scram);
    Talk t(s.address());
    t.line();
    send_plain(t, "AUTH SCRAM-SHA-256 " + plain_b64(ScramClientFirst));
    const std::string sf = t.line();
    ASSERT_EQ(sf.substr(0, 2), "+ ") << sf;
    WrongFinal w = wrong_final(plain_unb64(sf.substr(2)));
    ASSERT_EQ(managed_scan::patterns_found(w.patterns), 0u) << "the client-final in managed memory before it was sent";
    send_plain(t, w.line);
    EXPECT_EQ(t.line().rfind("-ERR", 0), 0u);
    EXPECT_EQ(managed_scan::patterns_found(w.patterns), 0u) << "the client-final's bytes in managed memory after the answer";
    send_plain(t, "QUIT");
    t.line();
}
