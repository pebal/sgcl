//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The timers of async (src/async/timer.cpp: the heaps, the thread, its wake;
// DESIGN 247, 1046) against a model, on the manual clock (installed at the
// first input, never let go of: the time moves only by the harness's steps,
// and every step returns once each timer due has fired and the tasks it
// woke have run to their next waits). The input is a program of bytes, each
// operation applied to the library and to the model, a list of the timers
// with their points (the earliest first is the order they must fire in):
//
//   a call's timer added (detail::add_timer, the form of a deadline's and a
//   stop's), from the main thread (the shared heap) or from a worker (a heap
//   of its own); moved earlier (Timers::move_earlier, the delay queue's way),
//   from either; cancelled by its owner (the flag and the count, as a won
//   race cancels its timer); a sleep awaited by a task (sleep_until); a task
//   in a select of a timeout and its stop_token, stopped by its source; an
//   event at a point (at); a step of the clock (0 to 255 us); the runtime
//   stopped (scheduler::stop(): the timers stay in their heaps, the next add
//   or move starts the thread again). A point is now and 0 to 254 us after
//   it, or the end of time (255), which never comes.
//
// What must hold: a timer fires once and never before its point; the calls
// fire in the order of their points (ties in any order); a cancelled call
// and a stopped sleeper's timeout never fire (a stop or a cancel of a timer
// whose point has passed may come after its fire: either is right, the
// model takes both); after each step every timer due has fired, while the
// thread runs; a move is taken exactly when the model says (in its heap,
// not cancelled, earlier than its point); the thread runs exactly when the
// model says (started by an add or a move, joined by the runtime's stop).
// At the end of the input, the stoppables stopped and the calls at the end
// of time cancelled, the clock moved past every point: every timer fired or
// was cancelled or stopped, every task ended; the counts of 1046 for the
// input: the timers added are the model's adds, the moves its moves; on the
// kqueue no wait ended by a point (the manual clock's sleeps are not timed)
// and the adds' triggers of the thread are at most its sleeps and one (a
// trigger takes the flag the thread raises once a sleep); the waits at most
// the sleeps and one; and once the thread is joined (Timers::stop, which
// sweeps the cancelled and the closed) the heaps are empty.
//
// What it leaves to others: the delay queue's operations over its one timer
// (insert, reset, remove, the receive, the close) are delay_queue_fuzz.cpp's,
// whose earlier inserts move the timer as op 2 here does; the interleavings
// of many threads at once are the unit tests' (tests/async/timer.cpp:
// TwoThreadsAddingEarlierPointsAtOnce, AStopRacingAMoveOfItsTimerEndsTheSleepOnce,
// AStopOfTheThreadRacingAMoveFiresTheTimerAtItsLastPoint); ticks are
// TickUntilClosed's.
//
// How many inputs reached the moves and the stops is counted over the
// process and reported at its exit: an input with a move taken, one with a
// stoppable ended by its stop, one with a call cancelled; a run of 1 000
// inputs or more with none of the first two fails at its exit (a mapping of
// the operations that lost them).
//
// Memory: what an input holds grows with its operations (a timer, its
// call's record, a task's frame, a source's state and a select's channel),
// none collected within the input, and every runtime stop joins threads the
// next operation starts again; the caps below bound both per input
// (tests/fuzz/memory_bounds.txt, async/timers, the derivation there).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/async/fuzz/timers_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <src/async/timer_state.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <vector>

namespace {
    using namespace sgcl;
    using Timer = async::detail::Timer;

    void check(bool ok, std::source_location at = std::source_location::current()) {
        if (!ok) {
            std::fprintf(stderr, "timers_fuzz: check failed at line %u\n", (unsigned)at.line());
            __builtin_trap();
        }
    }

    constexpr size_t MaxSteps = 4096;
    constexpr size_t MaxCalls = 2048;        // calls' timers an input adds at most
    constexpr size_t MaxSleeps = 256;        // sleeping tasks
    constexpr size_t MaxStoppables = 64;     // tasks in a select with a stop (a source's state and a channel each)
    constexpr size_t MaxEvents = 256;        // events at a point
    constexpr size_t MaxStops = 32;          // the runtime's stops: each joins the thread and the workers, and the next op starts them again (about 100 KB malloc'd and freed a cycle, and a millisecond or more)

    // One clock for the process: installed at the first input, never let go
    async::manual_clock& the_clock() {
        static async::manual_clock* c = [] {
            async::scheduler::set_workers(2);   // a worker's heap and another's; the runtime's stop joins two
            auto* m = new async::manual_clock();
            m->install();
            return m;
        }();
        return *c;
    }

    int64_t rep(time_point t) {
        return t.time_since_epoch().count();
    }

    // The calls fired, in their order: written by the timers' thread alone
    // (a call runs in its pass), published by the count; read after a step
    struct Fire {
        uint32_t id;
        int64_t at;   // the clock at the call
    };
    std::vector<Fire>& fire_log() {
        static std::vector<Fire>* log = new std::vector<Fire>(MaxCalls + 1);
        return *log;
    }
    std::atomic<size_t> fires = {0};

    struct CallRec {
        uint32_t id;
    };

    void call_fire(void* p) {
        const size_t i = fires.load(std::memory_order_relaxed);
        if (i < fire_log().size()) {
            fire_log()[i] = Fire{static_cast<CallRec*>(p)->id, rep(clock::now())};
        }
        fires.store(i + 1, std::memory_order_release);
    }

    async::task<tracked_ptr<Timer>> add_on_worker(time_point when, tracked_ptr<CallRec> rec) {
        co_return async::detail::add_timer(when, rec, &call_fire);
    }

    async::task<bool> move_on_worker(tracked_ptr<Timer> t, time_point when) {
        co_return async::detail::timers_instance().move_earlier(*t, when);
    }

    async::task<int64_t> sleeper(time_point when) {
        co_await async::sleep_until(when);
        co_return rep(clock::now());
    }

    struct Ended {
        size_t index;   // 0 the timeout, 1 the stop
        int64_t at;
    };

    async::task<Ended> stoppable(time_point when, async::stop_token token) {
        const size_t i = co_await async::select(async::timeout(when, [] {}), token.on_stop([] {}));
        co_return Ended{i, rep(clock::now())};
    }

    enum Kind : uint8_t {
        Call,
        Sleep,
        Stoppable,
        Event
    };

    enum State : uint8_t {
        Armed,
        Cancelled,      // a call cancelled before its point
        Stopped,        // a stoppable stopped before its point
        MaybeStopped,   // stopped with its point passed: the timeout or the stop
        Fired           // a call seen in the log
    };

    struct Entry {
        int64_t when;   // INT64_MAX: the end of time
        uint32_t slot;  // in its kind's handles
        Kind kind;
        State state;
    };

    struct Reach {
        size_t inputs = 0;
        size_t moved = 0;       // a move taken
        size_t stopped = 0;     // a stoppable ended by its stop
        size_t cancelled = 0;   // a call cancelled
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "timers_fuzz: a move taken in %zu of %zu inputs, a stop in %zu, a cancel in %zu\n", reach.moved, reach.inputs, reach.stopped, reach.cancelled);
        const bool lost = reach.inputs >= ReachInputs && (reach.moved == 0 || reach.stopped == 0);
        if (lost) {
            std::fprintf(stderr, "timers_fuzz: the moves or the stops were never reached: the run fails\n");
        }
        check(!lost);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {
        return 0;
    }
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    async::manual_clock& clk = the_clock();
    auto& timers = async::detail::timers_instance();
    ++reach.inputs;
    bool any_moved = false, any_stopped = false, any_cancelled = false;

    std::vector<Entry> model;
    model.reserve(MaxSteps + 1);
    sgcl::vector<tracked_ptr<Timer>> calls;
    sgcl::vector<async::task<int64_t>> sleeps;
    sgcl::vector<async::task<Ended>> stoppables;
    sgcl::vector<async::stop_source> sources;
    sgcl::vector<async::event> events;
    std::vector<uint32_t> call_entry;        // a call's slot -> its entry
    std::vector<uint32_t> stoppable_entry;   // a stoppable's slot -> its entry
    std::vector<uint32_t> pending;           // the entries a step may still have to look at
    uint64_t adds = 0, moves = 0;
    size_t stops = 0;
    bool running = timers.thread_running();
    bool deferred = false;   // the runtime's stop held a worker's add: the workers' next start starts the thread (scheduler.h, timers_deferred)
    fires.store(0, std::memory_order_relaxed);
    size_t seen = 0;
    int64_t last_fired = INT64_MIN;
    const auto c0 = timers.counts();

    auto now = [&] { return rep(clk.now()); };
    auto point = [&](uint8_t d) { return d == 255 ? time_point::max() : clk.now() + std::chrono::microseconds(d); };

    // The calls fired since the last look: each an armed call whose point
    // has come, once, in the order of their points
    auto take_fires = [&] {
        const size_t n = fires.load(std::memory_order_acquire);
        check(n <= fire_log().size());
        for (; seen < n; ++seen) {
            const Fire f = fire_log()[seen];
            check(f.id < model.size());
            Entry& e = model[f.id];
            check(e.kind == Call);
            check(e.state == Armed);   // not cancelled, not fired before
            check(e.when <= f.at);     // never before its point
            check(last_fired <= e.when);
            last_fired = e.when;
            e.state = Fired;
        }
    };

    // After a step: nothing before its point; while the thread runs, every
    // timer due fired and every task it woke ended. An entry done with (a
    // call fired or cancelled: the log's look keeps it from firing again; a
    // task ended, an event set, each looked at) leaves the pending list
    auto check_due = [&] {
        take_fires();
        const int64_t t = now();
        bool look = running;   // while the thread runs, a step fires what is due
        if (deferred && !running && timers.thread_running()) {
            running = true;    // started by the workers' start, after the step's look at it: due timers fire from the next step on
            deferred = false;
        }
        check(timers.thread_running() == running || (deferred && !running));
        for (size_t i = 0; i < pending.size();) {
            const Entry& e = model[pending[i]];
            const bool due = e.when <= t;
            bool done = false;
            switch (e.kind) {
            case Call:
                if (look && due) {
                    check(e.state != Armed);
                }
                done = e.state != Armed;
                break;
            case Sleep: {
                auto& s = sleeps[e.slot];
                if (look && due) {
                    check(s.done());
                }
                if (s.done()) {
                    check(due && s.wait() >= e.when);
                    done = true;
                }
                break;
            }
            case Stoppable: {
                auto& s = stoppables[e.slot];
                if (e.state == Stopped || e.state == MaybeStopped || (look && due)) {
                    check(s.done());
                }
                if (s.done()) {
                    const Ended r = s.wait();
                    check(r.index == 0 || r.index == 1);
                    if (e.state == Stopped) {
                        check(r.index == 1);
                    } else if (e.state == Armed) {
                        check(r.index == 0);
                    }
                    if (r.index == 0) {
                        check(due && r.at >= e.when);
                    }
                    done = e.state != Armed || r.index == 0;   // an armed one ended by its timeout stays done whatever stops it later
                }
                break;
            }
            case Event:
                if (look && due) {
                    check(events[e.slot].is_set());
                }
                if (events[e.slot].is_set()) {
                    check(due);
                    done = true;
                }
                break;
            }
            if (done) {
                pending[i] = pending.back();
                pending.pop_back();
            } else {
                ++i;
            }
        }
    };

    auto step_to = [&](time_point to) {
        clk.advance_to(to);
        check_due();
    };

    auto step = [&](uint8_t d) {
        step_to(clk.now() + std::chrono::microseconds(d));
    };

    auto enter = [&](Entry e) {
        pending.push_back(uint32_t(model.size()));
        model.push_back(e);
    };

    auto add_call = [&](time_point when, bool on_worker) {
        tracked_ptr<CallRec> rec = make_tracked<CallRec>();
        rec->id = uint32_t(model.size());
        call_entry.push_back(uint32_t(model.size()));
        enter(Entry{rep(when), uint32_t(calls.size()), Call, Armed});
        if (on_worker) {
            calls.push_back(async::spawn(add_on_worker(when, rec)).wait());
        } else {
            calls.push_back(async::detail::add_timer(when, rec, &call_fire));
        }
        ++adds;
        running = true;
        deferred = false;
    };

    size_t at = 0;
    auto byte = [&]() -> uint8_t { return at < size ? data[at++] : 0; };
    size_t steps = 0;
    while (at < size && steps++ < MaxSteps) {
        const uint8_t op = byte() & 15;
        switch (op) {
        case 0:
        case 1:   // a call's timer, from the main thread or a worker
            if (calls.size() < MaxCalls) {
                add_call(point(byte()), op == 1);
            }
            break;
        case 2:
        case 3:   // a call moved earlier, from the main thread or a worker
            if (!calls.empty()) {
                const size_t k = byte() % calls.size();
                const uint8_t d = byte();
                const time_point to = clk.now() + std::chrono::microseconds(d == 255 ? 254 : d);
                Entry& e = model[call_entry[k]];
                take_fires();
                const bool expect = e.state == Armed && rep(to) < e.when;   // a call armed earlier than `to` cannot be due: never moved
                const bool got = op == 3 ? async::spawn(move_on_worker(calls[k], to)).wait() : timers.move_earlier(*calls[k], to);
                check(got == expect);
                if (got) {
                    e.when = rep(to);
                    ++moves;
                    any_moved = true;
                    running = true;
                    deferred = false;
                }
            }
            break;
        case 4:   // a call cancelled by its owner, before its point
            if (!calls.empty()) {
                const size_t k = byte() % calls.size();
                Entry& e = model[call_entry[k]];
                if (e.state == Armed && e.when > now()) {
                    calls[k]->cancelled.store(true, std::memory_order_release);
                    async::detail::timer_cancelled(*calls[k]);
                    e.state = Cancelled;
                    any_cancelled = true;
                }
            }
            break;
        case 5:   // a sleep a task awaits
            if (sleeps.size() < MaxSleeps) {
                const uint8_t d = byte();
                const time_point when = clk.now() + std::chrono::microseconds(d == 255 ? 254 : d);
                enter(Entry{rep(when), uint32_t(sleeps.size()), Sleep, Armed});
                if (rep(when) > now()) {   // a point that has come arms nothing (sleep_until's await_ready)
                    ++adds;
                    running = true;
                    deferred = false;
                }
                sleeps.push_back(async::spawn(sleeper(when)));
            }
            break;
        case 6:   // a task in a select of a timeout and its stop
            if (stoppables.size() < MaxStoppables) {
                const time_point when = point(byte());
                stoppable_entry.push_back(uint32_t(model.size()));
                enter(Entry{rep(when), uint32_t(stoppables.size()), Stoppable, Armed});
                sources.push_back(async::stop_source());
                ++adds;
                running = true;
                deferred = false;
                stoppables.push_back(async::spawn(stoppable(when, sources.back().token())));
            }
            break;
        case 7:   // a stoppable stopped by its source
            if (!stoppables.empty()) {
                const size_t k = byte() % stoppables.size();
                Entry& e = model[stoppable_entry[k]];
                if (e.state == Armed) {
                    e.state = e.when > now() ? Stopped : MaybeStopped;
                    if (e.state == Stopped) {
                        any_stopped = true;                      // a stop before the point: the end by the stop, checked
                        pending.push_back(stoppable_entry[k]);   // looked at again: it must end by the stop (an armed one ended by its timeout left the list)
                    }
                }
                sources[k].request_stop();
            }
            break;
        case 8:   // an event at a point
            if (events.size() < MaxEvents) {
                const time_point when = point(byte());
                enter(Entry{rep(when), uint32_t(events.size()), Event, Armed});
                ++adds;
                running = true;
                deferred = false;
                events.push_back(async::at(when));
            }
            break;
        case 14:   // a step of nothing: every timer due fired
            step(0);
            break;
        case 15:   // the runtime stopped: the thread joined, the timers left in their heaps
            if ((byte() & 7) == 0 && stops < MaxStops) {
                ++stops;
                async::scheduler::stop();
                running = false;
                deferred = async::detail::timers_deferred.load(std::memory_order_seq_cst);   // a task ready at the stop added its timer during the workers' join
                check_due();
            }
            break;
        default:   // 9 to 13: a step of the clock
            step(byte());
            break;
        }
    }

    // The end: the stoppables stopped, the calls at the end of time
    // cancelled, the events at it set by hand; the clock past every point,
    // the thread started for it when the runtime's stop left it joined
    int64_t last = now();
    for (Entry& e : model) {
        if (e.kind == Stoppable && e.state == Armed && !stoppables[e.slot].done()) {
            e.state = e.when > now() ? Stopped : MaybeStopped;
            sources[e.slot].request_stop();
        } else if (e.kind == Call && e.state == Armed && e.when == INT64_MAX) {
            calls[e.slot]->cancelled.store(true, std::memory_order_release);
            async::detail::timer_cancelled(*calls[e.slot]);
            e.state = Cancelled;
        }
        if (e.when != INT64_MAX && e.when > last) {
            last = e.when;
        }
    }
    if (!running) {
        enter(Entry{now(), uint32_t(events.size()), Event, Armed});
        ++adds;
        running = true;
        deferred = false;
        events.push_back(async::at(clk.now()));
    }
    step_to(time_point(time_point::duration(last)) + std::chrono::microseconds(1));
    for (const Entry& e : model) {
        switch (e.kind) {
        case Call:
            check(e.state == Fired || e.state == Cancelled);
            break;
        case Sleep:
            check(sleeps[e.slot].done());
            break;
        case Stoppable:
            check(stoppables[e.slot].done());
            check(e.state != Stopped || stoppables[e.slot].wait().index == 1);
            break;
        case Event:
            if (e.when == INT64_MAX) {
                check(!events[e.slot].is_set());
                events[e.slot].set();   // its timer's channel closed: swept with the cancelled
            } else {
                check(events[e.slot].is_set());
            }
            break;
        }
    }
    const auto c1 = timers.counts();
    check(c1.added - c0.added == adds);
    check(c1.moved - c0.moved == moves);
#if SGCL_TIMERS_KQUEUE
    check(c1.by_point == c0.by_point);
    check(c1.triggers - c0.triggers <= c1.sleeps - c0.sleeps + 1);
#endif
    check(c1.waits - c0.waits <= c1.sleeps - c0.sleeps + 1);
    check(timers.heaps_valid());
    timers.stop();             // joined, the cancelled and the closed swept
    check(timers.size() == 0);
    reach.moved += any_moved;
    reach.stopped += any_stopped;
    reach.cancelled += any_cancelled;
    return 0;
}
