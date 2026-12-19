//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/watch.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/io/watch.h>
#include <src/io/detail/c_text.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/reactor.h>
#include <sgcl/async/select.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/detail/scheduler_core.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/fork_lock.h>
#include <sgcl/io/detail/levels.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/io/watch.h>
#include <src/io/detail/apple_fsevents.h>
#include <src/io/detail/apple_vnode.h>
#include <src/io/watch_snapshot.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#if defined(__APPLE__)
#include <sys/attr.h>
#include <sys/vnode.h>   // enum vtype: getattrlistbulk's ATTR_CMN_OBJTYPE
#endif
#if defined(__linux__)
#include <sys/inotify.h>   // its short macros stay in this unit: the library's own constants checked against them
static_assert(sgcl::io::detail::InModify == IN_MODIFY);
static_assert(sgcl::io::detail::InAttrib == IN_ATTRIB);
static_assert(sgcl::io::detail::InCloseWrite == IN_CLOSE_WRITE);
static_assert(sgcl::io::detail::InMovedFrom == IN_MOVED_FROM);
static_assert(sgcl::io::detail::InMovedTo == IN_MOVED_TO);
static_assert(sgcl::io::detail::InCreate == IN_CREATE);
static_assert(sgcl::io::detail::InDelete == IN_DELETE);
static_assert(sgcl::io::detail::InDeleteSelf == IN_DELETE_SELF);
static_assert(sgcl::io::detail::InMoveSelf == IN_MOVE_SELF);
static_assert(sgcl::io::detail::InQOverflow == IN_Q_OVERFLOW);
static_assert(sgcl::io::detail::InIgnored == IN_IGNORED);
static_assert(sgcl::io::detail::InOnlyDir == IN_ONLYDIR);
static_assert(sgcl::io::detail::InExclUnlink == IN_EXCL_UNLINK);
static_assert(sgcl::io::detail::InIsDir == IN_ISDIR);
#endif

namespace sgcl::inline v1::io {
    namespace detail {
        constinit std::atomic<uint64_t> watch_deliveries{0};
        constinit std::atomic<uint64_t> watch_note_wakes{0};
        constinit std::atomic<bool> watch_fsevents_held{false};
        constinit std::atomic<void (*)(const char*)> watch_notes_listed{nullptr};
        constinit std::atomic<void (*)(const char*)> watch_notes_listing{nullptr};

        auto WatchSource::take() -> std::pair<std::vector<WatchRecord>, bool> {
            drain();
            std::lock_guard g(_m);
            std::vector<WatchRecord> out;
            out.swap(_records);
            bool lost = _overflow;
            _overflow = false;
            return {std::move(out), lost};
        }

#if (defined(__APPLE__))
        uint8_t WatchSource::_ops_of(apple::EventFlags f) noexcept {
            uint8_t ops = 0;
            ops |= (f & apple::ItemCreated) ? uint8_t(watch_op::created) : 0;
            ops |= (f & apple::ItemModified) ? uint8_t(watch_op::modified) : 0;
            ops |= (f & apple::ItemRemoved) ? uint8_t(watch_op::removed) : 0;
            ops |= (f & apple::ItemRenamed) ? uint8_t(watch_op::renamed) : 0;
            ops |= (f & (apple::ItemInodeMetaMod | apple::ItemChangeOwner | apple::ItemXattrMod | apple::ItemFinderInfoMod)) ? uint8_t(watch_op::attribute) : 0;
            return ops;
        }

        void WatchSource::_callback(const apple::__FSEventStream*, void* info, size_t count, void* paths, const apple::EventFlags flags[], const apple::EventId[]) {
            watch_deliveries.fetch_add(1, std::memory_order_relaxed);
            if (watch_fsevents_held.load(std::memory_order_relaxed)) [[unlikely]] {
                return;   // a test's: the daemon's batch dropped, as if it never came (DESIGN 1051)
            }
            auto* s = static_cast<WatchSource*>(info);
            char** p = static_cast<char**>(paths);
            for (size_t i = 0; i < count; ++i) {
                const apple::EventFlags f = flags[i];
                if (f & (apple::MustScanSubDirs | apple::UserDropped | apple::KernelDropped)) {
                    s->lost();
                }
                if (f & apple::RootChanged) {
                    s->push(s->target.empty() ? s->root : s->target, uint8_t(watch_op::removed), s->target.empty());
                    continue;
                }
                const uint8_t ops = _ops_of(f);
                if (ops) {
                    s->push(std::string(p[i]), ops, (f & apple::ItemIsDir) != 0);
                }
            }
            s->_wake();
        }
#endif

#if !(defined(__APPLE__)) && (defined(__linux__))
        bool WatchSource::add_dir(const std::string& dir) {
            const int wd = ::inotify_add_watch(_inotify, dir.c_str(), _Mask);
            if (wd < 0) {
                return false;   // past PATH_MAX, or refused: the rescan is not all of it
            }
            _dirs[wd] = dir;
            return true;
        }

        auto WatchSource::_add(const std::string& dir, bool tree) -> std::string {
            auto add = [this](const std::string& d) {
                int wd = ::inotify_add_watch(_inotify, d.c_str(), _Mask);
                if (wd < 0) {
                    return errno;
                }
                _dirs[wd] = d;
                return 0;
            };
            if (!tree) {
                return add(dir) == ENAMETOOLONG ? dir : std::string();
            }
            return watch_tree(dir, add);
        }
#endif

#if (defined(__APPLE__))
        expected<void, error> WatchSource::start(const string& given) noexcept {
            {
                // no child forked between the pipe and its flags (detail/fork_lock.h)
                std::shared_lock made(detail::fork_lock());
                if (::pipe(_pipe) != 0) {
                    _pipe[0] = _pipe[1] = -1;
                    return detail::fail(last_error("watch", given));
                }
                for (int fd : _pipe) {
                    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
                }
            }
            for (int fd : _pipe) {
                ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
            }
            (void)::fcntl(_pipe[1], F_SETNOSIGPIPE, 1);
            _queue = apple::queue_create("sgcl.io.watch", nullptr);
            apple::Ref dir = apple::string_create(nullptr, root.c_str(), apple::Utf8);
            const void* one[1] = {dir};
            apple::Ref paths = apple::array_create(nullptr, one, 1, apple::type_array_callbacks);
            apple::StreamContext context = {0, this, nullptr, nullptr, nullptr};
            _stream = apple::stream_create(nullptr, &_callback, &context, paths, apple::SinceNow, latency, apple::CreateFileEvents | apple::CreateWatchRoot | (latency == 0 ? apple::CreateNoDefer : 0));
            apple::release(paths);
            apple::release(dir);
            if (!_stream) {
                stop();
                return detail::fail(error(std::make_error_code(std::errc::not_supported), "watch", given));
            }
            apple::stream_set_dispatch_queue(_stream, _queue);
            if (!apple::stream_start(_stream)) {
                stop();
                return detail::fail(error(std::make_error_code(std::errc::not_supported), "watch", given));
            }
            _started = true;
            return {};
        }

        void WatchSource::stop() noexcept {
            if (_stream) {
                if (_started) {
                    apple::stream_stop(_stream);
                }
                apple::stream_invalidate(_stream);
                apple::sync_f(_queue, nullptr, [](void*) {});   // a callback still on the queue has run
                apple::stream_release(_stream);
                _stream = nullptr;
                _started = false;
            }
            if (_queue) {
                apple::queue_release(_queue);
                _queue = nullptr;
            }
            for (int& fd : _pipe) {
                if (fd >= 0) {
                    // No wake can throw here (async's rule 5; DESIGN 1151): the waits on
                    // this source's descriptors are the task's alone (its `piped` and
                    // `notes` events, made by the task or by watch_with for it), and
                    // stop() runs where none of them has a waiter parked: in the task
                    // after its select returned (a served select leaves no case
                    // pending), in watch_with before the task's first step (abandon),
                    // or in ~WatchSource after that. A close with no parked waiter
                    // starts no worker, so cancel_waits rethrows nothing
                    // rules-lint: ok E7: no waiter parked on these descriptors here: a close wakes no one and starts no worker (DESIGN 1151)
                    async::cancel_waits(fd);
                    ::close(fd);
                    fd = -1;
                }
            }
            _close_notes();
        }

        void WatchSource::_close_notes() noexcept {
            for (auto& n : _notes) {
                // the waits on its note ended before the number can be
                // another's; no parked waiter, so nothing thrown (stop's
                // comment above: the notes' event is the task's, and this
                // runs from stop())
                // rules-lint: ok E7: no waiter parked on these descriptors here: a close wakes no one and starts no worker (DESIGN 1151)
                async::cancel_waits(n.fd);
            }
            sgcl::detail::parked([&] {
                for (auto& n : _notes) {
                    ::close(n.fd);
                }
            });
            _notes.clear();
        }

        void WatchSource::refresh_notes() noexcept {
            // What is there: the directories in the order they are taken
            // (the root, then level by level, each directory's
            // subdirectories in the order of their names), up to the cap,
            // with their identity; then what the notes hold matched with it
            // by path: kept where the identity is the same, else a new
            // descriptor. Plain memory alone, all of it inside the park
            // (RULES 3.15a): the listings, the stats, the opens. A path's
            // last component is never followed when it is a symlink (a
            // directory swapped for one after the listing that found it):
            // its stat is lstat, its listing and its note's open
            // O_NOFOLLOW, so it is left out, never noted outside the root
            // (DESIGN 1070). A symlink the listing finds is skipped there
            struct Found {
                std::string path;
                uint64_t dev = 0;
                uint64_t ino = 0;
                bool there = false;
            };
            std::vector<Found> found;
            std::vector<NoteDir> next;
            std::vector<int> dropped;
            std::vector<int> opened;
            bool failed = false;
            sgcl::detail::parked([&] {
                try {
                    found.push_back(Found{root});
                    std::vector<std::string> names;
                    for (size_t i = 0; i < found.size(); ++i) {
                        struct ::stat st;
                        if (!recursive || found.size() >= WatchNoteCap) {
                            // its identity alone: without recursion, or past
                            // the cap (no listing read: the cap checked where
                            // the list grows)
                            if (::lstat(found[i].path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                                found[i].dev = uint64_t(st.st_dev);
                                found[i].ino = uint64_t(st.st_ino);
                                found[i].there = true;
                            }
                            continue;
                        }
                        const int listed = ::open(found[i].path.c_str(), apple::OpenReadOnly | apple::OpenDirectory | apple::OpenNoFollow | apple::OpenCloseOnExec);
                        if (listed < 0) {
                            continue;   // gone, a symlink now, or past PATH_MAX: FSEvents' alone
                        }
                        // the listing's DIR, closed on every way out: at
                        // the listing's end, and by the guard when a growth
                        // of the names throws (plain memory refused), which
                        // the catch below takes (DESIGN 1082 E)
                        struct Listing {
                            DIR* d;

                            explicit Listing(DIR* p) noexcept
                            : d(p) {
                            }

                            Listing(const Listing&) = delete;
                            Listing& operator=(const Listing&) = delete;

                            ~Listing() {
                                if (d) {
                                    ::closedir(d);
                                }
                            }
                        };
                        Listing listing{::fdopendir(listed)};
                        DIR* d = listing.d;
                        if (!d) {
                            ::close(listed);
                            continue;
                        }
                        if (auto hook = watch_notes_listing.load(std::memory_order_relaxed)) [[unlikely]] {
                            hook(found[i].path.c_str());
                        }
                        if (::fstat(::dirfd(d), &st) == 0) {
                            found[i].dev = uint64_t(st.st_dev);
                            found[i].ino = uint64_t(st.st_ino);
                            found[i].there = true;
                        }
                        // the first `room` subdirectories by name, no more
                        // held: a heap of the largest kept on top (the
                        // listing's memory bounded by the cap, O(n log cap))
                        const size_t room = WatchNoteCap - found.size();
                        names.clear();
                        while (struct dirent* e = ::readdir(d)) {
                            const char* n = e->d_name;
                            if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) {
                                continue;
                            }
                            bool dir = e->d_type == DT_DIR;
                            if (e->d_type == DT_UNKNOWN) {
                                struct ::stat at;
                                dir = ::fstatat(::dirfd(d), n, &at, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(at.st_mode);
                            }
                            if (!dir) {
                                continue;
                            }
                            if (names.size() < room) {
                                names.emplace_back(n);
                                std::push_heap(names.begin(), names.end());
                            } else if (std::string_view(n) < std::string_view(names.front())) {
                                std::pop_heap(names.begin(), names.end());
                                names.back() = n;
                                std::push_heap(names.begin(), names.end());
                            }
                        }
                        ::closedir(std::exchange(listing.d, nullptr));
                        std::sort_heap(names.begin(), names.end());
                        for (auto& n : names) {
                            std::string p = found[i].path;
                            p += '/';
                            p += n;
                            found.push_back(Found{std::move(p)});
                        }
                        if (auto hook = watch_notes_listed.load(std::memory_order_relaxed)) [[unlikely]] {
                            hook(found[i].path.c_str());
                        }
                    }
                    std::erase_if(found, [](const Found& f) { return !f.there; });
                    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.path < b.path; });
                    // matched by path with what the notes hold (both sorted)
                    next.reserve(found.size());
                    opened.reserve(found.size());   // each open kept track of without a throw after it
                    dropped.reserve(_notes.size());
                    size_t k = 0;
                    for (auto& f : found) {
                        while (k < _notes.size() && _notes[k].path < f.path) {
                            dropped.push_back(_notes[k++].fd);
                        }
                        if (k < _notes.size() && _notes[k].path == f.path) {
                            if (_notes[k].dev == f.dev && _notes[k].ino == f.ino) {
                                next.push_back(_notes[k++]);   // a copy: _notes stays whole until the end
                                continue;
                            }
                            dropped.push_back(_notes[k++].fd);   // another directory at the path: removed and made again
                        }
                        const int fd = ::open(f.path.c_str(), apple::OpenEventsOnly | apple::OpenDirectory | apple::OpenNoFollow | apple::OpenCloseOnExec);
                        if (fd < 0) {
                            continue;   // refused (the open-files limit, a symlink now): FSEvents' alone
                        }
                        struct ::stat st;
                        if (::fstat(fd, &st) != 0) {
                            ::close(fd);
                            continue;
                        }
                        opened.push_back(fd);
                        next.push_back(NoteDir{std::move(f.path), fd, uint64_t(st.st_dev), uint64_t(st.st_ino)});
                    }
                    while (k < _notes.size()) {
                        dropped.push_back(_notes[k++].fd);
                    }
                } catch (...) {
                    failed = true;   // plain memory refused: the notes stay as they were
                }
            });
            if (failed) {
                sgcl::detail::parked([&] {
                    for (int fd : opened) {   // the ones opened here closed; the notes stay as they were
                        ::close(fd);
                    }
                });
                return;
            }
            // No wake can throw here (async's rule 5; DESIGN 1151): a note's
            // wait signals the notes' event, which only the task waits on, and
            // refresh_notes runs in the task (or in a job of the blocking pool
            // the task awaits, or in watch_with before the task exists), never
            // while the task's select is pending; a close with no parked waiter
            // starts no worker, so cancel_waits rethrows nothing
            for (int fd : dropped) {
                // rules-lint: ok E7: no waiter parked on these descriptors here: a close wakes no one and starts no worker (DESIGN 1151)
                async::cancel_waits(fd);
            }
            sgcl::detail::parked([&] {
                for (int fd : dropped) {
                    ::close(fd);
                }
            });
            _notes = std::move(next);
        }

        void WatchSource::arm_notes(const tracked_ptr<void>& keep, async::detail::ChannelState<void>* ch, bool fresh) {
            auto& reactor = async::detail::reactor_instance();
            for (auto& n : _notes) {
                if (!fresh || n.fresh) {
                    reactor.watch_vnode(n.fd, apple::DirectoryNotes, keep, ch);
                    n.fresh = false;
                }
            }
        }

        async::event WatchSource::notes_event(tracked_ptr<async::detail::ChannelState<void>> ch) noexcept {
            return async::detail::EventAccess::make(std::move(ch));
        }
#endif

#if !(defined(__APPLE__)) && (defined(__linux__))
        expected<void, error> WatchSource::start(const string& given) noexcept {
            _inotify = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
            if (_inotify < 0) {
                return detail::fail(last_error("watch", given));
            }
            int wd = ::inotify_add_watch(_inotify, root.c_str(), _Mask);
            if (wd < 0) {
                error e = last_error("watch", given);
                stop();
                return detail::fail(e);
            }
            _dirs[wd] = root;
            if (recursive) {
                // a directory of the tree past PATH_MAX cannot be watched:
                // the watch refused with ENAMETOOLONG naming it (DESIGN 550)
                std::string too_long;
                auto entries = detail::_block_read_dir(root);
                if (entries) {
                    for (auto& e : *entries) {
                        if (e.type == file_type::directory) {
                            std::string refused = _add(root + "/" + std::string(e.name.as_string_view()), true);
                            if (too_long.empty()) {
                                too_long = std::move(refused);
                            }
                        }
                    }
                }
                if (!too_long.empty()) {
                    stop();
                    return detail::fail(error(error_code(ENAMETOOLONG, std::system_category()), "watch", string(too_long)));
                }
            }
            _started = true;
            return {};
        }

        void WatchSource::stop() noexcept {
            if (_inotify >= 0) {
                // no parked waiter (the task's alone, as on macOS above): no
                // wake, nothing thrown (DESIGN 1151)
                async::cancel_waits(_inotify);
                ::close(_inotify);
                _inotify = -1;
            }
            _dirs.clear();
            _started = false;
        }

        void WatchSource::drain() {
            alignas(struct inotify_event) char buf[16384];
            for (;;) {
                ssize_t n = ::read(_inotify, buf, sizeof buf);
                if (n <= 0) {
                    return;
                }
                watch_deliveries.fetch_add(1, std::memory_order_relaxed);
                for (char* at = buf; at < buf + n;) {
                    auto* e = reinterpret_cast<struct inotify_event*>(at);
                    at += sizeof(struct inotify_event) + e->len;
                    if (e->mask & IN_Q_OVERFLOW) {
                        lost();
                        continue;
                    }
                    auto dir = _dirs.find(e->wd);
                    if (dir == _dirs.end()) {
                        continue;
                    }
                    if (e->mask & (IN_DELETE_SELF | IN_MOVE_SELF)) {
                        if (dir->second == root) {
                            push(target.empty() ? root : target, uint8_t(watch_op::removed), target.empty());
                        }
                        continue;
                    }
                    if (e->mask & IN_IGNORED) {
                        _dirs.erase(dir);
                        continue;
                    }
                    std::string path = e->len ? dir->second + "/" + e->name : dir->second;
                    const bool is_dir = (e->mask & IN_ISDIR) != 0;
                    uint8_t ops = 0;
                    ops |= (e->mask & IN_CREATE) ? uint8_t(watch_op::created) : 0;
                    ops |= (e->mask & (IN_MODIFY | IN_CLOSE_WRITE)) ? uint8_t(watch_op::modified) : 0;
                    ops |= (e->mask & IN_DELETE) ? uint8_t(watch_op::removed) : 0;
                    ops |= (e->mask & (IN_MOVED_FROM | IN_MOVED_TO)) ? uint8_t(watch_op::renamed) : 0;
                    ops |= (e->mask & IN_ATTRIB) ? uint8_t(watch_op::attribute) : 0;
                    if (recursive && is_dir && (e->mask & (IN_CREATE | IN_MOVED_TO)) && !_add(path, true).empty()) {
                        lost();   // a directory past PATH_MAX in the tree, not watched: an overflow event says so (DESIGN 550)
                    }
                    if (ops) {
                        push(std::move(path), ops, is_dir);
                    }
                }
            }
        }
#endif

        std::string watch_path_of(const WatchSource& s, const std::string& real, std::string_view given, uint8_t ops) {
            if (!s.target.empty()) {
                return real == s.target ? std::string(given) : std::string();
            }
            if (real == s.root) {
                return (ops & uint8_t(watch_op::removed | watch_op::renamed)) ? std::string(given) : std::string();
            }
            if (real.size() <= s.root.size() + 1 || real.compare(0, s.root.size(), s.root) != 0 || real[s.root.size()] != '/') {
                return {};
            }
            std::string_view below = std::string_view(real).substr(s.root.size() + 1);
            if (!s.recursive && below.find('/') != std::string_view::npos) {
                return {};
            }
            std::string out(given);
            if (out.empty() || out.back() != '/') {
                out += '/';
            }
            out.append(below);
            return out;
        }

        namespace {
#if !(defined(__APPLE__)) && (defined(__linux__))
            // a directory a rescan lists watched first (inotify)
            bool watch_dir_first(void* source, const std::string& dir) {
                return static_cast<WatchSource*>(source)->add_dir(dir);
            }
#endif

            // A piece of a rescan's changes made on the blocking pool: the
            // comparison moved there and back, the records of the piece
            struct DiffStep {
                WatchDiff diff;
                std::vector<WatchRecord> piece;
                bool failed = false;
            };

            // The task between the system's side and the program: a wait on
            // the reactor (or the stop), the coalescing interval where the
            // system does not coalesce, the records of a path merged in the
            // order they came, sent. Events lost (the system's queue, or the
            // records past their cap): what is there rescanned on the
            // blocking pool and compared with what the program was told (the
            // snapshot `base` and the paths told since, folded into it when
            // their bytes reach its own, WatchToldList), the changes sent a
            // piece at a time (WatchChangesChunk bytes of records), then an
            // overflow. Without a listing (`listed` false: watch_unlisted)
            // a loss is one overflow with an empty path. The end stops the
            // source and closes the channel. The snapshot and the paths told
            // are plain memory without a tracked word (RULES 3.2): they go to
            // the blocking pool's jobs and back by value, and are released
            // when the watch ends, not left to the collector's sweep of the
            // frame (RULES 3.13); `budget` bounds them (WatchSnapshotBudget;
            // a test's smaller)
            async::task<> follow_watch(WatchSource* raw, string given, async::channel<watch_event> out, async::stop_token stop, duration coalesce,
                                       WatchSnapshot base, size_t budget, bool listed, async::event notes) noexcept {
                if (!WatchSource::claim(raw)) {
                    // watch_with let go of the source: its async::go threw
                    // and queued this frame for the workers' next start,
                    // which is now; the caller has nothing of this watch
                    co_return;
                }
                std::unique_ptr<WatchSource> source(raw);
#if defined(__APPLE__)
                const bool system_coalesces = true;   // FSEvents' latency is the interval
#else
                const bool system_coalesces = false;
#endif
                // a path told, under the root: the given path's part after
                // it and its separator (a file watched: its name)
                const std::string only = source->target.empty() ? std::string() : source->target.substr(source->target.rfind('/') + 1);
                const size_t prefix = given.size() + ((given.empty() || given.as_string_view().back() != '/') ? 1 : 0);
                WatchToldList told;
#if defined(__APPLE__)
                // `notes`: the kqueue notes of a watch without a listing
                // (DESIGN 1051), one event over every directory's note,
                // armed by watch_with before it returned. It is kept while
                // no note has fired (a wake by FSEvents alone leaves every
                // registration as it is) and replaced only once set: a
                // registration's wait ends only when its channel closes,
                // so an event replaced unset would stay in the reactor
                // until its directory's next change (review D1 of 1051)
#else
                (void)notes;
#endif
                // the wait on the pipe (or inotify), kept across the wakes
                // it did not cause, for the same reason
                async::event piped;
                bool piped_armed = false;
                bool ended = false;
                while (!ended) {
                    const int fd = source->wait_fd();
                    if (!piped_armed) {
                        piped = async::readable(fd);
                        piped_armed = true;
                    }
                    bool stopped = false;
                    bool by_note = false;
                    bool by_pipe = false;
                    // the stop: the program's, or its close() of the channel (watch_with's link)
#if defined(__APPLE__)
                    if (source->notes) {
                        co_await async::select(piped.on_set([&] { by_pipe = true; }), notes.on_set([&] { by_note = true; }), stop.on_stop([&] { stopped = true; }));
                    } else {
                        co_await async::select(piped.on_set([&] { by_pipe = true; }), stop.on_stop([&] { stopped = true; }));
                    }
#else
                    co_await async::select(piped.on_set([&] { by_pipe = true; }), stop.on_stop([&] { stopped = true; }));
#endif
                    if (by_pipe) {
                        piped_armed = false;   // fired: a new wait at the next turn
                    }
                    // The end of the program (async/scheduler.h: runtime_exit)
                    // ends the watch as its stop does: from then on kqueue's
                    // reactor ends every new wait at once with nothing
                    // (Reactor::_watch, refused by RuntimeStart), so a task
                    // awake then would read, arm and wake again for ever, and
                    // the exit's join of the workers would never return (DESIGN
                    // 1626). epoll's registers a wait begun during the join as
                    // before (running() is live until the reactor stops, after
                    // the join): the task ends here at the next change, or
                    // stays asleep. A task asleep when the end begins stays
                    // asleep, as every task does
                    if (stopped || out.closed() || async::detail::runtime_exiting()) [[unlikely]] {
                        break;
                    }
                    if (!system_coalesces && coalesce > duration::zero()) {
                        co_await async::sleep(coalesce);
                    }
                    std::vector<WatchRecord> records;
                    bool lost = false;
                    try {
                        auto taken = source->take();
                        records = std::move(taken.first);
                        lost = taken.second;
                    } catch (...) {
                        lost = true;
                    }
#if defined(__APPLE__)
                    if (source->notes) {
                        if (by_note) {
                            watch_note_wakes.fetch_add(1, std::memory_order_relaxed);
                        }
                        // the directories again where they may have changed:
                        // a note (an entry of a directory made, removed or
                        // renamed), a directory among the records, a loss
                        bool refresh = by_note || lost;
                        for (size_t i = 0; i < records.size() && !refresh; ++i) {
                            refresh = records[i].dir;
                        }
                        // A note fired: every note armed again on a new
                        // event before the refresh looks (a change after it
                        // is a wake), the refresh, then the notes it opened:
                        // a change between is in what the refresh and the
                        // program's reading see. No note fired: the event
                        // and its registrations stay, and only the notes a
                        // refresh opens join it. A note the refresh drops
                        // ends its wait with nothing, which sets the event:
                        // one wake more, whose refresh looks again (never a
                        // gap)
                        if (by_note || notes.is_set()) {
                            notes.set();   // set already; said for the reader: nothing of it stays open
                            tracked_ptr<async::detail::ChannelState<void>> fresh = async::detail::make_linked_state<void>(1);
                            source->arm_notes(fresh, fresh.get(), false);
                            notes = WatchSource::notes_event(std::move(fresh));
                        }
                        const tracked_ptr<async::detail::ChannelState<void>> ch = async::detail::EventAccess::state(notes);
                        if (refresh) {
                            if (source->recursive) {
                                // a walk of the tree on the blocking pool; the
                                // task awaits it: the source is the job's alone
                                // meanwhile (as a rescan's)
                                co_await async::spawn_blocking([src = source.get()]() noexcept {
                                    src->refresh_notes();
                                    return true;
                                });
                            } else {
                                source->refresh_notes();   // one stat (parked)
                            }
                            source->arm_notes(ch, ch.get(), true);
                        }
                        if (by_note && records.empty() && !lost) {
                            // a wake by the kernel alone: no path, no
                            // overflow (watch_note_wake), the program's to
                            // read again; the daemon's records come later
                            if (!co_await out.send(watch_event())) {
                                break;
                            }
                            continue;
                        }
                    }
#endif
                    std::vector<WatchRecord> merged = merge_watch_records(records, [&](const WatchRecord& r) {
                        return watch_path_of(*source, r.path, given.as_string_view(), r.ops);
                    }, coalesce > duration::zero());
                    for (auto& m : merged) {
                        watch_event e;
                        e.path = string(m.path);
                        e.ops = watch_op(m.ops);
                        e.is_directory = m.dir;
                        if (!co_await out.send(std::move(e))) {
                            ended = true;
                            break;
                        }
                        if (base.valid && (!only.empty() || m.path.size() > prefix)) {
                            // the path's own string kept (no copy): under the root
                            if (only.empty()) {
                                m.path.erase(0, prefix);
                            } else {
                                m.path = only;
                            }
                            told.add(WatchTold{std::move(m.path), m.ops, m.dir});
                            if (told.due(base)) {
                                // the paths told folded into the snapshot (their
                                // bytes bounded by its own), on the blocking
                                // pool: linear in it
                                base = co_await async::spawn_blocking([b = std::move(base), t = std::move(told.paths), budget]() mutable noexcept {
                                    try {
                                        watch_fold(b, t, budget);
                                    } catch (...) {
                                        b = WatchSnapshot();
                                    }
                                    return std::move(b);
                                });
                                told.clear();
                            }
                        }
                    }
                    if (ended || !lost) {
                        continue;
                    }
                    if (!listed) {
                        // no snapshot: the program's to read again
                        watch_event e;
                        e.ops = watch_op::overflow;
                        ended = !co_await out.send(std::move(e));
                        continue;
                    }
                    WatchRescan r = co_await async::spawn_blocking([root = source->root, only, recursive = source->recursive, before = std::move(base),
                                                                    t = std::move(told.paths), src = source.get(), budget]() mutable noexcept {
                        WatchOnDir on_dir = nullptr;
#if !(defined(__APPLE__)) && (defined(__linux__))
                        if (recursive) {
                            on_dir = &watch_dir_first;   // the task awaits this job: the source is its alone meanwhile
                        }
#endif
                        try {
                            return watch_rescan(std::move(before), std::move(t), root, only, recursive, budget, on_dir, src);
                        } catch (...) {
                            return WatchRescan();
                        }
                    });
                    told.clear();
                    bool complete = r.complete;
                    std::vector<WatchRecord> piece;
                    while (!ended && !r.diff.done()) {
                        DiffStep step = co_await async::spawn_blocking([d = std::move(r.diff), p = std::move(piece)]() mutable noexcept {
                            DiffStep s;
                            p.clear();
                            try {
                                d.next(p, WatchChangesChunk);
                            } catch (...) {
                                s.failed = true;
                            }
                            s.diff = std::move(d);
                            s.piece = std::move(p);
                            return s;
                        });
                        r.diff = std::move(step.diff);
                        piece = std::move(step.piece);
                        for (auto& c : piece) {
                            watch_event e;
                            if (only.empty()) {
                                std::string p(given.as_string_view());
                                if (p.empty() || p.back() != '/') {
                                    p += '/';
                                }
                                p += c.path;
                                e.path = string(p);
                            } else {
                                e.path = given;
                            }
                            e.ops = watch_op(c.ops);
                            e.is_directory = c.dir;
                            if (!co_await out.send(std::move(e))) {
                                ended = true;
                                break;
                            }
                        }
                        if (step.failed) {
                            complete = false;   // not all of it sent: the program's to find
                            break;
                        }
                    }
                    piece = std::vector<WatchRecord>();
                    base = r.diff.take_now();
                    if (!ended) {
                        // the changes found above when complete (the path
                        // named), else the program's to find (no path)
                        watch_event e;
                        e.ops = watch_op::overflow;
                        if (complete) {
                            e.path = given;
                            e.is_directory = only.empty();
                        }
                        ended = !co_await out.send(std::move(e));
                    }
                }
                // the snapshot is a parameter, kept by the frame until the
                // collector frees it: released now, with the watch (RULES 3.13)
                base = WatchSnapshot();
                told = WatchToldList();
                source->stop();
                out.close();
            }
        }

        expected<async::channel<watch_event>, error> watch_with(const string& path, const watch_options& options, async::stop_token stop, size_t max_records,
                                                                size_t drop_every, size_t budget, bool listed) {
            if (io::detail::nul_inside(path.as_string_view())) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
                return io::detail::nul_refused("watch", path.as_string_view());
            }
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                sim::detail::escape("io::watch of the real file system in a simulation run");
            }
#endif
            struct ::stat st;
            if (::stat(path.c_str(), &st) != 0) {
                return detail::fail(last_error("watch", path));
            }
            char real[PATH_MAX];
            if (!::realpath(path.c_str(), real)) {
                return detail::fail(last_error("watch", path));
            }
            auto source = std::make_unique<WatchSource>();
            if (S_ISDIR(st.st_mode)) {
                source->root = real;
                source->recursive = options.recursive;
            } else {
                source->target = real;
                source->root = io::path::dir(string(real)).str();
            }
            source->latency = options.coalesce > duration::zero() ? double(options.coalesce.nanoseconds()) / 1e9 : 0.0;
            source->max_records = max_records;
            source->drop_every = drop_every;
            if (auto r = source->start(path); !r) {
                return detail::fail(r);
            }
#if defined(__APPLE__)
            async::event notes;
            if (!listed) {
                // the kqueue notes beside FSEvents (DESIGN 1051): the
                // directories' descriptors opened and armed now, after the
                // stream's start, so a change from the return on wakes the
                // task
                source->notes = true;
                source->refresh_notes();
                tracked_ptr<async::detail::ChannelState<void>> ch = async::detail::make_linked_state<void>(1);
                source->arm_notes(ch, ch.get(), false);
                notes = WatchSource::notes_event(std::move(ch));
            }
#else
            async::event notes;
#endif
            // what is there now, after the start (a change during the scan
            // is in it or comes as an event): what a rescan compares with
            WatchSnapshot base;
            if (listed) {
                const std::string only = source->target.empty() ? std::string() : source->target.substr(source->target.rfind('/') + 1);
                base = watch_scan(source->root, only, source->recursive, budget).snapshot;
            }
            async::channel<watch_event> out(64);
            // the watch's own stop, a child of the program's: requested by
            // the program's stop and by the program's close() of the
            // channel (linked before the channel leaves this call and
            // before the task starts, DESIGN 997), so that a closed channel
            // ends the source at once, not at the next change (RULES 3.13)
            async::stop_source ends(stop);
            async::detail::stop_on_close(out, ends);
            string given = io::path::clean(path);
            // The task's frame made with the source, then started. A throw
            // of go (std::system_error: the workers could not start) comes
            // after the frame was queued for their next start, so the
            // frame is never destroyed here and may still run: the source
            // goes to whichever of the two takes it first (claim, abandon).
            // On the throw it is stopped here, every descriptor of the
            // stream, the pipe and the notes released at once (RULES 3.13);
            // a task that took it first is stopped (DESIGN 1070)
            async::task<> task = follow_watch(source.get(), given, out, ends.token(), options.coalesce, std::move(base), budget, listed, std::move(notes));
            WatchSource* raw = source.release();
            try {
                async::go(std::move(task));
            } catch (...) {
                if (!WatchSource::abandon(raw)) {
                    try {
                        ends.request_stop();   // the stop recorded; its wake waits for the workers when it cannot start them
                    } catch (...) {
                    }
                }
                throw;
            }
            return out;
        }

        bool WatchSource::claim(WatchSource* s) noexcept {
            uint8_t hand = _HandFree;
            if (s->_hand.compare_exchange_strong(hand, _HandTask, std::memory_order_acq_rel)) {
                return true;
            }
            // abandoned: the last of the two to be done with it deletes it
            if (hand == _HandStopped || s->_hand.exchange(_HandTaskGone, std::memory_order_acq_rel) == _HandStopped) {
                delete s;
            }
            return false;
        }

        bool WatchSource::abandon(WatchSource* s) noexcept {
            uint8_t hand = _HandFree;
            if (!s->_hand.compare_exchange_strong(hand, _HandStopping, std::memory_order_acq_rel)) {
                return false;   // the task's
            }
            s->stop();
            if (s->_hand.exchange(_HandStopped, std::memory_order_acq_rel) == _HandTaskGone) {
                delete s;
            }
            return true;
        }

        expected<async::channel<watch_event>, error> watch_unlisted(const string& path, const watch_options& options, async::stop_token stop) {
            return watch_with(path, options, stop, WatchMaxRecords, 0, WatchSnapshotBudget, false);
        }
    }

    expected<async::channel<watch_event>, error> watch(const string& path, const watch_options& options, async::stop_token stop) {
        return detail::watch_with(path, options, stop, detail::WatchMaxRecords, 0, detail::WatchSnapshotBudget);
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        void WatchSource::push(std::string path, uint8_t ops, bool dir) {
            std::lock_guard g(_m);
            if (_records.size() >= max_records || (drop_every && ++_pushed % drop_every == 0)) {
                _overflow = true;
                return;
            }
            _records.push_back(WatchRecord{std::move(path), ops, dir});
        }

        void WatchSource::lost() noexcept {
            std::lock_guard g(_m);
            _overflow = true;
        }

        int WatchSource::wait_fd() const noexcept {
#if defined(__linux__)
            return _inotify;
#else
            return _pipe[0];
#endif
        }

#if (defined(__APPLE__))
        void WatchSource::_wake() noexcept {
            char b = 1;
            (void)!::write(_pipe[1], &b, 1);   // a full pipe has a wake in it already
        }

        void WatchSource::drain() {
            char buf[256];
            while (::read(_pipe[0], buf, sizeof buf) > 0) {
            }
        }
#endif

#if !(defined(__APPLE__)) && !(defined(__linux__))
        void WatchSource::drain() {
        }
#endif
    }
}

// The snapshot of what a watch watches, and its rescan (src/io/watch_snapshot.h)
namespace sgcl::inline v1::io {
    namespace detail {
        namespace {
            constexpr uint8_t DirType = uint8_t(file_type::directory);

            // A byte's place in the order of paths: '/' below every other
            inline unsigned path_rank(char c) noexcept {
                return c == '/' ? 0u : unsigned(static_cast<unsigned char>(c)) + 1u;
            }

            // Whether `path` lies under the directory `dir` ("dir/...")
            inline bool under(std::string_view path, std::string_view dir) noexcept {
                return !dir.empty() && path.size() > dir.size() && path[dir.size()] == '/' && path.compare(0, dir.size(), dir) == 0;
            }

            // An entry of a listing being walked: its name in the names of
            // the listings, its type and state
            struct Listed {
                uint32_t name = 0;
                uint16_t len = 0;
                uint8_t type = 0;
                int64_t mtime = 0;
                int64_t ctime = 0;
                uint64_t size = 0;
            };

            inline int64_t ns_of(const struct ::timespec& t) noexcept {
                return int64_t(t.tv_sec) * 1000000000 + int64_t(t.tv_nsec);
            }

            inline void stamp_of(const struct ::stat& st, Listed& e) noexcept {
                e.type = uint8_t(type_of(st.st_mode));
#if defined(__APPLE__)
                e.mtime = ns_of(st.st_mtimespec);
                e.ctime = ns_of(st.st_ctimespec);
#else
                e.mtime = ns_of(st.st_mtim);
                e.ctime = ns_of(st.st_ctim);
#endif
                e.size = e.type == DirType ? 0 : uint64_t(st.st_size);
            }

            // A listing's entries, their names in `names`, kept while the
            // walk is in the directory (pitfall 10: names, not paths)
            struct Listings {
                std::vector<Listed> entries;
                std::string names;
                std::unique_ptr<char[]> buffer;   // getattrlistbulk's, made at the first listing

                std::string_view name(const Listed& e) const noexcept {
                    return std::string_view(names).substr(e.name, e.len);
                }

                bool push(std::string_view name, Listed e) {
                    if (name.size() > 0xFFFF) {
                        return false;
                    }
                    e.name = uint32_t(names.size());
                    e.len = uint16_t(name.size());
                    names.append(name);
                    entries.push_back(e);
                    return true;
                }

                // The bytes the listings being walked hold
                size_t bytes() const noexcept {
                    return entries.size() * sizeof(Listed) + names.size();
                }

                enum class Outcome : uint8_t { Listed, Refused, Gone, Over };

                // The listing of `dir` appended, sorted by name; Refused (and
                // nothing appended) when it cannot be read, Gone when it is not
                // there (removed since its parent was listed), Over (and the rest
                // not read) when the listings pass `limit` bytes while it is
                // read: checked where they grow (a batch of getattrlistbulk,
                // the entries' vector or the names full on Linux), never an entry
                Outcome list(const char* dir, size_t limit);
            };

#if defined(__APPLE__)
            constexpr size_t BulkBytes = 32 * 1024;

            // getattrlistbulk(2): the names, types, times and sizes of a
            // directory's entries, many a call (half the time of readdir and
            // a fstatat each, 50 000 files: 45 ms against 95 ms)
            auto Listings::list(const char* dir, size_t limit) -> Outcome {
                const size_t begin = entries.size();
                const size_t names_begin = names.size();
                int fd;
                do {
                    fd = ::open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                } while (fd < 0 && errno == EINTR);
                if (fd < 0) {
                    return errno == ENOENT ? Outcome::Gone : Outcome::Refused;
                }
                if (!buffer) {
                    buffer.reset(new char[BulkBytes]);
                }
                struct ::attrlist al = {};
                al.bitmapcount = ATTR_BIT_MAP_COUNT;
                al.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME | ATTR_CMN_OBJTYPE | ATTR_CMN_MODTIME | ATTR_CMN_CHGTIME;
                al.fileattr = ATTR_FILE_DATALENGTH;
                bool ok = true;
                bool over = false;
                for (;;) {
                    const int k = ::getattrlistbulk(fd, &al, buffer.get(), BulkBytes, 0);
                    if (k < 0 && errno == EINTR) {
                        continue;
                    }
                    if (k <= 0) {
                        ok = k == 0;
                        break;
                    }
                    const char* at = buffer.get();
                    const char* const end = at + BulkBytes;
                    for (int i = 0; i < k && ok; ++i) {
                        uint32_t length;
                        if (end - at < 4) {
                            ok = false;
                            break;
                        }
                        std::memcpy(&length, at, 4);
                        if (length < 4 + sizeof(::attribute_set_t) || size_t(end - at) < length) {
                            ok = false;
                            break;
                        }
                        const char* q = at + 4;
                        const char* const entry_end = at + length;
                        ::attribute_set_t got;
                        std::memcpy(&got, q, sizeof got);
                        q += sizeof got;
                        std::string_view name;
                        Listed e;
                        // an attribute of a fixed width, taken unaligned
                        auto take = [&](auto& to) {
                            if (size_t(entry_end - q) < sizeof to) {
                                return false;
                            }
                            std::memcpy(&to, q, sizeof to);
                            q += sizeof to;
                            return true;
                        };
                        if (got.commonattr & ATTR_CMN_NAME) {
                            const char* ref_at = q;
                            ::attrreference_t ref;
                            if (!take(ref)) {
                                ok = false;
                                break;
                            }
                            const char* n = ref_at + ref.attr_dataoffset;
                            if (n < ref_at || n > entry_end || ref.attr_length > size_t(entry_end - n)) {
                                ok = false;
                                break;
                            }
                            name = std::string_view(n, ::strnlen(n, ref.attr_length));
                        }
                        if (got.commonattr & ATTR_CMN_OBJTYPE) {
                            ::fsobj_type_t t;
                            ok = take(t);
                            switch (t) {
                                case VREG: e.type = uint8_t(file_type::regular); break;
                                case VDIR: e.type = DirType; break;
                                case VLNK: e.type = uint8_t(file_type::symlink); break;
                                case VBLK: e.type = uint8_t(file_type::block); break;
                                case VCHR: e.type = uint8_t(file_type::character); break;
                                case VFIFO: e.type = uint8_t(file_type::fifo); break;
                                case VSOCK: e.type = uint8_t(file_type::socket); break;
                                default: e.type = uint8_t(file_type::unknown); break;
                            }
                        }
                        struct ::timespec ts;
                        if (ok && (got.commonattr & ATTR_CMN_MODTIME)) {
                            ok = take(ts);
                            e.mtime = ns_of(ts);
                        }
                        if (ok && (got.commonattr & ATTR_CMN_CHGTIME)) {
                            ok = take(ts);
                            e.ctime = ns_of(ts);
                        }
                        if (ok && (got.fileattr & ATTR_FILE_DATALENGTH)) {
                            ::off_t sz;
                            ok = take(sz);
                            e.size = e.type == DirType ? 0 : uint64_t(sz);
                        }
                        if (ok && !name.empty() && !push(name, e)) {
                            ok = false;
                        }
                        at = entry_end;
                    }
                    if (!ok) {
                        break;
                    }
                    if (bytes() > limit) {
                        over = true;   // a batch read: the rest of the directory not
                        break;
                    }
                }
                ::close(fd);
                if (!ok || over) {
                    entries.resize(begin);
                    names.resize(names_begin);
                    return over ? Outcome::Over : Outcome::Refused;
                }
                std::sort(entries.begin() + std::ptrdiff_t(begin), entries.end(), [this](const Listed& a, const Listed& b) { return name(a) < name(b); });
                return Outcome::Listed;
            }
#else
            // readdir and a fstatat an entry (no bulk call on Linux)
            auto Listings::list(const char* dir, size_t limit) -> Outcome {
                const size_t begin = entries.size();
                const size_t names_begin = names.size();
                int fd;
                do {
                    fd = ::open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                } while (fd < 0 && errno == EINTR);
                if (fd < 0) {
                    return errno == ENOENT ? Outcome::Gone : Outcome::Refused;
                }
                DIR* d = ::fdopendir(fd);
                if (!d) {
                    ::close(fd);
                    return Outcome::Refused;
                }
                bool ok = true;
                bool over = false;
                for (;;) {
                    errno = 0;
                    const struct ::dirent* de = ::readdir(d);
                    if (!de) {
                        ok = errno == 0;
                        break;
                    }
                    const char* n = de->d_name;
                    if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) {
                        continue;
                    }
                    struct ::stat st;
                    if (::fstatat(::dirfd(d), n, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                        if (errno == ENOENT) {
                            continue;   // gone since the listing: not there
                        }
                        // refused (a directory readable but not searchable,
                        // mode r--): its entries cannot be told, as on macOS,
                        // where getattrlistbulk refuses such a directory
                        ok = false;
                        break;
                    }
                    const size_t len = std::strlen(n);
                    if ((entries.size() == entries.capacity() || names.size() + len > names.capacity()) && bytes() + sizeof(Listed) + len > limit) {
                        over = true;   // where the listing grows: the rest not read
                        break;
                    }
                    Listed e;
                    stamp_of(st, e);
                    if (!push(std::string_view(n), e)) {
                        ok = false;
                        break;
                    }
                }
                ::closedir(d);
                if (!ok || over) {
                    entries.resize(begin);
                    names.resize(names_begin);
                    return over ? Outcome::Over : Outcome::Refused;
                }
                std::sort(entries.begin() + std::ptrdiff_t(begin), entries.end(), [this](const Listed& a, const Listed& b) { return name(a) < name(b); });
                return Outcome::Listed;
            }
#endif
        }

        int watch_compare(std::string_view a, std::string_view b) noexcept {
            const size_t n = std::min(a.size(), b.size());
            size_t i = 0;
            while (i < n && a[i] == b[i]) {
                ++i;
            }
            if (i == n) {
                return a.size() < b.size() ? -1 : a.size() > b.size() ? 1 : 0;
            }
            return path_rank(a[i]) < path_rank(b[i]) ? -1 : 1;
        }

        bool WatchBuilder::add(std::string_view path, uint8_t type, uint8_t flags, int64_t mtime, int64_t ctime, uint64_t size) {
            if (_over) {
                return false;
            }
            if (path.size() > 0xFFFF) {
                _over = true;
                return false;
            }
            size_t shared = 0;
            const size_t most = std::min(_prev.size(), path.size());
            while (shared < most && _prev[shared] == path[shared]) {
                ++shared;
            }
            // in order: the path after the one before (watch_compare's
            // order, read off where the two part)
            if (!_s.nodes.empty() && (shared == path.size() || (shared < _prev.size() && path_rank(_prev[shared]) > path_rank(path[shared])))) {
                _over = true;
                return false;
            }
            const size_t rest = path.size() - shared;
            if (_s.nodes.size() == _s.nodes.capacity() || _s.text.size() + rest > _s.text.capacity()) {
                // a buffer grows: the budget checked here, the buffer grown
                // no further than it allows
                if ((_s.nodes.size() + 1) * sizeof(WatchNode) + _s.text.size() + rest > _budget || !_grow(_s.nodes.size() + 1, _s.text.size() + rest)) {
                    _over = true;
                    return false;
                }
            }
            WatchNode n;
            n.off = uint32_t(_s.text.size());
            n.shared = uint16_t(shared);
            n.len = uint16_t(rest);
            n.type = type;
            n.flags = flags;
            n.mtime = mtime;
            n.ctime = ctime;
            n.size = size;
            _s.text.append(path.substr(shared));
            _s.nodes.push_back(n);
            _prev.resize(shared);
            _prev.append(path.substr(shared));
            return true;
        }

        // The buffers' room for `nodes` entries and `text` bytes of paths:
        // exact the first time, doubling after, never past what the budget
        // can hold (its nodes alone, its paths alone; an offset of 32 bits)
        bool WatchBuilder::_grow(size_t nodes, size_t text) {
            const size_t most_nodes = _budget / sizeof(WatchNode);
            const size_t most_text = std::min<size_t>(_budget, 0xFFFFFFF0u);
            if (nodes > most_nodes || text > most_text) {
                return false;
            }
            auto grow = [](auto& v, size_t need, size_t most) {
                if (need > v.capacity()) {
                    v.reserve(v.capacity() ? std::min(std::max(need, 2 * v.capacity()), most) : need);
                }
            };
            grow(_s.nodes, nodes, most_nodes);
            grow(_s.text, text, most_text);
            return true;
        }

        bool WatchBuilder::reserve(size_t entries, size_t bytes) {
            if (_over) {
                return false;
            }
            // an entry is 40 bytes at least: past the budget for sure (its
            // paths, front coded, are known only as they come)
            const size_t nodes = _s.nodes.size() + entries;
            if (nodes > _budget / sizeof(WatchNode) || !_grow(nodes, std::min(_s.text.size() + bytes, std::min<size_t>(_budget, 0xFFFFFFF0u)))) {
                _over = true;
                return false;
            }
            return true;
        }

        WatchSnapshot WatchBuilder::finish() {
            WatchSnapshot s;
            if (_over || held() > _budget) {   // exact, once
                _over = true;
                return s;
            }
            s = std::move(_s);
            s.nodes.shrink_to_fit();   // kept for the watch's life: exact
            s.text.shrink_to_fit();
            s.valid = true;
            _s = WatchSnapshot();
            _prev.clear();
            return s;
        }

        WatchScanResult watch_scan(const std::string& root, const std::string& only, bool recursive, size_t budget, WatchOnDir on_dir, void* context) {
            WatchScanResult r;
            WatchBuilder b(budget);
            if (!only.empty()) {
                // a file watched: its one entry, or none
                const std::string path = root + "/" + only;
                struct ::stat st;
                if (::lstat(path.c_str(), &st) == 0) {
                    Listed e;
                    stamp_of(st, e);
                    b.add(only, e.type, e.type == DirType ? WatchNode::Unlisted : 0, e.mtime, e.ctime, e.size);
                } else if (errno != ENOENT && errno != ENOTDIR) {
                    return r;   // not known whether it is there
                }
                r.snapshot = b.finish();
                return r;
            }
            if (on_dir && !on_dir(context, root)) {
                r.incomplete = true;
            }
            Listings l;
            // the listings and the snapshot made so far within the budget
            auto room = [&] {
                return budget > b.held() ? budget - b.held() : 0;
            };
            if (l.list(root.c_str(), room()) != Listings::Outcome::Listed || !b.reserve(l.entries.size(), l.names.size())) {
                return r;
            }
            // a level a directory being walked: its listing's next entry and
            // end, where its names begin, the end of its path in `rel`
            struct Level {
                size_t next;
                size_t end;
                size_t names_begin;
                size_t path_end;
            };
            std::string rel;    // the entry's path under the root
            std::string full = root + "/";
            const size_t full_base = full.size();
            Levels<Level> levels;
            levels.push(Level{0, l.entries.size(), 0, 0});
            while (!levels.empty()) {
                Level& level = levels.top();
                if (level.next == level.end) {
                    // the listing of the directory left cut off: it was
                    // the last in the vector, its parent's ends where it began
                    const size_t names_begin = level.names_begin;
                    levels.pop();
                    if (!levels.empty()) {
                        l.entries.resize(levels.top().end);
                        l.names.resize(names_begin);
                    }
                    continue;
                }
                const Listed e = l.entries[level.next++];
                const size_t path_end = level.path_end;
                rel.resize(path_end);
                if (path_end) {
                    rel += '/';
                }
                rel.append(l.name(e));
                uint8_t flags = 0;
                const size_t begin = l.entries.size();
                const size_t names_begin = l.names.size();
                bool entered = false;
                if (e.type == DirType) {
                    flags = WatchNode::Unlisted;
                    if (recursive) {
                        full.resize(full_base);
                        full += rel;
                        const bool watched = !on_dir || on_dir(context, full);
                        const Listings::Outcome listed = l.list(full.c_str(), room());
                        if (listed == Listings::Outcome::Over) {
                            return r;   // past the budget: no snapshot
                        }
                        if (listed == Listings::Outcome::Gone) {
                            // removed since its parent was listed (a change
                            // while the scan walks): not there, nor anything
                            // under it, as a file gone before its stat
                            continue;
                        }
                        if (!watched) {
                            r.incomplete = true;
                        }
                        if (listed == Listings::Outcome::Listed) {
                            flags = 0;
                            entered = l.entries.size() > begin;
                            // the bytes of a path: its directory's, a '/', the name (front coding keeps fewer)
                            if (!b.reserve(l.entries.size() - begin, l.names.size() - names_begin)) {
                                return r;
                            }
                        } else {
                            // refused (its permissions, a path past PATH_MAX:
                            // DESIGN 550): what lies under it cannot be told
                            r.incomplete = true;
                        }
                    }
                }
                if (!b.add(rel, e.type, flags, e.mtime, e.ctime, e.size)) {
                    return r;
                }
                if (entered) {
                    levels.push(Level{begin, l.entries.size(), names_begin, rel.size()});
                }
            }
            r.snapshot = b.finish();
            return r;
        }

        int watch_belief(uint8_t ops) noexcept {
            const bool created = ops & uint8_t(watch_op::created);
            const bool removed = ops & uint8_t(watch_op::removed);
            if ((created && removed) || (ops & uint8_t(watch_op::renamed))) {
                return -1;
            }
            return removed ? 0 : 1;
        }

        bool watch_fold(WatchSnapshot& base, std::vector<WatchTold>& told, size_t budget) {
            std::stable_sort(told.begin(), told.end(), [](const WatchTold& a, const WatchTold& b) { return watch_compare(a.path, b.path) < 0; });
            // a path told more than once: its last event, and whether the
            // program was told it made since it was last told gone (a
            // removal, a rename, created and removed in one): a path it
            // believes there only by a later change (modified, attribute)
            // after its creation was lost (the system's two events of one
            // file, the created one dropped: the integration run of
            // 2026-10-31) is not known made, and the rescan says created
            const uint8_t gone_ops = uint8_t(watch_op::removed | watch_op::renamed);
            size_t kept = 0;
            bool made = false;    // created told since the path was last told gone, in this run of it
            bool lost = false;    // told gone in this run of it, with no creation after
            for (size_t i = 0; i < told.size(); ++i) {
                const uint8_t ops = told[i].ops;
                if (ops & gone_ops) {
                    made = false;
                    lost = true;
                } else if (ops & uint8_t(watch_op::created)) {
                    made = true;
                    lost = false;
                }
                if (i + 1 < told.size() && told[i + 1].path == told[i].path) {
                    continue;
                }
                if (watch_belief(ops) == 1) {
                    if (made) {
                        told[i].ops |= uint8_t(watch_op::created);   // there, made as told: Dirty
                    } else if (lost) {
                        told[i].ops |= uint8_t(watch_op::renamed);   // told gone, then a change: Unknown
                    }
                }
                made = false;
                lost = false;
                if (kept != i) {
                    told[kept] = std::move(told[i]);
                }
                ++kept;
            }
            told.resize(kept);
            WatchBuilder b(budget);
            WatchCursor c(base);
            std::string gone;   // a directory told gone: the entries under it dropped
            size_t t = 0;
            while (!c.done() || t < told.size()) {
                const int order = c.done() ? 1 : t == told.size() ? -1 : watch_compare(c.path(), told[t].path);
                if (order < 0) {
                    if (!under(c.path(), gone)) {
                        const WatchNode& n = c.node();
                        if (!b.add(c.path(), n.type, n.flags, n.mtime, n.ctime, n.size)) {
                            break;
                        }
                    }
                    c.next();
                    continue;
                }
                const WatchTold& w = told[t++];
                const WatchNode* had = order == 0 ? &c.node() : nullptr;
                const int belief = watch_belief(w.ops);
                if (belief == 0) {
                    if (!under(w.path, gone)) {
                        gone = w.path;   // one under the directory gone already: that one stays the wider
                    }
                } else {
                    uint8_t type = w.dir ? DirType : had && had->type != DirType ? had->type : uint8_t(file_type::regular);
                    // told there: Dirty where the program knows it made (its
                    // creation told, or in the snapshot as known, not left
                    // Unknown by an earlier fold, and not under a directory
                    // told gone), else Unknown (only a fold makes a node
                    // Unknown, a scan never: the state lasts across folds)
                    const bool known = (w.ops & uint8_t(watch_op::created)) || (had && !(had->flags & WatchNode::Unknown) && !under(w.path, gone));
                    uint8_t flags = belief == 1 && known ? WatchNode::Dirty : WatchNode::Unknown;
                    if (type == DirType && (!had || had->type != DirType || (had->flags & WatchNode::Unlisted))) {
                        flags |= WatchNode::Unlisted;   // its entries not known from a scan
                    }
                    if (!b.add(w.path, type, flags, had ? had->mtime : 0, had ? had->ctime : 0, had ? had->size : 0)) {
                        break;
                    }
                }
                if (order == 0) {
                    c.next();
                }
            }
            base = b.finish();
            return base.valid;
        }

        namespace {
            // The path of entry `i` of `s` into `path` (the one before's
            // there): its shared part kept, the rest appended
            void path_at(const WatchSnapshot& s, size_t i, std::string& path) {
                if (i < s.nodes.size()) {
                    const WatchNode& n = s.nodes[i];
                    path.resize(n.shared);
                    path.append(s.text, n.off, n.len);
                }
            }

            // The comparison from `at` on, its records appended to `out`
            // until their bytes reach `bytes`: a merge of two lists in path
            // order, one step an entry of either
            void diff_step(const WatchSnapshot& before, const WatchSnapshot& now, WatchDiff::Place& at, std::vector<WatchRecord>& out, size_t bytes) {
                if (!at.loaded) {
                    path_at(before, at.b, at.b_path);
                    path_at(now, at.n, at.n_path);
                    at.loaded = true;
                }
                size_t used = 0;
                auto record = [&](std::string_view path, uint8_t ops, bool dir) {
                    out.push_back(WatchRecord{std::string(path), ops, dir});
                    used += sizeof(WatchRecord) + out.back().path.capacity();
                };
                const size_t nb = before.nodes.size();
                const size_t nn = now.nodes.size();
                while ((at.b < nb || at.n < nn) && used < bytes) {
                    const int order = at.b >= nb ? 1 : at.n >= nn ? -1 : watch_compare(at.b_path, at.n_path);
                    if (order < 0) {
                        if (!under(at.b_path, at.unread)) {
                            record(at.b_path, uint8_t(watch_op::removed), before.nodes[at.b].type == DirType);
                        }
                        path_at(before, ++at.b, at.b_path);
                        continue;
                    }
                    const WatchNode& now_node = now.nodes[at.n];
                    const bool dir = now_node.type == DirType;
                    if (order > 0) {
                        record(at.n_path, uint8_t(watch_op::created), dir);
                    } else {
                        const WatchNode& was = before.nodes[at.b];
                        uint8_t ops = 0;
                        if (was.type != now_node.type) {
                            ops = uint8_t(watch_op::removed | watch_op::created);
                        } else if (was.flags & WatchNode::Unknown) {
                            ops = dir ? uint8_t(watch_op::created) : uint8_t(watch_op::created | watch_op::modified);
                        } else if (was.flags & WatchNode::Dirty) {
                            ops = dir ? 0 : uint8_t(watch_op::modified);
                        } else if (!dir && (was.mtime != now_node.mtime || was.size != now_node.size)) {
                            ops = uint8_t(watch_op::modified);
                        } else if (was.mtime == now_node.mtime && was.ctime != now_node.ctime) {
                            ops = uint8_t(watch_op::attribute);
                        }
                        if (ops) {
                            record(at.n_path, ops, dir);
                        }
                        path_at(before, ++at.b, at.b_path);
                    }
                    if (dir && (now_node.flags & WatchNode::Unlisted)) {
                        at.unread.assign(at.n_path);
                    }
                    path_at(now, ++at.n, at.n_path);
                }
            }
        }

        std::vector<WatchRecord> watch_changes(const WatchSnapshot& before, const WatchSnapshot& now) {
            std::vector<WatchRecord> out;
            WatchDiff::Place at;
            diff_step(before, now, at, out, SIZE_MAX);
            return out;
        }

        void WatchDiff::next(std::vector<WatchRecord>& out, size_t bytes) {
            if (!done()) {
                diff_step(_before, _now, _at, out, bytes);
            }
        }

        WatchRescan watch_rescan(WatchSnapshot before, std::vector<WatchTold> told, const std::string& root, const std::string& only, bool recursive, size_t budget,
                                 WatchOnDir on_dir, void* context) {
            if (before.valid && !told.empty()) {
                watch_fold(before, told, budget);
            }
            std::vector<WatchTold>().swap(told);   // folded: freed before the scan
            WatchScanResult s = watch_scan(root, only, recursive, budget, on_dir, context);
            WatchRescan r;
            r.complete = s.snapshot.valid && before.valid && !s.incomplete;
            r.diff = WatchDiff(std::move(before), std::move(s.snapshot));
            return r;
        }
    }
}
