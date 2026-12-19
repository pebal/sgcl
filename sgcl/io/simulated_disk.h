//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/async/task_local.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/crash_kind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>

#include <cassert>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::io {
    namespace detail {
        struct SimDisk;   // src/io/simulated_disk_state.h (the library's alone)
        struct SimDiskAccess;   // the disk under a handle, for sgcl::sim's machines

        // The disk of a task (simulated_disk::run sets it, the tasks it
        // starts inherit it)
        SGCL_API extern constinit sgcl::async::task_local<tracked_ptr<SimDisk>> sim_current_disk;
    }

    // A disk in memory for tests: files, directories and links in two
    // states, what reads see and what a power loss keeps, with the writes
    // between them pending in program order. Installed (or for the tasks
    // of run()), it is where io's files and paths go — open, read, write,
    // sync, stat, mkdir, rename, remove, read_dir, temp_file, lock_file and
    // everything built on them — so the code under test runs as it is. A
    // crash keeps what the kind of crash keeps: a process crash every
    // completed write, a power loss what was made durable (sync) and a
    // seeded part of the rest, in the order the barriers allow, a write of
    // several sectors possibly torn. Faults at rates of their own (an EIO,
    // a flipped bit in a sector read, a full disk) come from the seed, so a
    // test sees the same disk every run. Like simulated_network, an object
    // of a scope: install() at the top of a test, the destructor
    // uninstalls; one installed at a time; one word, not copied.
    class simulated_disk {
    public:
        struct options {
            uint64_t seed = 1;                          // every draw (faults, a crash's survivors) comes from it
            uint64_t capacity = uint64_t(1) << 30;      // bytes; a write past it is short, the next one ENOSPC
            size_t sector = 512;                        // the unit a write is atomic in; a larger write may be torn at a power loss
            duration latency = duration::zero();        // an operation's base time, under a simulation's run
            duration jitter = duration::zero();         // up to this added to each, uniformly
            double slow = 0.0;                          // the share of operations taking slow_latency
            duration slow_latency = 50 * millisecond;
            double read_error = 0.0;                    // the share of reads failing with EIO
            double write_error = 0.0;                   // ... of writes
            double sync_error = 0.0;                    // ... of syncs: the file's pending writes never become durable
            double corruption = 0.0;                    // the share of sectors read with a bit flipped
            double torn = 0.5;                          // at a power loss, the share of multi-sector writes kept in part
            bool reorder = true;                        // the writes between two barriers persist in any subset (false: a prefix)
            bool any_namespace_order = true;            // a directory's creates, renames, removes too (false: a prefix)
        };

        // What happened on the disk since it was made
        struct statistics {
            uint64_t files = 0;         // regular files now
            uint64_t bytes = 0;         // bytes in them
            uint64_t reads = 0;         // reads made
            uint64_t writes = 0;        // writes made
            uint64_t syncs = 0;         // syncs, sync_data and barriers made
            uint64_t faults = 0;        // faults injected (a rate's or a simulation's point)
            uint64_t crashes = 0;       // crashes of either kind
            uint64_t lost_writes = 0;   // pending writes a power loss dropped
            uint64_t torn_writes = 0;   // writes a power loss kept in part
        };

        // A disk with "/" and "/tmp" alone, not yet installed
        SGCL_API simulated_disk();
        SGCL_API explicit simulated_disk(const options& o);
        simulated_disk(const simulated_disk&) = delete;
        simulated_disk& operator=(const simulated_disk&) = delete;
        SGCL_API ~simulated_disk();

        // io's paths and files go to this disk from now on (one at a time)
        SGCL_API void install() noexcept;

        // ... to the system's again; the files opened stay this disk's
        SGCL_API void uninstall() noexcept;
        SGCL_API bool installed() const noexcept;

        // t run on this disk, installed or not, and every task it starts
        template<class T>
        async::task<T> run(async::task<T> t) const {
            assert(_disk && "a simulated_disk moved from");
            return detail::sim_current_disk.with(_disk, std::move(t));
        }

        // A file put on the disk by the test, outside the program's view:
        // durable at once, its directories made
        SGCL_API expected<void, error> add_file(string_view path, span<const byte> data, permissions p = permissions(0644));
        SGCL_API expected<void, error> add_file(string_view path, string_view text, permissions p = permissions(0644));

        // A real directory's tree copied in at `at`, durable
        SGCL_API expected<void, error> import(string_view real_dir, string_view at);

        // What a power loss now keeps of a file at least
        SGCL_API expected<vector<byte>, error> durable(string_view path) const;

        // The volatile state taken down as the kind says; the files opened
        // before it fail with EIO from then on, their locks gone
        SGCL_API void crash(crash_kind k = crash_kind::power);

        SGCL_API statistics get_statistics() const noexcept;

    private:
        friend struct detail::SimDiskAccess;

        tracked_ptr<detail::SimDisk> _disk;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::io::simulated_disk) == 8);
    static_assert(alignof(sgcl::io::simulated_disk) == 8);
    static_assert(sizeof(sgcl::io::simulated_disk::options) == 104);
    static_assert(alignof(sgcl::io::simulated_disk::options) == 8);
    static_assert(sizeof(sgcl::io::simulated_disk::statistics) == 72);
    static_assert(alignof(sgcl::io::simulated_disk::statistics) == 8);
}
#endif
// ABI layout end
