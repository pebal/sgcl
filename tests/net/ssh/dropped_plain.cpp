//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ssh::server: what a channel's data nobody read leaves in plain memory for
// the collector's sweep once its connection is gone (DESIGN 1402, tests/net/
// dropped_plain.h). A channel keeps what the peer sent and the program did
// not read, up to the window (2 MiB a direction by default); the data may be
// read after the connection ended, so nothing of the library knows when a
// channel's data is no longer wanted but the sweep that frees the channel.
// At c3b67f3ab it was plain memory the collector's trigger did not see
// (probe 1385's F1: 2 115 443 B a connection against 18 412 B of the
// control, no cycle in 10 connections); it is counted plain memory now
// (src/core/detail/counted_memory.h), which the trigger counts, and a block
// read out once nothing more comes is zeroed and given back at once.
//
// Client and server are of this process; the client's work is the same in
// both loops (512 KiB written to a session's input, then the connection
// closed), and the server's handler either reads the input to its end (the
// control) or never reads it (the input loop), so that the loops differ by
// what the server's channel keeps unread.
#include <tests/net/ssh/helpers.h>
#include <tests/net/dropped_plain.h>
#include <src/net/ssh/detail/conn.h>
#include <src/net/ssh/server_state.h>

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace std::chrono_literals;

// The bound: 32 KiB a connection beyond the control of plain memory the
// trigger does not count, a sixteenth of what each connection sent. A
// connection's own plain state waits for the sweep in both loops, so the
// difference of the two loops moves by a few KB a connection from run to
// run; at c3b67f3ab each connection with input left its 512 KiB uncounted
// (510 807 B a connection over the control, no cycle: it fails there)
TEST(SshDroppedPlain, AChannelsUnreadDataLeavesNoPlainMemory) {
    std::atomic<bool> reading{true};
    std::atomic<size_t> ended{0};
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.no_client_auth = true;
    srv.handle([&reading, &ended](net::ssh::server_session s) -> async::task<> {
        if (reading.load()) {
            vector<byte> buf(65536);
            for (;;) {
                auto n = co_await s.input().async_read(buf.as_slice());
                if (!n || *n == 0) {
                    break;
                }
            }
        } else {
            co_await s.stop().stopped();
        }
        ended.fetch_add(1);
    });
    LocalServer server(srv);
    auto o = client_options();
    o.keys = {};
    const vector<byte> data(size_t(512) << 10, byte('d'));
    auto one = [&](bool input) {
        reading.store(!input);
        const size_t before = ended.load();
        auto c = net::ssh::client::connect(server.address(), o);
        ASSERT_TRUE(c);
        auto ses = c->open_session();
        ASSERT_TRUE(ses);
        ASSERT_TRUE(ses->exec(sgcl::string("x")));
        auto w = ses->input().write(span<const byte>(data.data(), data.size()));
        ASSERT_TRUE(w);
        (void)c->close();
        // the handler's end: its connection gone and seen by the server
        // (waited for by the count; the 60 s is a net, not a measure)
        const auto limit = std::chrono::steady_clock::now() + 60s;
        while (ended.load() == before) {
            if (std::chrono::steady_clock::now() > limit) {
                FAIL() << "the handler still running after 60 s";
            }
            std::this_thread::sleep_for(200us);
        }
    };
    auto d = sgcl_test::dropped_plain("ssh channel", 12, one, 4);
    EXPECT_LT(d.per_connection(), 32768.0) << "control " << d.control << " B, input " << d.input << " B over " << d.n << " connections";
}

// A stream read out after the peer's EOF holds no block: nothing more comes
// for it, so its block is zeroed and given back by the read that empties it,
// not kept to the sweep (DESIGN 1402). At c3b67f3ab the read out kept its
// room, clear_buffer's keep, until the sweep (65 536 B: it fails there)
TEST(SshDroppedPlain, AStreamReadOutAfterTheEndHoldsNoBlock) {
    struct Seen {
        std::mutex m;
        bool done = false;
        size_t got = 0;
        size_t capacity = size_t(-1);
    };
    tracked_ptr<Seen> held = make_tracked<Seen>();
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.no_client_auth = true;
    srv.handle([held](net::ssh::server_session s) {
        std::array<byte, 4096> buf{};
        size_t got = 0;
        auto in = s.input();
        for (;;) {
            auto n = in.read(span<byte>(buf.data(), buf.size()));
            if (!n || *n == 0) {
                break;
            }
            got += *n;
        }
        tracked_ptr<net::ssh::detail::ChannelImpl> ch = net::ssh::detail::ServerSessionAccess::channel(s);
        size_t capacity = 0;
        {
            std::lock_guard<std::mutex> g(ch->m);
            capacity = ch->in[0].capacity() + ch->in[1].capacity();
        }
        std::lock_guard<std::mutex> g(held->m);
        held->got = got;
        held->capacity = capacity;
        held->done = true;
    });
    LocalServer server(srv);
    auto o = client_options();
    o.keys = {};
    const vector<byte> data(size_t(48) << 10, byte('d'));
    auto c = net::ssh::client::connect(server.address(), o);
    ASSERT_TRUE(c);
    auto ses = c->open_session();
    ASSERT_TRUE(ses);
    ASSERT_TRUE(ses->exec(sgcl::string("x")));
    ASSERT_TRUE(ses->input().write(span<const byte>(data.data(), data.size())));
    ASSERT_TRUE(ses->close_input());
    const auto limit = std::chrono::steady_clock::now() + 60s;   // a net, not a measure
    for (;;) {
        {
            std::lock_guard<std::mutex> g(held->m);
            if (held->done) {
                break;
            }
        }
        ASSERT_LT(std::chrono::steady_clock::now(), limit) << "the handler still running after 60 s";
        std::this_thread::sleep_for(200us);
    }
    std::lock_guard<std::mutex> g(held->m);
    EXPECT_EQ(held->got, data.size());
    EXPECT_EQ(held->capacity, 0u);
    (void)c->close();
}
