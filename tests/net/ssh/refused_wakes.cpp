//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The wakes of SSH where the workers cannot start (DESIGN 1130): a channel's
// close() and set_deadline() as a net::connection are noexcept, and woke the
// channel's waits through a wake that throws when the workers are stopped
// and their start refused (rule 5 of async): the program ended
// (std::terminate); now they wake quietly, the tasks queued for the workers'
// next start. A client's close() and a server's close() end a connection
// through one walk of wakes (SshConn::fail_with), which stopped at the first
// throw (the start of the wipe-out task) and left every channel's waits and
// the later connections unwoken for good; now the walk finishes and the
// first error is thrown after it, the close done all the same. A writer on
// a program's thread that seals the posted messages (a channel's write,
// try_channel_write_now) woke the read loop waiting for the backlog's room
// before our NEWKEYS' keys were installed: the throw left the exchange
// open for good and every writer waiting at its gate; now those wakes are
// quiet and the sealing ends with the keys installed. The loaders of
// SSH's files and known_hosts::add on a path whose reads or writes wait,
// where the reactor's thread cannot be made, answer with their error; the
// throw ended the program from these noexcept functions (DESIGN 1151)
#include <tests/net/ssh/helpers.h>
#include <tests/common/refused_start.h>
#include <tests/common/temp_dir.h>
#include <tests/common/waiting_path.h>
#include <sgcl/net/connection.h>
#include <src/net/ssh/detail/conn.h>

#include <atomic>
#include <filesystem>
#include <system_error>

using namespace sgcl_ssh_test;

namespace {
    // A read on c that waits (the echo behind it sends nothing): true when it
    // ends with an error, the connection closed
    async::task<bool> read_fails(net::connection c, std::atomic<int>* waiting) {
        vector<byte> b(16);
        ++*waiting;
        auto r = co_await c.async_read(b.as_slice());
        co_return !r;
    }

    async::task<bool> ends(net::ssh::client c, std::atomic<int>* waiting) {
        ++*waiting;
        (void)co_await c.async_wait();
        co_return true;
    }

    // A connection (never started: no read loop) whose posted queue the test
    // fills as the read loop does during a key exchange
    struct SealProbe final : net::ssh::detail::SshConn {
        explicit SealProbe(const net::connection& c)
        : net::ssh::detail::SshConn(c, false, net::ssh::detail::ConnSettings()) {
        }

        // Our NEWKEYS posted (action 1: the writing direction's new keys
        // installed after it), the exchange shutting the writers out; its
        // size brings the backlog to its mark, so that a waiter for room is
        // woken when it is sealed
        void post_newkeys() {
            namespace d = net::ssh::detail;
            std::lock_guard<std::mutex> g(_q);
            _kex_out = true;
            _gate = make_tracked<async::detail::ChannelState<void>>();
            t->next_out = std::make_unique<d::PacketKeys>();
            const size_t size = _backlog.high_water() - d::PostedItemCost;
            _backlog.add(size + d::PostedItemCost);
            _kex_q.push_back(d::OutItem{d::Bytes(size, uint8_t(21)), 1});
        }

        // The read loop's wait for the backlog's room
        async::task<bool> wait_for_room() {
            return _backlog.wait();
        }

        tracked_ptr<async::detail::ChannelState<void>> gate() {
            std::lock_guard<std::mutex> g(_q);
            return _gate;
        }

        // The posted messages sealed by a writer of this thread, as
        // try_channel_write_now seals them before its own packet
        void seal_posted() {
            std::lock_guard<std::mutex> g(_q);
            _seal_posted_locked(true);
        }

        bool exchange_open() {
            std::lock_guard<std::mutex> g(_q);
            return _kex_out;
        }
    };

    async::task<bool> room_waited(tracked_ptr<SealProbe> p, std::atomic<int>* waiting) {
        ++*waiting;
        co_return co_await p->wait_for_room();
    }

    async::task<bool> at_the_gate(tracked_ptr<async::detail::ChannelState<void>> gate, std::atomic<int>* waiting) {
        ++*waiting;
        (void)co_await gate->receive();
        co_return true;
    }

    net::ssh::server forwarding_server() {
        net::ssh::server srv = echo_server();
        srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
        return srv;
    }
}

TEST(SshRefusedWakes, AChannelsCloseWhereTheWorkersCannotStartQueuesItsReader) {
    EchoServer echo;
    LocalServer s(forwarding_server());
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto conn = c.dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
    ASSERT_TRUE(conn) << text(conn.error().message());
    std::atomic<int> waiting = {0};
    auto reader = async::spawn(read_fails(*conn, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 1; }));
    {
        sgcl_test::RefusedStart refused;   // the workers stopped after the reader's step: it waits on the channel
        EXPECT_TRUE(conn->close());        // on the old library the program ends here
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
        EXPECT_FALSE(reader.done());
    }
    (void)async::scheduler::workers();
    EXPECT_TRUE(reader.wait());
    (void)c.close();
    async::scheduler::stop();
}

TEST(SshRefusedWakes, AChannelsDeadlineWhereTheWorkersCannotStartQueuesItsReader) {
    EchoServer echo;
    LocalServer s(forwarding_server());
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto conn = c.dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
    ASSERT_TRUE(conn) << text(conn.error().message());
    std::atomic<int> waiting = {0};
    auto reader = async::spawn(read_fails(*conn, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 1; }));
    {
        sgcl_test::RefusedStart refused;
        conn->set_read_deadline(sgcl::clock::now() + 3600 * second);   // on the old library the program ends here
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the deadline woke nobody: the case was not reached";
    }
    (void)async::scheduler::workers();   // the reader looks at its new deadline and waits on
    EXPECT_FALSE(reader.done());
    EXPECT_TRUE(conn->close());
    EXPECT_TRUE(reader.wait());
    (void)c.close();
    async::scheduler::stop();
}

namespace {
    std::atomic<int> sessions_ended = {0};

    // A server whose session reads its input to the client's EOF or CLOSE,
    // and counts its end
    net::ssh::server closing_server() {
        net::ssh::server srv = echo_server();
        srv.handle([](net::ssh::server_session s) -> async::task<> {
            (void)co_await s.input().async_read_all();
            sessions_ended.fetch_add(1);
        });
        return srv;
    }

    async::task<bool> output_ends(net::ssh::session s, std::atomic<int>* waiting) {
        vector<byte> b(16);
        ++*waiting;
        auto r = co_await s.output().async_read(b.as_slice());
        co_return !r || *r == 0;
    }
}

// A session's close where the workers cannot start (DESIGN 1145):
// close_channel woke the channel's waits before it started the task that
// posts the CLOSE, and the wake's refused start (rule 5 of async) threw out
// of it, so the CLOSE never went out: the server's session waited for it
// for good. Now the wake and the start are one walk, the first error
// thrown after it: the CLOSE goes out at the workers' next start
TEST(SshRefusedWakes, ASessionsCloseWhereTheWorkersCannotStartPostsItsClose) {
    sessions_ended = 0;
    LocalServer srv(closing_server());
    auto c = *net::ssh::client::connect(srv.address(), client_options());
    auto s = c.open_session();
    ASSERT_TRUE(s) << text(s.error().message());
    ASSERT_TRUE(s->exec("wait"));
    std::atomic<int> waiting = {0};
    auto reader = async::spawn(output_ends(*s, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 1; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;   // the reader waits on the channel: its wake must start the workers
        try {
            (void)s->close();
        } catch (const std::system_error&) {
            ++threw;   // the close done all the same, its refused wake thrown after it
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
        EXPECT_EQ(sessions_ended.load(), 0);
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return sessions_ended.load() == 1; })) << "our CLOSE never went out";
    EXPECT_TRUE(test_wait::eventually([&] { return reader.done(); }));
    if (reader.done()) {
        EXPECT_TRUE(reader.wait());
    }
    (void)c.close();
    async::scheduler::stop();
}

TEST(SshRefusedWakes, AClientsCloseWhereTheWorkersCannotStartEndsEveryChannel) {
    EchoServer echo;
    LocalServer s(forwarding_server());
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto one = c.dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
    auto two = c.dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port)));
    ASSERT_TRUE(one && two);
    std::atomic<int> waiting = {0};
    auto r1 = async::spawn(read_fails(*one, &waiting));
    auto r2 = async::spawn(read_fails(*two, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            (void)c.close();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
        }
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return r1.done() && r2.done(); })) << "a channel's reader was never woken";
    if (r1.done() && r2.done()) {
        EXPECT_TRUE(r1.wait());
        EXPECT_TRUE(r2.wait());
    }
    async::scheduler::stop();
}

TEST(SshRefusedWakes, AServersCloseWhereTheWorkersCannotStartEndsEveryConnection) {
    LocalServer s(echo_server());
    auto c1 = *net::ssh::client::connect(s.address(), client_options());
    auto c2 = *net::ssh::client::connect(s.address(), client_options());
    std::atomic<int> waiting = {0};
    auto r1 = async::spawn(ends(c1, &waiting));
    auto r2 = async::spawn(ends(c2, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            s.srv.close();
        } catch (const std::system_error&) {
            ++threw;
        }
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return r1.done() && r2.done(); })) << "a connection the server's close skipped never ended";
    (void)c1.close();
    (void)c2.close();
    async::scheduler::stop();
}

TEST(SshRefusedWakes, SealingOurNewKeysWhereTheWorkersCannotStartInstallsThem) {
    auto [near, far] = net::connection::in_memory();
    tracked_ptr<SealProbe> p = make_tracked<SealProbe>(near);
    p->post_newkeys();
    std::atomic<int> waiting = {0};
    auto reader = async::spawn(room_waited(p, &waiting));        // the read loop, waiting for the backlog's room
    auto writer = async::spawn(at_the_gate(p->gate(), &waiting));   // a writer waiting for the exchange's end
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;   // the workers stopped after both steps: each waits
        try {
            p->seal_posted();
        } catch (const std::system_error&) {
            ++threw;   // the old code: the backlog's wake threw before the keys were installed
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the sealing woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 0) << "a wake of the sealing threw into the writer";
    EXPECT_FALSE(p->exchange_open()) << "our NEWKEYS sealed, its keys never installed: every writer waits for good";
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return reader.done() && writer.done(); })) << "a task the sealing woke was never run";
    (void)near.close();
    (void)far.close();
    async::scheduler::stop();
}

// The loaders of SSH's files on a path whose reads wait on the reactor
// (WaitingPath: a socket's /dev/fd/N on macOS, a FIFO on Linux, nothing
// written), where the reactor's thread cannot be made: read_text's and
// read_secret's std::system_error is the load's error, its code kept, and
// the file the read opened is closed (no descriptor more after the three
// loads, no collection between). These loads are noexcept, and the throw
// ended the program (DESIGN 1151); the first form of the fix left the file
// to the collector, one descriptor a load (its review, F1)
TEST(SshRefusedWakes, AFileLoadedWhereTheReactorCannotStartIsAnError) {
    sgcl_test::TempDir dir("ssh-wait");
    sgcl_test::WaitingPath waits(dir.path());
    ASSERT_TRUE(waits.ok());
    const string path(waits.path());
    const auto refused = std::make_error_code(std::errc::resource_unavailable_try_again);
    {
        sgcl_test::RefusedReactorStart no_reactor;
        const int before = sgcl_test::descriptors_open();
        auto a = net::ssh::authorized_keys::load(path);
        ASSERT_FALSE(a);
        EXPECT_EQ(a.error().code(), refused) << a.error().message();
        const int after_a = sgcl_test::refused_starts.load();
        EXPECT_GE(after_a, 1) << "authorized_keys::load waited on no reactor: the case was not reached";
        auto k = net::ssh::known_hosts::load(path);
        ASSERT_FALSE(k);
        EXPECT_EQ(k.error().code(), refused) << k.error().message();
        const int after_k = sgcl_test::refused_starts.load();
        EXPECT_GT(after_k, after_a) << "known_hosts::load waited on no reactor";
        auto p = net::ssh::private_key::load(path, "");
        ASSERT_FALSE(p);
        EXPECT_EQ(p.error().code(), refused) << p.error().message();
        EXPECT_GT(sgcl_test::refused_starts.load(), after_k) << "private_key::load waited on no reactor";
        EXPECT_EQ(sgcl_test::descriptors_open(), before) << "a refused load left its file open";
    }
    async::scheduler::stop();
}

// known_hosts::add on a file whose write waits on the reactor (the
// socket's buffer, the FIFO's, full), where the reactor's thread cannot be
// made: write's std::system_error is add's error, its code kept, the host
// not added, the file closed. add is noexcept, and the throw ended the
// program (DESIGN 1151)
TEST(SshRefusedWakes, AHostAddedWhereTheReactorCannotStartIsAnError) {
    sgcl_test::TempDir dir("ssh-wait");
    sgcl_test::WaitingPath waits(dir.path());
    ASSERT_TRUE(waits.ok());
    const auto link = dir.path() / "known_hosts";
    auto kh = net::ssh::known_hosts::load(string(link.string()));   // nothing there yet: empty, its path kept
    ASSERT_TRUE(kh);
    std::filesystem::create_symlink(waits.path(), link);   // the file is the waiting path from now on
    EXPECT_GT(waits.fill(), 0u);
    {
        sgcl_test::RefusedReactorStart no_reactor;
        const int before = sgcl_test::descriptors_open();
        auto r = kh->add(string("example.com"), pub("ed25519.pub"));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), std::make_error_code(std::errc::resource_unavailable_try_again)) << r.error().message();
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the write waited on no reactor: the case was not reached";
        EXPECT_EQ(sgcl_test::descriptors_open(), before) << "a refused add left its file open";
    }
    EXPECT_EQ(kh->size(), 0u);
    async::scheduler::stop();
}
