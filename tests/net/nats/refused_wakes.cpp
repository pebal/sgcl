//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A client's close() where the workers cannot start (DESIGN 1130): the close
// ends the connection through one walk of wakes (nats_end: every
// subscription's receivers, every request and PONG waited for, the room),
// which stopped at the first wake that threw (rule 5 of async: the workers
// stopped and their start refused) and left the receivers after it waiting
// for good. Now the walk finishes and the first error is thrown after it,
// the close done all the same. A drain awaited on an executor runs where
// the awaiting task does (sgcl/async/executor.h), a program's thread: its
// loop over the subscriptions' receivers stopped the same way and skipped
// the client's end; now it is a walk too
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/async/executor.h>
#include <sgcl/core/thread.h>
#include <sgcl/net/nats/client.h>

#include <array>
#include <atomic>
#include <string_view>
#include <system_error>

namespace {
    namespace nats = sgcl::net::nats;

    // The far end read on a thread of its own until the test closes it: the
    // in-memory pipe hands a write over to a read, so the client's writes
    // (its CONNECT, its requests) go through while nobody answers them
    struct Drain {
        net::connection far;
        std::atomic<size_t> received = {0};   // the bytes the client wrote
        sgcl::thread reader;

        explicit Drain(const net::connection& c)
        : far(c), reader([c, this] {
            std::array<byte, 512> buf;
            while (auto n = c.read(span<byte>(buf))) {
                received += *n;
            }
        }) {
        }

        Drain(const Drain&) = delete;
        Drain& operator=(const Drain&) = delete;

        ~Drain() {
            (void)far.close();
            reader.join();
        }
    };

    async::task<bool> receive_fails(nats::subscription s, std::atomic<int>* waiting) {
        ++*waiting;
        auto m = co_await s.async_receive();
        co_return !m;
    }
}

TEST(NatsRefusedWakes, ACloseWhereTheWorkersCannotStartEndsEverySubscription) {
    auto [near, far] = net::connection::in_memory();
    Drain drain(far);
    sgcl::thread server([far] {   // the server's INFO and its answer to the connect's PING, handed over to the connect's reads; nothing after
        std::string_view text = "INFO {}\r\nPONG\r\n";
        (void)far.write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
    });
    auto c = nats::client::connect(near, nats::client::options{});
    server.join();
    ASSERT_TRUE(c) << c.error().message();
    auto s1 = c->subscribe(sgcl::string("a"));
    auto s2 = c->subscribe(sgcl::string("b"));
    ASSERT_TRUE(s1 && s2);
    std::atomic<int> waiting = {0};
    auto r1 = async::spawn(receive_fails(*s1, &waiting));
    auto r2 = async::spawn(receive_fails(*s2, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            (void)c->close();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return r1.done() && r2.done(); })) << "a receiver the close's walk skipped was never woken";
    if (r1.done() && r2.done()) {
        EXPECT_TRUE(r1.wait());
        EXPECT_TRUE(r2.wait());
    }
    async::scheduler::stop();
}

TEST(NatsRefusedWakes, ADrainOnAnExecutorWhereTheWorkersCannotStartEndsEverySubscription) {
    auto [near, far] = net::connection::in_memory();
    Drain drain(far);
    sgcl::thread server([far] {   // the server's INFO and its answer to the connect's PING; the drain's PING is never answered
        std::string_view text = "INFO {}\r\nPONG\r\n";
        (void)far.write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
    });
    nats::client::options o;
    o.timeout = 2 * second;   // the drain's flush waits for its PONG this long: nobody answers it
    auto c = nats::client::connect(near, o);
    server.join();
    ASSERT_TRUE(c) << c.error().message();
    auto s1 = c->subscribe(sgcl::string("a"));
    auto s2 = c->subscribe(sgcl::string("b"));
    ASSERT_TRUE(s1 && s2);
    std::atomic<int> waiting = {0};
    auto r1 = async::spawn(receive_fails(*s1, &waiting));
    auto r2 = async::spawn(receive_fails(*s2, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        async::executor ex;   // the program's thread, as `executor main; return main.run(program());`
        auto d = ex.spawn(c->async_drain());
        EXPECT_TRUE(test_wait::eventually([&] {
            (void)ex.poll();
            return d.done();
        })) << "the drain did not end";
        if (d.done()) {
            try {
                (void)d.wait();
            } catch (const std::system_error&) {
                ++threw;   // rule 5 of async: the drain done all the same, its first refused wake thrown after it
            }
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the drain woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return r1.done() && r2.done(); })) << "a receiver the drain's walk skipped was never woken";
    if (r1.done() && r2.done()) {
        EXPECT_TRUE(r1.wait());
        EXPECT_TRUE(r2.wait());
    }
    async::scheduler::stop();
}
