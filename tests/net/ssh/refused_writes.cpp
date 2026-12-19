//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// SSH's connection where the transport refuses a write at once, the peer
// gone, while a channel's lock is held (DESIGN 1433). Our CLOSE, an EOF, a
// session's exit-status and a window adjust are posted under the channel's
// lock (so that nothing of the channel follows our CLOSE), and post wrote
// them at once when no write was in progress: a write the transport refused
// there ended the connection there (fail_with), which takes every channel's
// lock, the caller's own among them: the worker waited for good, and the
// program for that worker at its exit. Now the failure is run by a task of
// its own. Also client::run, which closed the channel of a refused exec
// under that channel's lock (close_channel takes it first thing).
//
// The transport is the test's own (Refusing): a socket's connection whose
// writes it refuses from the test's word on (EPIPE), its reads left open, so
// that the read loop does not see the end first. The server's side is
// reached through a listener of the test's own over a socket's (Wrapping),
// which hands the server such connections.
#include <tests/net/ssh/helpers.h>
#include <tests/common/refused_start.h>
#include <sgcl/core/thread.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>
#include <src/net/connection_state.h>
#include <src/net/ssh/client_state.h>
#include <src/net/ssh/detail/conn.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <system_error>
#include <vector>

using namespace sgcl_ssh_test;
namespace d = sgcl::net::ssh::detail;

namespace {
    // The test's word to the transports made with it
    struct Gate {
        std::atomic<bool> refuse{false};      // every write refused from now on (EPIPE)
        std::atomic<int> pass{-1};            // -1, or this many more writes pass, the later ones dropped (taken whole, not sent)
        std::atomic<int> dropped{0};          // writes dropped so far
        std::atomic<int> refused{0};          // writes refused so far
        std::atomic<int> started{0};          // the server's sessions begun
        std::atomic<int> ended{0};            // and ended
    };

    // A socket's connection whose writes the test refuses (above)
    class Refusing final : public net::detail::ConnImpl {
    public:
        Refusing(const net::connection& inner, const tracked_ptr<Gate>& gate)
        : _inner(inner)
        , _gate(gate) {
        }

        expected<size_t, io::error> raw_read(span<byte> b) override {
            return in().raw_read(b);
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> b) noexcept override {
            return in().awaited_raw_read(b);
        }

        expected<size_t, io::error> raw_write(span<const byte> data) override {
            if (auto r = look(data)) {
                return *r;
            }
            return in().raw_write(data);
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
            if (auto r = look(data)) {
                co_return *r;
            }
            co_return co_await in().awaited_raw_write(data);
        }

        expected<size_t, io::error> try_raw_write(span<const byte> data) override {
            if (auto r = look(data)) {
                return *r;
            }
            return in().try_raw_write(data);
        }

        expected<void, io::error> close() noexcept override {
            return in().close();
        }

        bool is_closed() const noexcept override {
            return net::detail::ConnectionAccess::impl(_inner).is_closed();
        }

        expected<void, io::error> close_write() override {
            return in().close_write();
        }

        void set_deadline(int dir, time_point t) noexcept override {
            in().set_deadline(dir, t);
        }

        time_point deadline(int dir) const noexcept override {
            return net::detail::ConnectionAccess::impl(_inner).deadline(dir);
        }

        net::endpoint local_endpoint() const noexcept override {
            return _inner.local_endpoint();
        }

        net::endpoint remote_endpoint() const noexcept override {
            return _inner.remote_endpoint();
        }

        string describe() const noexcept override {
            return string("refusing");
        }

    private:
        net::detail::ConnImpl& in() noexcept {
            return net::detail::ConnectionAccess::impl(_inner);
        }

        // The test's word on a write: refused, dropped, or nothing (sent)
        optional<expected<size_t, io::error>> look(span<const byte> data) noexcept {
            if (_gate->refuse.load()) {
                _gate->refused.fetch_add(1);
                return expected<size_t, io::error>(unexpected(net::detail::system_error(EPIPE, "write", string("refusing"))));
            }
            if (_gate->pass.load() == 0) {
                _gate->dropped.fetch_add(1);
                return expected<size_t, io::error>(data.size());
            }
            if (_gate->pass.load() > 0) {
                _gate->pass.fetch_sub(1);
            }
            return nullopt;
        }

        net::connection _inner;
        tracked_ptr<Gate> _gate;
    };

    net::connection refusing(const net::connection& c, const tracked_ptr<Gate>& gate) {
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<Refusing>(c, gate)));
    }

    // A socket's listener whose connections are Refusing ones: the even
    // ones (in the order of their accept) with `even`, the odd ones with
    // `odd`
    class Wrapping final : public net::detail::ListenerImpl {
    public:
        Wrapping(const net::listener& inner, const tracked_ptr<Gate>& even, const tracked_ptr<Gate>& odd)
        : _inner(inner)
        , _even(even)
        , _odd(odd) {
        }

        expected<net::connection, io::error> _block_accept() override {
            auto c = _inner.accept();
            if (!c) {
                return c;
            }
            return wrap(*c);
        }

        async::task<expected<net::connection, io::error>> _co_accept() noexcept override {
            auto c = co_await _inner.async_accept();
            if (!c) {
                co_return c;
            }
            co_return wrap(*c);
        }

        expected<void, io::error> close() noexcept override {
            _closed.store(true);
            return _inner.close();
        }

        bool is_closed() const noexcept override {
            return _closed.load();
        }

        net::endpoint local_endpoint() const noexcept override {
            return _inner.local_endpoint();
        }

        string describe() const noexcept override {
            return string("wrapping");
        }

    private:
        net::connection wrap(const net::connection& c) {
            return refusing(c, _accepted.fetch_add(1) % 2 == 0 ? _even : _odd);
        }

        net::listener _inner;
        tracked_ptr<Gate> _even;
        tracked_ptr<Gate> _odd;
        std::atomic<size_t> _accepted{0};
        std::atomic<bool> _closed{false};
    };

    // A session that reads its input to the end, counted
    async::task<> until_eof(tracked_ptr<Gate> gate, net::ssh::server_session s) {
        gate->started.fetch_add(1);
        (void)co_await s.input().async_read_all();
        gate->ended.fetch_add(1);
    }

    net::ssh::server reading_server(const tracked_ptr<Gate>& gate, bool forwarding = false) {
        net::ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return true; };
        if (forwarding) {
            srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        }
        srv.handle([gate](net::ssh::server_session s) -> async::task<> {   // no coroutine itself (pitfall 26)
            return until_eof(gate, s);
        });
        return srv;
    }

    // The module's server on a Wrapping listener of 127.0.0.1
    struct WrappedServer {
        net::ssh::server srv;
        net::listener l;
        uint16_t port = 0;

        WrappedServer(net::ssh::server s, const tracked_ptr<Gate>& even, const tracked_ptr<Gate>& odd)
        : srv(s) {
            auto inner = net::tcp::listen("127.0.0.1:0");
            port = inner->local_endpoint().port();
            l = net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(make_tracked<Wrapping>(*inner, even, odd)));
            async::go(serve_task(srv, l));
        }

        WrappedServer(const WrappedServer&) = delete;

        ~WrappedServer() {
            srv.close();
            (void)l.close();
        }

        sgcl::string address() const {
            return sgcl::string("127.0.0.1:" + std::to_string(port));
        }
    };

    // A client over a Refusing transport of `gate`
    expected<net::ssh::client, io::error> refusing_client(const sgcl::string& address, const tracked_ptr<Gate>& gate) {
        auto t = net::tcp::connect(address);
        if (!t) {
            return unexpected(t.error());
        }
        return net::ssh::client::async_connect(refusing(*t, gate), client_options()).wait();
    }

    async::task<bool> ends(net::ssh::client c) {
        (void)co_await c.async_wait();
        co_return true;
    }
}

// The client's side: the session's close posts our CLOSE under the
// channel's lock, the transport refuses its write at once. On the tip the
// worker waited for the channel's lock for good, the connection never
// ended, and the program never exited
TEST(SshRefusedWrites, OurCloseWhoseWriteIsRefusedEndsTheConnection) {
    tracked_ptr<Gate> server_gate = make_tracked<Gate>();
    WrappedServer srv(reading_server(server_gate), server_gate, server_gate);
    tracked_ptr<Gate> gate = make_tracked<Gate>();
    auto c = refusing_client(srv.address(), gate);
    ASSERT_TRUE(c) << text(c.error().message());
    auto s = c->open_session();
    ASSERT_TRUE(s) << text(s.error().message());
    ASSERT_TRUE(s->exec(sgcl::string("x")));
    auto end = async::spawn(ends(*c));
    gate->refuse = true;
    (void)s->close();
    EXPECT_TRUE(test_wait::eventually([&] { return end.done(); }, std::chrono::seconds(20))) << "the connection did not end after its write was refused";
    EXPECT_GE(gate->refused.load(), 1) << "no write was refused: the case was not reached";
    if (end.done()) {
        EXPECT_TRUE(end.wait());
    }
    (void)c->close();
}

// The server's side: the session's handler returns, the end of its channel
// written over a transport that refuses it. This one passed on the tip too:
// what it observes (the client's end, which the transport's close before
// the end's walk already gives, and the handler's end at its EOF, before
// the refused write) does not wait for that walk; kept as the server's end
// over refused writes, the shape itself being the next test's
TEST(SshRefusedWrites, ASessionsEndWhoseWriteIsRefusedEndsTheConnection) {
    tracked_ptr<Gate> server_gate = make_tracked<Gate>();
    WrappedServer srv(reading_server(server_gate), server_gate, server_gate);
    auto c = net::ssh::client::connect(srv.address(), client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    auto s = c->open_session();
    ASSERT_TRUE(s) << text(s.error().message());
    ASSERT_TRUE(s->exec(sgcl::string("x")));
    ASSERT_TRUE(test_wait::eventually([&] { return server_gate->started.load() == 1; }));
    auto end = async::spawn(ends(*c));
    server_gate->refuse = true;
    ASSERT_TRUE(s->close_input());   // the handler's input ends, the handler returns
    EXPECT_TRUE(test_wait::eventually([&] { return end.done(); }, std::chrono::seconds(20))) << "the server's connection did not end after its write was refused";
    EXPECT_GE(server_gate->refused.load(), 1) << "no write was refused: the case was not reached";
    EXPECT_TRUE(test_wait::eventually([&] { return server_gate->ended.load() == 1; }));
    if (end.done()) {
        EXPECT_TRUE(end.wait());
    }
    (void)c->close();
}

// The server's side, the shape itself: the session's handler reads its
// input, and once it has read half of its window (1 MiB of the 2 MiB a
// channel opens with) the server posts its window adjust under the
// channel's lock, the transport refusing the write. On the tip the server's
// worker waited for good after it closed the transport, and the session's
// handler was never woken
TEST(SshRefusedWrites, AServersWindowAdjustWhoseWriteIsRefusedEndsTheConnection) {
    tracked_ptr<Gate> server_gate = make_tracked<Gate>();
    WrappedServer srv(reading_server(server_gate), server_gate, server_gate);
    auto c = net::ssh::client::connect(srv.address(), client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    auto s = c->open_session();
    ASSERT_TRUE(s) << text(s.error().message());
    ASSERT_TRUE(s->exec(sgcl::string("x")));
    ASSERT_TRUE(test_wait::eventually([&] { return server_gate->started.load() == 1; }));
    auto end = async::spawn(ends(*c));
    server_gate->refuse = true;
    // the server's whole window: the adjust falls due at its half, and the
    // write waits for it past the window (it ends with the connection)
    sgcl::vector<byte> block(2 * 1024 * 1024, byte('x'));
    auto w = async::spawn(s->input().async_write(block.as_slice()));
    EXPECT_TRUE(test_wait::eventually([&] { return end.done(); }, std::chrono::seconds(20))) << "the server's connection did not end after its window adjust was refused";
    EXPECT_GE(server_gate->refused.load(), 1) << "no write was refused: the case was not reached";
    // the handler's read woken by the end's walk over the channels; on the
    // tip the transport was closed (so the client saw the end) but the walk
    // waited for the channel's lock its own caller held, and the handler
    // never ended
    EXPECT_TRUE(test_wait::eventually([&] { return server_gate->ended.load() == 1; }, std::chrono::seconds(20))) << "the server's session never ended: its worker waited for the channel's lock";
    if (end.done()) {
        EXPECT_TRUE(end.wait());
    }
    EXPECT_TRUE(test_wait::eventually([&] { return w.done(); })) << "the write did not end with the connection";
    (void)c->close();
}

// Our EOF on a program's thread (a dialed connection's close_write:
// eof_soon) whose write is refused while the workers cannot start (rule 5
// of async): the task that ends the connection is queued and its refused
// start thrown; the first error is the refused write's, the channel's
// write lock is let go of (post's throw left it held for good before), and
// the connection ends at the workers' next start
TEST(SshRefusedWrites, AnEofRefusedWhereTheWorkersCannotStartEndsTheConnectionAtTheirStart) {
    tracked_ptr<Gate> server_gate = make_tracked<Gate>();
    WrappedServer srv(reading_server(server_gate, true), server_gate, server_gate);
    EchoServer echo;
    tracked_ptr<Gate> gate = make_tracked<Gate>();
    auto c = refusing_client(srv.address(), gate);
    ASSERT_TRUE(c) << text(c.error().message());
    auto one = c->dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
    ASSERT_TRUE(one) << text(one.error().message());
    auto conn = d::ClientAccess::conn(*c);
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        gate->refuse = true;
        try {
            (void)one->close_write();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the task queued, its refused start thrown
        }
        EXPECT_GE(gate->refused.load(), 1) << "no write was refused: the case was not reached";
        EXPECT_FALSE(conn->failed.load()) << "the connection ended on the caller's stack";
        EXPECT_EQ(conn->current_error().code(), std::errc::broken_pipe) << text(conn->current_error().message());
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return conn->failed.load(); })) << "the queued task never ended the connection";
    EXPECT_EQ(conn->current_error().code(), std::errc::broken_pipe) << "the first error kept";
    auto w = async::spawn(one->async_write(sgcl::string("after")));
    EXPECT_TRUE(test_wait::eventually([&] { return w.done(); })) << "the channel's write lock was held for good";
    if (w.done()) {
        EXPECT_FALSE(w.wait());
    }
    (void)c->close();
    async::scheduler::stop();
}

// client::run, the command refused (CHANNEL_FAILURE for its exec): the
// channel is closed after run's lock on it; on the tip run closed it under
// that lock, and close_channel waited for it for good. The client's
// transport sends run's CHANNEL_OPEN and drops what follows it (the exec
// and the EOF: the server never answers), and the test hands the client a
// refusal of its own, as the read loop would
TEST(SshRefusedWrites, ARunWhoseCommandIsRefusedReturnsTheRefusal) {
    tracked_ptr<Gate> server_gate = make_tracked<Gate>();
    WrappedServer srv(reading_server(server_gate), server_gate, server_gate);
    tracked_ptr<Gate> gate = make_tracked<Gate>();
    auto c = refusing_client(srv.address(), gate);
    ASSERT_TRUE(c) << text(c.error().message());
    gate->pass = 1;   // the CHANNEL_OPEN goes, the rest is dropped
    auto run = async::spawn(c->async_run(sgcl::string("x")));
    ASSERT_TRUE(test_wait::eventually([&] { return gate->dropped.load() >= 1; })) << "the exec was never written";
    // CHANNEL_FAILURE (RFC 4254 §5.4) for the first channel, 0: run's
    // session, whose exec waits for its answer
    const uint8_t failure[5] = {d::MsgChannelFailure, 0, 0, 0, 0};
    EXPECT_FALSE(d::ClientAccess::conn(*c)->dispatch(failure, sizeof failure));
    EXPECT_TRUE(test_wait::eventually([&] { return run.done(); }, std::chrono::seconds(20))) << "run did not return after its command was refused";
    if (run.done()) {
        auto r = run.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::ssh_request_refused) << text(r.error().message());
    }
    EXPECT_EQ(server_gate->started.load(), 0) << "the exec reached the server";
    (void)c->close();
}

// Many connections and channels at once (more connections than the
// machine's cores), closes racing refused writes on both sides and the
// connections' own closes: every connection ends, every session of the
// server ends, every thread returns (RULES §7, a concurrent path changed)
TEST(SshRefusedWrites, ManyConnectionsClosingWhileTheirWritesAreRefusedAllEnd) {
    constexpr int Conns = 32;
    constexpr int Sessions = 3;
    tracked_ptr<Gate> server_even = make_tracked<Gate>();   // refused once every client is ready
    tracked_ptr<Gate> server_odd = make_tracked<Gate>();    // never refused
    tracked_ptr<Gate> counts = make_tracked<Gate>();        // the server's sessions, begun and ended
    net::ssh::server inner = reading_server(counts);
    inner.max_startups_per_address = Conns;   // every client from 127.0.0.1 at once (the default 10 refuses the rest)
    WrappedServer srv(inner, server_even, server_odd);
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> ended{0};
    std::atomic<int> setup_failed{0};
    std::vector<sgcl::thread> threads;
    threads.reserve(Conns);
    const sgcl::string address = srv.address();
    for (int i = 0; i < Conns; ++i) {
        threads.emplace_back([i, address, &ready, &go, &ended, &setup_failed] {
            tracked_ptr<Gate> gate = make_tracked<Gate>();
            auto c = refusing_client(address, gate);
            if (!c) {
                setup_failed.fetch_add(1);
                ready.fetch_add(1);
                return;
            }
            sgcl::vector<net::ssh::session> ss;
            for (int k = 0; k < Sessions; ++k) {
                auto s = c->open_session();
                if (!s || !s->exec(sgcl::string("x"))) {
                    setup_failed.fetch_add(1);
                    break;
                }
                ss.push_back(*s);
            }
            ready.fetch_add(1);
            while (!go.load()) {
                std::this_thread::yield();
            }
            switch (i % 4) {
                case 0:   // our CLOSEs, refused
                    gate->refuse = true;
                    for (auto& s : ss) {
                        (void)s.close();
                    }
                    break;
                case 1:   // our EOFs: the server's sessions end, their ends refused where the server refuses
                    for (auto& s : ss) {
                        (void)s.close_input();
                    }
                    // each session's end (the server's close, or the
                    // connection's where the server's writes are refused),
                    // then the connection's own close: a connection whose
                    // server is not refused does not end by itself
                    for (auto& s : ss) {
                        (void)s.wait();
                    }
                    (void)c->close();
                    break;
                case 2:   // the sessions' closes racing the connection's
                    for (auto& s : ss) {
                        (void)s.close();
                    }
                    (void)c->close();
                    break;
                default:   // our EOFs, refused
                    gate->refuse = true;
                    for (auto& s : ss) {
                        (void)s.close_input();
                    }
                    break;
            }
            ss.clear();
            auto end = async::spawn(ends(*c));
            if (!test_wait::eventually([&] { return end.done(); }, std::chrono::seconds(30))) {
                (void)c->close();   // the net: the count tells
                (void)test_wait::eventually([&] { return end.done(); }, std::chrono::seconds(30));
                return;
            }
            ended.fetch_add(1);
            (void)c->close();
        });
    }
    ASSERT_TRUE(test_wait::eventually([&] { return ready.load() == Conns; }, std::chrono::seconds(60)));
    server_even->refuse = true;   // the server's writes refused on every other connection
    go = true;
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(setup_failed.load(), 0);
    EXPECT_EQ(ended.load(), Conns) << "a connection did not end within its net";
    // every session of the server ended (its input's end, or the connection's)
    EXPECT_TRUE(test_wait::eventually([&] { return counts->ended.load() == counts->started.load(); })) << counts->ended.load() << " of " << counts->started.load();
    EXPECT_EQ(counts->started.load(), Conns * Sessions);
}
