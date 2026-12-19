//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#if !SGCL_SIMULATION
#error "sgcl/sim.h belongs to the library's simulation variant: link sgcl_sim (CMake: -DSGCL_BUILD_SIMULATION=ON), which gives the program SGCL_SIMULATION=1"
#endif

#include <sgcl/core/aliases.h>
#include <sgcl/core/buggify.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/simulated_disk.h>
#include <sgcl/io/user.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::sim {
    // How a run picks the next task among the ready ones
    enum class schedule : uint8_t {
        random,   // a uniform draw among the ready tasks at every step (the default)
        pct,      // probabilistic concurrency testing: random priorities, pct_depth - 1 points that lower one
        fifo      // in the order they became ready: close to one worker, no exploration
    };

    // What of a run's trace is written to a file
    enum class trace_level : uint8_t {
        off,       // the hash alone
        failure,   // a failed seed is run again with its trace written (the default)
        full       // every run writes its trace
    };

    // Why a run failed
    enum class failure_kind : uint8_t {
        check,           // world::check, or the error the test returned
        exception,       // thrown out of the test's task
        unhandled,       // thrown out of a task let go of (async::on_unhandled)
        deadlock,        // nothing ready, no timer armed, the test not done
        time_limit,      // the virtual time passed options::time_limit
        step_limit,      // more steps than options::step_limit (a livelock)
        escape,          // the program left the simulated world
        blocking_wait,   // a thread's blocking form waited on the run's thread
        nondeterminism,  // the same seed gave another trace
        stuck            // a step did not return in real time
    };

    // What a run is: its order, its limits, its faults and its devices
    struct options {
        schedule order = schedule::random;
        unsigned pct_depth = 3;                          // pct: the bugs of this depth have a probability bound
        duration time_limit = 1 * hour;                  // virtual
        uint64_t step_limit = 50'000'000;
        duration step_wall_limit = 10 * second;          // real: one step's watchdog (failure_kind::stuck)
        fault faults = fault::all;                       // the classes that may fire at all
        bool swarm = true;                               // each run turns a seeded half of the classes off
        double site_activation = 0.25;                   // the share of buggify points live in a run
        double site_rate = 0.25;                         // the share of a live point's hits that fire
        vector<string> allow;                            // when not empty, only these fault ids fire (shrinking, replay)
        net::simulated_network::link link = {.latency = 1 * millisecond, .jitter = 1 * millisecond};
        io::simulated_disk::options disk = {.latency = 50 * microsecond, .jitter = 200 * microsecond};
        time::datetime start = time::datetime::from_unix(1767225600, time::zone::utc());   // the wall clock at the start (2026-01-01T00:00:00Z)
        unsigned workers = 4;                            // what scheduler::workers() answers; one thread runs everything
        trace_level trace = trace_level::failure;
        string trace_dir;                                // a real directory; empty: the system's temporary one
        bool check_determinism = false;                  // every seed run twice, the trace hashes compared
    };

    // A run that passed
    struct summary {
        uint64_t steps = 0;
        duration elapsed = duration::zero();             // virtual
        uint64_t trace_hash = 0;
        size_t faults = 0;                               // fired
        vector<string> reached;                          // the names of world::sometimes that were true
    };

    // What a machine is beyond its name
    struct machine_options {
        optional<net::ip_address> address;               // default: the next 10.0.0.N
        optional<io::simulated_disk::options> disk;      // default: the run's options::disk
        vector<pair<string, string>> environment;        // what io::getenv reads on the machine
        string hostname;                                 // default: the machine's name
        vector<io::user> users;                          // its accounts, root's beside them; its tasks run as the first; empty: sim, 1000, /home/sim
        vector<io::group> groups;                        // its groups, root's beside them; empty: one per account, named after it
    };

    // How explore runs the seeds
    struct explore_options {
        uint64_t first_seed = 1;                         // seeds first_seed, first_seed + 1, ...
        size_t seeds = 1000;
        unsigned workers = 1;                            // processes; > 1 needs a scenario and sim::init in main
        duration wall_limit = duration::zero();          // stop after this much real time (0: none)
        bool shrink = true;                              // a failure's faults cut down to the ones it needs
        size_t shrink_runs = 200;
        bool mix_schedules = true;                       // one seed in four with schedule::pct (depth 2 to 4)
        options run;                                     // every seed's options
    };

    // explore found nothing
    struct explore_summary {
        size_t seeds = 0;
        uint64_t steps = 0;
        duration wall = duration::zero();
        size_t faults = 0;
        vector<string> never_reached;                    // world::sometimes names never true
    };
}
