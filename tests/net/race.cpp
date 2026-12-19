//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: the race of a close with an operation in progress (detail/fd.h). A
// task reads a connection a byte at a time, its data all 'A'; another
// thread closes the connection and at once opens new socket pairs with 'B'
// waiting in both directions, so that the number just given back is taken
// again. A read on a stale number would return a 'B'. Ten thousand rounds;
// run under the thread sanitizer as well. The close that leaves the
// ::close to the last operation is what makes it pass: with a ::close made
// by close() itself, the reads see a 'B' (checked by mutation).
#include <tests/types.h>
#include <sgcl/net/net.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

using namespace sgcl::net;
using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    // A connection over one end of a socket pair, as the module makes one
    net::connection wrap(int fd) {
        net::detail::prepare_socket(fd);
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
    }

    struct Round {
        std::atomic<size_t> foreign = {0};   // bytes read that were not the connection's
        std::atomic<size_t> read = {0};
    };

    task<> read_until_closed(net::connection c, Round* round) {
        sgcl::vector<byte> b(1);   // an async read keeps its buffer: a managed one
        for (;;) {
            auto r = co_await c.async_read(b.as_slice());
            if (!r || *r == 0) {
                co_return;
            }
            round->read.fetch_add(1, std::memory_order_relaxed);
            if (b[0] != byte('A')) {
                round->foreign.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    void fill(int fd, char c, size_t n) {
        std::vector<char> data(n, c);
        size_t done = 0;
        while (done < n) {
            ssize_t w = ::send(fd, data.data() + done, n - done, 0);
            if (w <= 0) {
                break;
            }
            done += size_t(w);
        }
    }
}

// Each round waits for the reader's first byte before the close, so that
// the close lands inside the reader's loop (between two reads, in one, or
// in the wait after the data ran out) by construction, not by luck: at
// 7f3242fcf the round closed after 0 to 63 yields from the spawn, and in the
// stage close's run under the thread sanitizer no reader of the 10 000 had
// read a byte by then (0 reads: a read begun after the close is refused as
// closed, TheLastOperationCloses below); the old count of closes before the
// last byte took those rounds for closes inside the reads
TEST(NetRace_Tests, CloseAgainstAReadInProgress) {
    const int rounds = 10000;
    size_t foreign = 0, read = 0;
    for (int i = 0; i < rounds; ++i) {
        int a[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, a), 0);
        fill(a[0], 'A', 512);   // enough for the reader to be inside its loop when the close comes
        net::connection c = wrap(a[1]);
        Round round;
        auto reader = spawn(read_until_closed(c, &round));
        const auto net_end = std::chrono::steady_clock::now() + std::chrono::seconds(30);   // a net, never the measure
        while (round.read.load(std::memory_order_relaxed) == 0 && std::chrono::steady_clock::now() < net_end) {
            std::this_thread::yield();
        }
        const bool began = round.read.load() > 0;
        EXPECT_TRUE(began) << "round " << i << ": the reader read nothing within 30 s";
        for (int spin = 0; spin < (i % 64); ++spin) {
            std::this_thread::yield();
        }
        c.close();
        int fresh[4][2];
        for (auto& p : fresh) {   // the numbers taken again, 'B' waiting at every end
            ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
            fill(p[0], 'B', 64);
            fill(p[1], 'B', 64);
        }
        reader.wait();
        foreign += round.foreign;
        read += round.read;
        for (auto& p : fresh) {
            ::close(p[0]);
            ::close(p[1]);
        }
        ::close(a[0]);
        if (!began) {
            break;   // the round ended and cleaned up; the failure is reported
        }
    }
    EXPECT_EQ(foreign, 0u);
    EXPECT_GE(read, size_t(rounds));   // every round's close came after a read: inside the reader's loop
}

// The mechanism itself, without a race to win: an operation in progress
// keeps the number the descriptor's across a close, no operation starts
// after it, and the last one to end gives the number back
TEST(NetRace_Tests, TheLastOperationCloses) {
    struct Holder {
        explicit Holder(int fd)
        : d(fd) {
        }

        net::detail::Descriptor d;
    };
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    tracked_ptr<Holder> h = make_tracked<Holder>(p[1]);
    {
        net::detail::Operation first(h->d);
        ASSERT_TRUE(first);
        net::detail::Operation second(h->d);
        ASSERT_TRUE(second);
        int closed = -1;
        std::thread([&] { closed = h->d.close(); }).join();   // from another thread, while two run
        EXPECT_EQ(closed, 0);
        EXPECT_TRUE(h->d.closing());
        EXPECT_NE(::fcntl(p[1], F_GETFD), -1);                 // still open: the operations hold it
        int other = ::dup(0);
        EXPECT_NE(other, p[1]);                                // so the number is not given to another
        ::close(other);
        net::detail::Operation late(h->d);
        EXPECT_FALSE(late);                                    // nothing starts after the close
        EXPECT_EQ(h->d.close(), 0);                            // a second close: nothing
    }
    errno = 0;
    EXPECT_EQ(::fcntl(p[1], F_GETFD), -1);                     // the last one out closed it
    EXPECT_EQ(errno, EBADF);
    ::close(p[0]);
}

// The same from a thread in the blocking form, the close from a task
TEST(NetRace_Tests, CloseFromATaskAgainstABlockingRead) {
    const int rounds = 2000;
    size_t foreign = 0;
    for (int i = 0; i < rounds; ++i) {
        int a[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, a), 0);
        fill(a[0], 'A', 256);
        net::connection c = wrap(a[1]);
        std::atomic<size_t> bad = 0;
        std::thread reader([&] {
            byte b[1];
            for (;;) {
                auto r = c.read(b);
                if (!r || *r == 0) {
                    return;
                }
                if (b[0] != byte('A')) {
                    ++bad;
                }
            }
        });
        spawn([](net::connection c, int spins) -> task<> {
            for (int s = 0; s < spins; ++s) {
                std::this_thread::yield();
            }
            (void)c.close();
            co_return;
        }(c, i % 32)).wait();
        int fresh[4][2];
        for (auto& p : fresh) {
            ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
            fill(p[0], 'B', 64);
            fill(p[1], 'B', 64);
        }
        ::close(a[0]);   // the reader that is still waiting sees the end
        reader.join();
        foreign += bad;
        for (auto& p : fresh) {
            ::close(p[0]);
            ::close(p[1]);
        }
    }
    EXPECT_EQ(foreign, 0u);
}
