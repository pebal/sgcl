//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sftp::client against a server that answers by hand (DESIGN 1433): the
// module's ssh server hands the "sftp" subsystem to the test, whose session
// reads the client's packets and answers VERSION, HANDLE (a handle of the
// test's length, padded past it with the test's bytes), STATUS for READDIR
// (end of file) and CLOSE (OK), or holds a READDIR unanswered. Two tests:
// the bounds of a HANDLE's handle that read_dir and open refuse (empty, past
// 256 bytes: the protocol's limit), and what read_dir's frame holds of the
// HANDLE packet while its READDIR waits (the loop of tests/net/
// client_frames.h, its heap form). The sessions are counted from their
// start to their end and each test waits for them, as the loop waits for
// the calls it let go of: nothing of the test runs on past it (pitfall 17).
#include <tests/net/ssh/helpers.h>
#include <tests/net/client_frames.h>
#include <sgcl/net/sftp.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

using namespace sgcl;
using namespace sgcl_ssh_test;

namespace {
    // What the test's server answers, set by the test before a client connects
    struct Answers {
        std::atomic<uint32_t> handle = {8};      // the handle's length in a HANDLE
        std::atomic<uint32_t> pad = {0};         // bytes after the handle in the HANDLE packet
        std::atomic<bool> hold = {false};        // a READDIR left unanswered
        std::atomic<size_t> held = {0};          // READDIRs left unanswered so far
        std::atomic<size_t> live = {0};          // sessions begun and not ended

        // true once every session has ended (60 s a net, not a measure):
        // a test waits for it before it ends, so that no session runs on
        // past the test (pitfall 17)
        bool sessions_ended() const {
            const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (live.load() != 0 && std::chrono::steady_clock::now() < net) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return live.load() == 0;
        }
    };

    std::string u32(uint32_t v) {
        const char b[4] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
        return std::string(b, 4);
    }

    std::string text_of(std::string_view s) {
        return u32(uint32_t(s.size())) + std::string(s);
    }

    std::string packet(uint8_t type, const std::string& rest) {
        return u32(uint32_t(rest.size() + 1)) + char(type) + rest;
    }

    uint32_t be32(const byte* p) {
        return uint32_t(uint8_t(p[0])) << 24 | uint32_t(uint8_t(p[1])) << 16 | uint32_t(uint8_t(p[2])) << 8 | uint8_t(p[3]);
    }

    // The packet types and status codes of SFTP version 3
    // (draft-ietf-secsh-filexfer-02, sections 3 and 7)
    constexpr uint8_t Init = 1, Version = 2, Open = 3, Close = 4, Opendir = 11, Readdir = 12, Status = 101, Handle = 102;
    constexpr uint32_t Ok = 0, Eof = 1, Unsupported = 8;

    // One session's packets, answered until the client's end
    async::task<> answer(tracked_ptr<Answers> a, net::ssh::server_session s) {
        for (;;) {
            vector<byte> head(4);
            auto h = co_await s.input().async_read_full(head.as_slice());
            if (!h || *h != 4) {
                co_return;   // the client's end
            }
            vector<byte> body(be32(head.data()));
            auto b = co_await s.input().async_read_full(body.as_slice());
            if (!b || *b != body.size() || body.empty()) {
                co_return;
            }
            const uint8_t type = uint8_t(body[0]);
            const uint32_t id = body.size() >= 5 ? be32(body.data() + 1) : 0;
            std::string reply;
            if (type == Init) {
                reply = packet(Version, u32(3));
            } else if (type == Open || type == Opendir) {
                reply = packet(Handle, u32(id) + text_of(std::string(a->handle.load(), 'h')) + std::string(a->pad.load(), 'p'));
            } else if (type == Readdir && a->hold.load()) {
                a->held.fetch_add(1);
                continue;   // never answered: the client waits until its end
            } else if (type == Readdir) {
                reply = packet(Status, u32(id) + u32(Eof) + text_of("") + text_of(""));
            } else if (type == Close) {
                reply = packet(Status, u32(id) + u32(Ok) + text_of("") + text_of(""));
            } else {
                reply = packet(Status, u32(id) + u32(Unsupported) + text_of("") + text_of(""));
            }
            if (!co_await s.output().async_write(sgcl::string(reply))) {
                co_return;
            }
        }
    }

    // A session of the "sftp" subsystem, counted from its start to its end
    async::task<> session(tracked_ptr<Answers> a, net::ssh::server_session s) {
        if (text(s.subsystem()) == "sftp") {
            co_await answer(a, s);
        }
        a->live.fetch_sub(1);
    }

    // The handler is no coroutine itself (pitfall 26): it counts the
    // session and returns the task of a function that takes `a` by value
    net::ssh::server by_hand(tracked_ptr<Answers> a) {
        net::ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return true; };
        srv.handle([a](net::ssh::server_session s) -> async::task<> {
            a->live.fetch_add(1);
            return session(a, s);
        });
        return srv;
    }

    net::sftp::client connected(const LocalServer& srv, sgcl_test::HeldEnds* held) {
        auto t = net::tcp::connect(srv.address());
        EXPECT_TRUE(t.has_value());
        if (!t) {
            return net::sftp::client();
        }
        if (held) {
            held->keep(*t);
        }
        auto ssh = net::ssh::client::async_connect(*t, client_options()).wait();
        EXPECT_TRUE(ssh.has_value()) << text(ssh.error().message());
        if (!ssh) {
            return net::sftp::client();
        }
        auto c = net::sftp::client::connect(*ssh);
        EXPECT_TRUE(c.has_value()) << text(c.error().message());
        return c ? *c : net::sftp::client();
    }
}

// A HANDLE's handle at the protocol's bounds (at most 256 bytes, SFTP
// version 3, draft-ietf-secsh-filexfer-02, from memory; an empty one names
// nothing):
// read_dir and open refuse an empty one and one of 257 bytes with
// sftp_protocol, and take one of 256 (read_dir's listing then empty, its
// READDIR answered with end of file; open's file closed with CLOSE)
TEST(SftpClientFrames, AHandleIsRefusedEmptyOrPast256Bytes) {
    tracked_ptr<Answers> a = make_tracked<Answers>();
    LocalServer srv(by_hand(a));
    sgcl_test::HeldEnds ends;   // the client's transport, closed at the end
    auto fs = connected(srv, &ends);
    ASSERT_TRUE(fs);
    for (uint32_t n : {0u, 257u}) {
        a->handle = n;
        auto d = fs.read_dir(sgcl::string("/d"));
        ASSERT_FALSE(d) << "read_dir, a handle of " << n << " bytes";
        EXPECT_EQ(d.error().code(), net::errc::sftp_protocol) << n;
        auto f = fs.open(sgcl::string("/f"));
        ASSERT_FALSE(f) << "open, a handle of " << n << " bytes";
        EXPECT_EQ(f.error().code(), net::errc::sftp_protocol) << n;
    }
    a->handle = 256;
    auto d = fs.read_dir(sgcl::string("/d"));
    ASSERT_TRUE(d) << text(d.error().message());
    EXPECT_TRUE(d->empty());
    auto f = fs.open(sgcl::string("/f"));
    ASSERT_TRUE(f) << text(f.error().message());
    EXPECT_TRUE(f->close());
    (void)fs.close();
    ends.close();
    EXPECT_TRUE(a->sessions_ended());
}

// read_dir: the server's HANDLE packet, a 10-byte handle padded to 200 000
// bytes (the control: unpadded), and a READDIR the server never answers.
// The bound, a client: the malloc heap less the count, input less control,
// under half the padding while the READDIR waits, so that the packet does
// not stay in the frame. On b14497113 the packet (`reply`) lived to the
// function's end
TEST(SftpClientFrames, AReadDirWaitingForItsReaddirHoldsNoHandlePacket) {
    constexpr uint32_t Pad = 200000;
    tracked_ptr<Answers> a = make_tracked<Answers>();
    a->handle = 10;
    a->hold = true;
    LocalServer srv(by_hand(a));
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_heap("sftp read_dir handle packet", k, [&](bool input, sgcl_test::HeldEnds& held) {
            a->pad = input ? Pad : 0;
            const size_t before = a->held.load();
            auto fs = connected(srv, &held);
            ASSERT_TRUE(fs);
            held.let_go(fs.async_read_dir(sgcl::string("/d")));   // let go of: it runs to its end, at the end of the connection, which the loop waits for
            const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(60);   // a net, not a measure
            while (a->held.load() == before && std::chrono::steady_clock::now() < net) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            ASSERT_GT(a->held.load(), before) << "the READDIR, sent once the HANDLE is read";
        });
        EXPECT_LT(f.per_client(k), double(Pad) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
    }
    EXPECT_TRUE(a->sessions_ended());
}
