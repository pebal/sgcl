//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The mail clients' logins and the IMAP server's read block (RULES 3.17;
// the module review of net-mail, D1 and D8, DESIGN 1006): smtp's, pop3's
// and imap's clients write a line that carries the password (AUTH PLAIN,
// AUTH LOGIN's answer, PASS, LOGIN, AUTHENTICATE PLAIN, SCRAM's
// client-final) from storage they zero once it is written, so that neither
// the password nor the base64 that carries it lies in managed memory or in
// a plain block freed during the login. SCRAM's client-final is also sasl's
// own result (scram_client::final, a crypto::secret_text since DESIGN 1006
// item 1): its text and its proof are watched too. Each client talks to a server of
// the test's own, on a thread of its own, that reads into its stack and
// zeroes it. Here, in tests_crypto, because this
// program's operator new keeps the freed-block watch (secret_bytes.cpp,
// freed_watch.h).
#include <sgcl/async/async.h>
#include <sgcl/core/thread.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/imap/client.h>
#include <sgcl/net/pop3/client.h>
#include <sgcl/net/smtp/client.h>
#include <sgcl/net/socket.h>
#include <tests/crypto/freed_watch.h>
#include <tests/managed_scan.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    // A password of 40 characters found nowhere else in the process (letters
    // and digits: an IMAP atom, sent as it is)
    const std::string Password = "Mk4Tz9Qw2Rp7Lx5Vb8Nc3Hd6Jf1Gs0Ya4Ue7Io2P";

    // The server's part of SCRAM's nonce, 12 characters (four groups of
    // three, so that its base64 is the same wherever a group of three
    // starts with it); the server pads in front of it so that it starts a
    // group in the client-final, whose base64 then carries UniqueB64
    constexpr std::string_view Unique = "Zq8Xv3Lm6Tp1";

    std::string plain_b64(std::string_view s) {
        std::string text(encoding::base64::standard.encoded_size(s.size()), '\0');
        const size_t n = encoding::base64::standard.encode_to(span<char>(text.data(), text.size()), span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        text.resize(n);
        return text;
    }

    std::string unb64(std::string_view s) {
        auto d = encoding::base64::standard.decode(std::string_view(s));
        return d ? std::string(reinterpret_cast<const char*>(d->data()), d->size()) : std::string();
    }

    managed_scan::bytes_t bytes_of(std::string_view s) {
        return managed_scan::bytes_t(s.begin(), s.end());
    }

    span<const byte> span_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // SCRAM's server-first for a client-first ("n,,n=alice,r=<nonce>"): the
    // client's nonce, a pad, Unique; a salt and 4096 iterations. The pad
    // makes "c=biws,r=" + nonce + pad a multiple of three bytes
    std::string server_first(std::string_view client_first) {
        const size_t r = client_first.find(",r=");
        const std::string nonce(r == std::string_view::npos ? std::string_view() : client_first.substr(r + 3));
        const size_t before = std::string_view("c=biws,r=").size() + nonce.size();
        const std::string pad((3 - before % 3) % 3, 'x');
        return "r=" + nonce + pad + std::string(Unique) + ",s=" + plain_b64("0123456789abcdef") + ",i=4096";
    }

    // The client-final message's own text where the server's nonce ends and
    // the proof begins: in the client-final alone (the server-first has
    // ",s=" after the nonce), so that a copy of the message (sasl's result,
    // a temporary it was built in) is found by it, the proof unknown before
    // the exchange (the client's nonce is random)
    std::string final_text() {
        return std::string(Unique) + ",p=";
    }

    // The patterns of a SCRAM login: the password, the base64 of Unique as
    // the client-final's line holds it (the clients' base64 of the message,
    // D8) and the message's own text (sasl::scram_client::final's result,
    // 1006 item 1); the proof itself joins as the server reads it
    // (learn_proof)
    std::vector<managed_scan::bytes_t> scram_patterns() {
        return {bytes_of(Password), bytes_of(plain_b64(Unique)), bytes_of(final_text())};
    }

    // The proof of the client-final line the server read (the base64 of the
    // message): its base64 as the message holds it and its bytes, added to
    // the patterns the managed scan searches once the login is over
    // Decoded into blocks of its stack, zeroed after, so that the test leaves
    // no copy of the message of its own (a managed decode, a freed string);
    // the patterns' room taken before the login (reserve_for_proof)
    void learn_proof(std::string_view line, std::vector<managed_scan::bytes_t>& patterns) {
        byte message[1024];
        byte proof[64];
        auto n = encoding::base64::standard.decode_to(span<byte>(message, sizeof message), line);
        if (n) {
            const std::string_view m(reinterpret_cast<const char*>(message), *n);
            const size_t p = m.rfind(",p=");
            if (p != std::string_view::npos) {
                const std::string_view proof64 = m.substr(p + 3);
                patterns.push_back(bytes_of(proof64));
                auto k = encoding::base64::standard.decode_to(span<byte>(proof, sizeof proof), proof64);
                if (k) {
                    patterns.push_back(bytes_of(std::string_view(reinterpret_cast<const char*>(proof), *k)));
                }
            }
        }
        crypto::detail::secure_zero(message, sizeof message);
        crypto::detail::secure_zero(proof, sizeof proof);
    }

    // The case's patterns with room for the two learn_proof adds: no block
    // of them moved or freed during the watch
    std::vector<managed_scan::bytes_t> reserve_for_proof(const std::vector<managed_scan::bytes_t>& of) {
        std::vector<managed_scan::bytes_t> out;
        out.reserve(of.size() + 2);
        out = of;
        out.reserve(of.size() + 2);
        return out;
    }

    // A server of the test's own for one client: each line read into a block
    // of its stack and given to `answer` as a view, the block zeroed at the
    // end, so that nothing the client sent lies in a block it frees; answers
    // until the client closes (or the read deadline, a net of 30 s)
    template<class Answer>
    void serve_lines(const net::connection& c, std::string_view greeting, Answer& answer) {
        char block[8192];
        size_t have = 0;
        (void)c.write(span_of(greeting));
        for (;;) {
            const char* end = have >= 2 ? static_cast<const char*>(memmem(block, have, "\r\n", 2)) : nullptr;
            if (!end) {
                if (have == sizeof block) {
                    break;
                }
                auto r = c.read(span<byte>(reinterpret_cast<byte*>(block + have), sizeof block - have));
                if (!r || *r == 0) {
                    break;
                }
                have += *r;
                continue;
            }
            const size_t n = size_t(end - block);
            const std::string reply = answer(std::string_view(block, n));
            if (!reply.empty()) {
                (void)c.write(span_of(reply));
            }
            std::memmove(block, block + n + 2, have - n - 2);
            have -= n + 2;
        }
        crypto::detail::secure_zero(block, sizeof block);
    }

    struct LoginRun {
        bool logged_in = false;
        size_t freed = 0;     // plain blocks freed with the password in them
        size_t managed = 0;   // patterns found in managed memory after the login
        std::vector<size_t> which;   // their indexes in the patterns

        std::string found() const {
            std::string t;
            for (size_t i : which) {
                t += " " + std::to_string(i);
            }
            return "patterns found:" + t;
        }
    };

    // The client made by `connect(address)` logs in against the server of
    // `answer`, watched: the blocks any thread frees during it searched for
    // `watched` (the password, the base64 that carries it, or the
    // client-final's text: at most its first 16 bytes), the managed pages
    // for the patterns once its frames are gone (`answer` may add to them)
    template<class Connect, class Answer>
    LoginRun login_watched(const std::string& watched, std::vector<managed_scan::bytes_t>& patterns, std::string_view greeting, Connect connect, Answer answer) {
        LoginRun out;
        EXPECT_EQ(managed_scan::patterns_found(patterns), 0u) << "a pattern in managed memory before the login";
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l);
        if (!l) {
            return out;
        }
        const sgcl::string address = l->local_endpoint().to_string();
        out.managed = managed_scan::found_after(patterns, [&] {
            crypto_test::begin_freed_watch_all_threads(watched.data(), std::min<size_t>(watched.size(), 16));
            {
                auto t = async::spawn(connect(address));
                auto served = l->accept();
                EXPECT_TRUE(served);
                if (served) {
                    served->set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
                    sgcl::thread server([&] { serve_lines(*served, greeting, answer); });
                    auto c = t.wait();
                    out.logged_in = c.has_value();
                    if (c) {
                        (void)c->close();
                    }
                    server.join();
                    (void)served->close();
                }
            }
            out.freed = crypto_test::end_freed_watch_all_threads();
        }, &out.which);
        (void)l->close();
        return out;
    }
}

// smtp's client: AUTH PLAIN's line, AUTH LOGIN's answer with the password,
// SCRAM-SHA-256's client-final, each built in a crypto::secret_bytes and
// written from there, zeroed once written. The old code built each line in
// a managed string (the password's base64 in it) that nothing zeroed
TEST(MailSecretsFreed_Tests, SmtpClientLeavesNoPasswordBehind) {
    const std::string plain_line = "AUTH PLAIN " + plain_b64(std::string("\0alice\0", 7) + Password);
    const std::string login_line = plain_b64(Password);
    struct Case {
        const char* auth;
        std::string watched;
        std::vector<managed_scan::bytes_t> patterns;
        bool logs_in;
    };
    const std::vector<Case> cases = {
        {"PLAIN", plain_line.substr(11), {bytes_of(Password), bytes_of(plain_line.substr(11))}, true},
        {"LOGIN", login_line, {bytes_of(Password), bytes_of(login_line)}, true},
        {"SCRAM-SHA-256", plain_b64(Unique), scram_patterns(), false},
        {"SCRAM-SHA-256", final_text(), scram_patterns(), false},   // the message's own text watched (sasl's result)
    };
    for (const auto& c : cases) {
        std::atomic<bool> heard{false};
        int state = 0;   // 1: LOGIN's user asked, 2: its password asked, 3: SCRAM's client-final awaited
        std::vector<managed_scan::bytes_t> patterns = reserve_for_proof(c.patterns);
        auto answer = [&](std::string_view l) -> std::string {
            if (state == 1) {
                state = 2;
                return "334 UGFzc3dvcmQ6\r\n";
            }
            if (state == 2) {
                state = 0;
                heard = l == login_line;
                return "235 2.7.0 ok\r\n";
            }
            if (state == 3) {
                state = 0;
                heard = l.substr(0, 12) == "Yz1iaXdzLHI9";   // "c=biws,r="
                learn_proof(l, patterns);
                return "535 5.7.8 no\r\n";
            }
            if (l.substr(0, 5) == "EHLO ") {
                return "250-fake\r\n250 AUTH PLAIN LOGIN SCRAM-SHA-256\r\n";
            }
            if (l.substr(0, 11) == "AUTH PLAIN ") {
                heard = l == plain_line;
                return "235 2.7.0 ok\r\n";
            }
            if (l == "AUTH LOGIN") {
                state = 1;
                return "334 VXNlcm5hbWU6\r\n";
            }
            if (l.substr(0, 19) == "AUTH SCRAM-SHA-256 ") {
                state = 3;
                return "334 " + plain_b64(server_first(unb64(l.substr(19)))) + "\r\n";
            }
            if (l == "QUIT") {
                return "221 bye\r\n";
            }
            return "250 ok\r\n";
        };
        const std::string auth = c.auth;
        auto connect = [&auth](const sgcl::string& address) {
            net::smtp::options o;
            o.username = "alice";
            o.password = crypto::secret_text(std::string_view(Password));
            o.auth = sgcl::string(auth);
            o.starttls = false;
            o.allow_insecure_auth = true;
            o.timeout = 30s;   // a net, not a measure
            return net::smtp::client::async_connect(sgcl::string("smtp://" + std::string(address.as_string_view())), o);
        };
        const LoginRun r = login_watched(c.watched, patterns, "220 fake ESMTP\r\n", connect, answer);
        EXPECT_TRUE(heard.load()) << c.auth << ": the server read another line";
        EXPECT_EQ(r.logged_in, c.logs_in) << c.auth;
        EXPECT_EQ(r.freed, 0u) << c.auth << ": a plain block freed with the password or its base64 in it";
        EXPECT_EQ(r.managed, 0u) << c.auth << ": the password or its base64 in managed memory after the login; " << r.found();
    }
}

// pop3's client: PASS, AUTH PLAIN, SCRAM-SHA-256's client-final, each in a
// crypto::secret_bytes, zeroed once written. The old code built them in a
// std::string freed unzeroed and in a managed string
TEST(MailSecretsFreed_Tests, Pop3ClientLeavesNoPasswordBehind) {
    const std::string pass_line = "PASS " + Password;
    const std::string plain_line = "AUTH PLAIN " + plain_b64(std::string("\0alice\0", 7) + Password);
    struct Case {
        net::pop3::mechanism mechanism;
        const char* what;
        std::string watched;
        std::vector<managed_scan::bytes_t> patterns;
        bool logs_in;
    };
    const std::vector<Case> cases = {
        {net::pop3::mechanism::user, "USER and PASS", Password, {bytes_of(Password)}, true},
        {net::pop3::mechanism::plain, "AUTH PLAIN", plain_line.substr(11), {bytes_of(Password), bytes_of(plain_line.substr(11))}, true},
        {net::pop3::mechanism::scram_sha256, "SCRAM-SHA-256", plain_b64(Unique), scram_patterns(), false},
        {net::pop3::mechanism::scram_sha256, "SCRAM-SHA-256 (the message)", final_text(), scram_patterns(), false},
    };
    for (const auto& c : cases) {
        std::atomic<bool> heard{false};
        bool final_awaited = false;
        std::vector<managed_scan::bytes_t> patterns = reserve_for_proof(c.patterns);
        auto answer = [&](std::string_view l) -> std::string {
            if (final_awaited) {
                final_awaited = false;
                heard = l.substr(0, 12) == "Yz1iaXdzLHI9";
                learn_proof(l, patterns);
                return "-ERR no\r\n";
            }
            if (l == "CAPA") {
                return "+OK\r\nUSER\r\nSASL PLAIN SCRAM-SHA-256\r\n.\r\n";
            }
            if (l.substr(0, 5) == "PASS ") {
                heard = l == pass_line;
                return "+OK\r\n";
            }
            if (l.substr(0, 11) == "AUTH PLAIN ") {
                heard = l == plain_line;
                return "+OK\r\n";
            }
            if (l.substr(0, 19) == "AUTH SCRAM-SHA-256 ") {
                final_awaited = true;
                return "+ " + plain_b64(server_first(unb64(l.substr(19)))) + "\r\n";
            }
            return "+OK\r\n";   // USER, QUIT, NOOP
        };
        const net::pop3::mechanism m = c.mechanism;
        auto connect = [m](const sgcl::string& address) {
            net::pop3::client::options o;
            o.user = "alice";
            o.password = crypto::secret_text(std::string_view(Password));
            o.mechanism = m;
            o.security = net::pop3::security::none;
            o.timeout = 30s;
            return net::pop3::client::async_connect(address, o);
        };
        const LoginRun r = login_watched(c.watched, patterns, "+OK fake\r\n", connect, answer);
        EXPECT_TRUE(heard.load()) << c.what << ": the server read another line";
        EXPECT_EQ(r.logged_in, c.logs_in) << c.what;
        EXPECT_EQ(r.freed, 0u) << c.what << ": a plain block freed with the password or its base64 in it";
        EXPECT_EQ(r.managed, 0u) << c.what << ": the password or its base64 in managed memory after the login; " << r.found();
    }
}

// imap's client: the LOGIN command, AUTHENTICATE PLAIN's initial response,
// SCRAM-SHA-256's client-final. The command's text is zeroed once written
// (its plain block freed unzeroed before), an answer of the exchange is a
// crypto::secret_bytes (a managed string before)
TEST(MailSecretsFreed_Tests, ImapClientLeavesNoPasswordBehind) {
    const std::string plain = plain_b64(std::string("\0alice\0", 7) + Password);
    struct Case {
        net::imap::mechanism mechanism;
        const char* what;
        std::string watched;
        std::vector<managed_scan::bytes_t> patterns;
        bool logs_in;
    };
    const std::vector<Case> cases = {
        {net::imap::mechanism::login_command, "LOGIN", Password, {bytes_of(Password)}, true},
        {net::imap::mechanism::plain, "AUTHENTICATE PLAIN", plain, {bytes_of(Password), bytes_of(plain)}, true},
        {net::imap::mechanism::scram_sha256, "SCRAM-SHA-256", plain_b64(Unique), scram_patterns(), false},
        {net::imap::mechanism::scram_sha256, "SCRAM-SHA-256 (the message)", final_text(), scram_patterns(), false},
    };
    const char* caps = "IMAP4rev1 SASL-IR AUTH=PLAIN AUTH=SCRAM-SHA-256";
    for (const auto& c : cases) {
        std::atomic<bool> heard{false};
        std::string pending;   // the tag of an AUTHENTICATE waiting for its client-final
        std::vector<managed_scan::bytes_t> patterns = reserve_for_proof(c.patterns);
        auto answer = [&](std::string_view l) -> std::string {
            if (!pending.empty()) {
                const std::string tag = pending;
                pending.clear();
                heard = l.substr(0, 12) == "Yz1iaXdzLHI9";
                learn_proof(l, patterns);
                return tag + " NO [AUTHENTICATIONFAILED] no\r\n";
            }
            const size_t sp = l.find(' ');
            const std::string tag(l.substr(0, sp));
            const std::string_view rest = sp == std::string_view::npos ? std::string_view() : l.substr(sp + 1);
            if (rest.substr(0, 6) == "LOGIN ") {
                heard = rest.find(Password) != std::string_view::npos;
                return tag + " OK [CAPABILITY IMAP4rev1] done\r\n";
            }
            if (rest.substr(0, 19) == "AUTHENTICATE PLAIN ") {
                heard = rest.substr(19) == plain;
                return tag + " OK [CAPABILITY IMAP4rev1] done\r\n";
            }
            if (rest.substr(0, 27) == "AUTHENTICATE SCRAM-SHA-256 ") {
                pending = tag;
                return "+ " + plain_b64(server_first(unb64(rest.substr(27)))) + "\r\n";
            }
            if (rest == "CAPABILITY") {
                return "* CAPABILITY " + std::string(caps) + "\r\n" + tag + " OK done\r\n";
            }
            if (rest == "LOGOUT") {
                return "* BYE\r\n" + tag + " OK done\r\n";
            }
            return tag + " OK done\r\n";
        };
        const net::imap::mechanism m = c.mechanism;
        auto connect = [m](const sgcl::string& address) {
            net::imap::client::options o;
            o.user = "alice";
            o.password = crypto::secret_text(std::string_view(Password));
            o.mechanism = m;
            o.security = net::imap::security::none;
            o.timeout = 30s;
            return net::imap::client::async_connect(address, o);
        };
        const std::string greeting = "* OK [CAPABILITY " + std::string(caps) + "] fake\r\n";
        const LoginRun r = login_watched(c.watched, patterns, greeting, connect, answer);
        EXPECT_TRUE(heard.load()) << c.what << ": the server read another line";
        EXPECT_EQ(r.logged_in, c.logs_in) << c.what;
        EXPECT_EQ(r.freed, 0u) << c.what << ": a plain block freed with the password or its base64 in it";
        EXPECT_EQ(r.managed, 0u) << c.what << ": the password or its base64 in managed memory after the login; " << r.found();
    }
}
