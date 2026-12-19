//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A connection's synchronous read in a task (DESIGN 1234): the read finds no
// byte, and its wait for readiness, io::detail::Descriptor::wait, parks the
// thread. On a worker that takes the worker from every other task, the
// writer among them: in a pool of one worker the read never ends. A build
// with assertions says so at the wait; a task writes
// `co_await c.async_read(b)`. On the code before the assertion the child
// holds its one worker for good, and the net below ends it with a line the
// pattern does not match, so the test fails rather than hangs. A build
// without assertions (NDEBUG) checks nothing: the test says so and is
// skipped. A thread's read waits as before (NetSocket_Tests and the
// boundary tests of NetSocketBounds_Tests read on the test's thread).
//
// The library's own coroutines that end a writing half (the relay of a
// tunnel, the HTTP/1 server's lingering close, HTTP/2's pumps) did it by
// the thread's close_write(): over TLS its close_notify waits while the
// socket's send buffer is full, on the worker (the review of package 1234,
// D1). Each site now awaits connection::async_close_write. Two sites are
// driven here as the library calls them, over a TLS end whose socket is
// full and whose peer reads nothing yet, in a pool of one worker: a ticker
// task must go on ticking while the site's task waits (the count, not the
// time, is the check: on the code before, the worker was held and the
// ticker stood still until the peer read; in a build with assertions the
// wait asserted), then the peer reads every byte sent and the end of the
// stream (the close_notify written).
#include <tests/types.h>
#include <tests/source_root.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>
// the library's own sites and states the test drives (src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/detail/relay.h>
#include <src/net/http/detail/server_state.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

#ifdef NDEBUG
    constexpr bool assertions = false;
#else
    constexpr bool assertions = true;
#endif

    void one_worker_and_a_net() {
        std::thread([] {
            std::this_thread::sleep_for(20s);
            std::fputs("the task held the one worker: nothing asserted\n", stderr);
            std::_Exit(3);
        }).detach();
        async::scheduler::set_workers(1);
    }

    std::string slurp(const char* name) {
        std::ifstream in((source_root() / "tests/net/tls_testdata" / name).string());
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // Two ends of a TLS connection
    struct TlsPair {
        net::connection client, server;
    };

    // A stream socket pair of the system (AF_UNIX: no window of TCP's that
    // the kernel opens or grows on its own) with buffers of 8 KB, each end a
    // socket connection of the library
    net::connection socket_end(int fd) {
        int bytes = 8192;
        ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof bytes);
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof bytes);
        net::detail::prepare_socket(fd);
        return net::detail::ConnectionAccess::make(
            tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
    }

    // Two ends of a TLS connection over that pair, ours on both sides: a
    // peer that reads nothing leaves the other end's buffers full for good
    TlsPair tls_pair() {
        int fds[2];
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
            return {};
        }
        net::connection raw_server = socket_end(fds[0]);
        net::connection raw_client = socket_end(fds[1]);
        net::tls::config scfg;
        scfg.identities = {net::tls::identity(sgcl::string(slurp("ecdsa.pem")), sgcl::string(slurp("ecdsa.key")).as_span())};
        net::connection accepted;
        std::thread t([&] {
            if (auto s = net::tls::server(raw_server, scfg)) {
                accepted = *s;
            }
        });
        net::tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp("ca.pem")));
        ccfg.server_name = sgcl::string("localhost");
        auto c = net::tls::client(raw_client, ccfg);
        t.join();
        return TlsPair{c ? *c : net::connection(), accepted};
    }

    // The end's socket filled with records its peer does not read: tries,
    // 10 ms apart once the socket takes less than a try, until 50 in a row
    // took nothing; the bytes taken, 0 on a failure
    size_t fill(const net::connection& end) {
        std::vector<byte> chunk(1024, byte(7));   // a record smaller than the socket's buffers
        size_t total = 0;
        int idle = 0;
        while (idle < 50) {
            auto w = net::detail::ConnectionAccess::impl(end).try_raw_write(span<const byte>(chunk.data(), chunk.size()));
            if (!w) {
                return 0;
            }
            total += *w;
            idle = *w == 0 ? idle + 1 : 0;
            if (*w < chunk.size()) {
                std::this_thread::sleep_for(10ms);
            }
        }
        return total;
    }

    // A site of the library run in a task over the server end of a TLS
    // pair whose socket is full, in a pool of one worker; 0 when a ticker
    // ran 20 times while the site waited for its peer, and the peer then
    // read every byte the tries reported taken (and the rest of the record
    // a try took in part) and the end of the stream. The figures go to stderr
    template<class Site>
    int a_site_over_a_full_tls_socket(Site site) {
        one_worker_and_a_net();
        TlsPair p = tls_pair();
        if (!p.client || !p.server) {
            return 10;
        }
        const size_t filled = fill(p.server);
        if (filled == 0) {
            return 11;
        }
        std::atomic<long> ticks = 0;
        std::atomic<bool> stop = false;
        std::atomic<bool> finished = false;
        auto ticker = async::spawn([&ticks, &stop]() -> async::task<> {
            while (!stop.load()) {
                co_await async::sleep(1ms);
                ticks.fetch_add(1);
            }
        });
        auto job = async::spawn([site, s = p.server, &finished]() -> async::task<> {
            co_await site(s);
            finished.store(true);
        });
        // this thread is no worker: it waits for 20 ticks, the site's end or
        // the net of 10 s (where the worker is held, the ticks stay 0)
        const auto net_at = std::chrono::steady_clock::now() + 10s;
        while (ticks.load() < 20 && !finished.load() && std::chrono::steady_clock::now() < net_at) {
            std::this_thread::sleep_for(1ms);
        }
        const long ticks_while_waiting = ticks.load();
        const bool waiting = !finished.load();
        size_t got = 0;
        bool end = false;
        std::vector<byte> b(65536);
        for (;;) {
            auto n = p.client.read(span<byte>(b.data(), b.size()));
            if (!n) {
                std::fprintf(stderr, "the peer's read failed: %s\n", n.error().message().c_str());
                break;
            }
            if (*n == 0) {
                end = true;
                break;
            }
            got += *n;
        }
        job.wait();
        stop.store(true);
        ticker.wait();
        (void)p.client.close();
        (void)p.server.close();
        std::fprintf(stderr, "ticks while the site waited %ld (waiting %d), bytes %zu of %zu, end %d\n", ticks_while_waiting, int(waiting),
                     got, filled, int(end));
        if (ticks_while_waiting < 20 || !waiting) {
            return 1;
        }
        return got >= filled && end ? 0 : 2;   // more: a try the socket took in part kept its whole record, sent later
    }
}

// The relay of a tunnel (socks5's server, the reverse proxy's CONNECT):
// its source ends at once, so the pump goes straight to its end, the
// writing half of the TLS side ended
TEST(NetBlockingInTask_DeathTest, ARelaysEndOverAFullTlsSocketHoldsNoWorker) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        std::_Exit(a_site_over_a_full_tls_socket([](net::connection to) -> async::task<> {
            auto [from, other] = net::connection::in_memory();
            (void)other.close_write();   // the source's end of the stream
            co_await net::detail::relay_pump(from, to, duration::zero(), net::detail::relay_activity());
        }));
    }, testing::ExitedWithCode(0), "");
}

// The HTTP/1 server's lingering close: the writing half ended, then what
// the client still sends read and dropped for half a second
TEST(NetBlockingInTask_DeathTest, ALingeringCloseOverAFullTlsSocketHoldsNoWorker) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        std::_Exit(a_site_over_a_full_tls_socket([](net::connection c) -> async::task<> {
            co_await net::http::detail::linger(c);
        }));
    }, testing::ExitedWithCode(0), "");
}

TEST(NetBlockingInTask_DeathTest, AConnectionsReadInATaskAsserts) {
    if (!assertions) {
        GTEST_SKIP() << "a build without assertions (NDEBUG): the wait for readiness asserts nothing, as before";
    }
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        auto l = net::tcp::listen("127.0.0.1:0");
        auto client = net::tcp::connect(l->local_endpoint());
        auto server = l->accept();
        net::connection c = *client;
        net::connection s = *server;
        auto writer = async::spawn([s]() -> async::task<> {
            co_await async::sleep(20ms);
            (void)co_await s.async_write(sgcl::string("x"));
        });
        auto reader = async::spawn([c]() -> async::task<size_t> {
            byte b[1];
            auto n = c.read(span<byte>(b));   // no byte yet: the wait for readiness
            co_return n ? *n : 0;
        });
        (void)reader.wait();
        writer.wait();
    }, "a blocking call on a descriptor blocks the worker: co_await its async_ form from a task");
}
