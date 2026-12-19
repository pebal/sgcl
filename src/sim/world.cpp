//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The world of a run (DESIGN 531, 609), in the library's simulation variant
// alone.
//
// sim::run stops the runtime (scheduler::stop: the workers, the timers'
// thread, the reactor's and the blocking pool joined), and from then on the
// scheduler is "not running": every frame made ready takes the cold branch
// of enqueue_on_workers to Scheduler::_start_for, whose hook hands it to the
// world; every timer reaches Timers::add, every job BlockingPool::submit, and
// their hooks hand them over too. The calling thread then runs the world
// alone, one step at a time: a step resumes one frame to its next
// suspension, or runs one job, picked among the ready ones by the seed's
// draw (schedule::random), by priorities (pct), or in order (fifo). When
// nothing is ready the time jumps to the earliest timer or delayed entry,
// and what is due there fires, in the order of (time, sequence). Every
// choice is a draw keyed by the seed and by what it decides, never by an
// address or the time of the machine, so the same seed gives the same
// steps, the same faults and the same trace hash in every run and process.
#include <sgcl/async/blocking.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/task_local.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/buggify.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/coroutine.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/crash_kind.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/path.h>
#include <sgcl/io/simulated_disk.h>
#include <sgcl/io/user.h>
#include <sgcl/math/random.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/sim/failure.h>
#include <sgcl/sim/options.h>
#include <sgcl/sim/run.h>
#include <sgcl/sim/world.h>
#include <src/sim/world_state.h>
#include <src/sim/world_test.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/io/os.h>
#include <src/io/simulated_disk_state.h>
#include <src/net/simulated_network_state.h>

#include <algorithm>
#include <cassert>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io::detail {
    struct SimDiskAccess {
        static const tracked_ptr<SimDisk>& disk(const simulated_disk& d) noexcept {
            return d._disk;
        }
    };
}

namespace sgcl::inline v1::net::detail {
    struct SimHostAccess {
        static const tracked_ptr<SimHost>& host(const simulated_network::host& h) noexcept {
            return h._host;
        }
    };
}

namespace sgcl::inline v1::detail {
    constinit std::atomic<bool> sim_running = {false};
}

namespace sgcl::inline v1::crypto::detail {
    void drbg_sim_bump() noexcept;   // src/crypto/detail/drbg.cpp: every thread's generator seeded again at its next call
}

namespace sgcl::inline v1::encoding::detail {
    void uuid_sim_reset() noexcept;  // src/encoding/uuid.cpp: v7's monotonic counter from zero
}

namespace sgcl::inline v1::sim::detail {
    constinit thread_local WorldState* active_world = nullptr;
    uint32_t run_generation = 0;
    constinit sgcl::async::task_local<tracked_ptr<MachineLife>> current_life;
    bool worker_mode = false;
    uint64_t worker_seed = 0;

    namespace {
        // The steady clock's origin of every run: a constant, so that
        // clock::now() reads the same in every run and every process
        constexpr int64_t Origin = int64_t(1) << 40;

        // The keys of the draws
        constexpr uint64_t KeySched = 0x7363686564ull;
        constexpr uint64_t KeyPrio = 0x7072696full;
        constexpr uint64_t KeyChange = 0x6368616e6765ull;
        constexpr uint64_t KeySite = 0x73697465ull;
        constexpr uint64_t KeyFire = 0x66697265ull;
        constexpr uint64_t KeyKnob = 0x6b6e6f62ull;
        constexpr uint64_t KeySwarm = 0x737761726dull;
        constexpr uint64_t KeySelect = 0x73656c656374ull;
        constexpr uint64_t KeyRetry = 0x7265747279ull;
        constexpr uint64_t KeyTest = 0x74657374ull;
        constexpr uint64_t KeyDelay = 0x64656c6179ull;
        constexpr uint64_t KeyNet = 0x6e6574ull;
        constexpr uint64_t KeyDisk = 0x6469736bull;

        constexpr int ExitBlockingWait = 86;
        constexpr int ExitStuck = 87;

        // The tag a frame of a run carries in the upper bits of its live
        // word (core/coroutine.h: FrameLiveWord): the world's bit, the
        // run's number, the task's id. Never an address of the heap
        constexpr uintptr_t TagBit = uintptr_t(1) << 61;

        uint64_t fnv(std::string_view s, uint64_t h = 1469598103934665603ull) noexcept {
            for (unsigned char c : s) {
                h = (h ^ c) * 1099511628211ull;
            }
            return h;
        }

        // The watchdog of a run: a real thread of its own, outside the
        // world, that ends the process when one step does not return in
        // real time (a std::mutex held across an await, a system call that
        // blocks), the seed printed
        struct Watchdog {
            std::atomic<uint64_t> step = {0};
            std::atomic<bool> in_step = {false};
            std::atomic<bool> stop = {false};
            std::mutex m;
            std::condition_variable cv;
            std::thread thread;
            std::chrono::nanoseconds limit{0};
            uint64_t seed = 0;
            std::string scenario;
        };

        Watchdog* watchdog = nullptr;

        // At a run's start and end, the library's state that outlives a
        // run (sketch 3.4): crypto's generators and the thread-local streams
        // of math (and of what draws from them, uuid) seeded again, from the
        // run's draws inside it and from the system outside; uuid v7's
        // monotonic counter from zero
        void crypto_reseed() noexcept {
            crypto::detail::drbg_sim_bump();
            math::detail::fork_generation.fetch_add(1, std::memory_order_relaxed);
            encoding::detail::uuid_sim_reset();
        }
    }

    [[noreturn]] void fatal(failure_kind kind, const char* what);

    namespace {
        void watch(Watchdog* d) {
            uint64_t last = ~uint64_t(0);
            auto since = std::chrono::steady_clock::now();
            std::unique_lock lock(d->m);
            while (!d->stop.load(std::memory_order_acquire)) {
                d->cv.wait_for(lock, std::chrono::milliseconds(20));
                if (d->stop.load(std::memory_order_acquire)) {
                    return;
                }
                const auto now = std::chrono::steady_clock::now();
                if (!d->in_step.load(std::memory_order_acquire)) {
                    last = ~uint64_t(0);
                    continue;
                }
                const uint64_t s = d->step.load(std::memory_order_acquire);
                if (s != last) {
                    last = s;
                    since = now;
                    continue;
                }
                if (d->limit.count() > 0 && now - since > d->limit) {
                    fatal(failure_kind::stuck, "a step did not return in real time (a lock held across an await, a call that blocks)");
                }
            }
        }
    }

    uint64_t mix(uint64_t x) noexcept {
        x += 0x9e3779b97f4a7c15ull;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return x ^ (x >> 31);
    }

    uint64_t draw_of(const WorldState& w, uint64_t key, uint64_t a, uint64_t b) noexcept {
        return mix(w.seed ^ mix(key ^ mix(a ^ mix(b + 0x51))));
    }

    double unit_of(uint64_t r) noexcept {
        return double(r >> 11) * 0x1.0p-53;
    }

    const char* kind_name(failure_kind k) noexcept {
        switch (k) {
            case failure_kind::check: return "check";
            case failure_kind::exception: return "exception";
            case failure_kind::unhandled: return "unhandled";
            case failure_kind::deadlock: return "deadlock";
            case failure_kind::time_limit: return "time_limit";
            case failure_kind::step_limit: return "step_limit";
            case failure_kind::escape: return "escape";
            case failure_kind::blocking_wait: return "blocking_wait";
            case failure_kind::nondeterminism: return "nondeterminism";
            case failure_kind::stuck: return "stuck";
        }
        return "check";
    }

    bool kind_of(std::string_view name, failure_kind& k) noexcept {
        for (int i = 0; i <= int(failure_kind::stuck); ++i) {
            if (name == kind_name(failure_kind(i))) {
                k = failure_kind(i);
                return true;
            }
        }
        return false;
    }

    namespace {
        // A JSON string's text, escaped
        void json_text(std::string& out, std::string_view s) {
            for (unsigned char c : s) {
                if (c == '"' || c == '\\') {
                    out += '\\';
                    out += char(c);
                } else if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += char(c);
                }
            }
        }

        std::string seconds_text(int64_t ns) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "%" PRId64 ".%06" PRId64, ns / 1000000000, (ns % 1000000000) / 1000);
            return buf;
        }

        std::string exe_path() {
            auto e = io::executable();
            return e ? e->str() : std::string("<program>");
        }

        // How a failure is replayed: run()'s by the same call (the seed is
        // its argument), explore()'s by SGCL_SIM_SEED in the program; with
        // the hash key the seeds ran under when it is known (the
        // environment's, or the one explore gives its worker processes), so
        // the hash containers iterate in the same order
        std::string replay_line(uint64_t seed, Replay how) {
            std::string key;
            if (const char* k = std::getenv("SGCL_HASH_SEED"); k && *k) {
                key = k;
            } else if (how == Replay::explore_processes) {
                key = WorkerHashKey;
            }
            const std::string env = key.empty() ? std::string() : "SGCL_HASH_SEED=" + key + " ";
            if (how == Replay::run) {
                return env + "sim::run(" + std::to_string(seed) + ", ...) again in " + exe_path();
            }
            return env + "SGCL_SIM_SEED=" + std::to_string(seed) + " " + exe_path();
        }
    }

    void trace_event(WorldState& w, std::string_view kind, std::string_view fields, uint64_t h1, uint64_t h2) {
        w.hash = mix(w.hash ^ mix(fnv(kind) ^ mix(fnv(fields) ^ mix(h1 ^ mix(h2)))));
        if (!w.keep) {
            return;
        }
        std::string line = "{\"s\":" + std::to_string(w.step) + ",\"t\":\"" + seconds_text(w.now) + "\",\"ev\":\"";
        line += kind;
        line += '"';
        if (!fields.empty()) {
            line += ',';
            line += fields;
        }
        line += '}';
        constexpr size_t Cap = size_t(1) << 18;   // the last 262,144 events
        if (w.lines.size() == Cap) {
            w.lines.pop_front();
            ++w.dropped_lines;
        }
        w.lines.push_back(std::move(line));
    }

    void fail(WorldState& w, failure_kind kind, std::string signature) {
        if (w.failed.failed) {
            return;
        }
        w.failed.failed = true;
        w.failed.kind = kind;
        w.failed.signature = std::move(signature);
        w.failed.step = w.step;
        w.failed.at = w.now;
    }

    // The process ends with the failure printed: what no step can return
    // from (a thread's wait on the run's own thread, a step that never
    // returns). A worker process of explore writes its result line first
    [[noreturn]] void fatal(failure_kind kind, const char* what) {
        WorldState* w = active_world;   // the run's thread's; on the watchdog's thread its own copies and the run's published step and time
        const uint64_t seed = w ? w->seed : (watchdog ? watchdog->seed : 0);
        const std::string scenario = w ? w->scenario : (watchdog ? watchdog->scenario : std::string());
        const uint64_t step = w ? w->step : (watchdog ? watchdog->step.load(std::memory_order_acquire) : 0);
        const int64_t now = w ? w->now : sgcl::detail::manual_clock_now.load(std::memory_order_acquire) - Origin;
        if (worker_mode) {
            std::string hex;
            for (unsigned char c : std::string_view(what)) {
                char b[3];
                std::snprintf(b, sizeof b, "%02x", c);
                hex += b;
            }
            std::printf("R %" PRIu64 " fail %s %" PRIu64 " %" PRId64 " 0 %s -\n", worker_seed, kind_name(kind), step, now, hex.empty() ? "-" : hex.c_str());
            std::fflush(stdout);
        }
        const std::string replay = replay_line(seed, scenario.empty() ? Replay::run : worker_mode ? Replay::explore_processes : Replay::explore);
        std::fprintf(stderr, "sim: \"%s\" failed at seed %" PRIu64 " (%s: %s) at step %" PRIu64 "; the process ends; replay: %s\n",
                     scenario.c_str(), seed, kind_name(kind), what, step, replay.c_str());
        std::fflush(stderr);
        std::_Exit(kind == failure_kind::stuck ? ExitStuck : ExitBlockingWait);
    }

    // --- the hooks ------------------------------------------------------------

    bool on_world_thread() noexcept {
        return active_world != nullptr;
    }

    namespace {
        // What reaches a run from a thread that is not the run's (DESIGN
        // 909): the one word of a run such a thread reads and writes, never
        // the world itself. The run's number in the upper half, its state in
        // the lower: Closed outside a run, Open while it runs, Reported + i
        // once a thread outside has left the world (i the index of its text
        // in foreign_texts). The first such thread wins, by a
        // compare-exchange from the run's open word; the run's thread reads
        // the word before each step and records the failure itself, with its
        // own step and time, and closes the word at the run's end. A thread
        // that read the word of a run that has ended since finds its
        // exchange refused and records nothing, in that run or a later one.
        // No lock and no managed object: a destructor the collector runs
        // reports through it too. A line of its own: the run's thread reads
        // it at every step
        struct alignas(sgcl::config::cache_line_size) ForeignSlot {
            std::atomic<uint64_t> word = {0};
        };

        constexpr uint64_t StateMask = 0xFFFFFFFFull;
        constexpr uint64_t Closed = 0;
        constexpr uint64_t Open = 1;
        constexpr uint64_t Reported = 2;

        constinit ForeignSlot foreign;

        // The texts of the reports, the library's literals, each given an
        // index once (a process-wide table that only grows: the library has
        // a fixed set of them, fewer than it holds); a text past the table
        // is reported by the one below
        constexpr unsigned ForeignTextCount = 64;
        constinit std::atomic<const char*> foreign_texts[ForeignTextCount] = {};
        constexpr const char* ForeignUnnamed = "a thread outside the run left the world";

        uint64_t text_index(const char* what) noexcept {
            for (unsigned i = 0; i < ForeignTextCount; ++i) {
                const char* t = foreign_texts[i].load(std::memory_order_acquire);
                if (!t && foreign_texts[i].compare_exchange_strong(t, what, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return i;
                }
                if (t == what) {
                    return i;
                }
            }
            return ForeignTextCount;
        }

        const char* text_at(uint64_t i) noexcept {
            return i < ForeignTextCount ? foreign_texts[i].load(std::memory_order_acquire) : ForeignUnnamed;
        }

        // The run's word as a thread that is not the run's finds it
        uint64_t foreign_seen() noexcept {
            return foreign.word.load(std::memory_order_acquire);
        }

        bool run_open(uint64_t seen) noexcept {
            return (seen & StateMask) != Closed;
        }

        // A thread that is not the run's left the world of the run whose
        // word it read: recorded unless another report came first or that
        // run has ended
        void report_foreign(uint64_t seen, const char* what) noexcept {
            if ((seen & StateMask) != Open) {
                return;   // reported already
            }
            const uint64_t index = text_index(what);
            if (auto hook = foreign_report_test_hook.load(std::memory_order_acquire)) [[unlikely]] {
                hook();
            }
            (void)foreign.word.compare_exchange_strong(seen, (seen & ~StateMask) | (Reported + index), std::memory_order_release, std::memory_order_relaxed);
        }

        // On the run's thread: a report of a thread outside, read from the
        // word, as the run's failure (the first one wins, as ever)
        SGCL_NOINLINE void take_foreign(WorldState& w, uint64_t seen) {
            if ((seen & StateMask) >= Reported) {
                fail(w, failure_kind::escape, text_at((seen & StateMask) - Reported));
            }
        }

        // options::workers of the run in progress, for every thread
        constinit std::atomic<unsigned> run_workers = {1};
    }

    constinit std::atomic<void (*)()> foreign_report_test_hook = {nullptr};

    namespace {
        // The life a frame carries (its task-locals' chain), null for one
        // started outside every machine
        tracked_ptr<MachineLife> life_of(sgcl::detail::FrameWord* frame) noexcept {
            for (auto n = async::detail::frame_header(frame).locals.get(); n; n = n->next.get()) {
                if (n->key == &current_life) {
                    return static_cast<const async::detail::TaskLocalValue<tracked_ptr<MachineLife>>*>(n)->value;
                }
            }
            return tracked_ptr<MachineLife>();
        }

        tracked_ptr<MachineLife> life_here() noexcept {
            if (auto f = async::detail::current_frame) {
                return life_of(f);
            }
            return tracked_ptr<MachineLife>();
        }

        // The life of the calling code: its frame's, else the step's (a
        // blocking job's or a timer's, which run in no frame of their own;
        // null in a step of none). A job a job submits, a timer it arms and
        // signals it registers carry it, so they are its machine's and stop
        // with its crash
        tracked_ptr<MachineLife> life_of_the_step(const WorldState& w) noexcept {
            tracked_ptr<MachineLife> life = life_here();
            return life ? life : w.life;
        }

        // The task id of a frame: its tag, given at its first push in this run
        uint32_t task_of(WorldState& w, sgcl::detail::FrameWord* frame, bool& born) {
            auto word = sgcl::detail::frame_live_word(frame);
            const uintptr_t v = word.load(std::memory_order_relaxed);
            const uintptr_t tag = v >> 1;
            if ((tag & TagBit) && ((tag >> 32) & 0xFFFF) == (w.generation & 0xFFFF)) {
                born = false;
                return uint32_t(tag);
            }
            const uint32_t id = w.next_task++;
            const uintptr_t mine = TagBit | (uintptr_t(w.generation & 0xFFFF) << 32) | id;
            word.store((mine << 1) | (v & 1), std::memory_order_relaxed);
            born = true;
            return id;
        }

        void heap_push_delayed(WorldState& w, Entry e) {
            w.delayed.push_back(std::move(e));
            std::push_heap(w.delayed.begin(), w.delayed.end(), [](const Entry& a, const Entry& b) {
                return a.at != b.at ? a.at > b.at : a.order > b.order;
            });
        }

        Entry heap_pop_delayed(WorldState& w) {
            std::pop_heap(w.delayed.begin(), w.delayed.end(), [](const Entry& a, const Entry& b) {
                return a.at != b.at ? a.at > b.at : a.order > b.order;
            });
            Entry e = std::move(w.delayed.back());
            w.delayed.pop_back();
            return e;
        }

        constexpr auto TimerLater = [](const TimerEntry& a, const TimerEntry& b) {
            return a.when != b.when ? a.when > b.when : a.seq > b.seq;
        };

        void timer_push(WorldState& w, TimerEntry e) {
            w.timers.push_back(std::move(e));
            std::push_heap(w.timers.begin(), w.timers.end(), TimerLater);
        }

        TimerEntry timer_pop(WorldState& w) {
            std::pop_heap(w.timers.begin(), w.timers.end(), TimerLater);
            TimerEntry e = std::move(w.timers.back());
            w.timers.pop_back();
            return e;
        }

        int64_t virtual_of(time_point t) noexcept {
            const int64_t v = int64_t(t.time_since_epoch().count()) - Origin;
            return v;
        }

        // An entry made ready, now or (delay > 0) later
        void make_ready(WorldState& w, Entry e, int64_t delay) {
            e.order = w.order++;
            if (delay > 0) {
                e.at = w.now + delay;
                heap_push_delayed(w, std::move(e));
            } else {
                w.ready.push_back(std::move(e));
            }
        }

        // A frame made ready on the world's thread
        void push_frame(WorldState& w, Frame frame) {
            Entry e;
            bool born = false;
            e.task = task_of(w, frame.get(), born);
            e.life = life_of(frame.get());
            if (e.life && !e.life->alive) {
                return;   // a task of a crashed machine: never runs again
            }
            if (born) {
                std::string f = "\"task\":" + std::to_string(e.task) + ",\"parent\":" + std::to_string(w.task) + ",\"m\":\"";
                json_text(f, e.life ? e.life->machine->name.as_string_view() : std::string_view("main"));
                f += '"';
                trace_event(w, "task", f, e.task, w.task);
            }
            int64_t delay = w.in_job ? w.charge : 0;
            if (w.o.order == schedule::pct && e.task == w.task) {
                w.priority[e.task] = --w.lowered;   // a task that makes itself ready again (a yield) drops below the others
            }
            if (buggify(fault::delayed_wake)) {
                delay += 1 + int64_t(draw_of(w, KeyDelay, w.order, 1) % 5000000);   // 0 to 5 ms later: a busy worker
            }
            e.frame = std::move(frame);
            make_ready(w, std::move(e), delay);
        }
    }

    bool take_frames(tracked_ptr<sgcl::detail::FrameWord>* frames, unsigned n) {
        if (WorldState* w = active_world) {
            for (unsigned i = 0; i < n; ++i) {
                push_frame(*w, std::move(frames[i]));
            }
            return true;
        }
        // another thread: a destructor the collector runs for a frame of an
        // earlier run (dropped, as the frame was abandoned), or the
        // program's own thread or destructor waking a task of this run: it
        // left the world. The frames are dropped, the world not touched
        const uint64_t seen = foreign_seen();
        if (!run_open(seen)) {
            return false;
        }
        const uint32_t generation = uint32_t(seen >> 32);
        bool left = !sgcl::detail::sweeping;
        for (unsigned i = 0; i < n; ++i) {
            const uintptr_t tag = sgcl::detail::frame_live_word(frames[i].get()).load(std::memory_order_relaxed) >> 1;
            left = left || ((tag & TagBit) && ((tag >> 32) & 0xFFFF) == (generation & 0xFFFF));
            frames[i] = nullptr;
        }
        if (left) {
            report_foreign(seen, sgcl::detail::sweeping ? "a destructor the collector ran woke a task of the run" : "a thread outside the run woke a task (a std::thread, a callback of the system)");
        }
        return true;
    }

    bool take_timer(root_ptr<async::detail::Timer>& t) {
        WorldState* w = active_world;
        if (!w) {
            const uint64_t seen = foreign_seen();
            if (!run_open(seen)) {
                return false;
            }
            if (!sgcl::detail::sweeping) {
                report_foreign(seen, "a thread outside the run armed a timer");
            }
            return true;   // dropped
        }
        TimerEntry e;
        e.when = virtual_of(t->when);
        e.seq = w->timer_seq++;
        e.timer = t.ptr();
        e.life = life_of_the_step(*w);
        timer_push(*w, std::move(e));
        return true;
    }

    bool take_job(const tracked_ptr<async::detail::BlockingJobBase>& job) {
        WorldState* w = active_world;
        if (!w) {
            const uint64_t seen = foreign_seen();
            if (!run_open(seen)) {
                return false;
            }
            report_foreign(seen, sgcl::detail::sweeping ? "a destructor the collector ran submitted a blocking job" : "a thread outside the run submitted a blocking job");
            return true;   // dropped
        }
        Entry e;
        e.job = job;
        e.life = life_of_the_step(*w);
        e.task = w->task;
        int64_t delay = 0;
        if (buggify(fault::pool_saturated)) {
            delay = 1000000 + int64_t(draw_of(*w, KeyDelay, w->order, 2) % 99000000);   // 1 to 100 ms: every thread of the pool busy
        }
        make_ready(*w, std::move(e), delay);
        return true;
    }

    unsigned workers() noexcept {
        return run_workers.load(std::memory_order_relaxed);
    }

    void blocking_wait(const char* what) noexcept {
        if (active_world) {
            fatal(failure_kind::blocking_wait, what);
        }
    }

    void escape(const char* what) noexcept {
        if (WorldState* w = active_world) {
            fail(*w, failure_kind::escape, what);
            return;
        }
        const uint64_t seen = foreign_seen();
        if (run_open(seen)) {
            report_foreign(seen, what);
        }
    }

    namespace {
        // The handler the program had when the run began (run_raw stores it
        // before it installs on_unhandled_in_run, and again after): what
        // reaches a run off its thread, or is not the run's, goes there
        constinit std::atomic<void (*)(std::exception_ptr)> program_handler = {nullptr};

        // The program's handler called with an exception nobody read; the
        // default one where none was stored yet
        void report_to_program(const std::exception_ptr& e) noexcept {
            auto h = program_handler.load(std::memory_order_acquire);
            (h ? h : &async::detail::unhandled_default)(e);
        }
    }

    // A task's frame tagged by a run (task_of) belongs to that run. Its
    // exception nobody read fails the run (the handler in place,
    // on_unhandled_in_run) when it is found on the run's thread while the
    // run runs. One found by the collector's sweep, a destructor it runs for
    // what held the task's object (a frame a run abandoned, or an object of
    // the program, swept apart from the task's own frame: the report cannot
    // tell them apart), during the run or after it, at a time no seed
    // replays, reaches no handler: dropped (DESIGN 907). One of an earlier
    // run found on a later run's thread is not the later run's: the
    // program's handler. Anywhere else (a thread of the program, not
    // sweeping, that lets go of the task: after the run, or during it) the
    // handler in place takes it, as for any task: the program's, or
    // on_unhandled_in_run, which passes it to the program's. The world is not
    // read off its thread: the tag says whose the frame is, `active_world`
    // (the run's thread's own) whether this is the run's thread, `sweeping`
    // whether the collector runs the destructor
    bool unhandled_taken(sgcl::detail::FrameWord* frame, const std::exception_ptr& e) noexcept {
        const uintptr_t tag = sgcl::detail::frame_live_word(frame).load(std::memory_order_relaxed) >> 1;
        if (!(tag & TagBit)) {
            return false;   // no run's task: the handler's
        }
        if (WorldState* w = active_world) {
            if (((tag >> 32) & 0xFFFF) == (w->generation & 0xFFFF)) {
                return false;   // the run's own, on its thread: the run's handler fails it
            }
            report_to_program(e);   // a task of an earlier run, let go of during this one
            return true;
        }
        return sgcl::detail::sweeping;   // the collector's sweep, whatever held the task: dropped
    }

    uint32_t draw_select() noexcept {
        return uint32_t(draw_next(KeySelect));
    }

    double draw_retry() noexcept {
        return unit_of(draw_next(KeyRetry));
    }

    bool take_signals(std::initializer_list<int> numbers, const tracked_ptr<void>& keep, async::detail::ChannelState<int>* ch) {
        WorldState* w = active_world;
        if (!w) {
            const uint64_t seen = foreign_seen();
            if (!run_open(seen)) {
                return false;
            }
            report_foreign(seen, "a thread outside the run registered signals");
            return true;   // not registered
        }
        tracked_ptr<MachineLife> life = life_of_the_step(*w);   // a blocking job's registration its machine's
        tracked_ptr<MachineState> m = life ? life->machine : w->main;
        SignalRegistration r;
        for (int n : numbers) {
            if (n > 0 && n < 64) {
                r.numbers |= uint64_t(1) << n;
            }
        }
        r.keep = keep;
        r.ch = ch;
        m->signals.push_back(std::move(r));
        return true;
    }

    void charge(duration d) noexcept {
        WorldState* w = active_world;
        if (w && w->in_job) {
            w->charge += d.nanoseconds();
        }
    }

    void trace_device(std::string_view kind, std::string_view text) noexcept {
        if (WorldState* w = active_world) {
            try {
                trace_event(*w, kind, text);
            } catch (...) {
            }
        }
    }

    uint64_t draw(uint64_t key, uint64_t a) noexcept {
        WorldState* w = active_world;
        return w ? draw_of(*w, key, a) : mix(key ^ a);
    }

    uint64_t draw_next(uint64_t key) noexcept {
        WorldState* w = active_world;
        if (!w) {
            return mix(key ^ uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()));
        }
        const uint64_t n = w->draws[key]++;
        return draw_of(*w, key, n, 7);
    }

    void draw_bytes(uint64_t key, unsigned char* out, size_t n) noexcept {
        while (n > 0) {
            uint64_t v = draw_next(key);
            const size_t k = std::min<size_t>(n, 8);
            sgcl::detail::copy_bytes(out, &v, k);
            out += k;
            n -= k;
        }
    }

    int64_t wall_now_ns() noexcept {
        if (sgcl::detail::manual_clock_installed.load(std::memory_order_acquire)) {
            const auto moved = sgcl::detail::manual_clock_now.load(std::memory_order_acquire) - sgcl::detail::manual_clock_origin.load(std::memory_order_relaxed);
            return sgcl::detail::manual_clock_wall_origin.load(std::memory_order_relaxed) + std::chrono::duration_cast<std::chrono::nanoseconds>(time_point::duration(moved)).count();
        }
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    namespace {
        // The machine of the calling task: its frame's, else the step's (a
        // blocking job's or a timer's, which run in no frame of their own),
        // else the main machine
        tracked_ptr<MachineState> machine_here() {
            WorldState* w = active_world;
            if (!w) {
                return tracked_ptr<MachineState>();
            }
            tracked_ptr<MachineLife> life = life_of_the_step(*w);
            return life ? life->machine : w->main;
        }
    }

    std::optional<std::string> machine_getenv(std::string_view name) {
        auto m = machine_here();
        if (!m) {
            return std::nullopt;
        }
        for (auto& [k, v] : m->environment) {
            if (k.as_string_view() == name) {
                return std::string(v.as_string_view());
            }
        }
        return std::nullopt;
    }

    bool machine_setenv(std::string_view name, std::string_view value, bool remove) {
        auto m = machine_here();
        if (!m) {
            return false;
        }
        for (size_t i = 0; i < m->environment.size(); ++i) {
            if (m->environment[i].first.as_string_view() == name) {
                if (remove) {
                    m->environment.erase(m->environment.begin() + ptrdiff_t(i));
                } else {
                    m->environment[i].second = string(value);
                }
                return true;
            }
        }
        if (!remove) {
            m->environment.push_back(pair<string, string>(string(name), string(value)));
        }
        return true;
    }

    bool machine_user(std::string_view name, io::user& out) {
        auto m = machine_here();
        if (!m) {
            return false;
        }
        for (const auto& u : m->users) {
            if (u.name.as_string_view() == name) {
                out = u;
                return true;
            }
        }
        return false;
    }

    bool machine_user(uint32_t uid, io::user& out) {
        auto m = machine_here();
        if (!m) {
            return false;
        }
        for (const auto& u : m->users) {
            if (u.uid == uid) {
                out = u;
                return true;
            }
        }
        return false;
    }

    bool machine_current_user(io::user& out) {
        auto m = machine_here();
        if (!m || m->users.empty()) {
            return false;
        }
        out = m->users.front();
        return true;
    }

    bool machine_group(std::string_view name, io::group& out) {
        auto m = machine_here();
        if (!m) {
            return false;
        }
        for (const auto& g : m->groups) {
            if (g.name.as_string_view() == name) {
                out = g;
                return true;
            }
        }
        return false;
    }

    bool machine_group(uint32_t gid, io::group& out) {
        auto m = machine_here();
        if (!m) {
            return false;
        }
        for (const auto& g : m->groups) {
            if (g.gid == gid) {
                out = g;
                return true;
            }
        }
        return false;
    }

    int process_id() noexcept {
        return active_world ? 1 : int(::getpid());
    }

    uint64_t count_next(uint64_t key) noexcept {
        WorldState* w = active_world;
        if (!w) {
            static constinit std::atomic<uint64_t> outside = {0};
            return outside.fetch_add(1, std::memory_order_relaxed) + 1;   // a thread outside the run: a count of the process, the world not touched
        }
        return ++w->draws[key ^ 0x636f756e74000000ull];   // apart from draw_next's stream of the same key
    }

    std::string machine_hostname() {
        auto m = machine_here();
        return m ? std::string(m->hostname.as_string_view()) : std::string("localhost");
    }

    uint64_t machine_key() noexcept {
        WorldState* w = active_world;
        auto m = machine_here();
        if (!w || !m) {
            return 0;
        }
        return uint64_t(w->generation) << 32 | (uint64_t(m->index) + 1);   // never 0 for a machine
    }

    // --- buggify --------------------------------------------------------------

    namespace {
        const char* fault_name(uint32_t bits) noexcept {
            static const char* const names[] = {
                "short_io", "io_error", "no_space", "too_many_files", "slow_io", "delayed_wake", "late_timer", "pool_saturated",
                "connection_reset", "connect_error", "timeout", "accept_error", "dns_failure", "stale_connection", "server_close",
                "flow_control", "small_buffers"};
            if (bits & (1u << 31)) {
                return "user";
            }
            for (unsigned i = 0; i < 17; ++i) {
                if (bits & (1u << i)) {
                    return names[i];
                }
            }
            return "user";
        }

        // A source file as a fault id names it: from the tree's top
        // directory of the library or the tests, else the base name
        std::string_view short_file(const char* file) noexcept {
            std::string_view f(file);
            size_t best = std::string_view::npos;
            for (std::string_view top : {std::string_view("/src/"), std::string_view("/sgcl/"), std::string_view("/tests/")}) {
                const size_t at = f.rfind(top);
                if (at != std::string_view::npos && (best == std::string_view::npos || at > best)) {
                    best = at;
                }
            }
            if (best != std::string_view::npos) {
                return f.substr(best + 1);
            }
            const size_t slash = f.rfind('/');
            return slash == std::string_view::npos ? f : f.substr(slash + 1);
        }

        uint32_t mask_here(WorldState& w) noexcept {
            uint32_t mask = w.fault_mask;
            if (w.life && w.life->machine) {
                mask &= static_cast<uint32_t>(w.life->machine->faults);
            }
            return mask;
        }

        bool decide(fault f, const char* file, uint_least32_t line, uint_least32_t column, bool knob) noexcept {
            WorldState* w = active_world;
            if (!w) {
                return false;
            }
            const uint32_t cls = static_cast<uint32_t>(f);
            if (!(cls & mask_here(*w))) {
                return false;
            }
            const std::string_view file_name = short_file(file);
            const uint64_t id = mix(fnv(file_name) ^ mix((uint64_t(line) << 20) ^ column));
            try {
                Site& site = w->sites[id];
                if (site.live < 0) {
                    site.live = unit_of(draw_of(*w, KeySite, id)) < w->o.site_activation ? 1 : 0;
                }
                if (!site.live) {
                    return false;
                }
                uint64_t hit;
                if (knob) {
                    if (site.knob >= 0) {
                        return site.knob == 1;
                    }
                    hit = 0;
                    site.knob = unit_of(draw_of(*w, KeyKnob, id)) < 0.5 ? 1 : 0;
                    if (!site.knob) {
                        return false;
                    }
                } else {
                    hit = site.hits++;
                    if (unit_of(draw_of(*w, KeyFire, id, hit)) >= w->o.site_rate) {
                        return false;
                    }
                }
                std::string fid = fault_name(cls);
                fid += '@';
                fid += file_name;
                fid += ':';
                fid += std::to_string(line);
                fid += '#';
                fid += std::to_string(hit);
                if (w->allow_list && !w->allowed.count(fid)) {
                    if (knob) {
                        site.knob = 0;
                    }
                    return false;
                }
                std::string fields = "\"id\":\"";
                json_text(fields, fid);
                fields += "\",\"task\":" + std::to_string(w->task);
                trace_event(*w, "fault", fields);
                w->fired.push_back(std::move(fid));
                return true;
            } catch (...) {
                return false;
            }
        }
    }
}

namespace sgcl::inline v1::detail {
    bool sim_buggify(fault f, const char* file, uint_least32_t line, uint_least32_t column) noexcept {
        return sim::detail::decide(f, file, line, column, false);
    }

    bool sim_buggify_knob(fault f, const char* file, uint_least32_t line, uint_least32_t column) noexcept {
        return sim::detail::decide(f, file, line, column, true);
    }
}

namespace sgcl::inline v1::sim::detail {
    WorldState::WorldState(const options& opts, uint64_t s)
    : o(opts)
    , seed(s)
    , net([&] {
        net::simulated_network::options n;
        n.seed = mix(s ^ KeyNet);
        n.default_link = opts.link;
        return n;
    }()) {
    }

    namespace {
        // A machine's accounts (DESIGN 1585): the ones given, or the
        // default, root's beside them; refused where no lookup could find one
        // or two answer one name or id
        [[noreturn]] void bad_account(const char* what) {
            throw invalid_argument(std::string("sim::world::add_machine: ") + what);
        }

        // The text of a home the disk could not make, with the system's reason
        std::string home_refused(std::string_view home, int e) {
            return "an account's home " + std::string(home.substr(0, 64)) + (home.size() > 64 ? "..." : "") + " cannot be made: " +
                   std::generic_category().message(e);
        }

        bool names_nothing(const string& s) noexcept {
            return s.empty() || s.as_string_view().find('\0') != std::string_view::npos;
        }

        // Whether two of the keys are equal: sorted, then neighbours
        // compared (O(n log n) in the accounts given)
        template<class Key>
        bool repeats(std::vector<Key> keys) {
            std::sort(keys.begin(), keys.end());
            return std::adjacent_find(keys.begin(), keys.end()) != keys.end();
        }

        void check_accounts(const machine_options& o) {
            std::vector<std::string_view> names;
            std::vector<uint32_t> ids;
            names.reserve(o.users.size());
            ids.reserve(o.users.size());
            for (const io::user& u : o.users) {
                if (names_nothing(u.name)) {
                    bad_account("an account's name is empty or holds a NUL");
                }
                if (u.home.as_string_view().find('\0') != std::string_view::npos || u.shell.as_string_view().find('\0') != std::string_view::npos) {
                    bad_account("an account's home or shell holds a NUL");
                }
                if (!u.home.empty() && io::path::clean(u.home) != u.home) {
                    bad_account("an account's home is no clean path (\".\" or \"..\" in it, a separator doubled or at its end)");
                }
                if (u.uid == uint32_t(-1) || u.gid == uint32_t(-1)) {
                    bad_account("an account's id is uint32_t(-1), which names no account");
                }
                names.push_back(u.name.as_string_view());
                ids.push_back(u.uid);
            }
            if (repeats(std::move(names)) || repeats(std::move(ids))) {
                bad_account("two accounts have one name or one uid");
            }
            names.clear();
            ids.clear();
            for (const io::group& g : o.groups) {
                if (names_nothing(g.name)) {
                    bad_account("a group's name is empty or holds a NUL");
                }
                if (g.gid == uint32_t(-1)) {
                    bad_account("a group's id is uint32_t(-1), which names no group");
                }
                names.push_back(g.name.as_string_view());
                ids.push_back(g.gid);
            }
            if (repeats(std::move(names)) || repeats(std::move(ids))) {
                bad_account("two groups have one name or one gid");
            }
        }

        // The account a machine's tasks run as when none is given: the same
        // on every host, an ordinary one (not root), the first useradd gives
        // on Debian, Ubuntu and Fedora
        io::user default_account() {
            return io::user{.uid = 1000, .gid = 1000, .name = string("sim"), .home = string("/home/sim"), .shell = string("/bin/sh")};
        }

        void set_accounts(MachineState& m, const machine_options& o) {
            m.users = o.users.empty() ? vector<io::user>{default_account()} : o.users;
            bool root = false;
            for (const auto& u : m.users) {
                root = root || u.uid == 0 || u.name == string("root");
            }
            if (!root) {
                m.users.push_back(io::user{.uid = 0, .gid = 0, .name = string("root"), .home = string("/root"), .shell = string("/bin/sh")});
            }
            if (!o.groups.empty()) {
                m.groups = o.groups;
            } else {
                // one group an account, named after it, of its gid (as
                // useradd makes a user's own group); the first account of a
                // gid names it (the accounts' names are unique, checked)
                std::set<uint32_t> taken;
                for (const auto& u : m.users) {
                    if (taken.insert(u.gid).second) {
                        m.groups.push_back(io::group{.gid = u.gid, .name = u.name});
                    }
                }
            }
            bool root_group = false;
            for (const auto& g : m.groups) {
                root_group = root_group || g.gid == 0 || g.name == string("root");
            }
            if (!root_group) {
                m.groups.push_back(io::group{.gid = 0, .name = string("root")});
            }
            // the first account's variables, as login sets them, where the
            // environment given does not name them
            const io::user& first = m.users.front();
            auto add = [&m](const char* name, const string& value) {
                for (const auto& [k, v] : m.environment) {
                    if (k.as_string_view() == name) {
                        return;
                    }
                }
                m.environment.push_back(pair<string, string>(string(name), value));
            };
            if (!first.home.empty()) {
                add("HOME", first.home);
            }
            add("LOGNAME", first.name);
            add("USER", first.name);
            // every account's home on the disk, its own (root's 0700), the
            // directories above it root's; a home there already stays as it
            // is, its owner's (/tmp root's, a home two accounts share the
            // first's in the order given); one the disk cannot make (a name
            // longer than a file system's) is refused, the machine not made;
            // what the tasks make, the first account's
            auto disk = io::detail::SimDiskAccess::disk(m.disk);
            for (const auto& u : m.users) {
                const std::string_view home = u.home.as_string_view();
                if (!home.empty() && home.front() == '/' && home != "/") {
                    if (int e = io::detail::sim_setup_directory(*disk, home, u.uid == 0 ? 0700 : 0755, u.uid, u.gid)) {
                        bad_account(home_refused(home, e).c_str());
                    }
                }
            }
            disk->owner = (uint64_t(first.uid) << 32) | first.gid;
        }

        tracked_ptr<MachineState> new_machine(const tracked_ptr<WorldState>& w, const string& name, const machine_options& o, bool main) {
            check_accounts(o);
            io::simulated_disk::options d = o.disk ? *o.disk : w->o.disk;
            d.seed = mix(w->seed ^ KeyDisk ^ (uint64_t(w->machines.size()) << 8) ^ d.seed);
            tracked_ptr<MachineState> m = make_tracked<MachineState>(d);
            m->name = name;
            m->index = uint32_t(w->machines.size());
            m->environment = o.environment;
            m->hostname = o.hostname.empty() ? name : o.hostname;
            set_accounts(*m, o);   // before the host: a home refused leaves nothing on the network
            if (main) {
                m->host = w->net.main_host();
            } else if (o.address) {
                m->host = w->net.add_host(name, *o.address);
            } else {
                m->host = w->net.add_host(name);
            }
            m->world = w;
            m->life = make_tracked<MachineLife>();
            m->life->machine = m;
            w->machines.push_back(m);
            return m;
        }

        template<class T>
        void push_local(async::detail::FrameHeader& h, const void* key, T value) {
            tracked_ptr<async::detail::TaskLocalValue<T>> node = make_tracked<async::detail::TaskLocalValue<T>>(std::move(value));
            node->key = key;
            node->next = h.locals;
            h.locals = node;
        }

        // An empty handle's operation: std::logic_error at the call (DESIGN
        // 782; the throw out of line, io::detail::used_empty)
        WorldState& state_of(const tracked_ptr<WorldState>& w) {
            return *io::detail::held(w, "sim::world");
        }

        MachineState& state_of(const tracked_ptr<MachineState>& m) {
            return *io::detail::held(m, "sim::machine");
        }

        const FailureState& state_of(const tracked_ptr<FailureState>& f) {
            return *io::detail::held(f, "sim::failure");
        }
    }

    void enter_machine(sgcl::detail::FrameWord* frame, const tracked_ptr<MachineState>& m) {
        assert(m && "an empty sim::machine");   // machine::run refused an empty one at the call
        auto& h = async::detail::frame_header(frame);
        push_local(h, &io::detail::sim_current_disk, io::detail::SimDiskAccess::disk(m->disk));
        push_local(h, &net::detail::sim_current_host, net::detail::SimHostAccess::host(m->host));
        push_local(h, &current_life, m->life);
    }

    void test_returned(const world& w, const std::string& what) {
        if (auto& s = WorldAccess::state(w)) {
            fail(*s, failure_kind::check, what);
        }
    }
}

namespace sgcl::inline v1::sim {
    // --- world -----------------------------------------------------------------

    machine world::add_machine(const string& name) {
        return add_machine(name, machine_options());
    }

    machine world::add_machine(const string& name, const machine_options& o) {
        (void)detail::state_of(_w);
        return detail::WorldAccess::make_machine(detail::new_machine(_w, name, o, false));
    }

    machine world::main_machine() const {
        return detail::WorldAccess::make_machine(detail::state_of(_w).main);
    }

    net::simulated_network& world::network() const {
        return detail::state_of(_w).net;
    }

    uint64_t world::seed() const {
        return detail::state_of(_w).seed;
    }

    time_point world::now() const {
        return time_point(time_point::duration(detail::Origin + detail::state_of(_w).now));
    }

    math::random world::random() const {
        detail::WorldState& w = detail::state_of(_w);
        return math::random(detail::draw_of(w, detail::KeyTest, w.test_streams++));
    }

    void world::set_faults(fault f) const {
        detail::WorldState& w = detail::state_of(_w);
        w.fault_mask = static_cast<uint32_t>(f) & w.swarm_mask;
    }

    void world::check(bool ok, string_view what) const {
        detail::WorldState& w = detail::state_of(_w);
        if (ok) {
            return;
        }
        std::string text(what);
        std::string fields = "\"kind\":\"check\",\"what\":\"";
        detail::json_text(fields, text);
        fields += '"';
        detail::trace_event(w, "check", fields);
        detail::fail(w, failure_kind::check, text);
        throw check_failed(text.c_str());
    }

    void world::sometimes(bool happened, const string& what) const {
        detail::WorldState& w = detail::state_of(_w);
        auto& entry = w.sometimes[std::string(what.as_string_view())];
        if (happened && !entry) {
            entry = true;
            std::string fields = "\"what\":\"";
            detail::json_text(fields, what.as_string_view());
            fields += '"';
            detail::trace_event(w, "sometimes", fields);
        }
    }

    // --- machine ---------------------------------------------------------------

    string machine::name() const {
        return detail::state_of(_m).name;
    }

    net::simulated_network::host machine::host() const {
        return detail::state_of(_m).host;
    }

    io::simulated_disk& machine::disk() const {
        return detail::state_of(_m).disk;
    }

    void machine::crash(io::crash_kind k) const {
        (void)detail::state_of(_m);
        detail::WorldState& w = *_m->world;
        if (_m->life) {
            _m->life->alive = false;   // its later pushes dropped; its timers fire nothing
        }
        // its ready and delayed entries taken off, held to the run's end
        // (a frame freed now would run its destructors on the collector's
        // thread, at a time the seed does not decide)
        auto off = [&](vector<detail::Entry>& list, size_t from) {
            size_t keep = from;
            for (size_t i = from; i < list.size(); ++i) {
                if (list[i].life && list[i].life->machine == _m) {
                    w.graveyard.push_back(std::move(list[i]));
                } else {
                    if (keep != i) {
                        list[keep] = std::move(list[i]);
                    }
                    ++keep;
                }
            }
            list.resize(keep);
        };
        off(w.ready, w.head);
        off(w.delayed, 0);
        std::make_heap(w.delayed.begin(), w.delayed.end(), [](const detail::Entry& a, const detail::Entry& b) {
            return a.at != b.at ? a.at > b.at : a.order > b.order;
        });
        _m->signals.clear();
        _m->up = false;
        _m->host.crash(k);
        _m->disk.crash(k);
        std::string fields = "\"m\":\"";
        detail::json_text(fields, _m->name.as_string_view());
        fields += k == io::crash_kind::power ? "\",\"kind\":\"power\"" : "\",\"kind\":\"process\"";
        detail::trace_event(w, "crash", fields);
    }

    void machine::restart() const {
        if (detail::state_of(_m).up) {
            return;
        }
        _m->life = make_tracked<detail::MachineLife>();
        _m->life->machine = _m;
        _m->up = true;
        _m->host.restart();
        std::string fields = "\"m\":\"";
        detail::json_text(fields, _m->name.as_string_view());
        fields += '"';
        detail::trace_event(*_m->world, "restart", fields);
    }

    bool machine::is_up() const {
        return detail::state_of(_m).up;
    }

    void machine::signal(int number) const {
        detail::MachineState& m = detail::state_of(_m);
        if (number <= 0 || number >= 64) {
            return;
        }
        for (auto& r : m.signals) {
            if (r.numbers & (uint64_t(1) << number)) {
                (void)r.ch->try_send(number);
            }
        }
    }

    void machine::set_faults(fault f) const {
        detail::state_of(_m).faults = f;
    }

    // --- failure ---------------------------------------------------------------

    string failure::message() const {
        const auto& s = detail::state_of(_s);
        std::string m = "sim: \"" + std::string(s.scenario.as_string_view()) + "\" failed at seed " + std::to_string(s.seed) + " (" + detail::kind_name(s.kind) + ": " +
                        std::string(s.signature.as_string_view()) + ") at step " + std::to_string(s.step) + ", " + detail::seconds_text(s.at.nanoseconds()) + "s, " +
                        std::to_string(s.faults.size()) + (s.faults.size() == 1 ? " fault" : " faults");
        if (!s.faults.empty()) {   // the first 16 (one line, whatever the run fired: faults() has all)
            constexpr size_t shown = 16;
            m += " [";
            for (size_t i = 0; i < s.faults.size() && i < shown; ++i) {
                m += (i ? " " : "");
                m += s.faults[i].as_string_view();
            }
            if (s.faults.size() > shown) {
                m += " and " + std::to_string(s.faults.size() - shown) + " more";
            }
            m += "]";
        }
        if (!s.trace_path.empty()) {
            m += "; trace " + std::string(s.trace_path.as_string_view());
        }
        m += "; replay: " + std::string(s.replay.as_string_view());
        return string(m);
    }

    failure_kind failure::kind() const {
        return detail::state_of(_s).kind;
    }

    uint64_t failure::seed() const {
        return detail::state_of(_s).seed;
    }

    const string& failure::scenario() const {
        return detail::state_of(_s).scenario;
    }

    const string& failure::signature() const {
        return detail::state_of(_s).signature;
    }

    uint64_t failure::step() const {
        return detail::state_of(_s).step;
    }

    duration failure::at() const {
        return detail::state_of(_s).at;
    }

    const vector<string>& failure::faults() const {
        return detail::state_of(_s).faults;
    }

    const string& failure::trace_path() const {
        return detail::state_of(_s).trace_path;
    }

    check_failed::check_failed(const char* what)
    : _what(what) {
    }

    const char* check_failed::what() const noexcept {
        return _what.c_str();
    }
}

namespace sgcl::inline v1::sim::detail {
    failure make_failure(const RunResult& r, uint64_t seed, const char* scenario, Replay how) {
        tracked_ptr<FailureState> s = make_tracked<FailureState>();
        s->kind = r.failed.kind;
        s->seed = seed;
        s->scenario = scenario ? string(scenario) : string();
        s->signature = string(r.failed.signature);
        s->step = r.failed.step;
        s->at = duration(std::chrono::nanoseconds(r.failed.at));
        for (auto& f : r.fired) {
            s->faults.push_back(string(f));
        }
        s->trace_path = string(r.trace_path);
        s->replay = string(replay_line(seed, how));
        return FailureAccess::make(std::move(s));
    }

    namespace {
        std::string describe_exception(const std::exception_ptr& e) {
            try {
                std::rethrow_exception(e);
            } catch (const check_failed& c) {
                return c.what();
            } catch (const std::exception& x) {
                char name[256];
                async::detail::type_name(typeid(x), name, sizeof name);
                return std::string(name) + ": " + x.what();
            } catch (...) {
                return "an exception of a type not derived from std::exception";
            }
        }

        // The handler of a run: what a task of the run let go of threw
        // fails the run, on the run's thread alone (what the collector's
        // sweep finds, and a task of an earlier run found on the run's
        // thread, never reach it: unhandled_taken); a report off that thread
        // (a thread of the program that lets go of a task, a destructor the
        // collector runs for a frame no run made) goes to the program's
        // handler, and the world is not touched from there
        void on_unhandled_in_run(std::exception_ptr e) {
            WorldState* w = active_world;
            if (!w) {
                report_to_program(e);
                return;
            }
            try {
                fail(*w, failure_kind::unhandled, describe_exception(e));
            } catch (...) {
            }
        }

        // The ready entry to run next, taken off the list
        Entry pick(WorldState& w) {
            const size_t n = w.ready.size() - w.head;
            size_t at = w.head;
            switch (w.o.order) {
                case schedule::fifo:
                    break;
                case schedule::random:
                    at = w.head + size_t(draw_of(w, KeySched, w.step) % n);
                    break;
                case schedule::pct: {
                    int64_t best = INT64_MIN;
                    for (size_t i = w.head; i < w.ready.size(); ++i) {
                        auto [it, made] = w.priority.try_emplace(w.ready[i].task, 0);
                        if (made) {
                            it->second = int64_t(draw_of(w, KeyPrio, w.ready[i].task) >> 2);
                        }
                        if (it->second > best) {
                            best = it->second;
                            at = i;
                        }
                    }
                    break;
                }
            }
            Entry e = std::move(w.ready[at]);
            if (w.o.order == schedule::fifo) {
                ++w.head;
                if (w.head > 64 && w.head * 2 > w.ready.size()) {
                    w.ready.erase(w.ready.begin(), w.ready.begin() + ptrdiff_t(w.head));
                    w.head = 0;
                }
            } else {
                if (at != w.ready.size() - 1) {
                    w.ready[at] = std::move(w.ready.back());
                }
                w.ready.pop_back();
            }
            return e;
        }

        // A due timer fired, as the timers' thread fires one
        void fire(WorldState& w, TimerEntry& e) {
            auto& t = *e.timer;
            if (t.cancelled.load(std::memory_order_acquire)) {
                return;
            }
            if (e.life && !e.life->alive) {
                return;   // a timer of a crashed machine wakes nothing
            }
            w.life = e.life;
            w.task = 0;
            if (t.frame) {
                Frame f = t.frame;
                push_frame(w, std::move(f));
            } else if (t.fire) {
                if (!t.weakly) {
                    t.fire(t.keep.get());
                } else if (auto held = t.weak.lock()) {
                    t.fire(held.get());
                }
            } else if (t.period != duration::zero()) {
                (void)t.ch->try_send();
            } else {
                t.ch->close();
            }
            if (t.period != duration::zero() && t.ch && !t.ch->closed()) {
                TimerEntry again;
                again.when = e.when + t.period.nanoseconds();
                again.seq = w.timer_seq++;
                again.timer = e.timer;
                again.life = e.life;
                t.when = time_point(time_point::duration(Origin + again.when));
                timer_push(w, std::move(again));
            }
            w.life = nullptr;
        }

        // The timers due at the run's time fired, the delayed entries due
        // made ready, in their orders
        void fire_due(WorldState& w) {
            while (!w.timers.empty() && w.timers.front().when <= w.now) {
                TimerEntry e = timer_pop(w);
                if (!e.late && !e.timer->cancelled.load(std::memory_order_acquire) && !(e.life && !e.life->alive)) {
                    w.life = e.life;
                    const bool late = buggify(fault::late_timer);
                    w.life = nullptr;
                    if (late) {   // held back by up to 10 ms, once: never early, never for ever
                        e.when = w.now + 1000 + int64_t(draw_of(w, KeyDelay, e.seq, 3) % 10000000);
                        e.seq = w.timer_seq++;
                        e.late = true;
                        timer_push(w, std::move(e));
                        continue;
                    }
                }
                fire(w, e);
            }
            while (!w.delayed.empty() && w.delayed.front().at <= w.now) {
                Entry e = heap_pop_delayed(w);
                if (e.life && !e.life->alive) {
                    w.graveyard.push_back(std::move(e));
                    continue;
                }
                w.ready.push_back(std::move(e));
            }
        }

        // The earliest point anything is due at, INT64_MAX for none; the
        // cancelled timers at the front taken off first
        int64_t earliest(WorldState& w) {
            while (!w.timers.empty()) {
                auto& f = w.timers.front();
                if (f.timer->cancelled.load(std::memory_order_acquire) || (f.timer->ch && f.timer->ch->closed() && !f.timer->fire && !f.timer->frame) || (f.life && !f.life->alive)) {
                    (void)timer_pop(w);
                    continue;
                }
                break;
            }
            int64_t e = INT64_MAX;
            if (!w.timers.empty() && w.timers.front().when < INT64_MAX - Origin) {
                e = w.timers.front().when;
            }
            if (!w.delayed.empty()) {
                e = std::min(e, w.delayed.front().at);
            }
            return e;
        }

        void publish_time(WorldState& w) {
            sgcl::detail::manual_clock_now.store(Origin + w.now, std::memory_order_release);
        }

        constexpr uint64_t StepFrame = 0x73746570ull;
        constexpr uint64_t StepJob = 0x6a6f62ull;

        // A step's event: hashed by its numbers (a few nanoseconds), its line
        // made only when the trace is kept
        void trace_step(WorldState& w, uint64_t kind, uint32_t task) {
            w.hash = mix(w.hash ^ mix(kind ^ mix(uint64_t(task) ^ mix(uint64_t(w.now)))));
            if (w.keep) {
                const uint64_t saved = w.hash;
                trace_event(w, kind == StepFrame ? "step" : "job", "\"task\":" + std::to_string(task));
                w.hash = saved;
            }
        }

        // One step: a frame resumed to its next suspension, or a job run
        void run_step(WorldState& w, Entry& e) {
            w.task = e.task;
            w.life = e.life;
            if (e.frame) {
                trace_step(w, StepFrame, e.task);
                if (w.o.order == schedule::pct) {
                    for (auto cp : w.change_points) {
                        if (cp == w.step) {
                            w.priority[e.task] = --w.lowered;   // a change point: the running task drops to the lowest priority
                        }
                    }
                }
                Frame f = std::move(e.frame);
                async::detail::resume_frame(f);
            } else if (e.job) {
                trace_step(w, StepJob, e.task);
                w.in_job = true;
                w.charge = 0;
                // A job the world took never entered the pool's queue
                // (BlockingPool::submit gives it to take_job before its
                // push), so no submit dropped it (queue_state stays Queued):
                // it runs, both steps at once (DESIGN 687, 700)
                tracked_ptr<async::detail::BlockingJobBase> job = std::move(e.job);
                // the job's io on its machine's disk: a task's task-local
                // is not the job's, so the job's scope is set as the pool's
                // async io sets it (io::detail::on_disk); none for main's,
                // whose disk is the one installed
                tracked_ptr<io::detail::SimDisk> disk;
                if (e.life && e.life->machine) {
                    disk = io::detail::SimDiskAccess::disk(e.life->machine->disk);
                }
                struct Scope {
                    io::detail::SimDisk* saved;
                    ~Scope() {
                        io::detail::sim_disk_scope = saved;
                    }
                } scope{disk ? std::exchange(io::detail::sim_disk_scope, disk.get()) : io::detail::sim_disk_scope};
                job->run();
                w.in_job = false;
                w.charge = 0;
            }
            w.task = 0;
            w.life = nullptr;
        }

        std::string trace_file_path(const options& o, const char* scenario, uint64_t seed) {
            std::string dir = o.trace_dir.empty() ? std::string() : std::string(o.trace_dir.as_string_view());
            if (dir.empty()) {
                const char* t = std::getenv("TMPDIR");
                dir = t && *t ? t : "/tmp";
            }
            while (dir.size() > 1 && dir.back() == '/') {
                dir.pop_back();
            }
            std::string name = scenario && *scenario ? scenario : "run";
            for (auto& c : name) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
                    c = '_';
                }
            }
            return dir + "/sgcl-sim-" + name + "-" + std::to_string(seed) + ".jsonl";
        }

        // The trace on the real disk, once the run's hooks are off
        std::string write_trace(WorldState& w, const char* scenario) {
            const std::string path = trace_file_path(w.o, scenario, w.seed);
            FILE* f = std::fopen(path.c_str(), "w");
            if (!f) {
                return std::string();
            }
            std::string header = "{\"sgcl_sim\":1,\"seed\":" + std::to_string(w.seed) + ",\"scenario\":\"";
            json_text(header, scenario ? scenario : "");
            char buf[64];
            std::snprintf(buf, sizeof buf, "0x%08x", w.fault_mask);
            header += "\",\"schedule\":\"";
            header += w.o.order == schedule::random ? "random" : w.o.order == schedule::pct ? "pct" : "fifo";
            header += "\",\"faults\":\"";
            header += buf;
            header += "\",\"dropped\":" + std::to_string(w.dropped_lines) + "}\n";
            std::fputs(header.c_str(), f);
            for (auto& line : w.lines) {
                std::fputs(line.c_str(), f);
                std::fputc('\n', f);
            }
            std::fclose(f);
            return path;
        }
    }

    RunResult run_raw(uint64_t seed, TestCall call, void* test, const options& o, const char* scenario, const std::vector<std::string>* allow, bool keep_trace) {
        RunResult result;
        assert(!async::scheduler::on_worker() && "sim::run from a task: it stops the scheduler, which would join this worker");
        if (sgcl::detail::sim_running.load(std::memory_order_acquire)) {
            result.failed.failed = true;
            result.failed.kind = failure_kind::escape;
            result.failed.signature = "a run inside a run";
            return result;
        }
        if (sgcl::detail::manual_clock_installed.load(std::memory_order_acquire)) {
            result.failed.failed = true;
            result.failed.kind = failure_kind::escape;
            result.failed.signature = "a manual_clock is installed: the run owns the clock";
            return result;
        }
        async::scheduler::stop();   // the workers, the timers' thread, the reactor's and the pool joined: from here the world runs everything

        root_ptr<WorldState> w = make_tracked<WorldState>(o, seed);
        WorldState& ws = *w;
        ws.scenario = scenario ? scenario : "";
        ws.generation = ++run_generation;
        ws.keep = keep_trace;
        if (allow) {
            ws.allow_list = true;
            for (auto& id : *allow) {
                ws.allowed.insert(id);
            }
        } else if (!o.allow.empty()) {
            ws.allow_list = true;
            for (auto& id : o.allow) {
                ws.allowed.insert(std::string(id.as_string_view()));
            }
        }
        if (o.swarm) {
            uint32_t mask = 0;
            for (unsigned bit = 0; bit < 32; ++bit) {
                if (draw_of(ws, KeySwarm, bit) & 1) {
                    mask |= 1u << bit;
                }
            }
            ws.swarm_mask = mask;
        }
        ws.fault_mask = static_cast<uint32_t>(o.faults) & ws.swarm_mask;
        if (o.order == schedule::pct) {
            for (unsigned j = 1; j < std::max(1u, o.pct_depth); ++j) {
                ws.change_points.push_back(1 + draw_of(ws, KeyChange, j) % 1000);
            }
        }

        // the clock: a constant steady origin, the wall clock at options::start
        sgcl::detail::manual_clock_origin.store(Origin, std::memory_order_relaxed);
        sgcl::detail::manual_clock_wall_origin.store(o.start.unix_nano(), std::memory_order_relaxed);
        sgcl::detail::manual_clock_now.store(Origin, std::memory_order_release);
        sgcl::detail::manual_clock_installed.store(true, std::memory_order_release);

        // the devices: the network, the main machine and its disk
        ws.main = new_machine(w.ptr(), string("main"), machine_options(), true);
        ws.net.install();
        ws.main->disk.install();

        {
            std::string header = "\"seed\":" + std::to_string(seed) + ",\"scenario\":\"";
            json_text(header, ws.scenario);
            header += '"';
            trace_event(ws, "run", header, seed);
        }

        // the program's handler stored before the run's is installed: a
        // thread that finds on_unhandled_in_run installed (its load an
        // acquire of the exchange) finds the program's stored; stored again
        // from the exchange, for a handler the program set in between
        program_handler.store(async::detail::unhandled_handler.load(std::memory_order_acquire), std::memory_order_release);
        auto previous_handler = async::on_unhandled(&on_unhandled_in_run);
        program_handler.store(previous_handler, std::memory_order_release);
        crypto_reseed();
        Watchdog dog;
        dog.limit = std::chrono::nanoseconds(o.step_wall_limit.nanoseconds());
        dog.seed = seed;
        dog.scenario = ws.scenario;
        watchdog = &dog;
        dog.thread = std::thread([&dog] { watch(&dog); });

        // the run's word opened for the threads outside, before any hook
        // can see the run running (sim_running's release)
        const uint64_t open_word = (uint64_t(ws.generation) << 32) | Open;
        run_workers.store(std::max(1u, o.workers), std::memory_order_relaxed);
        foreign.word.store(open_word, std::memory_order_release);
        active_world = &ws;
        sgcl::detail::sim_running.store(true, std::memory_order_release);

        bool done = false;
        {
            world wd = WorldAccess::make_world(w.ptr());
            async::task<> t = WorldAccess::make_machine(ws.main).run(call(test, wd));
            (void)t.spawn();
            const int64_t limit = o.time_limit.nanoseconds();
            for (;;) {
                if (foreign.word.load(std::memory_order_relaxed) != open_word) [[unlikely]] {
                    take_foreign(ws, foreign.word.load(std::memory_order_acquire));   // a thread outside left the world: the run fails here, at its own step and time
                }
                if (ws.failed.failed) {
                    break;
                }
                if (t.done()) {
                    done = true;
                    break;
                }
                fire_due(ws);
                if (ws.ready.size() == ws.head) {
                    const int64_t next = earliest(ws);
                    if (next == INT64_MAX) {
                        fail(ws, failure_kind::deadlock, "nothing ready, no timer armed, the test not done");
                        break;
                    }
                    if (next > limit) {
                        fail(ws, failure_kind::time_limit, "the virtual time passed options::time_limit (" + seconds_text(limit) + " s)");
                        break;
                    }
                    ws.now = std::max(ws.now, next);
                    publish_time(ws);
                    continue;
                }
                if (ws.step >= o.step_limit) {
                    fail(ws, failure_kind::step_limit, "more steps than options::step_limit (" + std::to_string(o.step_limit) + ")");
                    break;
                }
                ++ws.step;
                Entry e = pick(ws);
                dog.step.store(ws.step, std::memory_order_release);
                dog.in_step.store(true, std::memory_order_release);
                run_step(ws, e);
                dog.in_step.store(false, std::memory_order_release);
            }
            if (done && !ws.failed.failed) {
                try {
                    t.result();
                } catch (...) {
                    fail(ws, failure_kind::exception, describe_exception(std::current_exception()));
                }
            }
            if (!done) {
                t.detach();   // abandoned with everything else of the run
            }
        }

        // the end: the run's word closed (a report that came after the last
        // step fails the run still; one that comes later is refused),
        // everything abandoned, the hooks off, the clock and the devices
        // given back
        take_foreign(ws, foreign.word.exchange((uint64_t(ws.generation) << 32) | Closed, std::memory_order_acq_rel));
        sgcl::detail::sim_running.store(false, std::memory_order_release);
        active_world = nullptr;
        {
            std::lock_guard lock(dog.m);
            dog.stop.store(true, std::memory_order_release);
        }
        dog.cv.notify_all();
        dog.thread.join();
        watchdog = nullptr;
        async::on_unhandled(previous_handler);
        crypto_reseed();
        ws.ready.clear();
        ws.delayed.clear();
        ws.timers.clear();
        ws.graveyard.clear();
        ws.main->disk.uninstall();
        ws.net.uninstall();
        sgcl::detail::manual_clock_installed.store(false, std::memory_order_release);

        if (ws.failed.failed) {
            std::string fields = "\"kind\":\"";
            fields += kind_name(ws.failed.kind);
            fields += "\",\"what\":\"";
            json_text(fields, ws.failed.signature);
            fields += '"';
            trace_event(ws, "fail", fields);
        }
        result.ok = !ws.failed.failed;
        result.failed = ws.failed;
        result.hash = ws.hash;
        result.fired = ws.fired;
        result.sometimes = ws.sometimes;
        result.sum.steps = ws.step;
        result.sum.elapsed = duration(std::chrono::nanoseconds(ws.now));
        result.sum.trace_hash = ws.hash;
        result.sum.faults = ws.fired.size();
        for (auto& [name, reached] : ws.sometimes) {
            if (reached) {
                result.sum.reached.push_back(string(name));
            }
        }
        if (keep_trace) {
            result.trace_path = write_trace(ws, scenario);
        }
        return result;
    }

    namespace {
        // The options as the environment overrides them (SGCL_SIM_ALLOW,
        // SGCL_SIM_TRACE), so that a failure printed by CI is replayed
        // without a rebuild
        options with_environment(const options& given) {
            options o = given;
            if (const char* a = std::getenv("SGCL_SIM_ALLOW"); a && *a) {
                o.allow.clear();
                std::string_view s(a);
                while (!s.empty()) {
                    const size_t comma = s.find(',');
                    const std::string_view id = s.substr(0, comma);
                    if (!id.empty()) {
                        o.allow.push_back(string(id));
                    }
                    s = comma == std::string_view::npos ? std::string_view() : s.substr(comma + 1);
                }
            }
            if (const char* t = std::getenv("SGCL_SIM_TRACE"); t && std::string_view(t) == "full") {
                o.trace = trace_level::full;
            }
            return o;
        }
    }

    expected<summary, failure> run_seed(uint64_t seed, TestCall call, void* test, const options& given, const char* scenario) {
        const options o = with_environment(given);
        RunResult r = run_raw(seed, call, test, o, scenario, nullptr, o.trace == trace_level::full);
        if (o.check_determinism) {
            RunResult again = run_raw(seed, call, test, o, scenario, nullptr, false);
            if (again.hash != r.hash) {
                RunResult n = r;
                n.ok = false;
                n.failed.failed = true;
                n.failed.kind = failure_kind::nondeterminism;
                char buf[96];
                std::snprintf(buf, sizeof buf, "the same seed gave the trace hashes %016" PRIx64 " and %016" PRIx64, r.hash, again.hash);
                n.failed.signature = buf;
                return unexpected<failure>(make_failure(n, seed, scenario, Replay::run));
            }
        }
        if (r.ok) {
            return std::move(r.sum);
        }
        if (o.trace == trace_level::failure) {
            RunResult traced = run_raw(seed, call, test, o, scenario, nullptr, true);   // the failed seed again, its trace written
            r.trace_path = traced.trace_path;
        }
        return unexpected<failure>(make_failure(r, seed, scenario, Replay::run));
    }
}
