//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): what io::watch's system side
// and its task share, which no inline code of sgcl/io/watch.h needs (RULES 5
// "The compiled library"; moved out of the public header with the platform
// headers it took in, DESIGN 997 D1)
#include <sgcl/async/channel.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/detail/levels.h>
#include <sgcl/core/detail/keyed_hash.h>

#include <atomic>
#include <cerrno>
#include <climits>   // IWYU pragma: keep (PATH_MAX of src/io/watch.cpp on Linux, where <limits.h> declares it; here <sys/syslimits.h> does)
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <sgcl/async/event.h>
#include <src/io/detail/apple_fsevents.h>
#elif defined(__linux__)
#include <map>
#endif

namespace sgcl::inline v1::io {
    namespace detail {
#if defined(__linux__)
        // inotify's event bits, the kernel's ABI (inotify(7)), as constants
        // of the library's: <sys/inotify.h> defines them as short macros
        // (IN_OPEN, IN_CLOSE, IN_ALL_EVENTS), which stay in watch.cpp, where
        // a static_assert holds each equal to its macro (RULES 5 "Platform
        // headers"; written to the pattern, UNTESTED on this machine)
        inline constexpr uint32_t InModify = 0x00000002;
        inline constexpr uint32_t InAttrib = 0x00000004;
        inline constexpr uint32_t InCloseWrite = 0x00000008;
        inline constexpr uint32_t InMovedFrom = 0x00000040;
        inline constexpr uint32_t InMovedTo = 0x00000080;
        inline constexpr uint32_t InCreate = 0x00000100;
        inline constexpr uint32_t InDelete = 0x00000200;
        inline constexpr uint32_t InDeleteSelf = 0x00000400;
        inline constexpr uint32_t InMoveSelf = 0x00000800;
        inline constexpr uint32_t InQOverflow = 0x00004000;
        inline constexpr uint32_t InIgnored = 0x00008000;
        inline constexpr uint32_t InOnlyDir = 0x01000000;
        inline constexpr uint32_t InExclUnlink = 0x04000000;
        inline constexpr uint32_t InIsDir = 0x40000000;
#endif

        // A change as the system's side leaves it: the real path, the ops,
        // whether a directory
        struct WatchRecord {
            std::string path;
            uint8_t ops = 0;
            bool dir = false;
        };

        inline constexpr size_t WatchMaxRecords = 65536;

        // The directories a watch without a listing puts a kqueue note on,
        // at most (macOS, DESIGN 1051): a descriptor each, so a few watchers
        // of large trees stay far below the open-files limit the runtime
        // raises (DESIGN 910: to kern.maxfilesperproc, which the system sizes
        // by its memory: 245 760 on the machine of DESIGN 1051), and the
        // notes' re-arming, one registration a directory a wake, stays well
        // below the reading that follows it. The first ones of the tree,
        // level by level, each directory's subdirectories in the order of
        // their names, have notes; FSEvents alone wakes for the rest
        inline constexpr size_t WatchNoteCap = 256;

        // The directories of a tree a recursive watch adds (inotify's, a
        // watch a directory): `add(dir)` watches one and gives 0, or the
        // error (errno) it met; the root first, then the subdirectories of
        // each directory in the order of its listing, each before those
        // under it. One that was not watched is not entered, nor one that
        // cannot be listed; a subdirectory's path is its parent's, "/", its
        // name. A directory whose path the system refuses as too long
        // (ENAMETOOLONG, past PATH_MAX), to watch or to list, is never passed
        // over in silence (DESIGN 550): the first such path is given back
        // ("" when none), the rest of the tree watched still. Without
        // recursion (DESIGN 545): the listings of the directories being
        // entered one after another in one vector, a level each on an
        // explicit stack, so the depth is the tree's and never bounded by
        // the thread's stack
        template<class Add>
        std::string watch_tree(const std::string& root, Add&& add) {
            std::string too_long;
            auto refused = [&](const std::string& dir, int e) {
                if (e == ENAMETOOLONG && too_long.empty()) {
                    too_long = dir;
                }
            };
            if (int e = add(root)) {
                refused(root, e);
                return too_long;
            }
            vector<directory_entry> entries;   // names and types
            // the paths of the directories being entered (pitfall 10): one
            // buffer, a level's its parent's, "/" and its name, the innermost
            // last; a level its end in it
            std::string dirs;
            std::vector<size_t> ends;
            Levels<WalkLevel> levels;
            auto enter = [&](const std::string& dir) {
                const size_t begin = entries.size();
                if (auto r = _read_dir_into(string(dir), entries, false)) {
                    levels.push(WalkLevel{begin, entries.size()});
                    ends.push_back(dir.size());
                } else {
                    refused(dir, r.error().code() == std::errc::filename_too_long ? ENAMETOOLONG : 0);
                }
            };
            dirs = root;
            enter(dirs);
            while (!levels.empty()) {
                WalkLevel& level = levels.top();
                if (level.next == level.end) {
                    levels.pop();
                    ends.pop_back();
                    entries.resize(levels.empty() ? 0 : levels.top().end);
                    continue;
                }
                const directory_entry& e = entries[level.next++];
                if (e.type != file_type::directory) {
                    continue;
                }
                dirs.resize(ends.back());
                dirs += '/';
                dirs += e.name.as_string_view();
                if (int err = add(dirs)) {
                    refused(dirs, err);
                } else {
                    enter(dirs);
                }
            }
            return too_long;
        }

        // What the system's side and the task share: plain memory, made by
        // watch() and deleted by the task when the source is stopped
        class WatchSource {
        public:
            std::string root;      // the real path of the directory watched (a file's directory)
            std::string target;    // a file watched: its real path; empty for a directory
            bool recursive = false;
            double latency = 0;    // FSEvents' latency, the coalescing interval in seconds
            size_t max_records = WatchMaxRecords;   // the records waiting; past them lost (an overflow)
            size_t drop_every = 0;   // a test's: every n-th record lost, as the system drops events (0: none)

            WatchSource() = default;
            WatchSource(const WatchSource&) = delete;
            WatchSource& operator=(const WatchSource&) = delete;

            ~WatchSource() {
                stop();
            }

            // A record left by the system's side, and the task woken
            SGCL_API void push(std::string path, uint8_t ops, bool dir);

            SGCL_API void lost() noexcept;

            // The records left since the last call, and whether some were lost
            SGCL_API std::pair<std::vector<WatchRecord>, bool> take();

            // The descriptor the task waits on: the pipe the system's side
            // writes to (macOS), the inotify descriptor (Linux)
            SGCL_API int wait_fd() const noexcept;

            SGCL_API expected<void, error> start(const string& given) noexcept;
            SGCL_API void stop() noexcept;

            // The hand-over of an opened source to its task (DESIGN 1070).
            // watch_with makes the task's frame with the source, then starts
            // it; async::go may throw (std::system_error: the workers could
            // not start) after it has queued the frame for their next start,
            // so the frame may still run, and the source is the task's or
            // the caller's by one exchange of `_hand`. claim(), the task's
            // first step: true when the task owns the source (and deletes it
            // at its end); false when watch_with let go of it, the source
            // deleted by whichever of the two is done with it last. abandon(),
            // watch_with's on the throw: true when it stopped the source
            // there (every descriptor released at the throw, never at the
            // workers' next start); false when the task had it already (it
            // runs: the caller requests its stop)
            SGCL_API static bool claim(WatchSource* s) noexcept;
            SGCL_API static bool abandon(WatchSource* s) noexcept;

#if defined(__APPLE__)
            // The kqueue notes of a watch without a listing (DESIGN 1051): a
            // second wake beside FSEvents, whose daemon falls seconds behind
            // under load (DESIGN 995). Set before start() by watch_with
            bool notes = false;

            // The directories' descriptors made to match what is there now:
            // the root, and for a recursive watch its tree level by level up
            // to WatchNoteCap directories, each subdirectory list in the
            // order of names; a directory new (or another at a known path:
            // removed and made again) opened O_EVTONLY, one gone closed (its
            // waits ended first). A directory that cannot be opened is left
            // to FSEvents. Blocking calls (a listing a directory, or one stat
            // without recursion), parked; the task's alone (it awaits this
            // on the blocking pool, as a rescan)
            SGCL_API void refresh_notes() noexcept;

            // The notes registered with the reactor on `ch` (made by the
            // task, which holds it: plain memory holds no tracked word),
            // signalled by the first change any of them reports from now:
            // every directory's, or (`fresh`) only those the last refresh
            // opened. After a note fired the task arms every note on a new
            // channel before a refresh looks, and the new ones after it, so
            // a change after either is a wake and one between is in what the
            // refresh and the reading see; while none fired it keeps the
            // channel and its registrations (a wait replaced unset would
            // stay in the reactor: review D1 of 1051)
            SGCL_API void arm_notes(const tracked_ptr<void>& keep, async::detail::ChannelState<void>* ch, bool fresh);

            // The event of a channel the notes are armed on (made by the task)
            SGCL_API static async::event notes_event(tracked_ptr<async::detail::ChannelState<void>> ch) noexcept;

            // The descriptors of the notes (for the tests)
            size_t note_count() const noexcept {
                return _notes.size();
            }
#endif

        private:
            SGCL_API void drain();

            // The hand-over's states (claim, abandon)
            static constexpr uint8_t _HandFree = 0;       // made, not taken
            static constexpr uint8_t _HandTask = 1;       // the task's
            static constexpr uint8_t _HandStopping = 2;   // watch_with's, being stopped
            static constexpr uint8_t _HandStopped = 3;    // stopped by watch_with, the task not come
            static constexpr uint8_t _HandTaskGone = 4;   // the task came while watch_with stopped it

            std::atomic<uint8_t> _hand{_HandFree};
            std::mutex _m;
            std::vector<WatchRecord> _records;
            size_t _pushed = 0;   // the records left, counted for drop_every
            bool _overflow = false;
            bool _started = false;
#if defined(__APPLE__)
            // A directory with a note: its path, its descriptor and its
            // identity when it was opened
            struct NoteDir {
                std::string path;
                int fd = -1;
                uint64_t dev = 0;
                uint64_t ino = 0;
                bool fresh = true;   // opened by the last refresh, not armed yet
            };

            std::vector<NoteDir> _notes;   // sorted by path (the task's alone)

            SGCL_API void _close_notes() noexcept;

            int _pipe[2] = {-1, -1};
            apple::Stream _stream = nullptr;
            apple::Queue _queue = nullptr;

            SGCL_API void _wake() noexcept;

            SGCL_API static uint8_t _ops_of(apple::EventFlags f) noexcept;

            // FSEvents' callback, on the dispatch queue's thread: plain
            // records under the lock, a byte to the pipe; nothing managed
            SGCL_API static void _callback(const apple::__FSEventStream*, void* info, size_t count, void* paths, const apple::EventFlags flags[], const apple::EventId[]);
#elif defined(__linux__)
            int _inotify = -1;
            std::map<int, std::string> _dirs;   // the watch descriptors and the directories they watch (the task's alone)

            static constexpr uint32_t _Mask = InCreate | InModify | InCloseWrite | InDelete | InMovedFrom | InMovedTo | InAttrib | InDeleteSelf | InMoveSelf | InExclUnlink | InOnlyDir;

            // A directory watched, and its tree for a recursive watch
            // (watch_tree: no recursion, the depth the tree's); the first
            // directory whose path is past PATH_MAX, which cannot be
            // watched, given back ("" when none)
            SGCL_API std::string _add(const std::string& dir, bool tree);

        public:
            // A directory of a recursive watch, watched before a rescan lists
            // it (one made while events were lost); false for one past
            // PATH_MAX, which cannot be (DESIGN 550)
            SGCL_API bool add_dir(const std::string& dir);
#endif
        };

#if defined(__APPLE__)





#elif defined(__linux__)




        // The events read off the inotify descriptor into records: the
        // directory of the watch joined with the name; a directory made
        // in a recursive watch watched in its turn

#else
        inline expected<void, error> WatchSource::start(const string& given) noexcept {
            return detail::fail(error(std::make_error_code(std::errc::not_supported), "watch", given));
        }

        inline void WatchSource::stop() noexcept {
        }


#endif

        // The path of a record under the path the program named: a file's
        // own, an entry of the directory (any entry of its tree when
        // recursive), the directory itself for its removal; empty for one
        // outside what is watched
        SGCL_API std::string watch_path_of(const WatchSource& s, const std::string& real, std::string_view given, uint8_t ops);

        // A batch's records under the paths the program named (path_of: an
        // empty path drops the record), and with `merging` a path's records
        // merged into one, in the order of their first: the index of a path
        // in the result found by a keyed table, so a batch of n records
        // costs O(n) (audit io-slog 10: a scan of the paths merged so far
        // made a batch of 65536 records 2·10^9 compares on a worker). The
        // index holds views of the paths in `merged`, which never
        // reallocates: reserved for every record first
        template<class PathOf>
        std::vector<WatchRecord> merge_watch_records(std::vector<WatchRecord>& records, PathOf&& path_of, bool merging) {
            std::vector<WatchRecord> merged;
            merged.reserve(records.size());
            sgcl::detail::KeyIndex index;
            for (auto& r : records) {
                std::string path = path_of(r);
                if (path.empty()) {
                    continue;
                }
                merged.push_back(WatchRecord{std::move(path), r.ops, r.dir});
                if (!merging) {
                    continue;
                }
                auto at = index.insert(std::string_view(merged.back().path), merged.size() - 1);
                if (!at.inserted) {
                    merged.pop_back();
                    merged[at.value].ops |= r.ops;
                    merged[at.value].dir = merged[at.value].dir || r.dir;
                }
            }
            return merged;
        }

    }

}
