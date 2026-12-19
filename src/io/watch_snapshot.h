//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/channel.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/watch.h>
#include <src/io/watch.h>
#include <src/io/detail/task_count.h>   // text_files_tasks, follow_tasks

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What io::watch keeps to rescan when events were lost (the system's queue
// overflowed: FSEvents' must-scan, inotify's IN_Q_OVERFLOW, a buffer of
// ReadDirectoryChangesW; or the records waiting past their cap): what the
// program was told is there, as the last scan saw it and as the events since
// changed it. A rescan compares a new scan with it and gives the program what
// differs (created, removed, modified, attribute), so no change is lost to
// it; an overflow is still sent after, for a program that wants to know.
//
// A snapshot is a list of entries in path order, a path relative to the
// watched directory: component by component, '/' below every other byte, so
// a directory's entries follow it, before its next sibling ("a", "a/x",
// "a-b"), the order a walk gives when each listing is sorted by name. A path
// is kept as the bytes it does not share with the one before (front coding):
// an entry costs its 40 bytes and about its name. A comparison of two
// snapshots and a fold of the paths told into one are merges of sorted lists:
// linear, no table keyed by names, no recursion.
namespace sgcl::inline v1::io::detail {
    // The most bytes a snapshot holds (its entries and the bytes of its
    // paths): past it the watch keeps none, and an overflow asks the program
    // to rescan by itself
    inline constexpr size_t WatchSnapshotBudget = size_t(32) << 20;

    // An entry as the scan saw it (the type file_type's value; the times in
    // nanoseconds), or as the program was told it is
    struct WatchNode {
        uint32_t off = 0;       // the bytes of its path not shared with the entry before, in `text`
        uint16_t shared = 0;    // the bytes it shares with the entry before
        uint16_t len = 0;
        uint8_t type = 0;
        uint8_t flags = 0;      // Unlisted, Dirty, Unknown
        int64_t mtime = 0;
        int64_t ctime = 0;
        uint64_t size = 0;

        static constexpr uint8_t Unlisted = 1;  // a directory whose entries were not read (not recursive, or refused)
        static constexpr uint8_t Dirty = 2;     // told there by an event: its state unknown
        static constexpr uint8_t Unknown = 4;   // told by an event that leaves it open (created and removed, renamed)
    };

    static_assert(sizeof(WatchNode) == 40);

    // Plain memory, without a tracked word; `valid` false when there is none
    // (the root could not be listed, or the budget was passed)
    class WatchSnapshot {
    public:
        std::vector<WatchNode> nodes;
        std::string text;
        bool valid = false;

        size_t bytes() const noexcept {
            return nodes.capacity() * sizeof(WatchNode) + text.capacity();
        }
    };

    // The order of the paths: -1, 0, 1
    SGCL_API int watch_compare(std::string_view a, std::string_view b) noexcept;

    // A snapshot made entry by entry, in path order (a path out of order, or
    // longer than 65535 bytes, refused as the budget is: add() false and
    // finish() an invalid snapshot). The budget is checked where a buffer
    // grows (reserve(), and add() at a full buffer, each grown no further
    // than the budget allows) and once exactly at finish(): never per entry
    class WatchBuilder {
    public:
        explicit WatchBuilder(size_t budget = WatchSnapshotBudget) noexcept
        : _budget(budget) {
        }

        SGCL_API bool add(std::string_view path, uint8_t type, uint8_t flags, int64_t mtime, int64_t ctime, uint64_t size);

        // Room for `entries` more entries and `bytes` more bytes of paths:
        // exact the first time (a directory's one listing kept as is, no
        // copy at finish()), doubling after; false (and the builder over)
        // when the entries alone pass the budget
        SGCL_API bool reserve(size_t entries, size_t bytes);

        // The bytes the entries made so far hold (their nodes and paths)
        size_t held() const noexcept {
            return _s.nodes.size() * sizeof(WatchNode) + _s.text.size();
        }

        bool over() const noexcept {
            return _over;
        }

        SGCL_API WatchSnapshot finish();

    private:
        bool _grow(size_t nodes, size_t text);

        WatchSnapshot _s;
        std::string _prev;
        size_t _budget;
        bool _over = false;
    };

    // The entries of a snapshot in order, each with its path
    class WatchCursor {
    public:
        explicit WatchCursor(const WatchSnapshot& s)
        : _s(s) {
            _load();
        }

        bool done() const noexcept {
            return _i >= _s.nodes.size();
        }

        const WatchNode& node() const noexcept {
            return _s.nodes[_i];
        }

        std::string_view path() const noexcept {
            return _path;
        }

        void next() {
            ++_i;
            _load();
        }

    private:
        void _load() {
            if (!done()) {
                const WatchNode& n = _s.nodes[_i];
                _path.resize(n.shared);
                _path.append(_s.text, n.off, n.len);
            }
        }

        const WatchSnapshot& _s;
        size_t _i = 0;
        std::string _path;
    };

    // A scan of the directory `root` (its real path): its entries, the whole
    // tree when recursive (a loop: DESIGN 545), or with `only` the one entry
    // of that name (a file watched). Links are not followed. A directory that
    // cannot be listed is kept Unlisted (in a recursive scan the result is
    // incomplete: what lies under it cannot be told). `on_dir`, when given, is called with
    // each directory's real path before it is listed (Linux: its inotify
    // watch added first, so nothing made in it after the listing goes
    // unheard); it gives false for one it could not watch. Invalid when the
    // root cannot be listed or the snapshot would pass `budget` bytes; the
    // listings being walked (an entry's 32 bytes and its name) count against
    // the budget with the snapshot made so far, checked while a directory is
    // read (each batch of getattrlistbulk, each growth of the listing on
    // Linux): past it the scan stops, its listing not read further
    struct WatchScanResult {
        WatchSnapshot snapshot;
        bool incomplete = false;   // a directory of a recursive scan not listed, or on_dir gave false for it
    };

    using WatchOnDir = bool (*)(void* context, const std::string& dir);

    SGCL_API WatchScanResult watch_scan(const std::string& root, const std::string& only, bool recursive, size_t budget = WatchSnapshotBudget,
                                        WatchOnDir on_dir = nullptr, void* context = nullptr);

    // A path the watch told the program about since its last scan, relative
    // to the root, with the event's ops and whether a directory
    struct WatchTold {
        std::string path;
        uint8_t ops = 0;
        bool dir = false;
    };

    // The bytes of the paths told before a fold is due when the snapshot is
    // smaller than them
    inline constexpr size_t WatchToldFloor = size_t(256) << 10;

    // The paths told since the last scan, with their bytes (each entry's and
    // its path's block): folded into the snapshot when they reach the
    // snapshot's bytes (at least WatchToldFloor), so what they hold stays
    // within max(WatchToldFloor, the snapshot) and an entry, whatever the
    // paths' lengths
    struct WatchToldList {
        std::vector<WatchTold> paths;
        size_t bytes = 0;

        void add(WatchTold t) {
            bytes += sizeof(WatchTold) + t.path.capacity();
            paths.push_back(std::move(t));
        }

        bool due(const WatchSnapshot& base) const noexcept {
            return bytes >= std::max(WatchToldFloor, base.bytes());
        }

        void clear() noexcept {
            paths.clear();
            bytes = 0;
        }
    };

    // What the program believes of a path after an event with `ops`:
    // 1 there, 0 gone, -1 not known (a rename, or created and removed in one)
    SGCL_API int watch_belief(uint8_t ops) noexcept;

    // The paths told folded into `base` (sorted, each with its last event):
    // one told gone dropped with the entries under it, one told there kept
    // Dirty, one left open kept Unknown. One told there by a change alone
    // (modified, attribute) that the program was never told was made (not
    // in `base`, Unknown there from an earlier fold, or under a directory
    // told gone, with no creation told; or told gone with no creation
    // after) is kept Unknown, so the rescan says created: its creation's
    // event was lost and the change's came. The told list is left sorted,
    // each path once with its last event's ops, created added to one known
    // made, renamed to one told gone and then changed. false (and `base`
    // invalid) when the result would pass `budget` bytes.
    // O(|base| + |told| log |told|)
    SGCL_API bool watch_fold(WatchSnapshot& base, std::vector<WatchTold>& told, size_t budget = WatchSnapshotBudget);

    // What differs from `before` (what the program was told) to `now` (a
    // scan), as records with paths relative to the root, in path order, each
    // path once: an entry only in `before` removed, only in `now` created; in
    // both, another type removed and created, Unknown created (and modified,
    // a file), Dirty modified (a file), else another mtime or size modified
    // (a file), another ctime alone attribute. Nothing is said of the entries
    // under a directory `now` could not list. O(|before| + |now|). The whole
    // list at once: the tests' and the fuzz harness's form; the watch hands
    // the changes out in bounded pieces (WatchDiff)
    SGCL_API std::vector<WatchRecord> watch_changes(const WatchSnapshot& before, const WatchSnapshot& now);

    // The bytes of the changes a rescan hands out at a time
    inline constexpr size_t WatchChangesChunk = size_t(64) << 10;

    // The changes from `before` to `now` (as watch_changes gives them),
    // handed out a piece at a time: the two snapshots and the places reached
    // in them, so the records held at once are bounded by the piece, never
    // the whole list (a path up to PATH_MAX each, where a snapshot keeps an
    // entry in about its name). Plain memory, moved to the blocking pool's
    // jobs and back: positions, not references. Nothing to hand out when
    // either snapshot is invalid
    class WatchDiff {
    public:
        WatchDiff() = default;

        WatchDiff(WatchSnapshot before, WatchSnapshot now) noexcept
        : _before(std::move(before))
        , _now(std::move(now)) {
        }

        bool done() const noexcept {
            return !_before.valid || !_now.valid || (_at.b >= _before.nodes.size() && _at.n >= _now.nodes.size());
        }

        // The next changes appended to `out`, until the bytes of the records
        // appended (each record's and its path's block) reach `bytes`, or
        // none is left
        SGCL_API void next(std::vector<WatchRecord>& out, size_t bytes);

        // The scan compared with, the snapshot after the rescan: taken once
        WatchSnapshot take_now() noexcept {
            _before = WatchSnapshot();
            return std::move(_now);
        }

        // Where a comparison stands: the next entry of each side, its path,
        // the directory `now` could not list whose entries are passed over
        struct Place {
            size_t b = 0;
            size_t n = 0;
            std::string b_path;
            std::string n_path;
            std::string unread;
            bool loaded = false;
        };

    private:
        WatchSnapshot _before;
        WatchSnapshot _now;
        Place _at;
    };

    // A rescan: the paths told folded into `before`, a scan of what is there
    // (watch_scan's arguments), the changes between them to be handed out,
    // and whether they are all of it (there was a snapshot to compare with,
    // and every directory was listed and watched)
    struct WatchRescan {
        WatchDiff diff;
        bool complete = false;
    };

    SGCL_API WatchRescan watch_rescan(WatchSnapshot before, std::vector<WatchTold> told, const std::string& root, const std::string& only, bool recursive,
                                      size_t budget = WatchSnapshotBudget, WatchOnDir on_dir = nullptr, void* context = nullptr);

    // io::watch with the cap of the records waiting given (watch():
    // WatchMaxRecords; a test gives 0 to lose every event to the rescans),
    // and every `drop_every`-th record lost as the system drops an event
    // under load and says so (FSEvents' UserDropped, inotify's
    // IN_Q_OVERFLOW): the events around it still come (0: none lost);
    // `budget` the snapshot's (watch(): WatchSnapshotBudget); `listed`
    // false: no snapshot (watch_unlisted)
    SGCL_API expected<async::channel<watch_event>, error> watch_with(const string& path, const watch_options& options, async::stop_token stop, size_t max_records,
                                                                     size_t drop_every = 0, size_t budget = WatchSnapshotBudget, bool listed = true);

    // io::watch without the snapshot, for the library's callers that read
    // again at any overflow (follow, watch_text_files, http::live_reload):
    // no listing in the call, no memory an entry, no rescan; events lost
    // come as one overflow with an empty path, as before the rescan
    SGCL_API expected<async::channel<watch_event>, error> watch_unlisted(const string& path, const watch_options& options, async::stop_token stop);

    // The batches of changes the watches of the process took from the
    // system, counted for the tests (one relaxed add a batch). On macOS an
    // FSEvents callback, counted at its entry on the system's dispatch
    // queue, before anything of the library's: a test waiting for a change
    // tells by it whether the system delivered anything since. FSEvents'
    // events come through its daemon (fseventsd, one per machine), which
    // falls seconds to minutes behind while the machine's file-system work
    // keeps it busy (DESIGN 995). On Linux a read of the inotify descriptor
    // that gave events, which the watch's task makes (drain() in take(),
    // after the reactor's wake and the coalescing interval): a count that
    // stays put there is the kernel's or the task's, which it cannot tell
    // apart (written to the pattern, not run here)
    SGCL_API extern constinit std::atomic<uint64_t> watch_deliveries;

    // A wake of a watch without a listing by a kqueue note alone (macOS,
    // DESIGN 1051): the event the watch's task sends when a note of one of
    // its directories woke it and the system's side had no record for it —
    // no path, no op (an overflow has its op): the change is the program's
    // to read again, and the daemon's records of it come later as events.
    // Never sent by io::watch itself (a listing)
    inline bool watch_note_wake(const watch_event& e) noexcept {
        return uint8_t(e.ops) == 0 && e.path.empty();
    }

    // The wakes of the watches without a listing by a kqueue note, counted
    // for the tests (one relaxed add a wake, in the watch's task): beside
    // watch_deliveries, which counts FSEvents' batches, a test tells which
    // side woke the watch (DESIGN 1051)
    SGCL_API extern constinit std::atomic<uint64_t> watch_note_wakes;

    // A test's hook: while true, every FSEvents batch is dropped at the
    // callback's entry (counted in watch_deliveries, then nothing: no
    // record, no wake, no loss), as a daemon that never delivers; false in
    // a program (DESIGN 1051)
    SGCL_API extern constinit std::atomic<bool> watch_fsevents_held;

    // A test's hook of the notes' refresh (macOS, WatchSource::refresh_notes):
    // run after each directory's listing, with that directory's path, before
    // the next listing and before any note is opened, inside the refresh's
    // park (plain system calls alone). A test swaps a directory for a symlink
    // there, between the listing that found it and its open (DESIGN 1070):
    // null in a program
    SGCL_API extern constinit std::atomic<void (*)(const char*)> watch_notes_listed;

    // A test's hook of the notes' refresh (macOS, WatchSource::refresh_notes):
    // run once a directory's listing is open (its DIR made), with that
    // directory's path, before its entries are read, inside the refresh's
    // park. A test throws from it, as a growth of the listing's names whose
    // plain memory is refused would, to count the DIR's descriptor after
    // (DESIGN 1082 E): null in a program; one relaxed load a listing
    SGCL_API extern constinit std::atomic<void (*)(const char*)> watch_notes_listing;

    // A test's hook of watch_text_files, run once its watch has started and
    // before its first reading (a save there must be in the first version
    // or come as an event; DESIGN 996): null in a program
    SGCL_API extern constinit std::atomic<void (*)()> text_files_watch_started;

    // The tasks of watch_text_files running, counted for the tests (a
    // relaxed add at the start, a subtraction at the end): a result closed
    // or let go of ends its task (DESIGN 1034); a line of its own
    // (TaskCount, review D6)
    SGCL_API extern constinit TaskCount text_files_tasks;

    // The followers' stop tasks running (follow_stop, src/io/follow.cpp),
    // counted for the tests by a guard in the task's frame (a relaxed add
    // when the task starts, a subtraction when its frame ends, a frame the
    // sweep destroys included): a follower closed, stopped or let go of ends
    // its task (DESIGN 1034, review D2); a line of its own (TaskCount,
    // review D6)
    SGCL_API extern constinit TaskCount follow_tasks;
}
