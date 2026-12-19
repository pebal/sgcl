//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The world of a run (DESIGN 531, 609): the library's own, the state of the
// handles of sgcl/sim/*.h. Built into sgcl_sim only.
#include <sgcl/core/aliases.h>
#include <sgcl/core/buggify.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/simulated_disk.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/sim.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/task_local.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <src/sim/hooks.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::sim::detail {
    using Frame = tracked_ptr<sgcl::detail::FrameWord>;

    struct WorldState;
    struct MachineState;

    // One life of a machine: what its tasks carry (a task-local), so that a
    // crash ends them all at once and a restart starts a new one
    struct MachineLife {
        tracked_ptr<MachineState> machine;
        bool alive = true;
    };

    // A registration of async::signals on a machine
    struct SignalRegistration {
        uint64_t numbers = 0;   // a bit per signal number (1..63)
        tracked_ptr<void> keep;
        async::detail::ChannelState<int>* ch = nullptr;
    };

    struct MachineState {
        SGCL_INLINE_HOT explicit MachineState(const io::simulated_disk::options& o)
        : disk(o) {
        }

        string name;
        uint32_t index = 0;
        net::simulated_network::host host;
        io::simulated_disk disk;
        tracked_ptr<MachineLife> life;
        vector<pair<string, string>> environment;
        string hostname;
        vector<io::user> users;     // its accounts, its tasks running as the first; root's among them (DESIGN 1585)
        vector<io::group> groups;   // its groups, root's among them
        fault faults = fault::all;
        bool up = true;
        tracked_ptr<WorldState> world;
        vector<SignalRegistration> signals;
    };

    // What is ready to run: a frame to resume, or a job of the blocking pool
    struct Entry {
        Frame frame;
        tracked_ptr<async::detail::BlockingJobBase> job;
        tracked_ptr<MachineLife> life;
        uint32_t task = 0;
        uint64_t order = 0;   // when it became ready: fifo, and the ties of the delayed
        int64_t at = 0;       // a delayed entry: the virtual time it becomes ready
    };

    struct TimerEntry {
        int64_t when = 0;     // virtual nanoseconds of the run
        uint64_t seq = 0;
        tracked_ptr<async::detail::Timer> timer;
        tracked_ptr<MachineLife> life;
        bool late = false;    // held back by late_timer once: never again
    };

    // A buggify point's state in a run
    struct Site {
        uint64_t hits = 0;
        int8_t live = -1;     // -1 not decided yet
        int8_t knob = -1;
    };

    struct FailureState {
        failure_kind kind = failure_kind::check;
        uint64_t seed = 0;
        string scenario;
        string signature;
        uint64_t step = 0;
        duration at = duration::zero();
        vector<string> faults;
        string trace_path;
        string replay;   // the command line that replays it
    };

    // A failure as the run records it (plain text: its state is made once
    // the run is over)
    struct Failed {
        bool failed = false;
        failure_kind kind = failure_kind::check;
        std::string signature;
        uint64_t step = 0;
        int64_t at = 0;
    };

    struct WorldState {
        WorldState(const options& o, uint64_t seed);

        options o;
        uint64_t seed = 0;
        std::string scenario;   // plain: the simulation run's world, one a run, kept to its end: a name (the scenario) (DESIGN 886)
        uint32_t generation = 0;            // the run's number in this process: the tag of its frames
        vector<Entry> ready;
        size_t head = 0;                    // fifo: the first of `ready` not yet taken
        vector<Entry> delayed;              // a heap by (at, order)
        vector<TimerEntry> timers;          // a heap by (when, seq)
        vector<Entry> graveyard;            // the entries of crashed machines, held to the end of the run
        uint64_t step = 0;
        uint64_t order = 0;
        uint64_t timer_seq = 0;
        uint32_t next_task = 1;
        int64_t now = 0;                    // virtual nanoseconds since the start
        net::simulated_network net;
        vector<tracked_ptr<MachineState>> machines;
        tracked_ptr<MachineState> main;
        uint32_t swarm_mask = 0xFFFFFFFFu;
        uint32_t fault_mask = 0xFFFFFFFFu;
        // lint-std-hash: ok a buggify site's id, a mix of the file, line and column of a call in the program's source: the code's sites, no input names one
        std::unordered_map<uint64_t, Site> sites;   // plain: the simulation run's world, one a run, kept to its end: the program's buggify sites (DESIGN 886)
        std::vector<std::string> fired;   // plain: the simulation run's world, one a run, kept to its end: the faults fired (DESIGN 886)
        // the fault ids of options::allow and of a replay line (DESIGN 658):
        // text given from outside the run, hashed with the process's key
        std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> allowed;   // plain: the simulation run's world, one a run, kept to its end: the faults allowed (DESIGN 886)
        bool allow_list = false;
        // lint-std-hash: ok the keys of the streams, the library's constants (KeyMath, KeyCrypto, KeyTemp, ...)
        // plain: the simulation run's world, one a run, kept to its end: the keyed streams' counters (DESIGN 886)
        std::unordered_map<uint64_t, uint64_t> draws;   // the counters of the keyed streams (draw_next)
        uint64_t test_streams = 0;

        // the step in progress
        uint32_t task = 0;
        tracked_ptr<MachineLife> life;
        bool in_job = false;
        int64_t charge = 0;

        // pct
        // plain: the simulation run's world, one a run, kept to its end: the tasks' priorities (DESIGN 886)
        std::unordered_map<uint32_t, int64_t> priority;   // lint-std-hash: ok a task's number, the world's own counter (next_task)
        std::vector<uint64_t> change_points;   // plain: the simulation run's world, one a run, kept to its end: the priority change points (DESIGN 886)
        int64_t lowered = 0;

        Failed failed;   // plain: the simulation run's world, one a run, kept to its end: the failure's signature (DESIGN 886)
        std::map<std::string, bool> sometimes;   // plain: the simulation run's world, one a run, kept to its end: the sometimes assertions (DESIGN 886)

        // the trace: its hash always, its text when kept
        uint64_t hash = 0x73676c2d73696d31ull;
        bool keep = false;
        std::deque<std::string> lines;   // plain: the simulation run's world, one a run, kept to its end: the trace's lines, when kept (DESIGN 886)
        uint64_t dropped_lines = 0;
    };

    // The world of the run in progress, on the run's thread alone: null on
    // every other thread and outside a run. A thread that is not the run's
    // never touches the world (DESIGN 909): it reads the run's number and
    // records what it did in one atomic word of world.cpp, which the run's
    // thread reads before each step
    extern constinit thread_local WorldState* active_world;
    extern uint32_t run_generation;

    // The task-local of a machine's life (machine::run sets it)
    extern sgcl::async::task_local<tracked_ptr<MachineLife>> current_life;

    // The trace: an event hashed (always) and kept as a line (when the
    // trace is kept)
    void trace_event(WorldState& w, std::string_view kind, std::string_view fields, uint64_t h1 = 0, uint64_t h2 = 0);

    // A failure recorded, on the run's thread: the first one wins; the run
    // stops after the step
    void fail(WorldState& w, failure_kind kind, std::string signature);

    // The draws of the run
    uint64_t mix(uint64_t x) noexcept;
    uint64_t draw_of(const WorldState& w, uint64_t key, uint64_t a, uint64_t b = 0) noexcept;
    double unit_of(uint64_t r) noexcept;

    // The run itself (world.cpp): the result with its trace hash and the
    // faults fired, whether it passed or failed
    struct RunResult {
        bool ok = false;
        summary sum;
        Failed failed;
        uint64_t hash = 0;
        std::vector<std::string> fired;
        std::string trace_path;
        std::map<std::string, bool> sometimes;
    };

    // `allow`: when not null, only these ids fire (an empty list: none)
    RunResult run_raw(uint64_t seed, TestCall call, void* test, const options& o, const char* scenario, const std::vector<std::string>* allow, bool keep_trace);

    // A failure's handle made of a run's result
    // How a failure is replayed (its replay line)
    enum class Replay { run, explore, explore_processes };

    // The hash key explore gives its worker processes (SGCL_HASH_SEED)
    inline constexpr const char* WorkerHashKey = "0x73676c2d73696d";

    failure make_failure(const RunResult& r, uint64_t seed, const char* scenario, Replay how);

    const char* kind_name(failure_kind k) noexcept;
    bool kind_of(std::string_view name, failure_kind& k) noexcept;

    // Worker mode (explore's processes): a fatal failure (stuck,
    // blocking_wait) writes its result line on stdout before the process ends
    extern bool worker_mode;
    extern uint64_t worker_seed;

    struct WorldAccess {
        static world make_world(const tracked_ptr<WorldState>& w) noexcept {
            return world(w);
        }

        static machine make_machine(const tracked_ptr<MachineState>& m) noexcept {
            return machine(m);
        }

        static const tracked_ptr<WorldState>& state(const world& w) noexcept {
            return w._w;
        }

        static const tracked_ptr<MachineState>& state(const machine& m) noexcept {
            return m._m;
        }

        static const scenario* next(const scenario& s) noexcept {
            return s._next;
        }

        static void link(scenario& s, const scenario* next) noexcept {
            s._next = next;
        }
    };

    struct FailureAccess {
        static failure make(tracked_ptr<FailureState> s) noexcept {
            return failure(std::move(s));
        }
    };

    // The registered scenarios
    const scenario* find_scenario(std::string_view name) noexcept;

    // The command line recorded by init()
    extern std::vector<std::string> recorded_args;
}
