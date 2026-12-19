//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/simulated_network.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <src/net/connection_state.h>
#include <src/net/detail/write_idle.h>
#include <src/net/socket_state.h>

#include <sgcl/net/simulated_network.h>
#include <sgcl/core/buggify.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/park_lock.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/coroutine.h>
#include <algorithm>
#include <atomic>
#include <cerrno>

#include <chrono>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net {
    namespace detail {
        // The states of a wait (SimWaiter::state)
        inline constexpr uint32_t SimArmed = 0;    // made, its task or thread not yet waiting
        inline constexpr uint32_t SimParked = 1;   // a task's frame stored, the task suspended
        inline constexpr uint32_t SimWoken = 2;    // woken (by its signal or its point), or given up

        // One wait of a task or a thread on a direction or a socket, made
        // and linked to its signal under the network's lock, woken once:
        // by the signal or the wait's point, whichever comes first. A task
        // parks only from armed, so a wake between its look and its
        // suspension lets it go on at once. Managed: a wake that races the
        // wait's end touches live memory (the waker holds it)
        struct SimWaiter {
            tracked_ptr<sgcl::detail::FrameWord> frame;   // the task's, stored before it parks
            tracked_ptr<SimWaiter> next;                  // the signal's list, under the lock
            tracked_ptr<async::detail::Timer> timer;      // the wait's point, armed by the waiter
            std::atomic<uint32_t> state = {SimArmed};
            bool thread = false;                          // a thread waits on `state`
        };

        // The waiter woken: a task to the waking worker's next slot (the
        // waker goes on to its own wait, as a channel's rendezvous does,
        // and the woken task runs on its core), a thread's word notified;
        // a second wake does nothing
        SGCL_INLINE_HOT void sim_wake(SimWaiter& w) noexcept {
            const uint32_t was = w.state.exchange(SimWoken, std::memory_order_acq_rel);
            if (was == SimParked) {
                tracked_ptr<sgcl::detail::FrameWord> f = w.frame;
                w.frame = nullptr;   // a tracked_ptr moved is copied: the waiter lets go of the frame
                async::detail::enqueue_quiet(std::move(f), true);
            } else if (was == SimArmed && w.thread) {
                w.state.notify_one();
            }
        }

        // The waits on one signal (the bytes of a direction, its room, a
        // socket's datagrams), under the network's lock: a list of the
        // waiters made since the last wake, the ones given up (a point
        // passed) dropped once the list has doubled since the last look,
        // so a signal nobody wakes holds twice its live waits at most
        struct SimWaiters {
            tracked_ptr<SimWaiter> head;
            uint32_t count = 0;
            uint32_t prune_at = 8;

            tracked_ptr<SimWaiter> wait_on(bool thread) {
                if (count >= prune_at) {
                    _prune();
                }
                tracked_ptr<SimWaiter> w = make_tracked<SimWaiter>();
                w->thread = thread;
                w->next = head;
                head = w;
                ++count;
                return w;
            }

            // The list taken for a wake: the signal empty again
            SGCL_INLINE_HOT tracked_ptr<SimWaiter> take() noexcept {
                tracked_ptr<SimWaiter> h = head;
                head = nullptr;
                count = 0;
                prune_at = 8;
                return h;
            }

        private:
            void _prune() noexcept {
                tracked_ptr<SimWaiter> w = take();
                uint32_t live = 0;
                while (w) {
                    tracked_ptr<SimWaiter> next = w->next;
                    if (w->state.load(std::memory_order_acquire) != SimWoken) {
                        w->next = head;
                        head = w;
                        ++live;
                    } else {
                        w->next = nullptr;
                    }
                    w = next;
                }
                count = live;
                prune_at = 2 * live + 8;
            }
        };

        using SimChannel = async::detail::ChannelState<void>;

        // A wake of the connects waiting for a heal (the network's
        // topology): a channel closed to wake them, made by the first one
        // after (so a heal nobody waits for costs nothing), which selects
        // on it with its stop token and its point; under the lock
        struct SimSignal {
            tracked_ptr<SimChannel> ch;

            tracked_ptr<SimChannel> wait_on() {
                if (!ch) {
                    ch = make_tracked<SimChannel>();
                }
                return ch;
            }
        };

        // The wakes of a call, made once the lock is let go of (fire, or
        // the destructor): the lists of waiters taken from their signals,
        // four inline (a read or a write wakes one, a close four), more in
        // a vector (a heal), and the topology's channels
        class SimWakes {
        public:
            SimWakes() noexcept = default;
            SimWakes(const SimWakes&) = delete;
            SimWakes& operator=(const SimWakes&) = delete;

            SGCL_INLINE_HOT void add(SimWaiters& s) {
                if (s.head) {
                    if (_n < Inline) {
                        _lists[_n++] = s.take();
                    } else {
                        _more.push_back(s.take());
                    }
                }
            }

            void add(SimSignal& s) {
                if (s.ch) {
                    _channels.push_back(s.ch);
                    s.ch = nullptr;
                }
            }

            SGCL_INLINE_HOT void fire() noexcept {
                for (unsigned i = 0; i < _n; ++i) {
                    _wake(_lists[i]);
                }
                _n = 0;
                if (!_more.empty() || !_channels.empty()) [[unlikely]] {
                    _fire_more();
                }
            }

            SGCL_INLINE_HOT ~SimWakes() {
                fire();
            }

        private:
            static constexpr unsigned Inline = 4;

            static void _wake(tracked_ptr<SimWaiter>& list) noexcept {
                tracked_ptr<SimWaiter> w = list;
                list = nullptr;
                while (w) {
                    tracked_ptr<SimWaiter> next = w->next;
                    w->next = nullptr;
                    sim_wake(*w);
                    w = next;
                }
            }

            SGCL_NOINLINE void _fire_more() noexcept {
                async::detail::QuietWakes quiet;   // noexcept: outside a simulation's run a wake where the workers cannot start queues its task (DESIGN 1130)
                for (auto& l : _more) {
                    _wake(l);
                }
                _more.clear();
                for (auto& c : _channels) {
                    c->close();
                }
                _channels.clear();
            }

            tracked_ptr<SimWaiter> _lists[Inline];
            unsigned _n = 0;
            vector<tracked_ptr<SimWaiter>> _more;
            vector<tracked_ptr<SimChannel>> _channels;
        };

        // Who waits: a task, a thread, or nobody (a look that never waits:
        // a receive that answers at once)
        inline constexpr uint8_t SimByTask = 0;
        inline constexpr uint8_t SimByThread = 1;
        inline constexpr uint8_t SimByNone = 2;

        // What a wait waits for: its waiter on the signal, and a point
        // (time_point() for none)
        struct SimWait {
            tracked_ptr<SimWaiter> on;
            time_point until;
            uint8_t by = SimByTask;

            // Under the lock: the wait on the signal
            SGCL_INLINE_HOT void at(SimWaiters& s, time_point point) {
                until = point;
                if (by != SimByNone) {
                    on = s.wait_on(by == SimByThread);
                }
            }
        };

        // The wait's point: a timer that wakes the waiter, held weakly (a
        // wait given up lets its waiter go); cancelled once the wait ends
        SGCL_API void sim_arm(SimWaiter& w, time_point until);

        SGCL_INLINE_HOT void sim_disarm(SimWaiter& w) noexcept {
            if (w.timer) [[unlikely]] {
                w.timer->cancelled.store(true, std::memory_order_release);
                async::detail::timer_cancelled(*w.timer);
                w.timer = nullptr;
            }
        }

        // A thread's wait, parked until the wake
        SGCL_API void sim_block(SimWait& w);

        // A task's wait: suspended, its frame in the waiter, unless the
        // wake came first. The wait lies in the awaiting frame, which the
        // awaiter is part of (RULES 3.5)
        struct SimAwait {
            SimWait* w;

            SGCL_INLINE_HOT bool await_ready() {
                if (w->until != time_point()) {
                    sim_arm(*w->on, w->until);
                }
                return w->on->state.load(std::memory_order_acquire) == SimWoken;
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) noexcept {
                SimWaiter& s = *w->on;
                s.frame = sgcl::detail::frame_of(h);
                uint32_t armed = SimArmed;
                if (s.state.compare_exchange_strong(armed, SimParked, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return true;   // nothing of the awaiter touched past this: a wake may resume the task at once
                }
                s.frame = nullptr;   // woken meanwhile
                return false;
            }

            SGCL_INLINE_HOT void await_resume() noexcept {
                sim_disarm(*w->on);
            }

            SGCL_INLINE_HOT ~SimAwait() {
                *static_cast<SimWait* volatile*>(&w) = nullptr;   // a dead frame's slot roots nothing (RULES 3.5)
            }
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        // The clock of a call, read once it is needed and not before: a
        // stream over a path without conditions, whose bytes are there at
        // once (their arrival time_point(), SimNet::push_segment), reads
        // it never
        class SimNow {
        public:
            SGCL_INLINE_HOT time_point operator()() noexcept {
                if (!_read) {
                    _t = sgcl::clock::now();
                    _read = true;
                }
                return _t;
            }

            // Whether `t` has come
            SGCL_INLINE_HOT bool reached(time_point t) noexcept {
                return t == time_point() || t <= (*this)();
            }

        private:
            time_point _t;
            bool _read = false;
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        struct SimPipe {
            tracked_ptr<SimHost> from;
            tracked_ptr<SimHost> to;
            tracked_ptr<SimPath> path;
            deque<SimBytes> segments;
            size_t queued = 0;          // bytes written and not yet read
            size_t held = 0;            // segments held across a cut
            time_point last;            // the arrival of the last segment (the order of the stream)
            bool fin = false;           // the writer is done: the end after the last segment
            bool fin_held = false;
            time_point fin_arrival;
            bool reader_gone = false;   // the reading end closed: a write's bytes go to nothing, and bring back a reset
            bool reset = false;         // a reset (RST) on its way to the reader: the writer closed with bytes unread, or bytes came to its closed end
            bool reset_held = false;    // across a cut, until the heal
            bool reset_answer = false;  // the reset answers bytes that came the other way: held until both ways are open, a round trip after the heal
            size_t reset_bytes = 0;     // a held answer's bytes that cross the other way first, after the heal, at that path's bandwidth
            bool reset_told = false;    // a read gave ECONNRESET: the next ones give 0
            time_point reset_arrival;
            uint64_t sender = 0;        // the draws: who sends, and the count
            uint64_t sent = 0;
            SimWaiters readable;        // the reader waits on it (and a write for a reset coming back)
            SimWaiters writable;        // the writer waits on it
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        struct SimHost {
            tracked_ptr<SimNet> net;
            string name;                         // lower case
            ip_address address;
            uint32_t index = 0;
            bool isolated = false;
            uint16_t next_tcp = SimFirstPort;
            uint16_t next_udp = SimFirstPort;
            uint64_t turn = 0;                   // the listeners sharing a port take connections in turn
            vector<tracked_ptr<SimPath>> paths;  // by the receiving host's index, made when first used
            vector<weak_ptr<SimListener>> listeners;
            vector<weak_ptr<SimUdp>> sockets;
            vector<weak_ptr<SimPipe>> pipes;     // the directions it sends on, for a heal
            size_t prune_at = 64;                // pipes's size at which the directions done with are dropped
            vector<weak_ptr<SimConn>> conns;     // its ends of connections, for a crash
            size_t conns_prune_at = 64;
            bool down = false;                   // a power loss: silent until restart()
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        struct SimNet {
            sgcl::detail::ParkLock m;   // everything below, and the state of the connections, listeners and sockets
            simulated_network::options o;
            vector<tracked_ptr<SimHost>> hosts;   // [0] the main host
            SimSignal topology;                   // closed at a heal: the connects waiting look again
            simulated_network::statistics stats;
            uint32_t next_address = 2;            // 10.0.0.N

            SimPath& path(SimHost& a, SimHost& b) {
                if (a.paths.size() <= b.index) {
                    a.paths.resize(hosts.size());
                }
                auto& p = a.paths[b.index];
                if (!p) {
                    p = make_tracked<SimPath>();
                    if (&a != &b) {
                        p->conditions = o.default_link;
                    }
                }
                return *p;
            }

            tracked_ptr<SimPath> path_ptr(SimHost& a, SimHost& b) {
                path(a, b);
                return a.paths[b.index];
            }

            bool cut(SimHost& a, SimHost& b) {
                return a.down || b.down || (&a != &b && (a.isolated || b.isolated || path(a, b).cut));
            }

            // The host an address reaches from `from`: itself for its
            // loopback and the unspecified address, the host of that
            // address, or none
            tracked_ptr<SimHost> route(const tracked_ptr<SimHost>& from, const ip_address& to) {
                ip_address a = to.unmap();
                if (a.is_loopback() || a.is_unspecified()) {
                    return from;
                }
                for (auto& h : hosts) {
                    if (h->address.unmap() == a.with_zone(string())) {
                        return h;
                    }
                }
                return tracked_ptr<SimHost>();
            }

            // When `size` bytes sent now on the path arrive, after `after`
            // (a stream's order), the path's bandwidth taken
            time_point arrival(SimPath& p, size_t size, time_point after, duration jitter) {
                time_point now = sgcl::clock::now();
                time_point departure = std::max(now, p.busy_until);
                duration tx = sim_transmission(size, p.conditions.bandwidth);
                p.busy_until = departure + tx;
                return std::max(after, departure + tx + p.conditions.latency + jitter);
            }

            // Whether a segment on a path without conditions is there at
            // once, after what went before: the path not busy past the
            // stream's last arrival. After segments that had conditions
            // (their arrivals, the path's bandwidth), once all of them are
            // past (the clock read once) the stream's last arrival and the
            // path's busy time are set back to none, so that the next
            // segments arrive at time_point() and their reads read no
            // clock; while one is still to come, nothing changes. A point
            // that has passed changes nothing once set back: an arrival is
            // the latest of the points and now
            static bool _at_once(SimPipe& pipe) noexcept {
                SimPath& path = *pipe.path;
                if (pipe.last == time_point() && path.busy_until == time_point()) {
                    return true;
                }
                const time_point now = sgcl::clock::now();
                if (pipe.last <= now && path.busy_until <= now) {
                    pipe.last = time_point();
                    path.busy_until = time_point();
                }
                return path.busy_until <= pipe.last;
            }

            // A segment of a stream appended, or held across a cut
            void push_segment(SimPipe& pipe, vector<byte> bytes) {
                SimBytes s;
                size_t n = bytes.size();
                s.bytes = std::move(bytes);
                const auto& c = pipe.path->conditions;
                const bool plain = c.latency == duration::zero() && c.bandwidth == 0 && c.jitter <= duration::zero();
                if (pipe.held || cut(*pipe.from, *pipe.to)) {
                    s.held = true;
                    s.arrival = time_point::max();
                    ++pipe.held;
                } else if (plain && _at_once(pipe)) {
                    // a path without conditions, not busy past the stream's last: there at once, after what
                    // went before (arrival's max(after, now)), with no clock read; a reader's now is past
                    // both (the jitter's draw, a span of zero, not made)
                    s.arrival = pipe.last;
                } else {
                    auto r = sim_draw(o.seed, pipe.sender, pipe.sent, 7);
                    s.arrival = arrival(*pipe.path, n, pipe.last, sim_span(r, pipe.path->conditions.jitter));
                    pipe.last = s.arrival;
                }
                ++pipe.sent;
                pipe.queued += n;
                pipe.segments.push_back(std::move(s));
                stats.bytes += n;
            }

            // The end of a stream, after its last segment
            void push_fin(SimPipe& pipe) {
                if (pipe.fin) {
                    return;
                }
                pipe.fin = true;
                if (pipe.held || cut(*pipe.from, *pipe.to)) {
                    pipe.fin_held = true;
                    pipe.fin_arrival = time_point::max();
                } else {
                    pipe.fin_arrival = arrival(*pipe.path, 0, pipe.last, duration::zero());
                    pipe.last = pipe.fin_arrival;
                }
            }

            // A reset toward the pipe's reader, leaving after `after` (the
            // time the bytes that brought it take to reach the closed end),
            // behind what the pipe carries; held across a cut
            void push_reset(SimPipe& pipe, duration after) {
                if (pipe.reset) {
                    return;
                }
                pipe.reset = true;
                if (pipe.held || cut(*pipe.from, *pipe.to)) {
                    pipe.reset_held = true;
                    pipe.reset_arrival = time_point::max();
                } else {
                    pipe.reset_arrival = arrival(*pipe.path, 0, pipe.last, after);
                    pipe.last = pipe.reset_arrival;
                }
            }

            // After a heal: what was held on the paths open now leaves, in
            // order, and its readers look again
            void restamp(SimWakes& wakes) {
                for (auto& h : hosts) {
                    auto& list = h->pipes;
                    size_t keep = 0;
                    for (size_t i = 0; i < list.size(); ++i) {
                        tracked_ptr<SimPipe> p = list[i].lock();
                        if (!p || sim_pipe_gone(*p)) {
                            continue;   // gone: dropped from the list
                        }
                        list[keep++] = list[i];
                        if ((p->held == 0 && !p->fin_held && !p->reset_held) || cut(*p->from, *p->to)) {
                            continue;
                        }
                        for (auto& s : p->segments) {
                            if (s.held) {
                                auto r = sim_draw(o.seed, p->sender, p->sent++, 7);
                                s.arrival = arrival(*p->path, s.bytes.size() - s.taken, p->last, sim_span(r, p->path->conditions.jitter));
                                s.held = false;
                                p->last = s.arrival;
                            }
                        }
                        p->held = 0;
                        if (p->fin_held) {
                            p->fin_arrival = arrival(*p->path, 0, p->last, duration::zero());
                            p->last = p->fin_arrival;
                            p->fin_held = false;
                        }
                        if (p->reset_held && !(p->reset_answer && cut(*p->to, *p->from))) {
                            // an answer to bytes of the other way: those cross first (taking that path's
                            // bandwidth; no jitter drawn), then the reset comes back
                            duration there = duration::zero();
                            if (p->reset_answer) {
                                const time_point crossed = arrival(path(*p->to, *p->from), p->reset_bytes, time_point(), duration::zero());
                                there = duration(crossed - sgcl::clock::now());
                                p->reset_bytes = 0;
                            }
                            p->reset_arrival = arrival(*p->path, 0, p->last, there);
                            p->last = p->reset_arrival;
                            p->reset_held = false;
                        }
                        wakes.add(p->readable);
                    }
                    list.resize(keep);
                }
                wakes.add(topology);
            }

            tracked_ptr<SimHost> named(std::string_view lower) {
                for (auto& h : hosts) {
                    if (h->name.as_string_view() == lower) {
                        return h;
                    }
                }
                return tracked_ptr<SimHost>();
            }

            tracked_ptr<SimHost> at_address(const ip_address& a) {
                for (auto& h : hosts) {
                    if (h->address.unmap() == a.unmap()) {
                        return h;
                    }
                }
                return tracked_ptr<SimHost>();
            }

            // A host made: the network's own, under the lock
            tracked_ptr<SimHost> make_host(const tracked_ptr<SimNet>& self, std::string_view lower, const ip_address& address) {
                tracked_ptr<SimHost> h = make_tracked<SimHost>();
                h->net = self;
                h->name = string(lower);
                h->address = address;
                h->index = uint32_t(hosts.size());
                hosts.push_back(h);
                return h;
            }
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        class SimConn final : public ConnImpl {
        public:
            SGCL_INLINE_HOT SimConn(const tracked_ptr<SimNet>& net, const tracked_ptr<SimPipe>& in, const tracked_ptr<SimPipe>& out, endpoint local, endpoint remote) noexcept
            : _net(net)
            , _in(in)
            , _out(out)
            , _local(local)
            , _remote(remote) {
                _tries = TryRead | TryWrite;   // the tasks' forms take what is there with no frame of the transport's
            }

            // The bytes there (0 at the end), the error, or nothing (it
            // would wait): one look under the lock, no wait registered
            expected<optional<size_t>, io::error> try_raw_read(span<byte> b) noexcept override {
                if (b.empty()) {
                    return optional<size_t>(0);
                }
                SimWait w{.by = SimByNone};
                SimWakes wakes;
                optional<expected<size_t, io::error>> r;
                {
                    std::lock_guard lock(_net->m);
                    r = _try_read(b, w, wakes);
                }
                wakes.fire();
                if (!r) {
                    return optional<size_t>();
                }
                if (!*r) {
                    return fail(*r);
                }
                return optional<size_t>(**r);
            }

            // What the direction has room for, taken; 0 when it has none
            // (the write would wait); or the error
            expected<size_t, io::error> try_raw_write(span<const byte> data) noexcept override {
                size_t written = 0;
                if (data.empty()) {
                    return written;
                }
                SimWait w{.by = SimByNone};
                SimWakes wakes;
                optional<io::error> e;
                {
                    std::lock_guard lock(_net->m);
                    e = _try_write(data, written, w, wakes, nullptr);
                }
                wakes.fire();
                if (e) {
                    return fail(*e);
                }
                return written;
            }

            expected<size_t, io::error> raw_read(span<byte> b) override {
                if (b.empty()) {
                    return size_t(0);
                }
                for (;;) {
                    SimWait w{.by = SimByThread};
                    SimWakes wakes;
                    optional<expected<size_t, io::error>> r;
                    {
                        std::lock_guard lock(_net->m);
                        r = _try_read(b, w, wakes);
                    }
                    wakes.fire();
                    if (r) {
                        return std::move(*r);
                    }
                    sim_block(w);
                }
            }

            async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> b) noexcept override {
                if (b.empty()) {
                    co_return size_t(0);
                }
                for (;;) {
                    SimWait w;
                    SimWakes wakes;
                    optional<expected<size_t, io::error>> r;
                    {
                        std::lock_guard lock(_net->m);
                        r = _try_read(b, w, wakes);
                    }
                    wakes.fire();
                    if (r) {
                        co_return std::move(*r);
                    }
                    co_await SimAwait{&w};
                }
            }

            expected<size_t, io::error> raw_write(span<const byte> data) override {
                size_t written = 0;
                while (written < data.size()) {
                    SimWait w{.by = SimByThread};
                    SimWakes wakes;
                    optional<io::error> e;
                    WriteIdleArm arm;
                    {
                        std::lock_guard lock(_net->m);
                        e = _try_write(data, written, w, wakes, &arm);
                    }
                    wakes.fire();
                    if (e) {
                        return fail(*e);
                    }
                    if (arm.point != time_point()) [[unlikely]] {
                        _idle_armed(arm);
                    }
                    if (w.on) {
                        sim_block(w);
                    }
                }
                return written;
            }

            async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
                size_t written = 0;
                while (written < data.size()) {
                    SimWait w;
                    SimWakes wakes;
                    optional<io::error> e;
                    WriteIdleArm arm;
                    {
                        std::lock_guard lock(_net->m);
                        e = _try_write(data, written, w, wakes, &arm);
                    }
                    wakes.fire();
                    if (e) {
                        co_return fail(*e);
                    }
                    if (arm.point != time_point()) [[unlikely]] {
                        _idle_armed(arm);
                    }
                    if (w.on) {
                        co_await SimAwait{&w};
                    }
                }
                co_return written;
            }

            // Both ways ended: the peer reads what was sent, then the end;
            // its write after that goes out and brings back a reset a round
            // trip later (then its writes are EPIPE, a read ECONNRESET once,
            // then the end), as macOS's socket does. Bytes arrived and
            // unread here: a reset in place of the end, as a socket closed
            // with data in its buffer sends; bytes still on their way: the
            // end, and the reset they bring after it (the ones not held by
            // a cut bring it; only bytes all held wait for the heal). This
            // end's waits end
            expected<void, io::error> close() noexcept override {
                SimWakes wakes;
                tracked_ptr<async::detail::Timer> idle_timer;   // the bound's, cancelled after the lock
                {
                    std::lock_guard lock(_net->m);
                    if (_closed) {
                        return {};
                    }
                    _closed = true;
                    _closed_flag.store(true, std::memory_order_release);
                    const time_point now = sgcl::clock::now();
                    SimPipe& in = *_in;
                    if (!in.segments.empty() && !in.segments.front().held && in.segments.front().arrival <= now) {
                        _net->push_reset(*_out, duration::zero());   // bytes here unread: a reset in place of the end
                    } else {
                        _net->push_fin(*_out);
                        if (in.queued > 0) {
                            // bytes still on their way come to a closed end, which answers each with a reset: the
                            // peer reads the end first, the reset a latency after the last of them arrives; the
                            // segments not held come first (held ones only follow them), and bring it
                            if (in.segments.size() > in.held) {
                                _net->push_reset(*_out, in.last > now ? duration(in.last - now) : duration::zero());
                            } else {
                                _out->reset = true;   // all held across a cut: they cross after the heal, then the reset
                                _out->reset_held = true;
                                _out->reset_answer = true;
                                _out->reset_bytes = in.queued;
                                _out->reset_arrival = time_point::max();
                            }
                        }
                    }
                    _in->reader_gone = true;
                    _in->segments.clear();
                    _in->queued = 0;
                    _in->held = 0;
                    _wake_all(wakes);
                    idle_timer = _idle.drop();
                }
                wakes.fire();
                WriteIdle::cancel(idle_timer);
                return {};
            }

            bool is_closed() const noexcept override {
                return _closed_flag.load(std::memory_order_acquire);
            }

            // Its host lost power (host::crash): this end gone without a
            // word to the peer. Under the network's lock: what it had not
            // yet sent is lost, the bytes coming to it go to nothing (and,
            // once the host is up again, bring a reset back)
            void power_off(SimWakes& wakes) {
                if (_closed) {
                    return;
                }
                _closed = true;
                _closed_flag.store(true, std::memory_order_release);
                const time_point now = sgcl::clock::now();
                SimPipe& out = *_out;
                while (!out.segments.empty() && (out.segments.back().held || out.segments.back().arrival > now)) {
                    out.queued -= out.segments.back().bytes.size() - out.segments.back().taken;
                    if (out.segments.back().held && out.held > 0) {
                        --out.held;
                    }
                    out.segments.pop_back();
                }
                _in->reader_gone = true;
                _in->segments.clear();
                _in->queued = 0;
                _in->held = 0;
                _wake_all(wakes);
                WriteIdle::cancel(_idle.drop());   // the bound's timer (a cancel is a flag and a count: no lock, no allocation)
            }

            expected<void, io::error> close_write() override {
                SimWakes wakes;
                tracked_ptr<async::detail::Timer> idle_timer;
                {
                    std::lock_guard lock(_net->m);
                    if (_closed) {
                        return fail(closed_error("close_write", describe()));
                    }
                    _net->push_fin(*_out);
                    wakes.add(_out->readable);
                    idle_timer = _idle.drop();   // no write waits from here on: one fails at once
                }
                wakes.fire();
                WriteIdle::cancel(idle_timer);
                return {};
            }

            void set_deadline(int dir, time_point t) noexcept override {
                SimWakes wakes;
                {
                    std::lock_guard lock(_net->m);
                    _deadline[dir] = t;
                    if (dir == Descriptor::Read) {
                        wakes.add(_in->readable);
                    } else {
                        wakes.add(_out->writable);
                        wakes.add(_in->readable);   // a write to a peer that closed waits for the reset there
                    }
                }
                wakes.fire();
            }

            time_point deadline(int dir) const noexcept override {
                std::lock_guard lock(_net->m);
                return _deadline[dir];
            }

            // The write's idle bound (an HTTP server's write_idle_timeout,
            // DESIGN 1246, 1276), on the network's clock (the simulation's
            // in a run): a write waiting for room on the link, or for the
            // reset of a peer that closed, fails ETIMEDOUT, marked for
            // take_write_idle_cut, once it waited the bound since its own
            // first wait or since its last look that wrote a byte, whichever
            // came later (a write's end, an error's included, leaves no
            // point to the next). Room the reader's read gave is progress only once the
            // write takes it; a link that delivers nothing (a cut, a
            // latency past the bound) gives none
            void set_write_idle(duration idle) noexcept override {
                _write_idle.store(idle > duration::zero() ? idle : duration::zero(), std::memory_order_relaxed);
            }

            bool take_write_idle_cut() noexcept override {
                return _idle_cut.exchange(false, std::memory_order_relaxed);
            }

            endpoint local_endpoint() const noexcept override {
                return _local;
            }

            endpoint remote_endpoint() const noexcept override {
                return _remote;
            }

            // A socket's options, which the simulation has no use for
            expected<void, io::error> set_no_delay(bool) noexcept override {
                return {};
            }

            expected<void, io::error> set_keep_alive(std::chrono::nanoseconds) noexcept override {
                return {};
            }

            string describe() const noexcept override {
                return string("tcp ") + _local.to_string() + "->" + _remote.to_string();
            }

        private:
            // Under the lock: the waits of this end woken (a close)
            void _wake_all(SimWakes& wakes) {
                wakes.add(_in->readable);
                wakes.add(_in->writable);
                wakes.add(_out->readable);
                wakes.add(_out->writable);
            }

            // Under the lock: a reset of the connection both ways (a
            // simulation's fault::connection_reset): the peer reads
            // ECONNRESET a latency later, this end's call gets it now
            io::error _reset_both(SimWakes& wakes, const char* op) {
                _net->push_reset(*_out, duration::zero());
                SimPipe& in = *_in;
                in.reset = true;
                in.reset_held = false;
                in.reset_told = true;
                in.reset_arrival = sgcl::clock::now();
                in.segments.clear();
                in.queued = 0;
                in.held = 0;
                _wake_all(wakes);
                return system_error(ECONNRESET, op, describe());
            }

            SGCL_INLINE_HOT bool _expired(int dir, SimNow& now) const noexcept {
                return _deadline[dir] != time_point() && now.reached(_deadline[dir]);
            }

            // Under the lock: the bytes there (0 at the end), the error, or
            // nothing and the wait
            optional<expected<size_t, io::error>> _try_read(span<byte> b, SimWait& w, SimWakes& wakes) {
                if (_closed) {
                    return expected<size_t, io::error>(fail(closed_error("read", describe())));
                }
                SimNow now;
                if (_expired(Descriptor::Read, now)) {
                    return expected<size_t, io::error>(fail(system_error(ETIMEDOUT, "read", describe())));
                }
                SimPipe& p = *_in;
                if (buggify(fault::connection_reset)) {   // a middlebox's reset, legal at any time: this end and the peer's
                    return expected<size_t, io::error>(fail(_reset_both(wakes, "read")));
                }
                size_t want = b.size();
                if (want > 1 && buggify(fault::short_io)) {
                    want = 1 + p.queued % (want - 1);   // a segment's boundary: fewer bytes than there are
                }
                size_t got = 0;
                while (got < want && !p.segments.empty()) {
                    SimBytes& s = p.segments.front();
                    if (s.held || !now.reached(s.arrival)) {
                        break;
                    }
                    size_t k = std::min(s.bytes.size() - s.taken, want - got);
                    copy_bytes(b.data() + got, s.bytes.data() + s.taken, k);
                    s.taken += k;
                    got += k;
                    if (s.taken == s.bytes.size()) {
                        p.segments.pop_front();
                    }
                }
                if (got > 0) {
                    p.queued -= got;
                    wakes.add(p.writable);
                    return expected<size_t, io::error>(got);
                }
                if (p.reset && !p.reset_held && now.reached(p.reset_arrival)) {
                    p.segments.clear();
                    p.queued = 0;
                    if (!p.reset_told) {   // once, then the end (as a socket's error is taken once)
                        p.reset_told = true;
                        return expected<size_t, io::error>(fail(system_error(ECONNRESET, "read", describe())));
                    }
                    return expected<size_t, io::error>(size_t(0));
                }
                if (p.segments.empty() && p.fin && !p.fin_held && now.reached(p.fin_arrival)) {
                    return expected<size_t, io::error>(size_t(0));
                }
                time_point next;
                if (!p.segments.empty()) {
                    if (!p.segments.front().held) {
                        next = p.segments.front().arrival;
                    }
                } else {   // the end or the reset, whichever arrives first
                    if (p.fin && !p.fin_held) {
                        next = p.fin_arrival;
                    }
                    if (p.reset && !p.reset_held) {
                        next = next == time_point() ? p.reset_arrival : std::min(next, p.reset_arrival);
                    }
                }
                if (_deadline[Descriptor::Read] != time_point()) {
                    next = next == time_point() ? _deadline[Descriptor::Read] : std::min(next, _deadline[Descriptor::Read]);
                }
                w.at(p.readable, next);
                return nullopt;
            }

            // Under the lock: as much of the rest as the direction has room
            // for, written; the error; or the wait for room (w.on set). A
            // look that writes a byte is the write's progress: the idle
            // bound (set_write_idle) starts again at its next wait. A wait
            // under the bound arms it once (`arm`: its point, for the
            // direction's timer after the lock), and a wait's look that
            // finds its point passed with no progress since fails the write
            // (ETIMEDOUT, marked); a try (arm null) neither arms nor fails
            optional<io::error> _try_write(span<const byte> data, size_t& written, SimWait& w, SimWakes& wakes, WriteIdleArm* arm) {
                if (_closed) {
                    return closed_error("write", describe());
                }
                SimPipe& p = *_out;
                if (p.fin) {
                    return closed_error("write", describe());   // close_write
                }
                // The errors below end the write: a bound's point it armed
                // is cleared, never carried to the next write of this end
                // (whose own first wait arms its own); the two above come
                // only after close or close_write, which cleared it
                SimNow now;
                if (buggify(fault::connection_reset)) {
                    _idle.end = time_point();
                    return _reset_both(wakes, "write");
                }
                SimPipe& back = *_in;   // the way a reset comes
                if (back.reset && !back.reset_held && now.reached(back.reset_arrival)) {
                    _idle.end = time_point();
                    return system_error(EPIPE, "write", describe());
                }
                if (_expired(Descriptor::Write, now)) {
                    _idle.end = time_point();   // the deadline's end, unmarked
                    return system_error(ETIMEDOUT, "write", describe());
                }
                const size_t buffer = _net->o.buffer;
                if (p.reader_gone) {
                    // the peer closed: the bytes go out and come to nothing; the first brings back a reset, a
                    // round trip from now (held while either way is cut); up to the buffer's worth is taken
                    // before it comes, then the write waits for it
                    if (!back.reset) {
                        back.reset_answer = true;   // released at a heal only when both ways are open
                        if (_net->cut(*p.from, *p.to)) {
                            back.reset = true;
                            back.reset_held = true;
                            back.reset_arrival = time_point::max();
                        } else {
                            _net->push_reset(back, p.path->conditions.latency);
                        }
                    }
                    const size_t k = std::min(data.size() - written, buffer > p.queued ? buffer - p.queued : size_t(0));
                    p.queued += k;
                    written += k;
                    _net->stats.bytes += k;
                    if (k > 0) {
                        _idle.end = time_point();   // taken (into nothing): progress, as a socket's buffer takes bytes before the reset
                    }
                    if (written < data.size()) {
                        if (arm && _idle_wait(now, arm)) [[unlikely]] {
                            return system_error(ETIMEDOUT, "write", describe());
                        }
                        w.at(back.readable, back.reset_held ? _deadline[Descriptor::Write] : (_deadline[Descriptor::Write] == time_point() ? back.reset_arrival : std::min(back.reset_arrival, _deadline[Descriptor::Write])));   // the reset's arrival, or a heal
                    }
                    return nullopt;
                }
                bool any = false;
                size_t limit = data.size();
                if (limit - written > 1 && buggify(fault::short_io)) {
                    limit = written + 1 + p.queued % (limit - written - 1);   // a partial write: the caller's loop sends the rest
                }
                while (written < limit && p.queued < buffer) {
                    // a path with a bandwidth or a jitter cut into segments, which leave
                    // one after another; one without, in pieces as large as the buffer has room for
                    const auto& link = p.path->conditions;
                    const size_t piece = link.bandwidth || link.jitter > duration::zero() ? SimSegment : SimPiece;
                    size_t k = std::min({limit - written, buffer - p.queued, piece});
                    vector<byte> bytes(data.data() + written, data.data() + written + k);   // copied once, not zeroed first
                    _net->push_segment(p, std::move(bytes));
                    written += k;
                    any = true;
                }
                if (any) {
                    wakes.add(p.readable);
                    _idle.end = time_point();
                }
                if (written < data.size() && !any) {
                    if (arm && _idle_wait(now, arm)) [[unlikely]] {
                        return system_error(ETIMEDOUT, "write", describe());
                    }
                    w.at(p.writable, _deadline[Descriptor::Write]);
                } else if (written == data.size()) {
                    _idle.end = time_point();
                }
                return nullopt;
            }

            // Under the lock, at a wait of a write (the deadline looked at
            // before): the bound's look (WriteIdle::passed) on the
            // network's clock, read at most once a look (SimNow); true marks
            // the cut for take_write_idle_cut. Nothing but a load and a test
            // while no bound is set
            SGCL_INLINE_HOT bool _idle_wait(SimNow& now, WriteIdleArm* arm) noexcept {
                const duration idle = _write_idle.load(std::memory_order_relaxed);
                if (idle == duration::zero() && _idle.end == time_point()) [[likely]] {
                    return false;
                }
                return _idle_look(now, idle, *arm);
            }

            SGCL_NOINLINE bool _idle_look(SimNow& now, duration idle, WriteIdleArm& arm) noexcept {
                if (!_idle.passed(idle, now, arm)) {
                    return false;
                }
                _idle_cut.store(true, std::memory_order_relaxed);
                return true;
            }

            // After the lock: the test hook told of the wait's point (tell),
            // and the timer claimed made and installed under the lock again,
            // unless a later wait or the timer's fire claimed another point
            // meanwhile or this end's writing half ended (then cancelled).
            // Held weakly (RULES 3.4): a connection dropped while its writer
            // waits is collected
            SGCL_NOINLINE void _idle_armed(const WriteIdleArm& arm, bool tell = true) noexcept {
                tracked_ptr<async::detail::Timer> t = WriteIdle::make(arm, tell, tracked_ptr<SimConn>(this), &SimConn::_idle_fired);
                if (!t) {
                    return;
                }
                tracked_ptr<async::detail::Timer> drop;
                {
                    std::lock_guard lock(_net->m);
                    drop = _idle.install(arm, t, !_closed && !_out->fin);
                }
                WriteIdle::cancel(drop);
            }

            // The bound's timer, on the timer's thread (the world's step in
            // a run; WriteIdle::fired): the waiting write's point passed,
            // its waits woken (the room's, and the reset's of a peer that
            // closed) and its look fails it; the point later, the rest armed
            static void _idle_fired(void* self) {
                auto& c = *static_cast<SimConn*>(self);
                WriteIdleArm again;
                WriteIdle::Fired f;
                {
                    SimWakes wakes;
                    {
                        std::lock_guard lock(c._net->m);
                        f = c._idle.fired(sgcl::clock::now(), !c._closed && !c._out->fin, again);
                        if (f == WriteIdle::Fired::wake) {
                            wakes.add(c._out->writable);
                            wakes.add(c._in->readable);   // a write to a peer that closed waits for the reset there
                        }
                    }
                    wakes.fire();
                }
                if (f == WriteIdle::Fired::again) {
                    c._idle_armed(again, false);   // the rest of the bound: no wait armed it, no hook told
                }
            }

            tracked_ptr<SimNet> _net;
            tracked_ptr<SimPipe> _in;
            tracked_ptr<SimPipe> _out;
            endpoint _local;
            endpoint _remote;
            time_point _deadline[2] = {};              // under the network's lock
            bool _closed = false;                      // under the network's lock
            std::atomic<bool> _closed_flag = {false};  // the same, for is_closed
            // The write's idle bound (set_write_idle), under the network's
            // lock: its point started again by a look that wrote a byte
            WriteIdle _idle;
            std::atomic<duration> _write_idle = {duration::zero()};   // set_write_idle's, zero for none
            std::atomic<bool> _idle_cut = {false};                    // a write failed on the bound (take_write_idle_cut)
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        class SimListener final : public ListenerImpl {
        public:
            SGCL_INLINE_HOT SimListener(endpoint local, bool shared) noexcept
            : _local(local)
            , _backlog(SimBacklog)
            , _shared(shared) {
            }

            expected<connection, io::error> _block_accept() override {
                auto c = _backlog.receive().wait();
                if (!c) {
                    return fail(closed_error("accept", describe()));
                }
                return *c;
            }

            async::task<expected<connection, io::error>> _co_accept() noexcept override {
                // ECONNABORTED once (the server's report-and-go-on path), never
                // twice in a row: the next accept waits for a connection, as a
                // kernel's does (an abort is a connection lost before its
                // accept, not a state of the listener). The flag is set only
                // in a run, where one thread runs everything.
                if (_aborted) {
                    _aborted = false;
                } else if (!is_closed() && buggify(fault::accept_error)) {
                    _aborted = true;
                    co_return fail(system_error(ECONNABORTED, "accept", describe()));
                }
                auto c = co_await _backlog.receive();
                if (!c) {
                    co_return fail(closed_error("accept", describe()));
                }
                co_return *c;
            }

            expected<void, io::error> close() noexcept override {
                if (_closed.exchange(true, std::memory_order_acq_rel)) {
                    return {};
                }
                async::detail::QuietWakes quiet;   // noexcept: an accept waiting woken quietly (DESIGN 1130)
                _backlog.close();
                while (auto c = _backlog.try_receive()) {   // connections not taken: reset
                    (void)c->close();
                }
                return {};
            }

            bool is_closed() const noexcept override {
                return _closed.load(std::memory_order_acquire);
            }

            endpoint local_endpoint() const noexcept override {
                return _local;
            }

            string describe() const noexcept override {
                return string("tcp ") + _local.to_string();
            }

            SGCL_INLINE_HOT bool shared() const noexcept {
                return _shared;
            }

            // A connection for an accept: 1 taken, 0 the backlog full, -1 closed
            SGCL_INLINE_HOT int offer(const connection& c) {
                if (is_closed()) {
                    return -1;
                }
                return _backlog.try_send(c) ? 1 : 0;
            }

        private:
            endpoint _local;
            async::channel<connection> _backlog;
            bool _shared;
            bool _aborted = false;   // the last accept failed with accept_error
            std::atomic<bool> _closed = {false};
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        class SimUdp final : public UdpImpl {
        public:
            SGCL_INLINE_HOT SimUdp(const tracked_ptr<SimNet>& net, const tracked_ptr<SimHost>& host, endpoint local, endpoint remote, bool shared) noexcept
            : UdpImpl(local.address().is_v4() ? AF_INET : AF_INET6, local, remote)
            , _host(host)
            , _net(net)
            , _shared(shared) {
            }

            expected<udp::datagram, io::error> _block_receive(span<byte> b) override {
                for (;;) {
                    SimWait w{.by = SimByThread};
                    optional<expected<udp::datagram, io::error>> r;
                    {
                        std::lock_guard lock(_net->m);
                        r = _try_receive(b, w);
                    }
                    if (r) {
                        return std::move(*r);
                    }
                    sim_block(w);
                }
            }

            async::task<expected<udp::datagram, io::error>> _co_receive(span<byte> b, tracked_ptr<const void> keep) noexcept override {
                for (;;) {
                    SimWait w;
                    optional<expected<udp::datagram, io::error>> r;
                    {
                        std::lock_guard lock(_net->m);
                        r = _try_receive(b, w);
                    }
                    if (r) {
                        co_return std::move(*r);
                    }
                    co_await SimAwait{&w};
                }
            }

            expected<optional<udp::datagram>, io::error> _receive_now(span<byte> b) noexcept override {
                SimWait w{.by = SimByNone};   // a look alone: nothing waits
                optional<expected<udp::datagram, io::error>> r;
                {
                    std::lock_guard lock(_net->m);
                    r = _try_receive(b, w);
                }
                if (!r) {
                    return optional<udp::datagram>();
                }
                if (!*r) {
                    return fail(r->error());
                }
                return optional<udp::datagram>(**r);
            }

            async::task<expected<void, io::error>> _co_readable(bool) noexcept override {
                for (;;) {
                    SimWait w;
                    optional<expected<udp::datagram, io::error>> r;
                    {
                        std::lock_guard lock(_net->m);
                        r = _try_receive(span<byte>(), w, true);
                    }
                    if (r) {
                        if (!*r) {
                            co_return fail(r->error());
                        }
                        co_return expected<void, io::error>();
                    }
                    co_await SimAwait{&w};
                }
            }

            // Never waits: a datagram leaves at once, or is lost on the way
            expected<size_t, io::error> send(span<const byte> data, const endpoint& to) override;

            async::task<expected<size_t, io::error>> _co_send(span<const byte> data, endpoint to, tracked_ptr<const void> keep) noexcept override {
                co_return send(data, to);
            }

            expected<void, io::error> close() noexcept override {
                SimWakes wakes;
                {
                    std::lock_guard lock(_net->m);
                    if (_closed) {
                        return {};
                    }
                    _closed = true;
                    _closed_flag.store(true, std::memory_order_release);
                    _queue.clear();
                    _queued = 0;
                    wakes.add(_readable);
                }
                wakes.fire();
                return {};
            }

            bool is_closed() const noexcept override {
                return _closed_flag.load(std::memory_order_acquire);
            }

            void set_deadline(int dir, time_point t) noexcept override {
                SimWakes wakes;
                {
                    std::lock_guard lock(_net->m);
                    _deadline[dir] = t;
                    wakes.add(_readable);
                }
                wakes.fire();
            }

            time_point deadline(int dir) const noexcept override {
                std::lock_guard lock(_net->m);
                return _deadline[dir];
            }

            // The groups as the socket's own list: a datagram to a group
            // reaches the sockets that joined it at its port
            expected<void, io::error> membership(int name, const ip_address& group, const ip_address* source, uint32_t, const char* op) noexcept override {
                ip_address g = group.unmap();
                if (!g.is_valid() || !g.is_multicast() || (source && (!source->is_valid() || source->unmap().is_multicast()))) {
                    return fail(net_error(errc::invalid_address, op, g.to_string()));
                }
                std::lock_guard lock(_net->m);
                if (_closed) {
                    return fail(closed_error(op, describe()));
                }
                bool join = name == MCAST_JOIN_GROUP || name == MCAST_JOIN_SOURCE_GROUP;
                auto it = std::find(_groups.begin(), _groups.end(), g);
                if (join && it == _groups.end()) {
                    _groups.push_back(g);
                } else if (!join && it != _groups.end()) {
                    _groups.erase(it);
                }
                return {};
            }

            expected<void, io::error> set_multicast_int(int v4_name, int, int value, const char* op) noexcept override {
                std::lock_guard lock(_net->m);
                if (_closed) {
                    return fail(closed_error(op, describe()));
                }
                if (v4_name == IP_MULTICAST_LOOP) {
                    _loop = value != 0;
                } else {
                    _ttl = value;
                }
                return {};
            }

            expected<int, io::error> multicast_int(int v4_name, int, const char* op) noexcept override {
                std::lock_guard lock(_net->m);
                if (_closed) {
                    return fail(closed_error(op, describe()));
                }
                return v4_name == IP_MULTICAST_LOOP ? int(_loop) : _ttl;
            }

            expected<void, io::error> set_multicast_interface(const network_interface&) noexcept override {
                return {};   // a host has one interface
            }

            // Under the network's lock, for a delivery
            SGCL_INLINE_HOT bool open() const noexcept {
                return !_closed;
            }

            SGCL_INLINE_HOT bool shared() const noexcept {
                return _shared;
            }

            SGCL_INLINE_HOT bool joined(const ip_address& g) const noexcept {
                return std::find(_groups.begin(), _groups.end(), g) != _groups.end();
            }

            SGCL_INLINE_HOT bool loop() const noexcept {
                return _loop;
            }

            // A datagram arriving at `arrival` queued in the order of
            // arrival; false when the queue has no room (lost)
            bool queue(SimDatagram d, SimWakes& wakes) {
                if (_queued + d.bytes.size() > _net->o.buffer) {
                    return false;
                }
                auto remote = remote_endpoint();
                if (remote.is_valid() && d.from != remote) {
                    return false;   // a connected socket takes its peer's alone
                }
                _queued += d.bytes.size();
                d.order = _order++;
                auto at = std::upper_bound(_queue.begin(), _queue.end(), d.arrival, [](time_point t, const SimDatagram& x) { return t < x.arrival; });
                _queue.insert(at, std::move(d));
                wakes.add(_readable);
                return true;
            }

            // Under the network's lock: a datagram of this connected socket
            // came to a port no socket holds; ICMP's port unreachable is
            // back at `at`, and the next receive after it is ECONNREFUSED
            // (once), as a connected socket's is
            void refused_at(time_point at, SimWakes& wakes) {
                if (!_refused) {
                    _refused = true;
                    _refused_at = at;
                    wakes.add(_readable);
                }
            }

            tracked_ptr<SimHost> _host;   // the host it is bound on
            uint64_t _sent = 0;           // the datagrams it sent, for the draws

        private:
            // `peek`: a datagram there is told (its size 0), left queued
            optional<expected<udp::datagram, io::error>> _try_receive(span<byte> b, SimWait& w, bool peek = false) {
                if (_closed) {
                    return expected<udp::datagram, io::error>(fail(closed_error("read", describe())));
                }
                time_point now = sgcl::clock::now();
                if (_refused && _refused_at <= now) {
                    _refused = false;
                    return expected<udp::datagram, io::error>(fail(system_error(ECONNREFUSED, "read", describe())));
                }
                if (_deadline[Descriptor::Read] != time_point() && now >= _deadline[Descriptor::Read]) {
                    return expected<udp::datagram, io::error>(fail(system_error(ETIMEDOUT, "read", describe())));
                }
                if (!_queue.empty() && _queue.front().arrival <= now) {
                    if (peek) {
                        return expected<udp::datagram, io::error>(udp::datagram());
                    }
                    SimDatagram& d = _queue.front();
                    udp::datagram got;
                    got.size = std::min(b.size(), d.bytes.size());
                    got.truncated = d.bytes.size() > b.size();
                    got.from = d.from;
                    copy_bytes(b.data(), d.bytes.data(), got.size);
                    _queued -= d.bytes.size();
                    _queue.erase(_queue.begin());
                    return expected<udp::datagram, io::error>(got);
                }
                time_point next = _queue.empty() ? time_point() : _queue.front().arrival;
                if (_refused) {
                    next = next == time_point() ? _refused_at : std::min(next, _refused_at);
                }
                if (_deadline[Descriptor::Read] != time_point()) {
                    next = next == time_point() ? _deadline[Descriptor::Read] : std::min(next, _deadline[Descriptor::Read]);
                }
                w.at(_readable, next);
                return nullopt;
            }

            tracked_ptr<SimNet> _net;
            bool _refused = false;        // a port unreachable on its way back (refused_at)
            time_point _refused_at;
            vector<SimDatagram> _queue;   // by arrival, and in the order queued among equals
            size_t _queued = 0;
            uint64_t _order = 0;
            SimWaiters _readable;
            vector<ip_address> _groups;
            bool _loop = true;
            int _ttl = 1;
            bool _shared;
            time_point _deadline[2] = {};
            bool _closed = false;
            std::atomic<bool> _closed_flag = {false};
        };
    }
}
