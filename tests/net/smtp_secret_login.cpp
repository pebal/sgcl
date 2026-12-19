//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The password of net::smtp's server in the read form (DESIGN 772, RULES
// 3.17): the auth hook takes it as the client sent it, a string_view,
// through AUTH PLAIN (the initial response and the one after the
// continuation) and AUTH LOGIN, with ':' and bytes outside ASCII in it and
// empty; the machine's bytes of the answer are zeroed once the hook
// answered (the machine fed directly).
#include <tests/net/smtp_common.h>
#include <src/net/smtp/detail/machine.h>
#include <tests/managed_scan.h>
#include <sgcl/encoding/base64.h>

#include <mutex>
#include <string>
#include <vector>

using namespace smtp_test;
using namespace std::chrono_literals;

namespace {
    struct Talk {
        net::connection c;

        explicit Talk(const sgcl::string& address) {
            auto conn = net::tcp::connect(address);
            EXPECT_TRUE(conn);
            c = *conn;
            c.set_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
        }

        std::string reply() {
            std::string out;
            for (;;) {
                auto line = c.read_line();
                if (!line || !*line) {
                    return out.empty() ? "EOF" : out + "\nEOF";
                }
                std::string l = str(**line);
                if (!l.empty() && l.back() == '\r') {
                    l.pop_back();
                }
                if (!out.empty()) {
                    out += "\n";
                }
                out += l;
                if (l.size() < 4 || l[3] != '-') {
                    return out;
                }
            }
        }

        std::string say(const std::string& line) {
            EXPECT_TRUE(c.write(sgcl::string(line + "\r\n")));
            return reply();
        }

        std::string code(const std::string& line) {
            return say(line).substr(0, 3);
        }
    };

    struct Seen {
        std::mutex m;
        std::vector<std::string> passwords;
    };

    std::string b64(std::string_view s) {
        return str(encoding::base64::standard.encode(sgcl::string(s)));
    }

    const std::string odd_password("pa:ss\xC3\xB6rd", 9);
}

TEST(SmtpSecretLogin, TheHookSeesThePasswordAsSent) {
    tracked_ptr seen = make_tracked<Seen>();   // the hook's state: a managed object the server's copies hold
    Running r;
    r.srv.auth = [seen](const sgcl::string& user, sgcl::string_view password) {
        std::lock_guard g(seen->m);
        seen->passwords.push_back(str(user) + "/" + std::string(password));
        return !password.empty();
    };
    r.srv.allow_insecure_auth = true;
    r.start();
    {
        Talk t(r.address());
        t.reply();
        t.say("EHLO c.test");
        EXPECT_EQ(t.code("AUTH PLAIN " + b64(std::string("\0alice\0", 7) + odd_password)), "235");
    }
    {
        Talk t(r.address());
        t.reply();
        t.say("EHLO c.test");
        EXPECT_EQ(t.say("AUTH PLAIN"), "334 ");
        EXPECT_EQ(t.code(b64(std::string("alice\0alice\0", 12) + "a:b")), "235");
    }
    {
        Talk t(r.address());
        t.reply();
        t.say("EHLO c.test");
        EXPECT_EQ(t.say("AUTH LOGIN"), "334 VXNlcm5hbWU6");
        EXPECT_EQ(t.say(b64("alice")), "334 UGFzc3dvcmQ6");
        EXPECT_EQ(t.code(b64(odd_password)), "235");
    }
    {
        Talk t(r.address());
        t.reply();
        t.say("EHLO c.test");
        EXPECT_EQ(t.say("AUTH LOGIN " + b64("alice")), "334 UGFzc3dvcmQ6");
        EXPECT_EQ(t.code("="), "535");   // "=": an empty password, which reaches the hook empty; this hook refuses it
    }
    {
        Talk t(r.address());
        t.reply();
        t.say("EHLO c.test");
        EXPECT_EQ(t.code("AUTH PLAIN " + b64(std::string("\0alice\0", 7))), "535");   // empty through PLAIN too
    }
    r.stop();
    std::lock_guard g(seen->m);
    std::vector<std::string> want = {"alice/" + odd_password, "alice/a:b", "alice/" + odd_password, "alice/", "alice/"};
    EXPECT_EQ(seen->passwords, want);
}

// The machine alone: the answer's base64 is zeroed in the input once taken
// and the hook sees the password; the next command still parses
TEST(SmtpSecretLogin, TheMachineZeroesTheAnswersBytes) {
    namespace sd = net::smtp::detail;
    sd::ServerMachine m;
    m.cfg.hostname = sgcl::string("mx.test");
    m.cfg.auth_offered = true;
    m.cfg.allow_insecure_auth = true;
    std::vector<std::string> seen;
    m.cfg.auth = [&seen](const sgcl::string& u, sgcl::string_view p) {
        seen.push_back(str(u) + "/" + std::string(p));
        return true;
    };
    const std::string answer = b64(std::string("\0alice\0", 7) + odd_password);
    std::string in = "EHLO c.test\r\nAUTH PLAIN\r\n" + answer + "\r\nNOOP\r\n";
    m.feed(std::string_view(in));
    auto step = m.step();
    EXPECT_EQ(step, sd::MachineStep::more);
    const std::string out(m.out.data(), m.out.size());
    EXPECT_NE(out.find("334 "), std::string::npos) << out;
    EXPECT_NE(out.find("235 2.7.0"), std::string::npos) << out;
    EXPECT_NE(out.find("250 2.0.0 OK"), std::string::npos) << out;   // the NOOP after the answer
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], "alice/" + odd_password);
}

// An initial response on the AUTH line itself (RFC 4954 §4) carries the
// credentials as an answer does: the line's bytes are zeroed in the input
// once taken, for PLAIN (the password), LOGIN (the user) and SCRAM (the
// client-first). The NOOP after it has no line end yet, so the input keeps
// what it holds and the zeroed bytes are read where the line stood. The
// step's own copy of such a line is a wiping buffer local to the step,
// which a test cannot reach: what it checks is the input.
TEST(SmtpSecretLogin, TheMachineZeroesTheAuthLinesInitialResponse) {
    namespace sd = net::smtp::detail;
    struct Case {
        const char* mech;
        std::string response;
        const char* reply;
    };
    const std::vector<Case> cases = {
        {"PLAIN", b64(std::string("\0alice\0", 7) + odd_password), "235 2.7.0"},
        {"LOGIN", b64("alice"), "334 UGFzc3dvcmQ6"},
        {"SCRAM-SHA-256", b64("n,,n=alice,r=fyko+d2lbbFgONRv9qkxdawL"), "334 "},
    };
    for (const auto& c : cases) {
        sd::ServerMachine m;
        m.cfg.hostname = sgcl::string("mx.test");
        m.cfg.auth_offered = true;
        m.cfg.allow_insecure_auth = true;
        std::vector<std::string> seen;
        m.cfg.auth = [&seen](const sgcl::string& u, sgcl::string_view p) {
            seen.push_back(str(u) + "/" + std::string(p));
            return true;
        };
        m.cfg.scram_credentials = [](const sgcl::string&, net::sasl::scram_hash h) -> optional<net::sasl::scram_credentials> {
            return net::sasl::scram_credentials::derive("p@ss:word", h, vector<byte>(16, byte(9)), 4096);
        };
        const std::string ehlo = "EHLO c.test\r\n";
        const std::string auth = std::string("AUTH ") + c.mech + " " + c.response;
        m.feed(std::string_view(ehlo + auth + "\r\nNOOP"));
        EXPECT_EQ(m.step(), sd::MachineStep::more) << c.mech;
        const std::string out(m.out.data(), m.out.size());
        EXPECT_NE(out.find(c.reply), std::string::npos) << c.mech << ": " << out;
        const std::string held(m.held_bytes());
        EXPECT_EQ(held.find(c.response), std::string::npos) << c.mech << ": the initial response stayed in the input";
        EXPECT_EQ(held, ehlo + std::string(auth.size(), '\0') + "\r\nNOOP") << c.mech;
        if (std::string_view(c.mech) == "PLAIN") {
            ASSERT_EQ(seen.size(), 1u);
            EXPECT_EQ(seen[0], "alice/" + odd_password);
        }
    }
}

// A line past max_line_bytes that carries credentials is skipped as every
// such line is, and its bytes are zeroed in the input as they are skipped:
// an AUTH answer (the line whole in the input, and the line arriving in two
// parts, its start past the limit before its end came) and an AUTH line
// with an initial response. The NOOP after it has no line end yet, so the
// input keeps what it holds
TEST(SmtpSecretLogin, TheMachineZeroesALineTooLongThatCarriesCredentials) {
    namespace sd = net::smtp::detail;
    const std::string long_password(200, 'p');
    const std::string answer = b64(std::string("\0alice\0", 7) + long_password);   // 276 bytes, past the limit of 64
    struct Case {
        const char* what;
        std::string head;      // fed first
        std::string rest;      // fed after the first step
        const char* reply;
    };
    const std::vector<Case> cases = {
        {"an answer", "EHLO c.test\r\nAUTH PLAIN\r\n" + answer + "\r\nNOOP", "", "500 5.5.2"},
        {"an answer in two parts", "EHLO c.test\r\nAUTH PLAIN\r\n" + answer.substr(0, 100), answer.substr(100) + "\r\nNOOP", "500 5.5.2"},
        {"an initial response", "EHLO c.test\r\nAUTH PLAIN " + answer + "\r\nNOOP", "", "500 5.5.2"},
    };
    for (const auto& c : cases) {
        sd::ServerMachine m;
        m.cfg.hostname = sgcl::string("mx.test");
        m.cfg.auth_offered = true;
        m.cfg.allow_insecure_auth = true;
        m.cfg.max_line_bytes = 64;
        int asked = 0;
        m.cfg.auth = [&asked](const sgcl::string&, sgcl::string_view) {
            ++asked;
            return true;
        };
        m.feed(std::string_view(c.head));
        EXPECT_EQ(m.step(), sd::MachineStep::more) << c.what;
        if (!c.rest.empty()) {
            m.feed(std::string_view(c.rest));
            EXPECT_EQ(m.step(), sd::MachineStep::more) << c.what;
        }
        const std::string out(m.out.data(), m.out.size());
        EXPECT_NE(out.find(c.reply), std::string::npos) << c.what << ": " << out;
        EXPECT_EQ(asked, 0) << c.what;
        const std::string held(m.held_bytes());
        EXPECT_EQ(held.find(answer.substr(answer.size() - 40)), std::string::npos) << c.what << ": the answer stayed in the input";
        EXPECT_EQ(held.find("cHBwcHBw"), std::string::npos) << c.what << ": a piece of the answer stayed in the input";
        EXPECT_EQ(held.substr(held.size() - 4), "NOOP") << c.what;
    }
}

namespace {
    // A password of 32 characters found nowhere else in the process, for
    // the scans; the hook compares the view with it and keeps nothing
    constexpr std::string_view WirePassword = "Gv5Qs8Zr1Wm4Tk7Bp0Xd3Jn6Lc9Hf2Ye";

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

    // A client of raw lines written from plain memory (Talk::say makes a
    // managed string of each)
    struct PlainTalk {
        net::connection c;
        std::string buf;

        explicit PlainTalk(const sgcl::string& address) {
            auto conn = net::tcp::connect(address);
            EXPECT_TRUE(conn);
            c = *conn;
            c.set_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
        }

        // The last line of a reply, its code first; "EOF" at the end
        std::string reply() {
            for (;;) {
                size_t nl = buf.find("\r\n");
                if (nl != std::string::npos) {
                    std::string l = buf.substr(0, nl);
                    buf.erase(0, nl + 2);
                    if (l.size() < 4 || l[3] != '-') {
                        return l;
                    }
                    continue;
                }
                char tmp[4096];
                auto r = c.read(span<byte>(reinterpret_cast<byte*>(tmp), sizeof tmp));
                if (!r || *r == 0) {
                    return "EOF";
                }
                buf.append(tmp, *r);
            }
        }

        std::string say(const std::string& line) {
            const std::string text = line + "\r\n";
            EXPECT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size())));
            return reply();
        }
    };
}

// An AUTH line or answer leaves none of its bytes in the session's managed
// memory once answered (RULES 3.17): the 16 KB read block the session
// reads into keeps the bytes of the last reads until it is read into
// again, so the scan of the managed heap, made while the session lives and
// waits for its next command, finds them there unless the answer zeroed
// them. PLAIN with an initial response, accepted and refused; PLAIN after
// the continuation; LOGIN's password
TEST(SmtpSecretLogin, AnAnsweredAuthLeavesNoBytesInManagedMemory) {
    const std::string plain = plain_b64(std::string("\0alice\0", 7) + std::string(WirePassword));
    const std::string wrong = plain_b64(std::string("\0alice\0", 7) + std::string(WirePassword.substr(1)) + "x");
    const std::string login = plain_b64(WirePassword);
    const std::vector<managed_scan::bytes_t> patterns = {bytes_of(WirePassword), bytes_of(plain), bytes_of(wrong), bytes_of(login)};
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the sessions";
    Running r;
    r.srv.auth = [](const sgcl::string&, sgcl::string_view password) { return password == WirePassword; };
    r.srv.allow_insecure_auth = true;
    r.start();
    struct Case {
        const char* what;
        std::vector<std::string> before;
        std::string line;
        const char* code;
    };
    const std::vector<Case> cases = {
        {"PLAIN accepted", {}, "AUTH PLAIN " + plain, "235"},
        {"PLAIN refused", {}, "AUTH PLAIN " + wrong, "535"},
        {"PLAIN after the continuation", {"AUTH PLAIN"}, plain, "235"},
        {"LOGIN's password", {"AUTH LOGIN", b64("alice")}, login, "235"},
    };
    for (const auto& c : cases) {
        PlainTalk t(r.address());
        t.reply();
        t.say("EHLO c.test");
        for (const auto& l : c.before) {
            t.say(l);
        }
        EXPECT_EQ(t.say(c.line).substr(0, 3), c.code) << c.what;
        // the session lives, its block and input as the answer left them
        EXPECT_EQ(managed_scan::patterns_found(patterns), 0u) << c.what << ": the credentials' bytes in managed memory after the answer";
        t.say("QUIT");
    }
    r.stop();
}

// SCRAM's client-final (D8): the server decodes it into storage it zeroes,
// and zeroes the line in its read block once answered, so that neither the
// base64 nor the decoded proof lies in managed memory while the session
// waits for its next command. The old code decoded it into a managed
// string. The proof is the test's own: refused (535)
TEST(SmtpSecretLogin, AnAnsweredScramFinalLeavesNoBytesInManagedMemory) {
    Running r;
    r.srv.allow_insecure_auth = true;
    r.srv.scram_credentials = [](const sgcl::string&, net::sasl::scram_hash h) -> optional<net::sasl::scram_credentials> {
        return net::sasl::scram_credentials::derive(WirePassword, h, vector<byte>(16, byte(7)), 4096);
    };
    r.start();
    PlainTalk t(r.address());
    t.reply();
    t.say("EHLO c.test");
    const std::string sf = t.say("AUTH SCRAM-SHA-256 " + plain_b64(ScramClientFirst));
    ASSERT_EQ(sf.substr(0, 4), "334 ") << sf;
    WrongFinal w = wrong_final(plain_unb64(sf.substr(4)));
    ASSERT_EQ(managed_scan::patterns_found(w.patterns), 0u) << "the client-final in managed memory before it was sent";
    EXPECT_EQ(t.say(w.line).substr(0, 3), "535");
    EXPECT_EQ(managed_scan::patterns_found(w.patterns), 0u) << "the client-final's bytes in managed memory after the answer";
    t.say("QUIT");
    r.stop();
}
