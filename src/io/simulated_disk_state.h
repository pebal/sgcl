//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of
// sgcl/io/simulated_disk.h and the calls io's files and paths make into it
// (DESIGN 531 addendum, 609). Included by file_state.h, so that a file of a
// simulated disk is a FileState whose descriptor is closed from the start:
// every operation's closed branch routes here, and the real path pays
// nothing per read or write.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/simulated_disk.h>
#include <sgcl/io/file.h>
#include <sgcl/io/lock.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io::detail {
    // An inode of a simulated disk, in one of its two trees
    struct SimInode {
        file_type type = file_type::regular;
        unsigned mode = 0644;
        uint32_t uid = 0;
        uint32_t gid = 0;
        int64_t mtime = 0;                         // nanoseconds since 1970
        uint64_t nlink = 0;
        uint64_t parent = 0;                       // a directory's
        uint64_t reserved = 0;                     // allocate(): bytes held for the file
        std::vector<std::byte> data;               // a regular file's
        std::map<std::string, uint64_t> entries;   // a directory's, by name
        std::string target;                        // a symlink's
    };

    // A tree of inodes: what reads see (volatile), or what a power loss
    // keeps for certain (durable)
    //
    // The disk's hash tables are keyed by its own counters, never by what a
    // caller gives: an inode's number (next_ino) and a log entry's seq (seq),
    // each handed out in order (DESIGN 658); under std::hash the order their
    // loops visit them in (drop_orphans, crash) does not follow the
    // process's hash key
    struct SimTree {
        std::unordered_map<uint64_t, SimInode> inodes;   // lint-std-hash: ok the disk's inode numbers (next_ino)
        uint64_t used = 0;   // data and reservations, bytes

        SimInode* find(uint64_t ino) noexcept {
            auto it = inodes.find(ino);
            return it == inodes.end() ? nullptr : &it->second;
        }

        bool has(uint64_t ino) const noexcept {
            return inodes.count(ino) != 0;
        }
    };

    // What a pending entry of the log does
    enum class SimOp : uint8_t { write, truncate, mode, owner, times, link, unlink, rename };

    // A change made in the volatile tree and not yet durable: replayed on
    // the durable tree when it persists (a sync, a writeback, the draw of a
    // power loss)
    struct SimPending {
        SimOp op = SimOp::write;
        uint64_t epoch = 0;              // the barrier epoch it was made in
        uint64_t seq = 0;
        uint64_t ino = 0;
        uint64_t offset = 0;
        uint64_t size = 0;               // truncate: the size; owner, and a link that makes its inode: uid << 32 | gid
        std::vector<std::byte> bytes;    // write
        uint64_t dir = 0;                // link, unlink, rename: the directory (rename: the source's)
        uint64_t dir2 = 0;               // rename: the target's
        std::string name;
        std::string name2;
        file_type type = file_type::regular;   // link: the inode's kind, as made
        unsigned mode = 0;                     // link, mode
        std::string target;                    // link of a symlink
        int64_t time = 0;                      // the time it was made at (mtime)
        uint64_t dep1 = 0;                     // the pending entries it needs persisted first (0: none)
        uint64_t dep2 = 0;
        uint64_t dep3 = 0;                     // rename: the entry that named its target (replaced by it)
        std::vector<uint64_t> more;            // unlink of a directory: every pending entry inside it
        bool creates = false;                  // link: the one that made the inode (its type and mode)
    };

    // A lock of an open file description
    struct SimLock {
        uint64_t owner = 0;
        bool exclusive = false;
        bool range = false;
        uint64_t offset = 0;
        uint64_t length = 0;
    };

    struct SimDisk {
        std::mutex m;                       // everything below
        simulated_disk::options o;
        SimTree live;   // plain: the simulated disk's contents, as a file system holds them: one disk a test run, its life the run's (DESIGN 886)
        SimTree durable;   // plain: the simulated disk's contents, as a file system holds them: one disk a test run, its life the run's (DESIGN 886)
        std::deque<SimPending> log;   // plain: the simulated disk's pending operations, until a sync or a crash: one disk a test run (DESIGN 886)
        // plain: the simulated disk's pending operations, until a sync or a crash: one disk a test run (DESIGN 886)
        std::unordered_set<uint64_t> pending;               // the seqs in the log; lint-std-hash: ok the disk's seqs
        // plain: the simulated disk's pending operations, until a sync or a crash: one disk a test run (DESIGN 886)
        std::map<std::pair<uint64_t, std::string>, uint64_t> namer;   // the last pending link, unlink or rename of a name
        // plain: the simulated disk's pending operations, until a sync or a crash: one disk a test run (DESIGN 886)
        std::set<std::pair<uint64_t, uint64_t>> in_dir;     // (directory, seq) of the pending link, unlink and rename entries naming in it
        // lint-std-hash: ok the disk's inode numbers (next_ino)
        // plain: the simulated disk's pending operations, until a sync or a crash: one disk a test run (DESIGN 886)
        std::unordered_map<uint64_t, uint64_t> creator;     // an inode's pending link that made it
        // lint-std-hash: ok the disk's inode numbers
        // plain: the simulated disk's pending operations, until a sync or a crash: one disk a test run (DESIGN 886)
        std::unordered_map<uint64_t, uint64_t> links;       // an inode's pending links, counted (any may give it a durable name)
        // lint-std-hash: ok the disk's inode numbers
        // plain: the simulated disk's open files, one entry an inode a program's file holds (DESIGN 886)
        std::unordered_map<uint64_t, uint64_t> open_count;  // live inodes held by open files
        // lint-std-hash: ok the disk's inode numbers
        std::unordered_map<uint64_t, std::vector<SimLock>> locks;   // plain: the simulated disk's locks, one entry an inode a program's lock holds (DESIGN 886)
        uint64_t log_bytes = 0;
        uint64_t visited = 0;                // entries the scans for a removal's dependencies and a sync's entries looked at (the tests' count of work)
        uint64_t excess_floor = 0;           // the durable tree's bytes beyond the volatile one's the last full persist left
        uint64_t epoch = 0;
        uint64_t seq = 0;
        uint64_t next_ino = 2;               // 1 is "/"
        uint64_t generation = 0;             // bumped by every crash
        uint64_t next_open = 1;              // open file descriptions
        uint64_t ops = 0;                    // the path operations, for the draws
        uint64_t temps = 0;                  // the names of the temporaries made
        bool full = false;                   // the last write crossed the capacity: the next one is ENOSPC
        uint64_t owner = 0;                  // uid << 32 | gid of what the program makes: 0, root's; a machine's disk its first account's (DESIGN 1585)
        simulated_disk::statistics stats;
    };

    // An open file of a simulated disk
    struct SimFile {
        tracked_ptr<SimDisk> disk;
        string path;
        uint64_t ino = 0;
        uint64_t generation = 0;
        uint64_t id = 0;
        uint64_t pos = 0;
        uint64_t ops = 0;
        bool read = false;
        bool write = false;
        bool append = false;
        bool sync = false;
        bool dir = false;
        bool closed = false;
    };

    // Whether a simulated disk exists at all: the one load a path-level
    // call of io makes on the real path
    SGCL_API extern constinit std::atomic<bool> sim_disks_present;

    // The disk of the calling code: the task's (simulated_disk::run, a
    // simulation's machine), else the installed one; null for the system's
    SGCL_API tracked_ptr<SimDisk> sim_disk_lookup() noexcept;

    SGCL_INLINE_HOT tracked_ptr<SimDisk> sim_disk_here() noexcept {
        if (!sim_disks_present.load(std::memory_order_acquire)) [[likely]] {
            return tracked_ptr<SimDisk>();
        }
        return sim_disk_lookup();
    }

    // The disk of a blocking job, its submitter's (a task's task-local is
    // not the pool's thread's): set around the job by on_disk
    extern thread_local SimDisk* sim_disk_scope;

    // f as a job of the blocking pool that sees the disk of the code that
    // made the job: the path-level async calls of io
    template<class F>
    auto on_disk(F f) {
        return [disk = sim_disk_here(), f = std::move(f)]() mutable {
            struct Scope {
                SimDisk* saved;
                ~Scope() {
                    sim_disk_scope = saved;
                }
            } scope{std::exchange(sim_disk_scope, disk.get())};
            return f();
        };
    }

    // The operations of an open file (FileState's closed branch)
    SGCL_API expected<size_t, error> sim_read(SimFile& f, span<byte> buffer, const uint64_t* at = nullptr);
    SGCL_API expected<size_t, error> sim_write(SimFile& f, span<const byte> data, const uint64_t* at = nullptr);
    SGCL_API expected<uint64_t, error> sim_seek(SimFile& f, int64_t offset, seek_from from);
    SGCL_API expected<void, error> sim_close(SimFile& f) noexcept;
    SGCL_API bool sim_closed(const SimFile& f) noexcept;
    SGCL_API expected<void, error> sim_sync(SimFile& f, int kind);   // 0 sync, 1 sync_data, 2 barrier
    SGCL_API expected<void, error> sim_allocate(SimFile& f, uint64_t size);
    SGCL_API expected<void, error> sim_truncate(SimFile& f, uint64_t size);
    SGCL_API expected<file_info, error> sim_fstat(SimFile& f);
    SGCL_API expected<void, error> sim_fchmod(SimFile& f, permissions p);
    SGCL_API expected<void, error> sim_fchown(SimFile& f, int uid, int gid);
    SGCL_API int sim_lock(SimFile& f, const lock_options& o, bool wait);   // 0 or an errno (EWOULDBLOCK)
    SGCL_API int sim_unlock(SimFile& f, bool range, uint64_t offset, uint64_t length) noexcept;

    // The path-level operations
    SGCL_API expected<file, error> sim_open(SimDisk& d, const string& path, open_flags flags, permissions p);
    SGCL_API expected<file_info, error> sim_stat(SimDisk& d, const string& path, bool follow);
    SGCL_API expected<void, error> sim_mkdir(SimDisk& d, const string& path, permissions p);
    SGCL_API expected<void, error> sim_remove(SimDisk& d, const string& path);
    SGCL_API expected<void, error> sim_rename(SimDisk& d, const string& from, const string& to);
    SGCL_API expected<void, error> sim_symlink(SimDisk& d, const string& target, const string& link);
    SGCL_API expected<void, error> sim_link(SimDisk& d, const string& target, const string& link);
    SGCL_API expected<string, error> sim_read_link(SimDisk& d, const string& link);
    SGCL_API expected<void, error> sim_chmod(SimDisk& d, const string& path, permissions p);
    SGCL_API expected<void, error> sim_chown(SimDisk& d, const string& path, int uid, int gid, bool follow);
    // A directory put on the disk by its setup (a simulated machine's
    // account's home, DESIGN 1585): its missing parents root's with mode
    // 0755, as add_file makes them, the directory itself with the mode and
    // the owner given; durable at once; one already there is left as it is.
    // 0 or an errno: ENAMETOOLONG for a path io's resolve would refuse (a
    // name past 255 bytes, the whole past 4096), ENOTDIR or EEXIST where a
    // file stands in the way, EINVAL for a last name "." or ".."
    SGCL_API int sim_setup_directory(SimDisk& d, std::string_view path, unsigned mode, uint32_t uid, uint32_t gid);
    SGCL_API expected<void, error> sim_set_modified(SimDisk& d, const string& path, file_time t);
    SGCL_API expected<void, error> sim_read_dir_into(SimDisk& d, const string& path, vector<directory_entry>& entries, bool with_paths);
    SGCL_API expected<void, error> sim_copy_file(SimDisk& d, const string& from, const string& to);
    SGCL_API expected<void, error> sim_replace_file(SimDisk& d, const string& path, span<const byte> data, permissions p);
    SGCL_API expected<disk_space, error> sim_disk_usage(SimDisk& d, const string& path);
    SGCL_API expected<void, error> sim_remove_all(SimDisk& d, const string& path);
    SGCL_API expected<void, error> sim_copy_dir(SimDisk& d, const string& from, const string& to, bool overwrite, bool follow);

    // The file of a FileState of a simulated disk, null for any other
    SGCL_API tracked_ptr<SimFile> sim_file_of(const file& f) noexcept;
}
