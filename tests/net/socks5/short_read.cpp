//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::socks5::server's relay and a peer's urgent mark (DESIGN 1436). The
// read after a short one waits without a try only on a connection whose
// protocol turned the switch on (amqp's and nats's clients); a relay never
// does: a TCP read stops short at a peer's urgent mark with no new event
// for the bytes after it (getsockopt(2)), and a relay with the switch on
// would hold those bytes until the peer sent more or closed. The stall
// itself, with the switch on, is NetShortRead_Tests's
// APeersUrgentMarkWithTheSwitchOnAndOff (tests/net/short_read.cpp).
//
// The relay reaches the mark with the bytes after it already there only
// when a backlog lies before the mark: the target fills the way to a client
// that does not read yet (its sends refused and no room for 300 ms), then
// the client reads, and the target sends the urgent byte and "def" while the
// relay drains the backlog. The target's send buffer is small (16 KiB): an
// urgent byte queued behind more than 64 KiB is announced by a clamped
// pointer, and macOS then takes inline bytes out of band (a megabyte before
// the byte lost 11 of them, probed in Python on the loopback). Whether the
// relay's read stopped at the mark with "def" there is the kernel's timing,
// printed, never asserted (RULES pitfall 18); every byte arriving is
// asserted, its read's deadline only the hang net (RULES §7 "Under load").
#include <tests/types.h>
#include <src/net/connection_state.h>
#include <sgcl/net/net.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/socks5_server.h>

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    // A proxy of the module's on the loopback for as long as the object lives
    struct Proxy {
        net::socks5::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Proxy() {
            srv.allow_anonymous = true;   // open: a test of short reads, not of who is served (DESIGN 1465)
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Proxy() {
            srv.close();
            (void)serving.wait();
        }

        sgcl::string address() const {
            return listener.local_endpoint().to_string();
        }
    };

    // A plain blocking listener of the test on the loopback: the target,
    // whose socket sends the urgent byte
    struct RawListener {
        int fd = -1;
        uint16_t port = 0;

        RawListener() {
            fd = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a = {};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            EXPECT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
            EXPECT_EQ(::listen(fd, 4), 0);
            socklen_t len = sizeof a;
            EXPECT_EQ(::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len), 0);
            port = ntohs(a.sin_port);
        }

        ~RawListener() {
            ::close(fd);
        }
    };

    bool writable(int fd, int ms) {
        pollfd p = {fd, POLLOUT, 0};
        return ::poll(&p, 1, ms) == 1;
    }

    // The results of the relay's recv calls from the target (the library's
    // hook, net::detail::socket_recv_test_hook): bytes, -1 would wait
    struct RelayReads {
        static constexpr int Size = 1 << 14;
        std::atomic<uint16_t> port = {0};
        std::atomic<int> count = {0};
        std::atomic<long> results[Size] = {};
    };

    RelayReads& relay_reads() {
        static RelayReads r;
        return r;
    }

    void note(const net::detail::ConnImpl* c, long n) {
        auto& r = relay_reads();
        if (c->remote_endpoint().port() != r.port.load(std::memory_order_relaxed)) {
            return;
        }
        const int i = r.count.fetch_add(1);
        if (i < RelayReads::Size) {
            r.results[i].store(n, std::memory_order_relaxed);
        }
    }

    // The hook set for the test's span, taken away on every way out
    struct Hooked {
        Hooked() {
            net::detail::socket_recv_test_hook.store(&note);
        }

        ~Hooked() {
            net::detail::socket_recv_test_hook.store(nullptr);
        }
    };

    // Whether the relay read "def" right after the read that stopped at the
    // mark, with no would-wait between
    bool read_past_the_mark_at_once() {
        auto& r = relay_reads();
        const int n = std::min(r.count.load(), RelayReads::Size);
        for (int i = 1; i < n; ++i) {
            if (r.results[i].load() == 3 && r.results[i - 1].load() > 0) {
                return true;
            }
        }
        return false;
    }
}

TEST(Socks5ShortRead, ARelayPassesTheBytesAfterAPeersUrgentMarkAtOnce) {
    RawListener target;
    Proxy p;
    relay_reads().port = target.port;
    Hooked hooked;
    int at_once = 0;
    constexpr int Rounds = 3;
    for (int round = 0; round < Rounds; ++round) {
        SCOPED_TRACE(round);
        relay_reads().count = 0;
        auto c = net::socks5::connect(p.address(), sgcl::string("127.0.0.1:" + std::to_string(target.port)));
        ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
        const int t = ::accept(target.fd, nullptr, nullptr);
        ASSERT_GE(t, 0);
        int room = 16384;
        ::setsockopt(t, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
        ::fcntl(t, F_SETFL, ::fcntl(t, F_GETFL) | O_NONBLOCK);
        // the way to the client filled: refused, and no room for 300 ms
        const std::string chunk(65536, char('a' + round));
        size_t sent = 0;
        for (;;) {
            const ssize_t n = ::send(t, chunk.data(), chunk.size(), 0);
            if (n > 0) {
                sent += size_t(n);
            } else if (!writable(t, 300)) {
                break;
            }
        }
        // the client reads; the urgent byte goes as soon as there is room, then "def"
        c->set_read_deadline(sgcl::clock::now() + 60s);   // the hang net only: with the switch on, the relay would hold "def" past it
        vector<byte> buf(sent + 3);
        auto reading = async::spawn([](net::connection c, slice<byte> into) -> async::task<expected<size_t, io::error>> {
            co_return co_await c.async_read_full(into);
        }(*c, buf.as_slice()));
        while (::send(t, "X", 1, MSG_OOB) != 1) {
            ASSERT_TRUE(errno == ENOBUFS || errno == EAGAIN) << errno;
            ASSERT_TRUE(writable(t, 30000));
        }
        while (::send(t, "def", 3, 0) != 3) {
            ASSERT_EQ(errno, EAGAIN);
            ASSERT_TRUE(writable(t, 30000));
        }
        auto r = reading.wait();
        ASSERT_TRUE(r) << std::string(r.error().message().as_string_view());
        ASSERT_EQ(*r, sent + 3);
        const std::string got(reinterpret_cast<const char*>(buf.data()), buf.size());
        EXPECT_EQ(got.find_first_not_of(char('a' + round)), sent);
        EXPECT_EQ(got.substr(sent), "def");   // the urgent byte is out of band: never relayed
        at_once += read_past_the_mark_at_once();
        ::close(t);
        (void)c->close();
    }
    std::printf("relay: %d of %d rounds read the bytes after the mark at once after the read that stopped at it\n", at_once, Rounds);
}
