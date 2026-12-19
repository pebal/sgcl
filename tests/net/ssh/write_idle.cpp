//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::server's write_idle_timeout over an SSH channel (DESIGN 1276): the
// server serves the listener of ssh::client::listen (a remote forward of
// the module's own server), and its client reaches it through the server's
// forwarded port. A client that reads nothing past the head leaves the
// server's forward unable to write it, so the server stops reading the
// channel and adjusts no window: the HTTP server's write waits for the
// window, and the bound ends it. The SSH client sends a keep-alive every
// 20 s of the clock meanwhile, answered: no progress of the write's. Before:
// the channel ignored the bound (set_write_idle did nothing)
#include <tests/net/ssh/helpers.h>
#include <tests/net/http/write_idle_transports.h>
#include <sgcl/net/socket.h>
#include <src/net/connection_state.h>

#include <sys/socket.h>

#include <chrono>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace std::chrono_literals;
namespace wi = write_idle_test;

namespace {
    net::ssh::server forwarding_server() {
        net::ssh::server srv = echo_server();
        srv.allow_tcpip_forward = [](const sgcl::string&, const sgcl::string& host, uint16_t) { return host == "127.0.0.1"; };
        return srv;
    }

    // A client of the forwarded port, its receive buffer small (RULES §7,
    // network writes)
    net::connection forwarded_client(uint16_t port) {
        auto c = net::tcp::connect(net::endpoint(net::ip_address::loopback_v4(), port));
        EXPECT_TRUE(c) << (c ? std::string() : text(c.error().message()));
        if (!c) {
            return net::connection();
        }
        const int fd = net::detail::ConnectionAccess::impl(*c).socket_fd();
        const int bytes = 4 * 1024;
        EXPECT_EQ(::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof bytes), 0);
        return *c;
    }

    // A case over a remote forward: the SSH server, its client listening
    // on the server's port, the manual clock installed once both are up
    // (the handshake on the steady clock), the client's keep-alive every 20
    // s of it
    template<class F>
    void on_forward(F&& f) {
        LocalServer s(forwarding_server());
        net::ssh::client::options o = client_options();
        o.keepalive_interval = 20 * second;
        auto c = net::ssh::client::connect(s.address(), o);
        ASSERT_TRUE(c) << text(c.error().message());
        auto l = c->listen(sgcl::string("127.0.0.1:0"));
        ASSERT_TRUE(l) << text(l.error().message());
        const uint16_t port = l->local_endpoint().port();
        wi::Ends ends;
        ends.listener = *l;
        ends.connect = [port]() { return forwarded_client(port); };
        {
            async::manual_clock clock;
            clock.install();
            f(clock, ends);
            clock.uninstall();
        }
        (void)c->close();
    }

    constexpr size_t Step = size_t(4) << 20;   // past the forward's buffers and half the channel's 2 MiB window, where the server adjusts it
}

TEST(SshWriteIdle, AClientThatTakesNothingIsCut) {
    on_forward([](async::manual_clock& clock, const wi::Ends& ends) { wi::cut_after_the_bound(clock, ends); });
}

TEST(SshWriteIdle, AClientTakingAStepWithinEachBoundIsNotCut) {
    on_forward([](async::manual_clock& clock, const wi::Ends& ends) { wi::steps_within_the_bound(clock, ends, Step); });
}

TEST(SshWriteIdle, ZeroIsNone) {
    on_forward([](async::manual_clock& clock, const wi::Ends& ends) { wi::zero_is_none(clock, ends); });
}

TEST(SshWriteIdle, WriteTimeoutEarlierEndsTheWriteUnmarked) {
    on_forward([](async::manual_clock& clock, const wi::Ends& ends) { wi::write_timeout_first(clock, ends); });
}

TEST(SshWriteIdle, AWriteEndedByItsDeadlineLeavesNoPointToTheNext) {
    on_forward([](async::manual_clock& clock, const wi::Ends& ends) { wi::no_point_carried(clock, ends); });
}

// A channel's connection dropped without close() while its writer waits
// for the window under the bound: the SSH connection still holds the
// channel (its table) and keeps it while it lives; once the client is
// closed and let go of, the waiting write ends, and the channel and the
// writer's frame are collected. One timer was made for the wait, holding
// the channel weakly
TEST(SshWriteIdle, AChannelDroppedWhileItsWriterWaitsIsCollected) {
    struct Held {
        net::ssh::client client;
        net::listener listener;
        net::connection outside;
    };
    LocalServer s(forwarding_server());
    tracked_ptr<Held> held = make_tracked<Held>();
    uint16_t port = 0;
    off_frame([&] {
        auto c = net::ssh::client::connect(s.address(), client_options());
        ASSERT_TRUE(c) << text(c.error().message());
        auto l = c->listen(sgcl::string("127.0.0.1:0"));
        ASSERT_TRUE(l) << text(l.error().message());
        held->client = *c;
        held->listener = *l;
        port = l->local_endpoint().port();
    });
    ASSERT_NE(port, 0);
    async::manual_clock clock;
    clock.install();
    {
        wi::ArmCounter counter;
        tracked_ptr<weak_ptr<int>> mark = make_tracked<weak_ptr<int>>();
        weak_ptr<net::detail::ConnImpl> channel;
        uint64_t added = 0;
        off_frame([&] {
            held->outside = forwarded_client(port);
            auto far = held->listener.accept();
            ASSERT_TRUE(far) << text(far.error().message());
            net::detail::ConnectionAccess::impl(*far).set_write_idle(60s);
            channel = weak_ptr<net::detail::ConnImpl>(tracked_ptr<net::detail::ConnImpl>(&net::detail::ConnectionAccess::impl(*far)));
            const int before = wi::arms.load();
            added = async::detail::timers_instance().counts().added;
            async::spawn(wi::parked_writer(*far, mark)).detach();   // 4 MiB: past the channel's window, which the server never adjusts
            ASSERT_TRUE(wi::armed(clock, before));
        });
        EXPECT_EQ(async::detail::timers_instance().counts().added - added, 1u);   // the bound's one timer
        off_frame([&] {
            (void)held->client.close();   // the SSH connection ends: the write's wait woken, the write fails
            (void)held->listener.close();
            held->client = net::ssh::client();
            held->listener = net::listener();
        });
        EXPECT_TRUE(test_wait::eventually([&] {
            settle_heap();
            return channel.expired() && mark->expired();
        }));
        off_frame([&] {
            (void)held->outside.close();
            held->outside = net::connection();
        });
        clock.advance(61s);   // the timer fires into nothing
        wi::settle(clock);
    }
    clock.uninstall();
}
