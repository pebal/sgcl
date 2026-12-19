//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::smtp's server: the session's state a peer sizes and its frame holds
// while the peer holds the next read (DESIGN 1429). LOGIN's user name, read
// before the client is authenticated and held across the read of its
// password, and the replies' buffer, whose room stays across the next read:
// counted plain memory (tests/net/held_plain.h); sessions let go of with
// them leave the sweep nothing (tests/net/dropped_plain.h)
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_plain.h>

#include <sgcl/async/scheduler.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/net.h>
#include <sgcl/net/smtp/server.h>

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace std::chrono_literals;

namespace {
    struct SmtpServer {
        net::smtp::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        SmtpServer() {
            srv.max_connections = 0;   // none: the control's sessions may still be ending as the input's come
            srv.max_connections_per_address = 0;
            srv.max_line_bytes = 300000;          // room for a user name of 100 000 bytes in base64
            srv.max_junk_commands = 1000000;      // the EHLOs of the replies' burst
            srv.allow_insecure_auth = true;
            srv.auth = [](const string&, string_view) { return false; };
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~SmtpServer() {
            srv.close();
            (void)serving.wait();
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        }
    };

    // The client's bytes sent and its replies read until `until` ends them
    // (the server has answered every line); `wrong` in a reply is a failure
    // at once, never waited out. The connection held open after
    net::connection talk(const SmtpServer& s, const std::string& bytes, const std::string& until, const std::string& wrong) {
        auto c = net::tcp::connect(string(s.address()));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        c->set_read_deadline(sgcl::clock::now() + sgcl_test::held_net());   // a net, not a measure
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        std::string got;
        std::byte b[16384];
        while (got.find(until) == std::string::npos) {
            auto r = c->read(b);
            if (!r || *r == 0) {
                ADD_FAILURE() << "the session ended before " << until;
                break;
            }
            got.append(reinterpret_cast<const char*>(b), *r);
            if (const size_t at = got.find(wrong); at != std::string::npos) {
                ADD_FAILURE() << "a reply other than " << until << ": " << got.substr(at, 64);
                break;
            }
        }
        return *c;
    }

    // What `talk` waits for and what it refuses: the password's prompt for
    // the name, a refusal (a reply line of 5xx) is wrong; 501 for the
    // control's answer, the password's prompt is wrong
    const char* until_login(bool input) {
        return input ? "334 UGFzc3dvcmQ6" : "501 ";
    }

    const char* wrong_login(bool input) {
        return input ? "\r\n5" : "334 UGFzc3dvcmQ6";
    }

    std::string b64(const std::string& s) {
        return std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())).as_string_view());
    }

    // AUTH LOGIN and a user name of `user` bytes, the password never sent;
    // the control's answer is as long and does not decode (501), so that
    // the input's buffer is the same and only the name differs
    std::string login_with_user(size_t user, bool input) {
        const std::string answer = input ? b64(std::string(user, 'u')) : std::string(b64(std::string(user, 'u')).size(), '!');
        return "EHLO c.test\r\nAUTH LOGIN\r\n" + answer + "\r\n";
    }

    // The bytes of one EHLO's reply as the wire carries it: what follows the
    // greeting up to the end of the reply's last line ("250 ")
    size_t ehlo_reply_bytes(const SmtpServer& s) {
        auto c = net::tcp::connect(string(s.address()));
        EXPECT_TRUE(c);
        if (!c) {
            return 0;
        }
        c->set_read_deadline(sgcl::clock::now() + sgcl_test::held_net());   // a net, not a measure
        const std::string ehlo = "EHLO a\r\n";
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(ehlo.data()), ehlo.size())));
        std::string got;
        std::byte b[4096];
        size_t start = std::string::npos;
        size_t end = std::string::npos;
        while (end == std::string::npos) {
            auto r = c->read(b);
            if (!r || *r == 0) {
                ADD_FAILURE() << "the session ended before the EHLO's reply";
                return 0;
            }
            got.append(reinterpret_cast<const char*>(b), *r);
            if (start == std::string::npos) {
                const size_t greeting = got.find("\r\n");
                start = greeting == std::string::npos ? std::string::npos : greeting + 2;
            }
            if (start != std::string::npos) {
                const size_t last = got.find("\r\n250 ", start - 2);
                const size_t line_end = last == std::string::npos ? std::string::npos : got.find("\r\n", last + 2);
                end = line_end == std::string::npos ? std::string::npos : line_end + 2;
            }
        }
        (void)c->close();
        return end - start;
    }

    // EHLOs whose replies fill the replies' buffer (each about 100 bytes
    // of reply for 8 of command), read whole, then a NOOP that ends them
    std::string ehlo_burst(size_t ehlos) {
        std::string out;
        for (size_t i = 0; i < ehlos; ++i) {
            out += "EHLO a\r\n";
        }
        return out + "NOOP\r\n";
    }
}

// LOGIN's user name, before the client is authenticated: 100 000 bytes of
// it held while the session waits for the password, against an answer as
// long that does not decode (its line the same length, so the input's
// buffer is the control's). Counted, read whole (tests/net/held_plain.h):
// the rise is the name's block, at least its 100 000 bytes less the count's
// slack; 100 008 B a session in the run that set it. Over the code before
// (6578f7a08) the name was a std::string the count does not see, and the
// rise is about 0
TEST(SmtpCountedServers, LoginsUserNameIsCounted) {
    SmtpServer s;
    const size_t user = 100000;
    const auto held = sgcl_test::held_plain("smtp login user", 16, 0, user, [&](bool in) {
        return talk(s, login_with_user(user, in), until_login(in), wrong_login(in));
    }, [] { return true; }, [] { return size_t(0); });
    EXPECT_GE(held.counted, double(user) - sgcl_test::count_slack);
}

// The replies' buffer: the answers to 1 000 EHLOs in one burst (8 006
// bytes of commands, one read), read whole by the client, the session then
// waiting for its next command with the buffer's room; against one EHLO.
// The buffer gathers the burst's replies before its write: its room is at
// least their bytes, 1 000 times an EHLO's reply as the wire carries it
// (ehlo_reply_bytes, about 210), less the control's one. Counted, read
// whole (tests/net/held_plain.h): the rise is at least that less the
// count's slack; 212 408 B a session in the run that set it. Over the code before
// (6578f7a08) it was a std::string the count does not see: the rise is
// about 0
TEST(SmtpCountedServers, TheRepliesBufferIsCounted) {
    SmtpServer s;
    const size_t reply = ehlo_reply_bytes(s);
    const auto held = sgcl_test::held_plain("smtp replies", 16, 0, 999 * reply, [&](bool in) {
        return talk(s, ehlo_burst(in ? 1000 : 1), "250 2.0.0 OK\r\n", "\r\n5");
    }, [] { return true; }, [] { return size_t(0); });
    EXPECT_GE(held.counted, double(999 * reply) - sgcl_test::count_slack) << "an EHLO's reply " << reply << " B";
}

// Sessions let go of after the user name, their clients gone, the server's
// end of each waited for: what they leave the sweep. The bound: 4 096 B a
// session of the heap's whole figure, at n and 4n. The loop cannot see the
// counted form: a session's end frees the name either way; it bounds what
// the sweep is left
TEST(SmtpCountedServers, SessionsLetGoOfAfterTheUserNameLeaveNoPlainMemory) {
    SmtpServer s;
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("smtp login user", n, [&](bool in) {
            auto c = talk(s, login_with_user(100000, in), until_login(in), wrong_login(in));
            (void)c.close_write();
            std::byte b[512];
            while (true) {
                auto r = c.read(b);
                if (!r || *r == 0) {
                    break;
                }
            }
            (void)c.close();
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}

// The helper itself (DESIGN 1669): where no rise of the heap is asked (the
// control's 0 B), a heap that falls below its first reading after it was
// read is no sign that never comes. A block of 1 MiB the test held is freed
// at the first connection of every hold, after its first reading: the heap
// stays under it while the hold waits. On the helper before, the wait asked
// for the heap at its first reading at least and ended at its net, a
// failure; the address sanitizer's random order read smtp's control so
// (SmtpCountedServers.TheRepliesBufferIsCounted, seed 56409)
TEST(SmtpCountedServers, AHeapThatFallsAfterItsFirstReadingIsNoSignWhereNoRiseIsAsked) {
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    const std::string at = "127.0.0.1:" + std::to_string(l.local_endpoint().port());
    void* big = nullptr;
    auto take = [&] {
        big = std::malloc(size_t(1) << 20);
        ASSERT_NE(big, nullptr);
        std::memset(big, 1, size_t(1) << 20);   // its pages written, as a block in use
    };
    take();
    const auto held = sgcl_test::held_plain("a heap that falls", 4, 0, 0, [&](bool) {
        if (big != nullptr) {
            std::free(big);   // after the hold's first reading
            big = nullptr;
        }
        auto c = net::tcp::connect(string(at));
        EXPECT_TRUE(c);
        return c ? *c : net::connection();
    }, [] { return true; }, [&] {
        if (big == nullptr) {
            take();   // the hold's connections closed: for the next hold, before its first reading
        }
        return size_t(0);
    });
    (void)held;
    EXPECT_FALSE(::testing::Test::HasFailure()) << "a hold waited for a heap that fell below its first reading";
    std::free(big);
    (void)l.close();
}
