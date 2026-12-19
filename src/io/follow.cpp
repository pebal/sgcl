//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/follow.h (DESIGN 625): a file followed as it grows,
// through rotations. Each wake (an event of the file's directory, the poll,
// the close) does one pread at the offset and, at the end of the file, one
// stat of the path: another inode is a new file (the old one read to its end
// first), a size below the offset a truncation.
#include <sgcl/async/channel.h>
#include <sgcl/async/detail/scheduler_core.h>
#include <sgcl/async/event.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/follow.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/reader.h>
#include <src/io/detail/c_text.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/watch.h>
#include <src/io/detail/task_count.h>
#include <src/io/simulated_disk_state.h>
#include <src/io/watch_snapshot.h>   // watch_unlisted, follow_tasks
#if defined(__APPLE__)
#include <sgcl/async/reactor.h>
#include <src/io/detail/apple_vnode.h>
#endif

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io::detail {
    std::atomic<bool> follow_without_events{false};
    constinit TaskCount follow_tasks;   // a line of its own (src/io/detail/task_count.h)

    struct FollowState {
        expected<size_t, error> read(span<byte> buffer);
        async::task<expected<size_t, error>> async_read(slice<byte> buffer) noexcept;

        string path;                        // as given
        string name;                        // its last element, what the directory's events are filtered by
        follow_options o;
        async::stop_source stop;            // close(), and the program's stop (its child)
        async::channel<watch_event> events; // the directory's watch, or a channel nothing is sent on
        std::mutex lock;                    // what follows, and a read's pread with its offset
        io::file file;                      // the file followed now; empty while there is none
        uint64_t dev = 0;                   // the file's identity (io::file_info's device and inode: the simulated disk's too)
        uint64_t ino = 0;
        uint64_t offset = 0;
        uint64_t rotations = 0;
        bool had_file = false;              // a file was followed: the next one is a rotation
        bool ended_at_exit = false;         // a look came to a wait at the end of the program: ended as at the stop (wait_or_end)
#if defined(__APPLE__)
        async::event noted;                // the file's own kqueue note, armed with the lock before the pread a wait follows (DESIGN 1051)
        int noted_fd = -1;                  // the descriptor `noted` is registered on; -1: none (an event nothing sets)
#endif

        FollowState(const string& p, const follow_options& opts, const async::stop_token& parent)
        : path(p)
        , name(io::path::base(p))
        , o(opts)
        , stop(parent)
        , events(1) {
        }

        FollowState(const FollowState&) = delete;
        FollowState& operator=(const FollowState&) = delete;

        // A follower dropped without close(): its watch's task waits on
        // this stop (the token given to watch_unlisted) and holds nothing
        // of the state, so the collector finds the state unreachable while
        // the watch would run for the life of the process (RULES 3.13). The
        // sweep runs this: the stop source is used in place, never copied
        // (README of core, rule 5), its state's stop starts with the dying
        // test (a state dying in this sweep answers as stopped and touches
        // nothing); the watch's task holds the token, so the stop's state
        // is alive here whenever a watch is, and the stop wakes that task,
        // which stops its source and closes its channel. The file (an
        // io::file member) closes in its own destructor, as before
        ~FollowState() {
            try {
                stop.request_stop();
            } catch (...) {   // the workers could not be started: the task runs at their next start
            }
        }

        enum class step { data, wait, end, failed };

        // The follower ended at once: the stop first (a wait in progress
        // wakes, every look after it ends; the watch's task ends with it),
        // then the file closed under the lock (RULES 3.13). close(), and a
        // start that fails once the file is open (DESIGN 1070 F5)
        void end() noexcept {
            try {
                stop.request_stop();
            } catch (...) {   // the workers could not be started: the watch's task ends at their next start
            }
            std::lock_guard g(lock);
            release_file();
        }

        // The file let go of, the lock held: close() and the stop's end
        void release_file() noexcept {
            if (file) {
                close_file();
            }
        }

        // The file closed, the lock held: on macOS its note's waits ended
        // first (a wait in progress wakes and looks), before its number can
        // be another descriptor's; the note is armed under the same lock
        // (arm_note), so a close never runs beside a registration (DESIGN
        // 930)
        void close_file() noexcept {
#if defined(__APPLE__)
            try {
                if (const int fd = file.fd(); fd >= 0) {
                    async::cancel_waits(fd);
                }
            } catch (...) {   // no descriptor (a simulated disk's file): no note was armed on it
            }
#endif
            (void)file.close();
            file = io::file();
        }

        // The wait's own wake by the file (macOS: a kqueue note on the
        // descriptor the follower holds, so a write, a growth, a removal
        // or a rename wakes the reader at once, whether or not FSEvents'
        // daemon has spoken; DESIGN 1051), armed with the lock held before
        // the pread whose 0 ends in a wait (look): kqueue tells only of
        // what comes after the registration, so a write between that pread
        // and a later arming would wake nothing (review D3 of 1051); a
        // wait without a file has an event nothing sets (the directory's
        // watch tells of a new one)
        void arm_note() {
#if defined(__APPLE__)
            int fd = -1;
            if (file) {
                try {
                    fd = file.fd();
                } catch (...) {   // a file without a descriptor (a simulated disk's): its poll alone
                }
            }
            // The note in place is kept while it has not fired and is on
            // the same descriptor: a registration's wait ends only when its
            // channel closes, so a note replaced unset would stay in the
            // reactor until the file's next change, one a look (review D1
            // of 1051). A close of the file (close_file) ends it first, so
            // a descriptor number used again never finds an old note unset
            if (!noted.is_set() && fd == noted_fd) {
                return;
            }
            noted.set();   // ends the wait it replaces (set already when it fired)
            noted_fd = fd;
            if (fd < 0) {
                noted = async::event();   // nothing sets it: the directory's watch tells of a file
                return;
            }
            tracked_ptr<async::detail::ChannelState<void>> ch = async::detail::make_linked_state<void>(1);
            async::detail::reactor_instance().watch_vnode(fd, apple::FileNotes, ch, ch.get());
            noted = async::detail::EventAccess::make(std::move(ch));
#endif
        }

        // Whether the file open now lacks a note that has not fired yet:
        // none armed on its descriptor, or the one armed fired already
        bool note_missing() const noexcept {
#if defined(__APPLE__)
            try {
                return noted.is_set() || file.fd() != noted_fd;
            } catch (...) {   // no descriptor (a simulated disk's file): its poll alone
                return false;
            }
#else
            return false;
#endif
        }

        // The file at the path opened: its identity taken; ENOENT left to
        // the caller (a file waited for)
        int open_path() noexcept {
            auto f = io::open(path);
            if (!f) {
                const int e = f.error().code().value();
                return e ? e : EIO;
            }
            auto st = f->stat();
            if (!st) {
                const int e = st.error().code().value();
                (void)f->close();
                return e ? e : EIO;
            }
            if (st->is_directory()) {
                (void)f->close();
                return EISDIR;
            }
            file = *f;
            dev = st->device;
            ino = st->inode;
            if (had_file) {
                ++rotations;
            }
            had_file = true;
            return 0;
        }

        // One look, the lock held: the bytes at the offset, or a rotation
        // followed and a look again, or nothing to read yet. A look that
        // ends in a wait with a file open has read the end of the file
        // after its note was armed (arm, then read, as the directories'
        // notes are): at the end of a file without a note not fired, the
        // note is armed and the file read once more, so a write after
        // the pread finds the note in place: at most one registration and
        // one pread more a wait, none a look that finds data
        step look(span<byte> buffer, size_t& got, error& failure) {
            bool armed = false;   // the note armed in this look: its end read once more, never twice
            for (int turns = 0;;) {   // turns: the rotations and truncations followed in this look
                if (stop.stop_requested() || ended_at_exit) {
                    release_file();   // the program's stop too: nothing held past the end (RULES 3.13)
                    return step::end;
                }
                if (!file) {
                    const int e = open_path();
                    if (e == ENOENT || e == ENOTDIR) {
                        arm_note();   // no file: an event nothing sets, the old note's wait ended
                        return wait_or_end();   // waited for (tail -F)
                    }
                    if (e) {
                        failure = error(error_code(e, std::generic_category()), "follow", path);
                        return step::failed;
                    }
                    offset = 0;   // a file come at the path: from its start
                }
                auto r = file.read_at(buffer, offset);
                if (!r) {
                    failure = error(r.error().code(), "follow", path);
                    return step::failed;
                }
                if (*r > 0) {
                    offset += *r;
                    got = *r;
                    return step::data;
                }
                if (buffer.empty()) {
                    got = 0;
                    return step::data;
                }
                if (!armed && note_missing()) {
                    arm_note();   // then the end read again: nothing written after this pread goes unnoticed
                    armed = true;
                    continue;
                }
                // at the end of the file: the path looked at
                auto st = io::stat(path);
                if (!st) {
                    return wait_or_end();   // removed, maybe made again later
                }
                if (st->device != dev || st->inode != ino) {
                    // a new file at the path: the old one read to its end
                    // (this read's 0), then the new one from its start
                    close_file();
                    armed = false;   // the new file's note before its last pread
                    if (turns > 4) {
                        arm_note();   // no file: an event nothing sets
                        return wait_or_end();   // a writer rotating faster than this looks: the next wake
                    }
                    ++turns;
                    continue;
                }
                if (st->size < offset) {
                    offset = 0;   // truncated below what was read (copytruncate)
                    ++rotations;
                    ++turns;
                    continue;
                }
                return wait_or_end();
            }
        }

        // A look that comes to a wait, the lock held: a wait, or, once the
        // end of the program has begun (async/scheduler.h: runtime_exit),
        // the end of the follower as at its stop, the file let go of. On
        // macOS kqueue's reactor then ends every new wait at once with
        // nothing (the file's note armed again sets its event in the call),
        // and on every system a thread's poll begun once the timers have
        // stopped (after the workers' join) ends at once, so a read that
        // waited would look, arm and wake again for ever, a task's holding
        // the exit's join of the workers (DESIGN 1626). epoll's reactor
        // registers a wait begun during the join as before: on Linux a
        // task's read ends here as well rather than wait for a change. What
        // the file held up to this look was read; every later look ends
        // too (`ended_at_exit`)
        step wait_or_end() noexcept {
            if (async::detail::runtime_exiting()) [[unlikely]] {
                ended_at_exit = true;
                release_file();
                return step::end;
            }
            return step::wait;
        }

        // An event of the directory that concerns the file: its name, or
        // lost events (a rescan)
        bool concerns(const watch_event& e) const noexcept {
            if ((e.ops & watch_op::overflow) || detail::watch_note_wake(e)) {
                return true;   // lost events, or a wake by the directory's note (a file made, removed or renamed in it)
            }
            return io::path::base(e.path) == name;
        }

        // The wait for the next look, on this thread: an event of the
        // file, the poll, the stop
        void wait_blocking() {
            for (;;) {
                bool look_again = false;
                bool ended = false;
                auto tick = [&] { look_again = true; };
                auto ev = [&](optional<watch_event> e) {
                    if (!e) {
                        ended = true;   // the watch's end: the poll alone from now
                    } else {
                        look_again = concerns(*e);
                    }
                };
#if defined(__APPLE__)
                if (o.poll > duration::zero()) {
                    (void)async::select(events.on_receive(ev), noted.on_set(tick), stop.token().on_stop(tick), async::timeout(o.poll, tick)).wait();
                } else {
                    (void)async::select(events.on_receive(ev), noted.on_set(tick), stop.token().on_stop(tick)).wait();
                }
#else
                if (o.poll > duration::zero()) {
                    (void)async::select(events.on_receive(ev), stop.token().on_stop(tick), async::timeout(o.poll, tick)).wait();
                } else {
                    (void)async::select(events.on_receive(ev), stop.token().on_stop(tick)).wait();
                }
#endif
                if (ended) {
                    events = async::channel<watch_event>(1);
                    if (o.poll <= duration::zero()) {
                        // nothing will wake this but the stop
                        (void)async::select(stop.token().on_stop(tick)).wait();
                        return;
                    }
                    continue;
                }
                if (look_again) {
                    return;
                }
            }
        }

        async::task<> wait_async() {
            for (;;) {
                bool look_again = false;
                bool ended = false;
                auto tick = [&] { look_again = true; };
                auto ev = [&](optional<watch_event> e) {
                    if (!e) {
                        ended = true;
                    } else {
                        look_again = concerns(*e);
                    }
                };
#if defined(__APPLE__)
                if (o.poll > duration::zero()) {
                    (void)co_await async::select(events.on_receive(ev), noted.on_set(tick), stop.token().on_stop(tick), async::timeout(o.poll, tick));
                } else {
                    (void)co_await async::select(events.on_receive(ev), noted.on_set(tick), stop.token().on_stop(tick));
                }
#else
                if (o.poll > duration::zero()) {
                    (void)co_await async::select(events.on_receive(ev), stop.token().on_stop(tick), async::timeout(o.poll, tick));
                } else {
                    (void)co_await async::select(events.on_receive(ev), stop.token().on_stop(tick));
                }
#endif
                if (ended) {
                    events = async::channel<watch_event>(1);
                    if (o.poll <= duration::zero()) {
                        (void)co_await async::select(stop.token().on_stop(tick));
                        co_return;
                    }
                    continue;
                }
                if (look_again) {
                    co_return;
                }
            }
        }
    };

    struct FollowAccess {
        static follower make(tracked_ptr<FollowState> s) noexcept {
            return follower(std::move(s));
        }
    };

    // The state's own read and async_read, what a value made of a follower
    // calls (the handle's forms over them)
    expected<size_t, error> FollowState::read(span<byte> buffer) {
        return FollowAccess::make(tracked_ptr<FollowState>(this)).read(buffer);
    }

    async::task<expected<size_t, error>> FollowState::async_read(slice<byte> buffer) noexcept {
        return FollowAccess::make(tracked_ptr<FollowState>(this)).async_read(buffer);
    }

    template<>
    const ReaderTable& reader_table<FollowState>() noexcept {
        return make_reader_table<FollowState>();
    }
}

namespace sgcl::inline v1::io {
    namespace {
        // The file let go of at the stop (the program's token, or close()),
        // not at the next read (RULES 3.13; DESIGN 1034). A plain function
        // (RULES 3.5, rules lint F1): the locked state lives in this frame
        // alone
        SGCL_NOINLINE void release_at_stop(const weak_ptr<detail::FollowState>& w) noexcept {
            if (tracked_ptr<detail::FollowState> s = w.lock()) {
                std::lock_guard g(s->lock);
                s->release_file();
            }
        }

        // The count of the running stop tasks (detail::follow_tasks, for the
        // tests): one for the life of the task's frame, a frame the sweep
        // destroys included (its destructor touches a plain counter alone)
        struct FollowTaskCount {
            FollowTaskCount() noexcept {
                detail::follow_tasks.started();
            }
            FollowTaskCount(const FollowTaskCount&) = delete;
            FollowTaskCount& operator=(const FollowTaskCount&) = delete;
            ~FollowTaskCount() {
                detail::follow_tasks.ended();
            }
        };

        // A task waiting on the follower's stop, the state held weakly: a
        // follower let go of is still collected, its destructor's stop
        // ending this task, whose lock then finds nothing
        async::task<> follow_stop(async::stop_token stop, weak_ptr<detail::FollowState> w) noexcept {
            const FollowTaskCount counted;
            co_await stop.stopped();
            release_at_stop(w);
        }

        async::task<expected<size_t, error>> co_follow_read(tracked_ptr<detail::FollowState> s, slice<byte> buffer) noexcept {
            using step = detail::FollowState::step;
            for (;;) {
                size_t got = 0;
                error failure;
                step st;
                {
                    std::lock_guard g(s->lock);
                    st = s->look(buffer, got, failure);   // a wait's note armed before its pread (look)
                }
                if (st == step::data) {
                    co_return got;
                }
                if (st == step::end) {
                    co_return size_t(0);
                }
                if (st == step::failed) {
                    co_return detail::fail(failure);
                }
                co_await s->wait_async();
            }
        }
    }

    expected<size_t, error> follower::read(span<byte> buffer) const {
        using step = detail::FollowState::step;
        detail::FollowState& s = *_s;
        for (;;) {
            size_t got = 0;
            error failure;
            step st;
            {
                std::lock_guard g(s.lock);
                st = s.look(buffer, got, failure);   // a wait's note armed before its pread (look)
            }
            if (st == step::data) {
                return got;
            }
            if (st == step::end) {
                return size_t(0);
            }
            if (st == step::failed) {
                return detail::fail(failure);
            }
            s.wait_blocking();
        }
    }

    async::task<expected<size_t, error>> follower::async_read(const slice<byte>& buffer) const noexcept {
        return co_follow_read(_s, buffer);
    }

    // The stop first (a wait in progress wakes, every look after it ends),
    // then the file closed under the lock, at once (RULES 3.13): a read in
    // its pread holds the lock, and the look after it reads no file. The
    // watch's task ends with the stop
    void follower::close() const noexcept {
        _s->end();
    }

    const string& follower::path() const noexcept {
        return _s->path;
    }

    uint64_t follower::offset() const noexcept {
        detail::FollowState& s = *_s;
        std::lock_guard g(s.lock);
        return s.offset;
    }

    uint64_t follower::rotations() const noexcept {
        detail::FollowState& s = *_s;
        std::lock_guard g(s.lock);
        return s.rotations;
    }

    expected<follower, error> follow(const string& path, const follow_options& o, async::stop_token stop) {
        if (io::detail::nul_inside(path.as_string_view())) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("follow", path.as_string_view());
        }
        tracked_ptr<detail::FollowState> s = make_tracked<detail::FollowState>(path, o, stop);
        {
            std::lock_guard g(s->lock);
            const int e = s->open_path();
            if (e == EISDIR || (e && e != ENOENT && e != ENOTDIR)) {
                return detail::fail(error(error_code(e, std::generic_category()), "follow", path));
            }
            if (e && !o.wait_for_file) {
                return detail::fail(error(error_code(e, std::generic_category()), "follow", path));
            }
            if (!e && !o.from_start) {
                if (auto st = s->file.stat()) {
                    s->offset = st->size;
                }
            }
        }
        // From here the file may be open: a start that fails, by an error
        // or a throw (async::go's: the workers' start refused, its frame
        // queued for their next start, holding the state weakly), ends the
        // state at once, its file closed and its watch's stop requested,
        // never left to the state's collection (RULES 3.13; DESIGN 1070 F5)
        try {
            // no events from a simulated disk (sgcl::sim): its poll alone, on the run's clock
            const bool events = !detail::follow_without_events.load(std::memory_order_relaxed) && !detail::sim_disk_here();
            optional<error> refused;
            if (events) {
                string dir = io::path::dir(path);
                // without the watch's listing: an overflow is a wake like an event of the file
                auto w = detail::watch_unlisted(dir.empty() ? string(".") : dir, watch_options{.recursive = false, .coalesce = o.coalesce}, s->stop.token());
                if (w) {
                    s->events = *w;
                } else if (o.poll <= duration::zero()) {
                    refused = error(w.error().code(), "follow", path);
                }
            } else if (o.poll <= duration::zero()) {
                refused = error(std::make_error_code(std::errc::not_supported), "follow", path);
            }
            if (refused) {
                s->end();
                return detail::fail(*refused);
            }
            async::go(follow_stop(s->stop.token(), weak_ptr<detail::FollowState>(s)));
        } catch (...) {
            s->end();
            throw;
        }
        return detail::FollowAccess::make(std::move(s));
    }
}
