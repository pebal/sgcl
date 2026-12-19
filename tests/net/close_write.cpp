//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// connection::async_close_write, the task form of close_write (DESIGN 1234,
// fix round 1): over a socket, the pair in memory and TLS the peer reads
// what was written and then the end of the stream, and this end still
// reads; a closed connection answers io::errc::closed, as close_write does;
// a second call answers as the thread's second call does. Over TLS whose
// socket is full and whose peer reads nothing, the close_notify waits no
// longer than the write deadline the program set, or 5 s without one (the
// bound of src/net/tls/detail/impl_state.h, CloseWriteBound), and the
// deadline is left as it was. The empty handle's throw is in
// tests/net/empty_handles.cpp; the library's sites that call it in a task in
// tests/net/blocking_in_task.cpp.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <tests/source_root.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>
// the library's own state the test fills the socket through (src/, never installed)
#include <src/net/connection_state.h>

#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    std::string slurp(const char* name) {
        std::ifstream in((source_root() / "tests/net/tls_testdata" / name).string());
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    struct Ends {
        net::connection a, b;
    };

    // A stream socket pair of the system (AF_UNIX: no window of TCP's that
    // the kernel opens or grows on its own) with buffers of 8 KB, each end a
    // socket connection of the library (as in tests/net/blocking_in_task.cpp)
    net::connection socket_end(int fd) {
        int bytes = 8192;
        ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof bytes);
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof bytes);
        net::detail::prepare_socket(fd);
        return net::detail::ConnectionAccess::make(
            tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
    }

    // Two ends of a TLS connection over that pair, ours on both sides
    Ends tls_pair() {
        int fds[2];
        EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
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
        EXPECT_TRUE(c.has_value());
        EXPECT_TRUE(accepted);
        return Ends{accepted, c ? *c : net::connection()};   // a: the server's end, b: the client's
    }

    Ends tcp_pair() {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        auto c = net::tcp::connect(l->local_endpoint());
        auto s = l->accept();
        (void)l->close();
        EXPECT_TRUE(c.has_value());
        EXPECT_TRUE(s.has_value());
        return Ends{s ? *s : net::connection(), c ? *c : net::connection()};
    }

    Ends memory_pair() {
        auto [a, b] = net::connection::in_memory();
        return Ends{a, b};
    }

    enum class Kind { tcp, memory, tls };

    Ends pair_of(Kind k) {
        return k == Kind::tcp ? tcp_pair() : k == Kind::memory ? memory_pair() : tls_pair();
    }

    const char* name_of(Kind k) {
        return k == Kind::tcp ? "tcp" : k == Kind::memory ? "memory" : "tls";
    }

    async::task<expected<void, io::error>> close_write_in_a_task(net::connection c) {
        co_return co_await c.async_close_write();
    }

    // Everything the end reads up to the end of its stream
    std::string read_to_end(const net::connection& c) {
        std::string got;
        char b[256];
        for (;;) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
            if (!n || *n == 0) {
                return got;
            }
            got.append(b, *n);
        }
    }

    // The end's socket filled with records its peer does not read (as in
    // tests/net/blocking_in_task.cpp)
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
}

TEST(NetCloseWrite_Tests, ThePeerReadsTheBytesThenTheEndAndThisEndStillReads) {
    for (Kind k : {Kind::tcp, Kind::memory, Kind::tls}) {
        SCOPED_TRACE(name_of(k));
        Ends e = pair_of(k);
        ASSERT_TRUE(e.a && e.b);
        // a task writes and ends its half (a pair in memory takes a write only as the peer reads)
        auto writer = async::spawn([a = e.a]() -> async::task<expected<void, io::error>> {
            if (auto w = co_await a.async_write(sgcl::string("abc")); !w) {
                co_return unexpected(w.error());
            }
            co_return co_await a.async_close_write();
        });
        EXPECT_EQ(read_to_end(e.b), "abc");
        auto r = writer.wait();
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_FALSE(e.a.write("x"));   // the writing half ended
        auto other = async::spawn([b = e.b]() -> async::task<bool> {
            co_return (bool)co_await b.async_write(sgcl::string("z"));   // the other half goes on
        });
        char c = 0;
        auto n = e.a.read(span<byte>(reinterpret_cast<byte*>(&c), 1));
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 1u);
        EXPECT_EQ(c, 'z');
        EXPECT_TRUE(other.wait());
        (void)e.a.close();
        (void)e.b.close();
    }
}

TEST(NetCloseWrite_Tests, AClosedConnectionAnswersClosed) {
    for (Kind k : {Kind::tcp, Kind::memory, Kind::tls}) {
        SCOPED_TRACE(name_of(k));
        Ends e = pair_of(k);
        ASSERT_TRUE(e.a.close());
        auto r = async::spawn(close_write_in_a_task(e.a)).wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), io::make_error_code(io::errc::closed));
        auto t = e.a.close_write();   // the thread's form answers the same
        ASSERT_FALSE(t);
        EXPECT_EQ(t.error().code(), io::make_error_code(io::errc::closed));
        (void)e.b.close();
    }
}

// A second call answers as the thread's second call does, on a pair of the
// same kind; neither waits
TEST(NetCloseWrite_Tests, ASecondCallAnswersAsTheThreadsSecondCall) {
    for (Kind k : {Kind::tcp, Kind::memory, Kind::tls}) {
        SCOPED_TRACE(name_of(k));
        Ends task_side = pair_of(k);
        Ends thread_side = pair_of(k);
        ASSERT_TRUE(async::spawn(close_write_in_a_task(task_side.a)).wait());
        ASSERT_TRUE(thread_side.a.close_write());
        auto second = async::spawn(close_write_in_a_task(task_side.a)).wait();
        auto thread_second = thread_side.a.close_write();
        EXPECT_EQ(bool(second), bool(thread_second));
        if (!second && !thread_second) {
            EXPECT_EQ(second.error().code(), thread_second.error().code());
        }
        EXPECT_EQ(read_to_end(task_side.b), "");
        EXPECT_EQ(read_to_end(thread_side.b), "");
        for (Ends* e : {&task_side, &thread_side}) {
            (void)e->a.close();
            (void)e->b.close();
        }
    }
}

// TLS whose socket is full and whose peer reads nothing: the program's
// write deadline ends the wait for the close_notify, which the call leaves
// as it was; the read half goes on
TEST(NetCloseWrite_Tests, OverAFullTlsSocketTheWriteDeadlineEndsTheWait) {
    Ends e = tls_pair();
    ASSERT_TRUE(e.a && e.b);
    ASSERT_GT(fill(e.a), 0u);
    const time_point by = sgcl::clock::now() + 100ms;
    e.a.set_write_deadline(by);
    auto r = async::spawn(close_write_in_a_task(e.a)).wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout()) << r.error().message();
    EXPECT_EQ(e.a.write_deadline(), by);
    ASSERT_TRUE(e.b.write("y"));
    char c = 0;
    auto n = e.a.read(span<byte>(reinterpret_cast<byte*>(&c), 1));
    ASSERT_TRUE(n);
    EXPECT_EQ(c, 'y');
    (void)e.a.close();
    (void)e.b.close();
}

// Without a deadline of the program's the wait ends at the library's bound
// (5 s), and the connection is left with no write deadline, as it was
TEST(NetCloseWrite_Tests, OverAFullTlsSocketWithoutADeadlineTheBoundEndsTheWait) {
    Ends e = tls_pair();
    ASSERT_TRUE(e.a && e.b);
    ASSERT_GT(fill(e.a), 0u);
    ASSERT_EQ(e.a.write_deadline(), time_point());
    auto r = async::spawn(close_write_in_a_task(e.a)).wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout()) << r.error().message();
    EXPECT_EQ(e.a.write_deadline(), time_point());
    (void)e.a.close();
    (void)e.b.close();
}

