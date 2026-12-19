//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A channel's and a client's close awaited on an executor where the workers
// cannot start (DESIGN 1130): a task the program's task awaits runs where
// that task does (sgcl/async/executor.h), here the test's thread, so the
// close's end (amqp_channel_end over the channel's consumers, amqp_end over
// the channels) walks its wakes on a program's thread. The walks stopped at
// the first wake that threw (rule 5 of async: the workers stopped and their
// start refused) and left the consumers after it waiting for good. Now each
// walk finishes and the first error is thrown after it, the close done all
// the same
#include <tests/types.h>
#include <tests/net/amqp/server.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/async/executor.h>
#include <sgcl/net/amqp/client.h>
#include <src/net/amqp/client_state.h>   // white box: the channel's method waiting for its reply

#include <atomic>
#include <system_error>

using namespace amqp_test;

namespace {
    async::task<bool> receive_fails(amqp::consumer in, std::atomic<int>* waiting) {
        ++*waiting;
        auto d = co_await in.async_receive();
        co_return !d;
    }

    // The client's close run by an executor on this thread with the workers
    // stopped and their start refused: the broker, served on the workers,
    // answers nothing, and the close's wait for its close-ok ends at the
    // client's timeout (a timer, whose wake pushes on the executor's queue);
    // the close's error (if it threw) counted
    int close_on_an_executor(async::task<expected<void, io::error>> close) {
        int threw = 0;
        sgcl_test::RefusedStart refused;
        async::executor ex;   // the program's thread, as `executor main; return main.run(program());`
        auto t = ex.spawn(std::move(close));
        EXPECT_TRUE(test_wait::eventually([&] {
            (void)ex.poll();
            return t.done();
        })) << "the close did not end";
        if (t.done()) {
            try {
                (void)t.wait();
            } catch (const std::system_error&) {
                ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
            }
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
        return threw;
    }

    amqp::client::options short_waits() {
        amqp::client::options o;
        o.timeout = 2 * second;   // the client's close waits for its close-ok this long: nobody answers while the workers are stopped
        return o;
    }
}

TEST(AmqpRefusedWakes, AChannelsCloseOnAnExecutorWhereTheWorkersCannotStartEndsEveryConsumer) {
    // the broker and the client end in this block, before the workers are
    // stopped: stop() lets go of the queue, and a broker task queued then
    // (its connection's end) would never run
    {
        Broker b;
        auto c = amqp::client::connect(b.url()).value();   // a method's timeout of 30 s: a net, the close-ok comes once let go
        auto ch = c.open_channel().value();
        ASSERT_TRUE(ch.declare_queue("a"));
        ASSERT_TRUE(ch.declare_queue("b"));
        auto a = ch.consume("a").value();
        auto bq = ch.consume("b").value();
        std::atomic<int> waiting = {0};
        auto r1 = async::spawn(receive_fails(a, &waiting));
        auto r2 = async::spawn(receive_fails(bq, &waiting));
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
        // A channel's method waits for its reply without a timer of its own (the
        // connection's watch, a task on the workers, times it out): the close
        // runs on the executor up to its wait for the close-ok, which the broker
        // holds; let go, the close-ok wakes it (a push on the executor's queue,
        // no start), and only then are the workers stopped and their start
        // refused, so that the close's end runs on this thread with the
        // consumers parked on them
        b.hold_close = true;
        async::executor ex;   // the program's thread, as `executor main; return main.run(program());`
        auto t = ex.spawn(ch.async_close());
        const auto& state = sgcl::detail::HandleWord::word(ch);
        tracked_ptr<ad::AmqpRpc> rpc;
        ASSERT_TRUE(test_wait::eventually([&] {
            (void)ex.poll();
            std::lock_guard g(state->lock);
            rpc = state->rpc;
            return rpc && rpc->deadline.load() != 0;   // written, its deadline stored: the next step waits for the close-ok
        })) << "the close's method never waited for its reply";
        b.let_go_held();
        ASSERT_TRUE(test_wait::eventually([&] { return rpc->done.done(); })) << "the broker's close-ok never came";
        int threw = 0;
        {
            sgcl_test::RefusedStart refused;   // stops the workers between frames: the read loop's push of the close is done
            EXPECT_TRUE(test_wait::eventually([&] {
                (void)ex.poll();
                return t.done();
            })) << "the close did not end";
            if (t.done()) {
                try {
                    (void)t.wait();
                } catch (const std::system_error&) {
                    ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
                }
            }
            EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
        }
        EXPECT_EQ(threw, 1);
        (void)async::scheduler::workers();
        EXPECT_TRUE(test_wait::eventually([&] { return r1.done() && r2.done(); })) << "a consumer the close's walk skipped was never woken";
        if (r1.done() && r2.done()) {
            EXPECT_TRUE(r1.wait());
            EXPECT_TRUE(r2.wait());
        }
        (void)c.close();
    }
    async::scheduler::stop();
}

TEST(AmqpRefusedWakes, AClientsCloseOnAnExecutorWhereTheWorkersCannotStartEndsEveryChannel) {
    // the broker and the client end in this block, before the workers are
    // stopped: stop() lets go of the queue, and a broker task queued then
    // (its connection's end) would never run
    {
        Broker b;
        auto c = amqp::client::connect(b.url(), short_waits()).value();
        auto ch1 = c.open_channel().value();
        auto ch2 = c.open_channel().value();
        ASSERT_TRUE(ch1.declare_queue("a"));
        ASSERT_TRUE(ch2.declare_queue("b"));
        auto a = ch1.consume("a").value();
        auto bq = ch2.consume("b").value();
        std::atomic<int> waiting = {0};
        auto r1 = async::spawn(receive_fails(a, &waiting));
        auto r2 = async::spawn(receive_fails(bq, &waiting));
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
        EXPECT_EQ(close_on_an_executor(c.async_close()), 1);
        (void)async::scheduler::workers();
        EXPECT_TRUE(test_wait::eventually([&] { return r1.done() && r2.done(); })) << "a channel's consumer the close's walk skipped was never woken";
        if (r1.done() && r2.done()) {
            EXPECT_TRUE(r1.wait());
            EXPECT_TRUE(r2.wait());
        }
    }
    async::scheduler::stop();
}
