//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The mail clients' login lines written in parts (RULES §7 "Network writes";
// DESIGN 1006): the line that carries a password is written from the
// client's wiping storage by a lent write whose rest the writing frame
// awaits, and zeroed after. Here each such line is longer than the
// client's send buffer and the server's receive window together (a
// password of 200 KB: the line about 267 KB in base64, the loopback's send
// buffer 128 KB, the server's window 4 KB), so the kernel takes it in
// parts; the server, a raw socket of the test's own on a thread of its
// own, reads slowly, 4 KB at a time, and checks every byte of the line.
// smtp: AUTH PLAIN's line, AUTH LOGIN's answer; pop3: PASS, AUTH PLAIN;
// imap: AUTHENTICATE PLAIN with its initial response (the command's text)
// and as the answer to the continuation (a line of its own)
#include <sgcl/async/async.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/imap/client.h>
#include <sgcl/net/pop3/client.h>
#include <sgcl/net/smtp/client.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    // 200 KB of letters and digits: an IMAP atom, base64 needing no padding
    // care (the length is the test's, not the protocol's)
    std::string long_password() {
        std::string p(200 * 1024, 'a');
        const char* digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        for (size_t i = 0; i < p.size(); ++i) {
            p[i] = digits[(i * 7 + i / 61) % 62];
        }
        return p;
    }

    std::string b64(std::string_view s) {
        std::string text(encoding::base64::standard.encoded_size(s.size()), '\0');
        const size_t n = encoding::base64::standard.encode_to(span<char>(text.data(), text.size()), span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        text.resize(n);
        return text;
    }

    // A server on a raw socket whose receive buffer is 4 KB (set on the
    // listening socket, so that the window it advertises is small from the
    // start), on a plain thread; `answer` gets each line without its CRLF
    // and returns the reply. Reads 4 KB at a time with a pause between
    // reads, until the client closes
    struct SlowServer {
        int listening = -1;
        uint16_t port = 0;
        std::thread t;

        explicit SlowServer(std::function<std::string(const std::string&)> answer, std::string greeting) {
            listening = ::socket(AF_INET, SOCK_STREAM, 0);
            int small = 4096;
            ::setsockopt(listening, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            EXPECT_EQ(::bind(listening, reinterpret_cast<sockaddr*>(&a), sizeof(a)), 0);
            EXPECT_EQ(::listen(listening, 4), 0);
            socklen_t len = sizeof(a);
            ::getsockname(listening, reinterpret_cast<sockaddr*>(&a), &len);
            port = ntohs(a.sin_port);
            t = std::thread([this, answer = std::move(answer), greeting = std::move(greeting)] {
                const int c = ::accept(listening, nullptr, nullptr);
                if (c < 0) {
                    return;
                }
                timeval tv{30, 0};   // a net (RULES, tests under load), not a measure
                ::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                (void)::send(c, greeting.data(), greeting.size(), 0);
                std::string got;
                char block[4096];
                for (;;) {
                    const ssize_t n = ::recv(c, block, sizeof block, 0);
                    if (n <= 0) {
                        break;
                    }
                    got.append(block, size_t(n));
                    for (size_t nl; (nl = got.find("\r\n")) != std::string::npos;) {
                        const std::string reply = answer(got.substr(0, nl));
                        got.erase(0, nl + 2);
                        (void)::send(c, reply.data(), reply.size(), 0);
                    }
                    std::this_thread::sleep_for(200us);   // the slow reader
                }
                ::close(c);
            });
        }

        ~SlowServer() {
            ::shutdown(listening, SHUT_RDWR);
            ::close(listening);
            if (t.joinable()) {
                t.join();
            }
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(port);
        }
    };
}

TEST(MailLoginPartialWrites, SmtpLinesArriveWhole) {
    const std::string password = long_password();
    const std::string plain = "AUTH PLAIN " + b64(std::string("\0alice\0", 7) + password);
    const std::string login = b64(password);
    ASSERT_GT(plain.size(), size_t(131072 + 4096));   // past the send buffer and the window together
    for (const char* auth : {"PLAIN", "LOGIN"}) {
        std::atomic<bool> whole{false};
        int state = 0;
        SlowServer s(
            [&](const std::string& l) -> std::string {
                if (state == 1) {
                    state = 2;
                    return "334 UGFzc3dvcmQ6\r\n";
                }
                if (state == 2) {
                    state = 0;
                    whole = l == login;
                    return whole ? "235 2.7.0 ok\r\n" : "535 5.7.8 no\r\n";
                }
                if (l.rfind("EHLO ", 0) == 0) {
                    return "250-fake\r\n250 AUTH PLAIN LOGIN\r\n";
                }
                if (l.rfind("AUTH PLAIN ", 0) == 0) {
                    whole = l == plain;
                    return whole ? "235 2.7.0 ok\r\n" : "535 5.7.8 no\r\n";
                }
                if (l == "AUTH LOGIN") {
                    state = 1;
                    return "334 VXNlcm5hbWU6\r\n";
                }
                return l == "QUIT" ? "221 bye\r\n" : "250 ok\r\n";
            },
            "220 fake ESMTP\r\n");
        net::smtp::options o;
        o.username = "alice";
        o.password = crypto::secret_text(std::string_view(password));
        o.auth = auth;
        o.starttls = false;
        o.allow_insecure_auth = true;
        o.timeout = 30s;
        auto c = net::smtp::client::connect(sgcl::string("smtp://" + s.address()), o);
        ASSERT_TRUE(c) << auth << ": " << std::string(c.error().message().as_string_view());
        EXPECT_TRUE(whole.load()) << auth;
        (void)c->quit();
    }
}

TEST(MailLoginPartialWrites, Pop3LinesArriveWhole) {
    const std::string password = long_password();
    const std::string pass = "PASS " + password;
    const std::string plain = "AUTH PLAIN " + b64(std::string("\0alice\0", 7) + password);
    for (auto m : {net::pop3::mechanism::user, net::pop3::mechanism::plain}) {
        std::atomic<bool> whole{false};
        SlowServer s(
            [&](const std::string& l) -> std::string {
                if (l == "CAPA") {
                    return "+OK\r\nUSER\r\nSASL PLAIN\r\n.\r\n";
                }
                if (l.rfind("PASS ", 0) == 0) {
                    whole = l == pass;
                    return whole ? "+OK\r\n" : "-ERR no\r\n";
                }
                if (l.rfind("AUTH PLAIN ", 0) == 0) {
                    whole = l == plain;
                    return whole ? "+OK\r\n" : "-ERR no\r\n";
                }
                return "+OK\r\n";
            },
            "+OK fake\r\n");
        net::pop3::client::options o;
        o.user = "alice";
        o.password = crypto::secret_text(std::string_view(password));
        o.mechanism = m;
        o.security = net::pop3::security::none;
        o.timeout = 30s;
        auto c = net::pop3::client::connect(sgcl::string(s.address()), o);
        ASSERT_TRUE(c) << int(m) << ": " << std::string(c.error().message().as_string_view());
        EXPECT_TRUE(whole.load()) << int(m);
        (void)c->quit();
    }
}

TEST(MailLoginPartialWrites, ImapLinesArriveWhole) {
    const std::string password = long_password();
    const std::string plain = b64(std::string("\0alice\0", 7) + password);
    for (bool initial_response : {true, false}) {
        std::atomic<bool> whole{false};
        std::string pending;   // the tag waiting for the answer to the continuation
        const std::string caps = initial_response ? "IMAP4rev1 SASL-IR AUTH=PLAIN" : "IMAP4rev1 AUTH=PLAIN";
        SlowServer s(
            [&](const std::string& l) -> std::string {
                if (!pending.empty()) {
                    whole = l == plain;
                    const std::string tag = pending;
                    pending.clear();
                    return tag + (whole ? " OK [CAPABILITY IMAP4rev1] done\r\n" : " NO no\r\n");
                }
                const size_t sp = l.find(' ');
                const std::string tag = l.substr(0, sp);
                const std::string rest = sp == std::string::npos ? std::string() : l.substr(sp + 1);
                if (rest == "AUTHENTICATE PLAIN") {
                    pending = tag;
                    return "+ \r\n";
                }
                if (rest.rfind("AUTHENTICATE PLAIN ", 0) == 0) {
                    whole = rest.substr(19) == plain;
                    return tag + (whole ? " OK [CAPABILITY IMAP4rev1] done\r\n" : " NO no\r\n");
                }
                if (rest == "CAPABILITY") {
                    return "* CAPABILITY " + caps + "\r\n" + tag + " OK done\r\n";
                }
                if (rest == "LOGOUT") {
                    return "* BYE\r\n" + tag + " OK done\r\n";
                }
                return tag + " OK done\r\n";
            },
            "* OK [CAPABILITY " + caps + "] fake\r\n");
        net::imap::client::options o;
        o.user = "alice";
        o.password = crypto::secret_text(std::string_view(password));
        o.mechanism = net::imap::mechanism::plain;
        o.security = net::imap::security::none;
        o.timeout = 30s;
        auto c = net::imap::client::connect(sgcl::string(s.address()), o);
        ASSERT_TRUE(c) << initial_response << ": " << std::string(c.error().message().as_string_view());
        EXPECT_TRUE(whole.load()) << initial_response;
        (void)c->close();
    }
}
