//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The cases of http::server's write_idle_timeout over the transports that
// see their peer's progress exactly (DESIGN 1276): the pair in memory
// (net/http/write_idle_transports.cpp), the simulated network (the same)
// and an SSH channel of ssh::client::listen (net/ssh/write_idle.cpp). A
// transport gives the server a listener and the test a way to reach it
// (Ends); the cases are the same for each. The time is the module's clock,
// a manual one, moved by the test; a wall-clock wait is only a net (RULES
// §7, tests under load). The waits counted are the bound's armings (the
// arming's hook, net::detail::idle_arm_test_hook), so the clock moves only
// once the server's write waits for the peer under the bound
#pragma once

#include <gtest/gtest.h>
#include <tests/common/eventually.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/function.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/http.h>
#include <src/async/timer_state.h>   // Timers::counts
#include <src/net/connection_state.h>   // idle_arm_test_hook (through src/net/detail/write_idle.h)

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace write_idle_test {
    using namespace sgcl;
    using namespace std::chrono_literals;
    namespace http = sgcl::net::http;

    inline std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    // The bound's armings (the hook): how many, and the point of the last.
    // A test moves the clock from the last one's point, not the first's:
    // each take of the client's starts the bound again at the next wait
    inline std::atomic<int> arms{0};
    inline std::atomic<int64_t> last_point{0};   // the clock's nanoseconds

    inline void count_arm(time_point by) {
        last_point.store(by.time_since_epoch().count());
        arms.fetch_add(1);   // after the point (both seq_cst): a test that sees the count sees its point
    }

    struct ArmCounter {
        ArmCounter() {
            net::detail::idle_arm_test_hook.store(&count_arm, std::memory_order_relaxed);
        }

        ~ArmCounter() {
            net::detail::idle_arm_test_hook.store(nullptr, std::memory_order_relaxed);
        }
    };

    // The time moved by nothing, the woken tasks run, real time given to
    // the threads outside the workers (the SSH connection's reactor), then
    // the timers due again
    inline void settle(async::manual_clock& clock) {
        clock.advance(0ms);
        std::this_thread::sleep_for(20ms);
        clock.advance(0ms);
    }

    // Until the server's write armed the bound `n` times more than
    // `before` (real time, 30 s a net), then settled
    inline bool armed(async::manual_clock& clock, int before, int n = 1) {
        const bool ok = test_wait::eventually([&] {
            clock.advance(0ms);
            return arms.load() >= before + n;
        });
        settle(clock);
        return ok;
    }

    // The clock moved to `offset` from the point of the bound the server's
    // last wait armed (before it when negative), again from a later wait's
    // when one armed meanwhile: false when the waits did not stop (64 moves)
    inline bool to_bound_end(async::manual_clock& clock, duration offset) {
        for (int i = 0; i < 64; ++i) {
            const int a = arms.load();
            const time_point end = time_point(time_point::duration(last_point.load()));
            const duration d = end + offset - sgcl::clock::now();
            clock.advance(d > duration::zero() ? d : duration::zero());
            settle(clock);
            if (arms.load() == a) {
                return true;
            }
        }
        return false;
    }

    // A stalled write held 1 s before the point of its last wait's bound
    // (`held`: the test's checks there) and the clock then moved 1 s past
    // it, with no wait armed before the point: the bound ended. Again from
    // a later wait when one armed before it (the bound started again); a
    // wait armed at the point or after is a write after the cut, not a
    // restart
    template<class F>
    void past_the_bound(async::manual_clock& clock, F&& held, duration bound = 60s) {
        for (int round = 0;; ++round) {
            ASSERT_LT(round, 16) << "the server's waits do not stop";
            ASSERT_TRUE(to_bound_end(clock, -1s)) << "the server's waits do not stop";
            const int a = arms.load();
            const time_point end = time_point(time_point::duration(last_point.load()));
            held();
            clock.advance(2s);
            settle(clock);
            if (arms.load() == a || time_point(time_point::duration(last_point.load())) >= end + bound) {
                return;
            }
        }
    }

    // What a handler saw: its end, the error of its failed write; and what
    // the server's on_error was told
    struct Seen {
        std::atomic<bool> done{false};
        std::atomic<bool> failed{false};
        std::atomic<uint64_t> sent{0};   // the bytes flushed
        std::mutex lock;
        int code = 0;
        bool timeout = false;
        std::string message;
        std::vector<std::string> errors;   // on_error's lines, under lock

        void fail(const io::error& e) {
            {
                std::lock_guard g(lock);
                code = e.code().value();
                timeout = e.is_timeout();
                message = text(e.message());
            }
            failed.store(true);
            done.store(true);
        }

        std::vector<std::string> told() {
            std::lock_guard g(lock);
            return errors;
        }

        // the lines naming the bound (write_idle_timeout)
        size_t cuts() {
            size_t n = 0;
            for (const std::string& e : told()) {
                n += e.find("cut by write_idle_timeout") != std::string::npos;
            }
            return n;
        }
    };

    constexpr size_t Chunk = 64 * 1024;
    constexpr uint64_t Most = uint64_t(1) << 30;   // what the handler writes at most: far past every buffer and window

    // One connection at a time; GET /ok answers "ok", GET /stream streams
    // a body by flushes until a write fails, recording its end
    inline http::server writer_server(const tracked_ptr<Seen>& seen) {
        http::server s;
        s.max_connections = 1;
        s.on_error = [seen](const sgcl::string& e) {
            std::lock_guard g(seen->lock);
            seen->errors.push_back(text(e));
        };
        s.route("GET /ok", [](http::request, http::response_writer w) { w.write("ok"); });
        s.route("GET /stream", [seen](http::request, http::response_writer w) -> async::task<> {
            const sgcl::string chunk(std::string(Chunk, 'x'));
            for (uint64_t at = 0; at < Most; at += Chunk) {
                if (auto n = w.write(chunk); !n) {
                    seen->fail(n.error());
                    co_return;
                }
                if (auto f = co_await w.async_flush(); !f) {
                    seen->fail(f.error());
                    co_return;
                }
                seen->sent.fetch_add(Chunk);
            }
            seen->done.store(true);
        });
        return s;
    }

    // Where the server serves, and how a client reaches it
    struct Ends {
        net::listener listener;
        function<net::connection()> connect;
    };

    // A listener of the pair in memory: each connect makes a pair and
    // hands the far end to the server's accept
    class MemoryListener final : public net::detail::ListenerImpl {
    public:
        MemoryListener()
        : _ready(16) {
        }

        expected<net::connection, io::error> _block_accept() override {
            auto c = _ready.receive().wait();
            if (!c) {
                return unexpected(net::detail::closed_error("accept", sgcl::string("memory")));
            }
            return *c;
        }

        async::task<expected<net::connection, io::error>> _co_accept() noexcept override {
            auto c = co_await _ready.receive();
            if (!c) {
                co_return unexpected(net::detail::closed_error("accept", sgcl::string("memory")));
            }
            co_return *c;
        }

        expected<void, io::error> close() noexcept override {
            if (_closed.exchange(true)) {
                return {};
            }
            async::detail::QuietWakes quiet;
            _ready.close();
            while (auto c = _ready.try_receive()) {
                (void)c->close();
            }
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed.load();
        }

        bool offer(const net::connection& c) {
            return _ready.try_send(c);
        }

    private:
        async::channel<net::connection> _ready;
        std::atomic<bool> _closed{false};
    };

    inline Ends memory_ends() {
        tracked_ptr<MemoryListener> l = make_tracked<MemoryListener>();
        Ends e;
        e.listener = net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(l));
        e.connect = [l]() {
            auto [near, far] = net::connection::in_memory();
            EXPECT_TRUE(l->offer(far));
            return near;
        };
        return e;
    }

    // The server serving the ends' listener, closed with the object
    struct Running {
        http::server server;
        async::task<expected<void, io::error>> serving;

        Running(http::server s, const Ends& ends)
        : server(s) {
            serving = async::spawn(server.async_serve(ends.listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }
    };

    inline void put(const net::connection& c, const std::string& s) {
        ASSERT_TRUE(c.write(sgcl::string(std::string_view(s))));
    }

    // A request's answer read to its end in a task, waited for in real
    // time (30 s a net), the connection closed after: "" for a connection
    // closed with nothing (one past max_connections; the pair in memory,
    // which holds no byte the server did not take, then fails the request's
    // write too)
    inline std::string answer(const Ends& ends) {
        auto c = ends.connect();
        (void)c.write(sgcl::string(std::string_view("GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")));
        auto t = async::spawn(c.async_read_all_text());
        const bool done = test_wait::eventually([&] { return t.done(); });
        (void)c.close();
        auto r = t.wait();
        EXPECT_TRUE(done) << "no answer and no close within the net";
        return r ? text(*r) : std::string();
    }

    inline bool served(const Ends& ends) {
        return answer(ends).find("\r\n\r\nok") != std::string::npos;
    }

    // `n` bytes read from c (a step of a slow client)
    inline void take(const net::connection& c, size_t n) {
        std::vector<char> buf(16 * 1024);
        while (n > 0) {
            auto got = c.read(span<byte>(reinterpret_cast<byte*>(buf.data()), std::min(n, buf.size())));
            if (!got || *got == 0) {
                ADD_FAILURE() << "the body ended short";
                return;
            }
            n -= *got;
        }
    }

    // A client that reads the head of GET /stream's response and then
    // nothing
    inline net::connection stalled(const Ends& ends) {
        auto c = ends.connect();
        put(c, "GET /stream HTTP/1.1\r\nHost: x\r\n\r\n");
        std::string got;
        char buf[1];
        while (got.find("\r\n\r\n") == std::string::npos) {   // a byte at a time: nothing of the body taken
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
            if (!n || *n == 0) {
                ADD_FAILURE() << "the head did not come";
                break;
            }
            got.append(buf, *n);
        }
        EXPECT_EQ(got.substr(0, 12), "HTTP/1.1 200") << got;
        return c;
    }

    // The cases, each with the clock installed by the caller and the ends
    // of one transport.
    //
    // A client that takes nothing past the head: the connection's place
    // held up to the bound (60 s from the server's last wait) and given
    // back past it (with max_connections 1, the next client served); the
    // handler's flush fails ETIMEDOUT; on_error told once, with the
    // request and the transport's text of the error. Before: the bound
    // ignored, the place held for good
    inline void cut_after_the_bound(async::manual_clock& clock, const Ends& ends) {
        ArmCounter counter;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s = writer_server(seen);
        EXPECT_TRUE(s.write_idle_timeout == duration(60s));
        Running run(s, ends);
        const int before = arms.load();
        auto c = stalled(ends);
        ASSERT_TRUE(armed(clock, before));   // the server's write waits under the bound
        EXPECT_EQ(answer(ends), "");         // its place held: one past max_connections closed at once
        past_the_bound(clock, [&] {
            EXPECT_FALSE(seen->failed.load());
            EXPECT_EQ(answer(ends), "");     // held still within the bound
        });
        EXPECT_TRUE(test_wait::eventually([&] { return served(ends); }));   // the place given back
        ASSERT_TRUE(test_wait::eventually([&] { return seen->cuts() >= 1; }));
        {
            const std::vector<std::string> told = seen->told();
            ASSERT_EQ(told.size(), 1u);
            EXPECT_EQ(told[0].rfind("a response to GET /stream cut by write_idle_timeout: ", 0), 0u) << told[0];
            EXPECT_NE(told[0].find("timed out"), std::string::npos) << told[0];
        }
        ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load(); }));
        ASSERT_TRUE(seen->failed.load());
        {
            std::lock_guard g(seen->lock);
            EXPECT_EQ(seen->code, ETIMEDOUT) << seen->message;
            EXPECT_TRUE(seen->timeout);
        }
        (void)c.close();
        settle(clock);
        EXPECT_EQ(seen->told().size(), 1u);   // once for the connection, not again at its end
    }

    // A client that takes a step of `step` bytes within each bound: each
    // step starts the bound again at the server's next wait (an arming
    // after it), and three bounds' time passes with no cut. Before: no
    // arming at all
    inline void steps_within_the_bound(async::manual_clock& clock, const Ends& ends, size_t step) {
        ArmCounter counter;
        tracked_ptr seen = make_tracked<Seen>();
        Running run(writer_server(seen), ends);
        const int before = arms.load();
        auto c = stalled(ends);
        ASSERT_TRUE(armed(clock, before));
        const time_point start = sgcl::clock::now();
        for (int i = 0; i < 3; ++i) {
            ASSERT_TRUE(to_bound_end(clock, -1s));   // 59 s of the bound gone
            EXPECT_FALSE(seen->failed.load());
            const int a = arms.load();
            take(c, step);
            ASSERT_TRUE(armed(clock, a)) << "the step did not start the bound again";
        }
        ASSERT_TRUE(to_bound_end(clock, -1s));
        EXPECT_GE(sgcl::clock::now() - start, duration(3 * 59s));
        EXPECT_FALSE(seen->failed.load());
        EXPECT_EQ(seen->cuts(), 0u);
        (void)c.close();
    }

    // A bound of zero is none: a client that takes nothing holds the
    // place while it stays connected, and no wait arms anything
    inline void zero_is_none(async::manual_clock& clock, const Ends& ends) {
        ArmCounter counter;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s = writer_server(seen);
        s.write_idle_timeout = duration::zero();
        Running run(s, ends);
        const int before = arms.load();
        auto c = stalled(ends);
        // the server's flushes stopped: its write waits for the peer (none
        // is armed to tell of it): 200 ms of real time with no flush
        ASSERT_TRUE(test_wait::eventually([&] {
            const uint64_t was = seen->sent.load();
            settle(clock);
            std::this_thread::sleep_for(200ms);
            return seen->sent.load() == was;
        }));
        clock.advance(600s);
        settle(clock);
        EXPECT_FALSE(seen->failed.load());
        EXPECT_EQ(answer(ends), "");   // held
        EXPECT_EQ(arms.load(), before);
        EXPECT_EQ(seen->cuts(), 0u);
        (void)c.close();
    }

    // write_timeout earlier than the bound ends the write by its deadline,
    // unmarked: not told as a cut. The bound was armed (before: never)
    inline void write_timeout_first(async::manual_clock& clock, const Ends& ends) {
        ArmCounter counter;
        tracked_ptr seen = make_tracked<Seen>();
        http::server s = writer_server(seen);
        s.write_timeout = 30s;
        Running run(s, ends);
        const int before = arms.load();
        const time_point start = sgcl::clock::now();
        auto c = stalled(ends);
        ASSERT_TRUE(armed(clock, before));
        clock.advance_to(start + 29s);
        settle(clock);
        EXPECT_FALSE(seen->failed.load());
        clock.advance(2s);
        settle(clock);
        ASSERT_TRUE(test_wait::eventually([&] { return seen->done.load(); }));
        EXPECT_TRUE(seen->failed.load());
        {
            std::lock_guard g(seen->lock);
            EXPECT_EQ(seen->code, ETIMEDOUT) << seen->message;
        }
        settle(clock);
        EXPECT_EQ(seen->cuts(), 0u);   // write_timeout's end is not the idle bound's
        (void)c.close();
    }

    // The point of the bound the last wait armed
    inline time_point last_armed() {
        return time_point(time_point::duration(last_point.load()));
    }

    // 4 MiB written to c: past every buffer and window of the three
    inline async::task<expected<size_t, io::error>> big_write(net::connection c) {
        const sgcl::string big(std::string(size_t(4) << 20, 'd'));
        co_return co_await c.async_write(big);
    }

    // Both ends closed when the case leaves, an ASSERT's return included:
    // a write still waiting ends (closed)
    struct ClosedAtEnd {
        net::connection near;
        net::connection far;

        ~ClosedAtEnd() {
            (void)near.close();
            (void)far.close();
        }
    };

    // A write ended by its write deadline while it waited under the
    // bound leaves no point to the next write of the same end: the next
    // write that waits arms its own, a whole bound from its first wait,
    // and is cut there, marked. The server's end of a connection whose
    // client never reads, the bound 60 s set on it, its deadline at t0 +
    // 10 s; the second write starts at t0 + 20 s. Before (the simulated
    // network, DESIGN 1276 round 1): the first write's point (t0 + 60 s)
    // kept, so the second write armed nothing and was cut 40 s after its
    // first wait
    inline void no_point_carried(async::manual_clock& clock, const Ends& ends) {
        ArmCounter counter;
        ClosedAtEnd both;
        both.near = ends.connect();
        auto far = ends.listener.accept();
        ASSERT_TRUE(far) << text(far.error().message());
        both.far = *far;
        auto& impl = net::detail::ConnectionAccess::impl(*far);
        impl.set_write_idle(60s);
        const time_point t0 = sgcl::clock::now();
        far->set_write_deadline(t0 + 10s);
        int before = arms.load();
        auto first = async::spawn(big_write(*far));
        ASSERT_TRUE(armed(clock, before)) << "the first write did not wait under the bound";
        EXPECT_EQ(last_armed(), t0 + 60s);
        clock.advance_to(t0 + 11s);
        settle(clock);
        ASSERT_TRUE(test_wait::eventually([&] {
            clock.advance(0ms);
            return first.done();
        }));
        auto r1 = first.wait();
        ASSERT_FALSE(r1);
        EXPECT_EQ(r1.error().code().value(), ETIMEDOUT);
        EXPECT_FALSE(impl.take_write_idle_cut()) << "the first write's end is the deadline's";
        far->set_write_deadline(time_point());
        clock.advance_to(t0 + 20s);
        settle(clock);
        before = arms.load();
        auto second = async::spawn(big_write(*far));
        ASSERT_TRUE(armed(clock, before)) << "the second write's wait armed no point of its own";
        EXPECT_EQ(last_armed(), t0 + 80s);   // a whole bound from its own first wait
        clock.advance_to(t0 + 79s);
        settle(clock);
        EXPECT_FALSE(second.done()) << "cut before it waited the bound";
        EXPECT_FALSE(impl.take_write_idle_cut());
        clock.advance_to(t0 + 81s);
        settle(clock);
        ASSERT_TRUE(test_wait::eventually([&] {
            clock.advance(0ms);
            return second.done();
        }));
        auto r2 = second.wait();
        ASSERT_FALSE(r2);
        EXPECT_EQ(r2.error().code().value(), ETIMEDOUT);
        EXPECT_TRUE(impl.take_write_idle_cut()) << "the second write's end is the bound's";
    }

    // A marker in a writer's frame: gone with the frame
    inline async::task<> parked_writer(net::connection c, tracked_ptr<weak_ptr<int>> mark) {
        tracked_ptr<int> m = make_tracked<int>(1);
        *mark = weak_ptr<int>(m);
        const sgcl::string big(std::string(size_t(4) << 20, 'd'));
        (void)co_await c.async_write(big);
    }
}
