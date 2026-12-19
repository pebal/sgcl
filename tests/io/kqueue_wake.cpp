//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The kqueue note as a second wake of the watches without a listing on macOS
// (DESIGN 1051): watch_text_files and follow woken by the kernel while
// FSEvents' daemon delivers nothing (io::detail::watch_fsevents_held, a
// test's hook that drops every batch at the callback's entry), the cap of the
// directories with a note, a directory removed and made again, the notes'
// descriptors after close(), a drop and a stop; the library's own constants
// held equal to the SDK's macros. Every wait is on a condition with a net
// (RULES §7 "Under load"): a wake by the note is the kernel's and the
// library's (0.3-7.4 ms measured in DESIGN 995), so its net is the hang net
// (30 s); a wake left to FSEvents has the system's (tests/io/fsevents_net.h)
#if defined(__APPLE__)

#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/io/fsevents_net.h>
#include <sgcl/async.h>
#include <sgcl/async/reactor.h>
#include <sgcl/io.h>
#include <sgcl/io/follow.h>
#include <src/io/detail/apple_vnode.h>
#include <src/io/watch_snapshot.h>   // watch_note_wakes, watch_fsevents_held, WatchNoteCap, text_files_tasks

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <typeinfo>
#include <fcntl.h>
#include <new>
#include <string>
#include <sys/event.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

// The library's own constants (src/io/detail/apple_vnode.h) against the SDK's
// macros, the real headers included here alone (RULES §5 "Platform headers";
// checked with the macOS 26.5 SDK)
static_assert(sgcl::io::detail::apple::NoteDelete == NOTE_DELETE);
static_assert(sgcl::io::detail::apple::NoteWrite == NOTE_WRITE);
static_assert(sgcl::io::detail::apple::NoteExtend == NOTE_EXTEND);
static_assert(sgcl::io::detail::apple::NoteAttrib == NOTE_ATTRIB);
static_assert(sgcl::io::detail::apple::NoteRename == NOTE_RENAME);
static_assert(sgcl::io::detail::apple::OpenEventsOnly == O_EVTONLY);
static_assert(sgcl::io::detail::apple::OpenDirectory == O_DIRECTORY);
static_assert(sgcl::io::detail::apple::OpenCloseOnExec == O_CLOEXEC);
static_assert(sgcl::io::detail::apple::OpenNoFollow == O_NOFOLLOW);
static_assert(sgcl::io::detail::apple::OpenReadOnly == O_RDONLY);

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using test_wait::eventually;

    // FSEvents' batches dropped for the guard's life: the note is the only wake
    struct FsEventsHeld {
        FsEventsHeld() noexcept {
            io::detail::watch_fsevents_held = true;
        }
        FsEventsHeld(const FsEventsHeld&) = delete;
        FsEventsHeld& operator=(const FsEventsHeld&) = delete;
        ~FsEventsHeld() {
            io::detail::watch_fsevents_held = false;
        }
    };

    // The descriptors of the process open on the device and inode
    int descriptors_of(dev_t dev, ino_t ino) {
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            struct stat st;
            if (::fstat(fd, &st) == 0 && st.st_dev == dev && st.st_ino == ino) {
                ++n;
            }
        }
        return n;
    }

    // The descriptors of the process open on the directory or file `p`:
    // the notes' among them
    int descriptors_of(const std::string& p) {
        struct stat want;
        if (::stat(p.c_str(), &want) != 0) {
            return -1;
        }
        return descriptors_of(want.st_dev, want.st_ino);
    }

    // A file saved as editors save it: written whole beside it, renamed
    // over it (an entry of its directory renamed: the directory's note)
    bool save(const std::string& path, const std::string& text) {
        const std::string part = path + ".part";
        return io::write_file(string(part), string(text)) && ::rename(part.c_str(), path.c_str()) == 0;
    }

    uint64_t note_wakes() {
        return io::detail::watch_note_wakes.load();
    }

    int64_t text_files_tasks() {
        return io::detail::text_files_tasks.running();
    }

    using Files = async::watch<sgcl::sorted_map<string, string>>;

    // The reactor's waits alive (async::detail::IoWait, each held by a root
    // of its registration until its channel closes): counted by name after a
    // full cycle (collector::get_type_statistics)
    size_t live_waits() {
        const char* name = typeid(async::detail::IoWait).name();
        size_t n = 0;
        for (auto& t : sgcl::collector::get_type_statistics()) {
            if (!t.buffers && std::strcmp(t.type->name(), name) == 0) {
                n += t.live_objects;
            }
        }
        return n;
    }

    bool holds(const Files& w, const char* name, const char* text) {
        auto v = w.load();
        auto it = v->find(string(name));
        return it != v->end() && it->second == text;
    }
}

// The reactor's vnode wait: a change of the directory sets the event, and
// cancel_waits ends one with nothing (the event set too), as a read's
TEST(IoKqueueWake_Tests, TheReactorsVnodeWait) {
    sgcl_test::TempDir dir("sgcl-kq-reactor");
    const int fd = ::open(dir.str().c_str(), O_EVTONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    auto wait_on = [&] {
        sgcl::tracked_ptr<async::detail::ChannelState<void>> ch = async::detail::make_linked_state<void>(1);
        async::detail::reactor_instance().watch_vnode(fd, io::detail::apple::DirectoryNotes, ch, ch.get());
        return async::detail::EventAccess::make(std::move(ch));
    };
    async::event changed = wait_on();
    EXPECT_FALSE(changed.is_set());
    ASSERT_TRUE(io::write_file(string(dir.str() + "/a"), "x"));
    EXPECT_TRUE(eventually([&] { return changed.is_set(); }));
    async::event cancelled = wait_on();
    EXPECT_FALSE(cancelled.is_set());
    async::cancel_waits(fd);
    EXPECT_TRUE(cancelled.is_set());
    ::close(fd);
}

// A save under watch_text_files with FSEvents' daemon delivering nothing:
// the directory's note wakes the watch (counted), and the version holds the
// save. On the old code nothing but FSEvents woke the watch: no version
TEST(IoKqueueWake_Tests, ASaveIsReadByTheNoteWithFsEventsHeld) {
    sgcl_test::TempDir dir("sgcl-kq-save");
    ASSERT_TRUE(save(dir.str() + "/a.txt", "one"));
    const FsEventsHeld held;
    async::stop_source stop;
    auto w = io::watch_text_files(string(dir.str()), "*.txt", {.coalesce = sgcl::duration(std::chrono::milliseconds(10))}, stop.token());
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_TRUE(holds(*w, "a.txt", "one"));
    const uint64_t wakes = note_wakes();
    const uint64_t delivered = io::detail::watch_deliveries.load();
    ASSERT_TRUE(save(dir.str() + "/a.txt", "two"));
    EXPECT_TRUE(eventually([&] { return holds(*w, "a.txt", "two"); }))
        << "note wakes " << note_wakes() - wakes << ", FSEvents batches (dropped) " << io::detail::watch_deliveries.load() - delivered;
    EXPECT_GT(note_wakes(), wakes);
    // a file made in it: the same
    ASSERT_TRUE(save(dir.str() + "/b.txt", "B"));
    EXPECT_TRUE(eventually([&] { return holds(*w, "b.txt", "B"); }));
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return w->closed(); }));
}

// The cap: a tree of the root and WatchNoteCap subdirectories, one more
// directory than the cap. The first ones (the root, then the
// subdirectories in the order of their names) have a note each, the last
// none; a save in the first is read by its note with FSEvents held, one in
// the last by FSEvents alone (no note wake while it is read)
TEST(IoKqueueWake_Tests, TheCapOfTheDirectoriesWithANote) {
    sgcl_test::TempDir dir("sgcl-kq-cap");
    const size_t subdirs = io::detail::WatchNoteCap;
    auto sub = [&](size_t i) {
        char name[16];
        std::snprintf(name, sizeof name, "/d%03zu", i);
        return dir.str() + name;
    };
    for (size_t i = 0; i < subdirs; ++i) {
        ASSERT_EQ(::mkdir(sub(i).c_str(), 0755), 0);
    }
    async::stop_source stop;
    auto w = io::watch_text_files(string(dir.str()), "**/*.txt", {.coalesce = sgcl::duration(std::chrono::milliseconds(10))}, stop.token());
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_EQ(descriptors_of(sub(0)), 1);                 // its note
    EXPECT_EQ(descriptors_of(sub(subdirs - 2)), 1);       // the cap's last: the root and 255 subdirectories
    EXPECT_EQ(descriptors_of(sub(subdirs - 1)), 0);       // past the cap
    {
        const FsEventsHeld held;
        const uint64_t wakes = note_wakes();
        ASSERT_TRUE(save(sub(0) + "/a.txt", "first"));
        EXPECT_TRUE(eventually([&] { return holds(*w, "d000/a.txt", "first"); }));
        EXPECT_GT(note_wakes(), wakes);
    }
    // past the cap: FSEvents' (the system's net), and no note woke for it
    const uint64_t wakes = note_wakes();
    char last[32];
    std::snprintf(last, sizeof last, "d%03zu/z.txt", subdirs - 1);
    ASSERT_TRUE(save(sub(subdirs - 1) + "/z.txt", "last"));
    EXPECT_TRUE(eventually([&] { return holds(*w, last, "last"); }, sgcl_test::FsEventsNet))
        << "FSEvents batches " << io::detail::watch_deliveries.load();
    EXPECT_EQ(note_wakes(), wakes);
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return w->closed(); }));
    EXPECT_TRUE(eventually([&] { return descriptors_of(sub(0)) == 0; }));
}

// A subdirectory removed and made again under the watch: its note goes with
// it, the new one gets its own (another inode at the same path), and a save
// in it is read by that note with FSEvents held
TEST(IoKqueueWake_Tests, ADirectoryRemovedAndMadeAgain) {
    sgcl_test::TempDir dir("sgcl-kq-again");
    const std::string sub = dir.str() + "/sub";
    ASSERT_EQ(::mkdir(sub.c_str(), 0755), 0);
    const FsEventsHeld held;
    async::stop_source stop;
    auto w = io::watch_text_files(string(dir.str()), "**/*.txt", {.coalesce = sgcl::duration(std::chrono::milliseconds(10))}, stop.token());
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_EQ(descriptors_of(sub), 1);
    struct stat first;
    ASSERT_EQ(::stat(sub.c_str(), &first), 0);
    const uint64_t wakes = note_wakes();
    ASSERT_EQ(::rmdir(sub.c_str()), 0);
    // the removed directory's note let go of (its descriptor, by its inode)
    EXPECT_TRUE(eventually([&] { return note_wakes() > wakes && descriptors_of(first.st_dev, first.st_ino) == 0; }))
        << "the removed directory's descriptors " << descriptors_of(first.st_dev, first.st_ino);
    // made again: another inode at the path, its own note (opened by the
    // wake of the root's note, or by the refresh of the removal's wake when
    // it looked after the mkdir)
    ASSERT_EQ(::mkdir(sub.c_str(), 0755), 0);
    struct stat again;
    ASSERT_EQ(::stat(sub.c_str(), &again), 0);
    EXPECT_NE(again.st_ino, first.st_ino);
    EXPECT_TRUE(eventually([&] { return descriptors_of(sub) == 1; })) << "descriptors " << descriptors_of(sub);
    ASSERT_TRUE(save(sub + "/n.txt", "new"));
    EXPECT_TRUE(eventually([&] { return holds(*w, "sub/n.txt", "new"); }));
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return w->closed() && descriptors_of(sub) == 0; }));
}

namespace {
    // A directory swapped for a symlink once, by the refresh's hook
    // (io::detail::watch_notes_listed), when the refresh has listed `at`:
    // `dir` (empty) removed and a symlink to `to` made in its place. Plain
    // strings, written only while the swap is not armed
    struct SwapOnce {
        std::string at;
        std::string dir;
        std::string to;
        std::atomic<bool> armed{false};
    };

    SwapOnce swap_once;

    void swap_when_listed(const char* listed) {
        if (!swap_once.armed.load(std::memory_order_acquire) || swap_once.at != listed) {
            return;
        }
        if (swap_once.armed.exchange(false)) {
            ::rmdir(swap_once.dir.c_str());
            ::symlink(swap_once.to.c_str(), swap_once.dir.c_str());
        }
    }

    std::string real_path(const std::string& p) {
        char real[PATH_MAX];
        return ::realpath(p.c_str(), real) ? std::string(real) : p;
    }
}

// §5 "Checks" (DESIGN 1070): a directory of the tree swapped for a symlink
// to a directory outside the root, between the listing that found it and
// what the refresh does with it, gets no note and is not listed through
// the link. Swapped once after the root's listing (before its own: the
// listing refuses it, so nothing under the target is found) and once after
// its own listing (before its note's open: the open refuses it). Nothing
// outside holds a descriptor; the watch goes on, a save in the root read
// by the root's note with FSEvents held. On the old code the listing and
// the open followed the link: notes on the outside directory and its
// subdirectory
TEST(IoKqueueWake_Tests, ADirectorySwappedForASymlinkIsNeverNoted) {
    sgcl_test::TempDir dir("sgcl-kq-swap");
    sgcl_test::TempDir away("sgcl-kq-away");
    const std::string root = real_path(dir.str());
    const std::string sub = root + "/d";
    const std::string outside = real_path(away.str());
    ASSERT_EQ(::mkdir((outside + "/x").c_str(), 0755), 0);
    const std::vector<std::string> outer{outside, outside + "/x"};
    auto held_outside = [&] {
        int n = 0;
        for (const auto& p : outer) {
            n += descriptors_of(p);
        }
        return n;
    };
    ASSERT_TRUE(save(root + "/a.txt", "one"));
    const FsEventsHeld held;
    for (bool before_its_listing : {true, false}) {
        const char* when = before_its_listing ? "after the root's listing" : "after its own listing";
        ::unlink(sub.c_str());
        ASSERT_EQ(::mkdir(sub.c_str(), 0755), 0);
        swap_once.at = before_its_listing ? root : sub;
        swap_once.dir = sub;
        swap_once.to = outside;
        swap_once.armed.store(true, std::memory_order_release);
        io::detail::watch_notes_listed.store(&swap_when_listed);
        async::stop_source stop;
        auto w = io::watch_text_files(string(root), "**/*.txt", {.coalesce = sgcl::duration(std::chrono::milliseconds(10))}, stop.token());
        io::detail::watch_notes_listed.store(nullptr);
        ASSERT_TRUE(w) << w.error().message();
        struct stat link;
        ASSERT_EQ(::lstat(sub.c_str(), &link), 0);
        EXPECT_TRUE(S_ISLNK(link.st_mode)) << when << ": the swap made";
        EXPECT_FALSE(swap_once.armed.load()) << when;
        EXPECT_EQ(held_outside(), 0) << when << ": descriptors outside the root";
        // the watch goes on: a save in the root, read by the root's note
        const uint64_t wakes = note_wakes();
        const std::string text = std::string("two ") + when;
        ASSERT_TRUE(save(root + "/a.txt", text));
        EXPECT_TRUE(eventually([&] { return holds(*w, "a.txt", text.c_str()); })) << when;
        EXPECT_GT(note_wakes(), wakes) << when;
        EXPECT_EQ(held_outside(), 0) << when << ": descriptors outside the root after a refresh";
        stop.request_stop();
        EXPECT_TRUE(eventually([&] { return w->closed(); })) << when;
    }
}

namespace {
    // The listing of `at` refused once, half-way (its DIR open, its entries
    // not read), by the refresh's hook (io::detail::watch_notes_listing): it
    // throws what a growth of the names whose plain memory is refused throws
    std::string refuse_listing_at;
    std::atomic<bool> refuse_listing_armed{false};

    void refuse_listing(const char* listing) {
        if (refuse_listing_armed.load(std::memory_order_acquire) && refuse_listing_at == listing && refuse_listing_armed.exchange(false)) {
            throw std::bad_alloc();
        }
    }
}

// RULES 3.13 (DESIGN 1082 E): a refresh of the notes whose listing fails
// half-way, a throw between the DIR's open and its close (the names' growth
// refused), closes the DIR: the refresh fails as a whole (no note, FSEvents
// alone, as for any failure of it), and no descriptor of the subdirectory
// whose listing threw is left, at the start or after the watch's stop. On
// the old code the throw went past the DIR to the park's catch: the
// subdirectory's listing descriptor left open for the process (1 at each
// check)
TEST(IoKqueueWake_Tests, AListingThatFailsHalfWayClosesItsDirectory) {
    sgcl_test::TempDir dir("sgcl-kq-listing");
    const std::string root = real_path(dir.str());
    const std::string sub = root + "/d";
    ASSERT_EQ(::mkdir(sub.c_str(), 0755), 0);
    ASSERT_EQ(::mkdir((sub + "/e").c_str(), 0755), 0);
    ASSERT_TRUE(save(sub + "/a.txt", "one"));
    refuse_listing_at = sub;
    refuse_listing_armed.store(true, std::memory_order_release);
    io::detail::watch_notes_listing.store(&refuse_listing);
    async::stop_source stop;
    auto w = io::watch_text_files(string(root), "**/*.txt", {}, stop.token());
    io::detail::watch_notes_listing.store(nullptr);
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_FALSE(refuse_listing_armed.load()) << "the listing was not refused: the test's premise";
    EXPECT_TRUE(holds(*w, "d/a.txt", "one"));
    EXPECT_EQ(descriptors_of(sub), 0) << "the refused listing's directory";
    EXPECT_EQ(descriptors_of(sub + "/e"), 0);
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return w->closed() && descriptors_of(sub) == 0 && descriptors_of(root) == 0; }))
        << "after the stop: " << descriptors_of(sub) << " of the subdirectory, " << descriptors_of(root) << " of the root";
}

// RULES §7 "Boundaries" and 3.13: the notes' descriptors after close(),
// after a drop without close() and a collection, and after the stop with
// a note armed (pending in the reactor): none left, the tasks ended
TEST(IoKqueueWake_Tests, TheNotesDescriptorsAtEveryEnd) {
    sgcl_test::TempDir dir("sgcl-kq-ends");
    const std::string sub = dir.str() + "/sub";
    ASSERT_EQ(::mkdir(sub.c_str(), 0755), 0);
    ASSERT_TRUE(save(sub + "/a.txt", "a"));
    const int64_t tasks = text_files_tasks();
    // close()
    off_frame([&] {
        async::stop_source never;
        auto w = io::watch_text_files(string(dir.str()), "**/*.txt", {}, never.token());
        ASSERT_TRUE(w) << w.error().message();
        EXPECT_EQ(descriptors_of(sub), 1);
        w->close();
    });
    EXPECT_TRUE(eventually([&] { return text_files_tasks() == tasks && descriptors_of(sub) == 0; }))
        << "after close(): tasks " << text_files_tasks() - tasks << ", descriptors " << descriptors_of(sub);
    // dropped without close(), collected
    off_frame([&] {
        auto w = io::watch_text_files(string(dir.str()), "**/*.txt");
        ASSERT_TRUE(w) << w.error().message();
        EXPECT_EQ(descriptors_of(sub), 1);
    });
    EXPECT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        return text_files_tasks() == tasks && descriptors_of(sub) == 0;
    })) << "after a drop: tasks " << text_files_tasks() - tasks << ", descriptors " << descriptors_of(sub);
    // the stop with the notes armed (the task waiting on them)
    async::stop_source stop;
    auto w = io::watch_text_files(string(dir.str()), "**/*.txt", {}, stop.token());
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_EQ(descriptors_of(sub), 1);
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return w->closed() && text_files_tasks() == tasks && descriptors_of(sub) == 0; }))
        << "after the stop: tasks " << text_files_tasks() - tasks << ", descriptors " << descriptors_of(sub);
}

// follow: an append to the followed file (its directory unchanged, so no
// note of the directory and FSEvents held) wakes the reader by the file's
// own note, before the poll. The poll is the net here: a read woken by it
// (the old code's only wake with FSEvents held) is the failure, told apart
// by the time the poll takes, not by a bound on the note's
TEST(IoKqueueWake_Tests, AnAppendWakesTheFollowerByTheFilesNote) {
    sgcl_test::TempDir dir("sgcl-kq-follow");
    const std::string p = dir.str() + "/app.log";
    ASSERT_TRUE(io::write_file(string(p), "start\n"));
    const FsEventsHeld held;
    constexpr auto poll = std::chrono::seconds(60);
    async::stop_source stop;
    auto f = io::follow(string(p), {.poll = sgcl::duration(poll)}, stop.token());
    ASSERT_TRUE(f) << f.error().message();
    EXPECT_EQ(descriptors_of(p), 1);   // its own: the note takes no descriptor
    // the read waits (nothing new), on a thread of the test's; the append after it is parked
    std::atomic<int> got{-1};
    std::atomic<int64_t> took_ms{-1};
    std::thread reader([&] {
        sgcl::byte b[64];
        const auto t0 = std::chrono::steady_clock::now();
        auto r = f->read(b);
        took_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        got = r ? int(*r) : -2;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // the reader in its wait (an earlier append is read at once, the same result)
    const int fd = ::open(p.c_str(), O_WRONLY | O_APPEND);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(::write(fd, "more\n", 5), 5);
    ::close(fd);
    reader.join();
    EXPECT_EQ(got.load(), 5);
    EXPECT_LT(took_ms.load(), std::chrono::duration_cast<std::chrono::milliseconds>(poll).count()) << "woken by the poll, not the note";
    f->close();
    EXPECT_EQ(descriptors_of(p), 0);
}

// Review D1 of 1051: a wait the watch or the follower replaced while its
// note had not fired was never ended (its channel never closed), so the
// reactor kept one wait, about 0.75 KB with its root, a directory or a file
// for every wake no note caused, until that note fired. Three forms, each
// waking N times with no note of its own, the reactor's live waits counted
// before and after: bounded now, growing by N (times the directories) on the
// old code (12c2c53da)

// (a) watch_text_files over 16 directories, a file written in place N times
// (FSEvents' wakes; a directory's note does not fire for a write in place):
// every wake armed all 16 notes on a new event
TEST(IoKqueueWake_Tests, WakesByFsEventsKeepTheNotesWaits) {
    sgcl_test::TempDir dir("sgcl-kq-inplace");
    constexpr int Dirs = 16;   // the root and 15 subdirectories
    for (int i = 1; i < Dirs; ++i) {
        ASSERT_EQ(::mkdir((dir.str() + "/d" + std::to_string(i)).c_str(), 0755), 0);
    }
    const std::string file = dir.str() + "/a.txt";
    ASSERT_TRUE(io::write_file(string(file), "0"));
    async::stop_source stop;
    auto w = io::watch_text_files(string(dir.str()), "**/*.txt", {.coalesce = sgcl::duration(std::chrono::milliseconds(10))}, stop.token());
    ASSERT_TRUE(w) << w.error().message();
    const size_t before = live_waits();
    const uint64_t wakes = note_wakes();
    constexpr int N = 10;
    for (int i = 1; i <= N; ++i) {
        const std::string text = std::to_string(i);
        const int fd = ::open(file.c_str(), O_WRONLY);   // in place: the same inode, no entry of the directory changed
        ASSERT_GE(fd, 0);
        ASSERT_EQ(::pwrite(fd, text.data(), text.size(), 0), ssize_t(text.size()));
        ::close(fd);
        ASSERT_TRUE(eventually([&] { return holds(*w, "a.txt", text.c_str()); }, sgcl_test::FsEventsNet))
            << "write " << i << ": FSEvents batches " << io::detail::watch_deliveries.load();
    }
    const size_t after = live_waits();
    EXPECT_EQ(note_wakes(), wakes);   // FSEvents' wakes alone
    EXPECT_LE(after, before + Dirs) << "the reactor's waits " << before << " -> " << after << " over " << N << " wakes";
    RecordProperty("waits_before", int(before));
    RecordProperty("waits_after", int(after));
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return w->closed(); }));
}

// (b) a follower on an idle file with a short poll: every look that found
// nothing made a new note on the file
TEST(IoKqueueWake_Tests, AnIdleFollowersLooksKeepOneNote) {
    sgcl_test::TempDir dir("sgcl-kq-idle");
    const std::string p = dir.str() + "/idle.log";
    ASSERT_TRUE(io::write_file(string(p), "x\n"));
    async::stop_source stop;
    auto f = io::follow(string(p), {.poll = sgcl::duration(std::chrono::milliseconds(2))}, stop.token());
    ASSERT_TRUE(f) << f.error().message();
    std::atomic<int> got{-1};
    std::thread reader([&] {
        sgcl::byte b[64];
        auto r = f->read(b);
        got = r ? int(*r) : -2;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // the reader in its wait
    const size_t before = live_waits();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));   // a look every 2 ms: about 250 of them
    const size_t after = live_waits();
    const int fd = ::open(p.c_str(), O_WRONLY | O_APPEND);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(::write(fd, "y\n", 2), 2);
    ::close(fd);
    reader.join();
    EXPECT_EQ(got.load(), 2);
    EXPECT_LE(after, before + 4) << "the reactor's waits " << before << " -> " << after << " over 500 ms of looks";
    RecordProperty("waits_before", int(before));
    RecordProperty("waits_after", int(after));
    f->close();
}

// (c) the pipe FSEvents' callback writes to: a wake by a note left the
// pipe's wait of that turn behind, FSEvents held so that it never fires
TEST(IoKqueueWake_Tests, WakesByANoteKeepThePipesWait) {
    sgcl_test::TempDir dir("sgcl-kq-pipe");
    ASSERT_TRUE(save(dir.str() + "/a.txt", "0"));
    const FsEventsHeld held;
    async::stop_source stop;
    auto w = io::watch_text_files(string(dir.str()), "*.txt", {.coalesce = sgcl::duration(std::chrono::milliseconds(10))}, stop.token());
    ASSERT_TRUE(w) << w.error().message();
    const size_t before = live_waits();
    const uint64_t wakes = note_wakes();
    constexpr int N = 30;
    for (int i = 1; i <= N; ++i) {
        const std::string text = std::to_string(i);
        ASSERT_TRUE(save(dir.str() + "/a.txt", text));
        ASSERT_TRUE(eventually([&] { return holds(*w, "a.txt", text.c_str()); })) << "save " << i;
    }
    const size_t after = live_waits();
    EXPECT_GE(note_wakes() - wakes, uint64_t(N));
    EXPECT_LE(after, before + 16) << "the reactor's waits " << before << " -> " << after << " over " << note_wakes() - wakes << " note wakes";
    RecordProperty("waits_before", int(before));
    RecordProperty("waits_after", int(after));
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return w->closed(); }));
}

// Review D3 of 1051: the followed file's note was armed after the look that
// found nothing, so an append between that look's pread and the note's
// registration woke nothing: with poll 0 and FSEvents held the reader waited
// for good (with a poll, until it). A writer appends one byte the moment the
// reader has read the previous one, N times, so appends land beside the
// reader's next look; every read is waited for within the hang net (the
// net is no bound on the note's latency: a read missed waits for ever). The
// rotation form renames the file away every tenth byte and writes the next
// byte into a new file at the path: the new descriptor's note before its
// last pread too (the rename itself wakes by the directory's note). The old
// code (70e8077a7) stalls within the N
namespace {
    void append_at_once_after_every_read(const char* name, bool rotate) {
        sgcl_test::TempDir dir(name);
        const std::string p = dir.str() + "/app.log";
        ASSERT_TRUE(io::write_file(string(p), ""));
        const FsEventsHeld held;
        async::stop_source stop;
        auto f = io::follow(string(p), {.poll = sgcl::duration::zero()}, stop.token());
        ASSERT_TRUE(f) << f.error().message();
        constexpr int N = 1000;
        std::atomic<int> consumed{0};
        std::atomic<bool> quit{false};
        std::atomic<int> write_failures{0};
        std::thread writer([&] {
            for (int i = 0; i < N && !quit.load(); ++i) {
                while (consumed.load() < i && !quit.load()) {   // the moment the previous byte is read
                }
                if (rotate && i > 0 && i % 10 == 0) {
                    if (::rename(p.c_str(), (p + ".1").c_str()) != 0) {
                        ++write_failures;
                    }
                }
                const int fd = ::open(p.c_str(), O_WRONLY | O_APPEND | O_CREAT, 0644);
                if (fd < 0 || ::write(fd, "x", 1) != 1) {
                    ++write_failures;
                }
                if (fd >= 0) {
                    ::close(fd);
                }
            }
        });
        std::thread reader([&] {
            sgcl::byte b[64];
            for (int total = 0; total < N;) {
                auto r = f->read(b);
                if (!r || *r == 0) {
                    break;   // closed by the net below, or a failure (the count tells)
                }
                total += int(*r);
                consumed = total;
            }
        });
        int stalled_at = -1;
        for (int seen = 0; seen < N;) {
            if (!eventually([&] { return consumed.load() > seen; })) {
                stalled_at = seen;   // no read for the hang net: the wake was lost
                break;
            }
            seen = consumed.load();
        }
        quit = true;
        f->close();   // ends a read that waits (the net's case)
        writer.join();
        reader.join();
        EXPECT_EQ(stalled_at, -1) << "a read waited past the hang net after " << stalled_at << " bytes";
        EXPECT_EQ(consumed.load(), N);
        EXPECT_EQ(write_failures.load(), 0);
        if (rotate) {
            EXPECT_EQ(f->rotations(), uint64_t((N - 1) / 10));
        }
    }
}

TEST(IoKqueueWake_Tests, AnAppendTheMomentAReadEndsWakesTheFollower) {
    append_at_once_after_every_read("sgcl-kq-race", false);
}

TEST(IoKqueueWake_Tests, AnAppendTheMomentAReadEndsWakesTheFollowerAcrossRotations) {
    append_at_once_after_every_read("sgcl-kq-race-rot", true);
}

#endif
