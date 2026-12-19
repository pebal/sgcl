//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A client's alert in the clear after the server's hello (DESIGN 1208).
// RFC 8446 Appendix A.1: "clients may send alerts that derive from
// post-ServerHello messages in the clear or with the early data keys". The
// TLS 1.3 server takes one such record, of type alert and exactly two bytes,
// between installing the keys of the client's handshake and the first
// record that opens under them; it ends the handshake whatever its level
// and description, nothing is sent back, and the server's error says the
// alert came in the clear (no key authenticates it). Every other plaintext
// record there, and every plaintext record once a record has opened under
// the keys or under the application's keys, stays unexpected_message.
#include <tests/types.h>

#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/record.h>
#include <tests/source_root.h>

#include <sgcl/net/tls.h>

#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace tls = sgcl::net::tls;
namespace td = sgcl::net::tls::detail;

namespace {
    using bytes_t = std::vector<uint8_t>;

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    const bytes_t ClearAlert = {21, 3, 3, 0, 2, 2, 42};   // fatal bad_certificate, in the clear
}

namespace {
    // What a client of the test's own saw: our client's machine, its
    // ClientHello and then `after` sent in one write (the server reads its
    // hello, answers, installs the keys of the client's handshake, then reads
    // `after`), every record the server sent opened under the keys the
    // machine installs; plain data for the test's thread
    struct Seen {
        std::vector<int> types;   // the content types the server sent, inner types under the keys
        std::string records;      // each record's header: its type and length
        std::string error;        // a record that did not open, a failure of the machine
    };

    void client(const net::endpoint& at, bytes_t after, Seen& seen) {
        auto t = net::tcp::connect(at);
        if (!t) {
            seen.error = "connect";
            return;
        }
        t->set_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net: a lost record fails, never hangs
        td::ClientSettings cs;
        cs.server_name = sgcl::string("localhost");
        cs.insecure_skip_verify = true;
        td::ClientHandshake hs(cs);
        td::RecordProtection read;
        read.accept_ccs(true);
        bytes_t out;
        const td::Step& start = hs.start();
        for (auto& a : start.actions) {
            if (a.kind == td::Action::Kind::send) {
                auto b = start.bytes(a);
                out.insert(out.end(), {22, 3, 1, uint8_t(b.size() >> 8), uint8_t(b.size())});
                auto p = reinterpret_cast<const uint8_t*>(b.data());
                out.insert(out.end(), p, p + b.size());
            }
        }
        out.insert(out.end(), after.begin(), after.end());
        if (!t->write(sgcl::span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()))) {
            seen.error = "write";
            return;
        }
        bytes_t in, messages;
        for (;;) {
            if (in.size() >= 5 && in.size() >= 5 + (size_t(in[3]) << 8 | in[4])) {
                const size_t n = 5 + (size_t(in[3]) << 8 | in[4]);
                bytes_t record(in.begin(), in.begin() + std::ptrdiff_t(n));
                in.erase(in.begin(), in.begin() + std::ptrdiff_t(n));
                seen.records += std::to_string(record[0]) + "/" + std::to_string(n - 5) + " ";
                auto o = read.open(record.data(), record.size());
                if (!o) {
                    seen.error = std::string("a record of the server that does not open: ") + (o.error().what ? o.error().what : "") + "; records " + seen.records;
                    break;
                }
                seen.types.push_back(int(o->type));
                if (o->type != td::ContentType::handshake) {
                    continue;
                }
                auto p = reinterpret_cast<const uint8_t*>(o->fragment.data());
                messages.insert(messages.end(), p, p + o->fragment.size());
                while (messages.size() >= 4 && messages.size() >= 4 + (size_t(messages[1]) << 16 | size_t(messages[2]) << 8 | messages[3])) {
                    const size_t m = 4 + (size_t(messages[1]) << 16 | size_t(messages[2]) << 8 | messages[3]);
                    const td::Step& step = hs.feed(td::bytes_of(messages.data(), m));
                    messages.erase(messages.begin(), messages.begin() + std::ptrdiff_t(m));
                    for (auto& a : step.actions) {
                        if (a.kind == td::Action::Kind::install_read) {
                            // the handshake's keys, then the application's
                            // after the server's Finished: a server's alert
                            // after its flight goes under its application
                            // keys, which it writes with from its Finished on
                            read.install(a.cipher, a.secret);
                        } else if (a.kind == td::Action::Kind::alert) {
                            seen.error = a.what ? a.what : "the client's machine failed";
                        }
                    }
                }
                continue;
            }
            byte buf[16384];
            auto n = t->read(buf);
            if (!n || *n == 0) {
                break;   // the server's end
            }
            auto b = reinterpret_cast<const uint8_t*>(buf);
            in.insert(in.end(), b, b + *n);
        }
        (void)t->close();
    }

    struct Outcome {
        Seen seen;
        bool failed = false;
        optional<tls::alert> alert;
        bool remote = false;
        std::string message;
    };

    Outcome after_hello(const bytes_t& after) {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        net::listener listener = *l;
        Outcome o;
        std::thread c([&listener, &after, &o] {   // by reference: no tracked handle in a std::thread's state
            client(listener.local_endpoint(), after, o.seen);
        });
        auto a = listener.accept();
        EXPECT_TRUE(a.has_value());
        if (a) {
            tls::config cfg;
            cfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
            auto s = tls::server(*a, cfg);
            if (!s) {
                o.failed = true;
                o.alert = tls::alert_of(s.error());
                o.remote = tls::is_remote(s.error());
                o.message = std::string(s.error().message().as_string_view());
            } else {
                (void)s->close();
            }
        }
        c.join();
        (void)listener.close();
        return o;
    }
}

// The client's fatal alert in the clear after the server's flight: the
// handshake ends with the client's alert, the peer's, and the server sends
// no alert (every record it sent opens and none is an alert)
TEST(TlsClearAlert, AFatalAlertInTheClearEndsTheHandshake) {
    auto o = after_hello(ClearAlert);
    ASSERT_TRUE(o.failed);
    EXPECT_EQ(o.alert, tls::alert::bad_certificate) << o.message;
    EXPECT_TRUE(o.remote) << o.message;
    EXPECT_NE(o.message.find("the alert came in the clear"), std::string::npos) << o.message;
    EXPECT_TRUE(o.seen.error.empty()) << o.seen.error;
    for (int t : o.seen.types) {
        EXPECT_NE(t, int(td::ContentType::alert));
    }
}

// A warning and a close_notify in the clear there end it too: nothing of
// the handshake goes on after an alert no key authenticates
TEST(TlsClearAlert, AWarningOrCloseNotifyInTheClearEndsItToo) {
    for (auto [level, description, want] : {std::tuple{uint8_t(1), uint8_t(0), tls::alert::close_notify}, std::tuple{uint8_t(1), uint8_t(90), tls::alert::user_canceled}}) {
        auto o = after_hello({21, 3, 3, 0, 2, level, description});
        ASSERT_TRUE(o.failed) << int(description);
        EXPECT_EQ(o.alert, want) << o.message;
        EXPECT_TRUE(o.remote) << o.message;
        EXPECT_NE(o.message.find("the alert came in the clear"), std::string::npos) << o.message;
        for (int t : o.seen.types) {
            EXPECT_NE(t, int(td::ContentType::alert)) << int(description);
        }
    }
}

// An alert record of three bytes in the clear there: unexpected_message, the
// server's own, sent under its handshake keys
TEST(TlsClearAlert, AnyOtherRecordInTheClearIsUnexpected) {
    auto o = after_hello({21, 3, 3, 0, 3, 2, 42, 0});
    ASSERT_TRUE(o.failed);
    EXPECT_EQ(o.alert, tls::alert::unexpected_message) << o.message;
    EXPECT_FALSE(o.remote) << o.message;
    EXPECT_TRUE(o.seen.error.empty()) << o.seen.error;
    ASSERT_FALSE(o.seen.types.empty()) << o.seen.error;
    EXPECT_EQ(o.seen.types.back(), int(td::ContentType::alert)) << o.seen.records;
}
