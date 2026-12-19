//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The simulation's entry points in the library's own code (DESIGN 531, 609):
// what the hooks of async, io, net, math, crypto, encoding and slog call in
// the library's simulation variant (sgcl_sim, SGCL_SIMULATION=1). Every
// hook lives in src/, on a path that is out of line already, under
// `#if SGCL_SIMULATION`: the library without the simulation compiles none of
// it, and no header under sgcl/ includes this one.
#include <sgcl/core/buggify.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/frame_word.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#if !SGCL_SIMULATION
#error "src/sim/hooks.h belongs to the library's simulation variant (SGCL_SIMULATION=1)"
#endif

namespace sgcl::inline v1::io {
    struct user;
    struct group;
}

namespace sgcl::inline v1::async::detail {
    struct Timer;
    struct BlockingJobBase;
    template<class T>
    class ChannelState;
}

namespace sgcl::inline v1::sim::detail {
    // A run in progress: the one load of a hook outside one
    SGCL_INLINE_HOT bool running() noexcept {
        return sgcl::detail::sim_running.load(std::memory_order_acquire);
    }

    // Whether the calling thread is the run's (the thread of sim::run)
    bool on_world_thread() noexcept;

    // --- async ------------------------------------------------------------

    // The hooks below that a thread other than the run's may call
    // (take_frames, take_timer, take_job, take_signals, escape) never touch
    // the world there: such a thread records that it left the world in one
    // atomic word, which the run's thread reads before each step and turns
    // into the run's failure (failure_kind::escape) at its own step and time;
    // what it handed over is dropped (DESIGN 909). They hold and make no
    // managed object and take no lock, so a destructor the collector runs
    // may call them

    // Frames made ready while the workers do not run (Scheduler::_start_for):
    // true when the world took them (on another thread: dropped)
    bool take_frames(tracked_ptr<sgcl::detail::FrameWord>* frames, unsigned n);

    // A timer added (Timers::add): true when the world took it (on another
    // thread: dropped)
    bool take_timer(root_ptr<async::detail::Timer>& t);

    // A job of the blocking pool (BlockingPool::submit): true when taken (on
    // another thread: dropped)
    bool take_job(const tracked_ptr<async::detail::BlockingJobBase>& job);

    // scheduler::workers() during a run (options::workers)
    unsigned workers() noexcept;

    // A thread's blocking form on the run's thread: the run fails at once
    // (failure_kind::blocking_wait) and the process ends, the seed printed;
    // a call from any other thread returns
    void blocking_wait(const char* what) noexcept;

    // The program left the simulated world: the run fails (escape) after
    // the step in progress. `what` is a literal (static storage): a thread
    // outside the run hands the run its address
    void escape(const char* what) noexcept;

    // An exception nobody read, of the task whose frame this is
    // (TaskPromiseBase::call_handler), on any thread: true when the world
    // took the report and the handler in place is not called. A task of a
    // run (its frame tagged): dropped when the collector's sweep finds it
    // (`sweeping`: a destructor for what held the task's object, a frame a
    // run abandoned or an object of the program, during that run or after
    // it); given to the program's handler when it is an earlier run's,
    // found on a later run's thread. False for the
    // run's own on its thread (the run's handler fails the run), for one a
    // thread of the program lets go of (the handler in place) and for a
    // frame no run tagged (DESIGN 907)
    bool unhandled_taken(sgcl::detail::FrameWord* frame, const std::exception_ptr& e) noexcept;

    // The draws of async's sources of chance: select's first case, retry's
    // jitter
    uint32_t draw_select() noexcept;
    double draw_retry() noexcept;

    // The registration of async::signals on the calling task's machine:
    // true when the world took it (on another thread: refused, the run fails
    // with escape)
    bool take_signals(std::initializer_list<int> numbers, const tracked_ptr<void>& keep, async::detail::ChannelState<int>* ch);

    // --- devices, randomness, the clock -----------------------------------

    // Each of these is the run's on the run's thread alone: on any other
    // thread, during a run too, it answers as outside one, and the world is
    // not read (DESIGN 909)

    // A device's time for one operation: during a blocking job of the run,
    // the frames the job makes ready run that much later (sketch 4.6)
    void charge(duration d) noexcept;

    // An event of a device, into the trace and its hash
    void trace_device(std::string_view kind, std::string_view text) noexcept;

    // The run's draw under a key of the caller's; draw_next the next of a
    // stream of the key (the run counts the draws of each key)
    uint64_t draw(uint64_t key, uint64_t a) noexcept;
    uint64_t draw_next(uint64_t key) noexcept;

    // math's and crypto's keys during a run: the seed's, not the system's
    void draw_bytes(uint64_t key, unsigned char* out, size_t n) noexcept;

    // The wall time, in nanoseconds since 1970: the run's clock during a
    // run (a manual clock's when one is installed), the system's otherwise
    int64_t wall_now_ns() noexcept;

    // The process's id: a constant during a run (the same seed, the same
    // names made of it, in any process), the system's otherwise
    int process_id() noexcept;

    // The next of a count of the caller's key during a run: 1, 2, 3, ...
    // (a counter that would outlive the run: maildir's deliveries); on
    // another thread the next of one count of the process
    uint64_t count_next(uint64_t key) noexcept;

    // The machine's environment and name during a run (io::getenv, hostname):
    // on another thread no machine (nullopt, false, "localhost"), io's
    // callers reading the process's own there
    std::optional<std::string> machine_getenv(std::string_view name);
    bool machine_setenv(std::string_view name, std::string_view value, bool remove);
    std::string machine_hostname();

    // The machine's accounts during a run (io's users and groups, DESIGN
    // 1585), for io's functions on the run's thread, which ask after their
    // own test of running() and on_world_thread(): the account or group
    // found is copied into `out`; false for none of that name or id. The
    // first account is the one the machine's tasks run as
    // (machine_current_user); root's account and group are always there
    bool machine_user(std::string_view name, io::user& out);
    bool machine_user(uint32_t uid, io::user& out);
    bool machine_current_user(io::user& out);
    bool machine_group(std::string_view name, io::group& out);
    bool machine_group(uint32_t gid, io::group& out);

    // The machine the calling task runs on, during a run on its thread: a
    // key no other machine of this run and no machine of another run of the
    // process has (the run's number, the machine's index); 0 on another
    // thread and outside a run. What net keeps of a machine's own files
    // (resolv.conf) is kept under it (DESIGN 1579)
    uint64_t machine_key() noexcept;

    // Keys of the draws
    inline constexpr uint64_t KeyMath = 0x6d617468u;
    inline constexpr uint64_t KeyCrypto = 0x63727970u;
    inline constexpr uint64_t KeyTemp = 0x74656d70u;
    inline constexpr uint64_t KeyMail = 0x6d61696cu;
    inline constexpr uint64_t KeyMaildir = 0x6d646972u;
}
