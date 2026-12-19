//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The io items after the module review's fixes (DESIGN 1034): a NUL in every
// text of exec's entry points that reaches the system (R2); watch_text_files'
// result closed, let go of, or held in a cycle through its callback lets go
// of the watch, the tree and the task (P2); a follower stopped by its token
// lets go of its file at the stop. Every wait is on a condition with the
// hang net (RULES §7 "Under load"), never on a time.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async.h>
#include <sgcl/core/vector.h>
#include <sgcl/io.h>
#include <sgcl/io/follow.h>          // follow_without_events
#include <src/io/watch_snapshot.h>   // text_files_tasks, follow_tasks

#include <algorithm>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using test_wait::eventually;

    // The descriptors the process holds: the entries of /dev/fd (the
    // listing's own among them, the same in every count)
    int descriptors() {
        int n = 0;
        DIR* d = ::opendir("/dev/fd");
        if (!d) {
            return -1;
        }
        while (::readdir(d)) {
            ++n;
        }
        ::closedir(d);
        return n;
    }

    // The descriptors of the process open on the file `p` (its device and
    // inode): exact where the count of all of them has a slack
    int descriptors_of(const std::string& p) {
        struct stat want;
        if (::stat(p.c_str(), &want) != 0) {
            return -1;
        }
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            struct stat st;
            if (::fstat(fd, &st) == 0 && st.st_dev == want.st_dev && st.st_ino == want.st_ino) {
                ++n;
            }
        }
        return n;
    }

    // The descriptors of the process open on any of `paths` (their devices
    // and inodes): one pass over the descriptors, exact where the count of
    // all of them has a slack
    int descriptors_among(const std::vector<std::string>& paths) {
        std::vector<std::pair<dev_t, ino_t>> want;
        for (const auto& p : paths) {
            struct stat st;
            if (::stat(p.c_str(), &st) == 0) {
                want.emplace_back(st.st_dev, st.st_ino);
            }
        }
        std::sort(want.begin(), want.end());
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            struct stat st;
            if (::fstat(fd, &st) == 0 && std::binary_search(want.begin(), want.end(), std::pair<dev_t, ino_t>(st.st_dev, st.st_ino))) {
                ++n;
            }
        }
        return n;
    }

    // The start of a worker's thread refused, as std::thread refuses one
    // (the scheduler's test hook)
    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    // The descriptors of the process open on the directory `p` other than
    // notes (macOS: O_EVTONLY, a watch's notes and FSEvents' root): a
    // dir_fs's root among them
    int plain_descriptors_of(const std::string& p) {
        struct stat want;
        if (::stat(p.c_str(), &want) != 0) {
            return -1;
        }
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            struct stat st;
            if (::fstat(fd, &st) != 0 || st.st_dev != want.st_dev || st.st_ino != want.st_ino) {
                continue;
            }
#if defined(__APPLE__)
            if (::fcntl(fd, F_GETFL) & O_EVTONLY) {
                continue;
            }
#endif
            ++n;
        }
        return n;
    }

    // watch_text_files' test hook, run once its watch has started: the
    // workers stopped and their next start refused, so its own async::go
    // throws
    void refuse_after_the_watch() {
        sgcl::async::scheduler::stop();
        sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    }

    int64_t text_files_tasks() {
        return io::detail::text_files_tasks.running();
    }

    int64_t follow_tasks() {
        return io::detail::follow_tasks.running();
    }

    // follow()'s event-free path (the poll alone, no stream of the system's
    // daemon) for the life of the guard
    struct WithoutEvents {
        WithoutEvents() noexcept {
            io::detail::follow_without_events = true;
        }
        WithoutEvents(const WithoutEvents&) = delete;
        WithoutEvents& operator=(const WithoutEvents&) = delete;
        ~WithoutEvents() {
            io::detail::follow_without_events = false;
        }
    };
}

// R2: every text of exec's entry points that reaches the system, with a NUL
// inside, through every entry point (start, run, output, combined_output and
// the async forms): a path (the program's, bare or with a separator, dir,
// argv0) is errc::invalid_path, as every io path; an argument and the
// environment's key and value are text, invalid_argument; look_path's name
// bare and with a separator. Nothing is started. (The codes are DESIGN
// 997's; this test covers each entry point at the rule RULES §7 names)
TEST(IoFollowups_Tests, ExecRefusesANulInEveryTextItHandsTheSystem) {
    using make = io::command (*)();
    struct Case {
        const char* what;
        make cmd;
        std::error_code code;
    };
    const std::error_code path = io::make_error_code(io::errc::invalid_path);
    const std::error_code text = std::make_error_code(std::errc::invalid_argument);
    const Case cases[] = {
        {"bare name", [] { return io::command(string(std::string("sh\0x", 4)), "-c", "true"); }, path},
        {"path", [] { return io::command(string(std::string("/bin/sh\0x", 9)), "-c", "true"); }, path},
        {"dir", [] {
             io::command c("/bin/sh", "-c", "true");
             c.dir = string(std::string("/tmp\0x", 6));
             return c;
         }, path},
        {"argv0", [] {
             io::command c("/bin/sh", "-c", "true");
             c.argv0 = string(std::string("sh\0x", 4));
             return c;
         }, path},
        {"argument", [] { return io::command("/bin/echo", string(std::string("a\0b", 3))); }, text},
        {"env key", [] {
             io::command c("/bin/sh", "-c", "true");
             c.env = sgcl::vector<sgcl::pair<string, string>>{{string(std::string("K\0x", 3)), string("v")}};
             return c;
         }, text},
        {"env value", [] {
             io::command c("/bin/sh", "-c", "true");
             c.env = sgcl::vector<sgcl::pair<string, string>>{{string("K"), string(std::string("a\0b", 3))}};
             return c;
         }, text},
    };
    for (const Case& k : cases) {
        auto check = [&](const char* entry, const io::command& c, auto r) {
            ASSERT_FALSE(r) << k.what << " " << entry;
            EXPECT_EQ(r.error().code(), k.code) << k.what << " " << entry;
            EXPECT_EQ(r.error().op(), "start") << k.what << " " << entry;
            EXPECT_FALSE(c.process) << k.what << " " << entry;
        };
        {
            io::command c = k.cmd();
            check("start", c, c.start());
        }
        {
            io::command c = k.cmd();
            check("run", c, c.run());
        }
        {
            io::command c = k.cmd();
            check("output", c, c.output());
        }
        {
            io::command c = k.cmd();
            check("combined_output", c, c.combined_output());
        }
        {
            sgcl::tracked_ptr<io::command> c = sgcl::make_tracked<io::command>(k.cmd());   // the task binds the command: held by a tracked_ptr (RULES 3.3)
            check("async_run", *c, async::spawn(c->async_run()).wait());
        }
        {
            sgcl::tracked_ptr<io::command> c = sgcl::make_tracked<io::command>(k.cmd());   // the task binds the command: held by a tracked_ptr (RULES 3.3)
            check("async_output", *c, async::spawn(c->async_output()).wait());
        }
        {
            sgcl::tracked_ptr<io::command> c = sgcl::make_tracked<io::command>(k.cmd());   // the task binds the command: held by a tracked_ptr (RULES 3.3)
            check("async_combined_output", *c, async::spawn(c->async_combined_output()).wait());
        }
    }
    for (std::string_view name : {std::string_view("sh\0x", 4), std::string_view("/bin/sh\0x", 9), std::string_view("\0", 1)}) {
        auto r = io::look_path(string(std::string(name)));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), io::errc::invalid_path);
        EXPECT_EQ(r.error().path(), name);
    }
}

namespace {
    struct WatchedTree {
        sgcl_test::TempDir dir{"sgcl-watched-files"};

        WatchedTree() {
            EXPECT_TRUE(io::write_file(string(dir.str() + "/a.txt"), "one"));
        }

        string path() const {
            return string(dir.str());
        }
    };
}

// P2: a result closed by the program kept its task, its io::watch (the
// descriptors of FSEvents' stream and its directories) and its dir_fs (the
// root's descriptor) until the next change under the directory. Now the
// close stops the io::watch through the watch's link, and the task ends at
// once. 16 closed, nothing changed in the directory
TEST(IoFollowups_Tests, WatchedFilesClosedLetGoAtOnce) {
    WatchedTree t;
    const int64_t tasks = text_files_tasks();
    const int before = descriptors();
    off_frame([&] {
        for (int i = 0; i < 16; ++i) {
            off_frame([&] {
                async::stop_source never;   // never requested: the close alone ends it
                auto w = io::watch_text_files(t.path(), "*.txt", {}, never.token());
                ASSERT_TRUE(w) << w.error().message();
                EXPECT_EQ(w->load()->size(), 1u);
                w->close();
            });
        }
    });
    EXPECT_TRUE(eventually([&] { return text_files_tasks() == tasks && descriptors() <= before + 4; }))
        << "tasks " << tasks << " -> " << text_files_tasks() << ", descriptors " << before << " -> " << descriptors();
}

// RULES 3.13 (DESIGN 1070): read_text_files closes each file when its
// reading ends, so a reading of the disk holds none of the files it read,
// with no collection: N files and 4N, none open after either. On the old
// code each file's reader kept its descriptor until the collector swept it
// (N and 4N open; WatchedFilesClosedLetGoAtOnce's 8 -> 15 descriptors)
TEST(IoFollowups_Tests, ReadTextFilesHoldsNoFileItRead) {
    for (int n : {64, 256}) {
        sgcl_test::TempDir dir("sgcl-read-text-files");
        std::vector<std::string> files;
        for (int i = 0; i < n; ++i) {
            files.push_back(dir.str() + "/f" + std::to_string(i) + ".txt");
            ASSERT_TRUE(io::write_file(string(files.back()), "text"));
        }
        auto tree = io::dir_fs(string(dir.str()));
        ASSERT_TRUE(tree) << tree.error().message();
        const int before = descriptors_among(files);
        off_frame([&] {
            auto read = io::read_text_files(*tree, "*.txt");
            ASSERT_TRUE(read) << read.error().message();
            EXPECT_EQ(read->size(), size_t(n));
        });
        EXPECT_EQ(before, 0) << n << " files";
        EXPECT_EQ(descriptors_among(files), 0) << n << " files read, no collection";
        (void)tree->close();
    }
}

// RULES 3.13 (DESIGN 1070): a watch whose async::go throws (the workers'
// start refused, std::system_error) lets go of what it opened at the throw:
// the stream, the pipe and, without a listing on macOS, the notes of the
// root and its four subdirectories. go queues the task's frame for the
// workers' next start before it throws, and that frame, run then, finds the
// source let go of and ends. On the old code the source was the frame's
// alone: everything stayed open until the workers started again, and then
// for the life of a watch nobody held (until its token's stop)
TEST(IoFollowups_Tests, AWatchWhoseTaskCannotStartLetsGoOfWhatItOpened) {
    sgcl_test::TempDir dir("sgcl-watch-unstarted");
    std::vector<std::string> dirs{dir.str()};
    for (int i = 0; i < 4; ++i) {
        dirs.push_back(dir.str() + "/d" + std::to_string(i));
        ASSERT_EQ(::mkdir(dirs.back().c_str(), 0755), 0);
    }
    const std::vector<std::string> subdirs(dirs.begin() + 1, dirs.end());   // the notes' alone (FSEvents' stream may hold the root)
    async::stop_source stop;   // requested at the end: on the old code the tasks would run on
    async::scheduler::stop();
    async::detail::scheduler_start_test_hook.store(&refuse_thread);
    auto refused = [&](bool listed) {
        try {
            off_frame([&] {
                (void)(listed ? io::watch(string(dir.str()), {.recursive = true}, stop.token())
                              : io::detail::watch_unlisted(string(dir.str()), {.recursive = true}, stop.token()));
            });
        } catch (const std::system_error&) {
            return true;
        }
        return false;
    };
    // a first refused watch: what the runtime opens for good (the
    // reactor's queue, which the notes' registration starts) is open before
    // the count; what stays above it is the watches'
    EXPECT_TRUE(refused(false));
    const int before = descriptors();
    EXPECT_TRUE(refused(false));
    EXPECT_TRUE(refused(true));
    // released at the throw, the workers still stopped (nothing of the
    // library runs; FSEvents' stream ends on the system's queue)
    EXPECT_EQ(descriptors_among(subdirs), 0) << "the notes' descriptors at the throw";
    EXPECT_TRUE(eventually([&] { return descriptors() <= before; })) << "descriptors " << before << " -> " << descriptors() << " with the workers stopped";
    async::detail::scheduler_start_test_hook.store(nullptr);
    (void)async::scheduler::workers();   // the queued frames run: each finds its source let go of
    EXPECT_TRUE(eventually([&] { return descriptors() <= before && descriptors_among(dirs) == 0; }))
        << "descriptors " << before << " -> " << descriptors() << ", on the directories " << descriptors_among(dirs) << " once the workers ran";
    stop.request_stop();
}

// RULES 3.13 (DESIGN 1070 F4): watch_text_files whose start fails lets go
// of what it opened at the throw. Its own async::go refused (the workers
// stopped and refused once its io::watch has started, by its test hook):
// the dir_fs's root descriptor closed and the task counted ended at the
// throw, the workers still stopped; the queued frame, run at their next
// start, ends at its first step; the io::watch under it, whose started task
// holds its source, ends then too (its channel closed at the throw). And
// the io::watch's own start refused: the tree closed at that throw. On the
// old code the frame held the tree and stayed counted until the workers
// started, then waited on the io::watch for good; the dropped tree of the
// second form kept its descriptor until a collection
TEST(IoFollowups_Tests, AWatchedFilesWhoseTaskCannotStartLetsGoOfWhatItOpened) {
    WatchedTree t;
    const std::string root = t.dir.str();
    const int64_t tasks = text_files_tasks();
    const int before = plain_descriptors_of(root);
    async::stop_source stop;   // requested at the end: on the old code the tasks would run on
    int threw = 0;
    io::detail::text_files_watch_started.store(&refuse_after_the_watch);
    off_frame([&] {
        try {
            (void)io::watch_text_files(t.path(), "*.txt", {}, stop.token());
        } catch (const std::system_error&) {
            ++threw;
        }
    });
    io::detail::text_files_watch_started.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_EQ(text_files_tasks(), tasks) << "watch_text_files' task counted at the throw";
    EXPECT_EQ(plain_descriptors_of(root), before) << "the tree's descriptor at the throw, the workers stopped";
    // its io::watch's start refused: the tree closed at that throw too
    off_frame([&] {
        try {
            (void)io::watch_text_files(t.path(), "*.txt", {}, stop.token());
        } catch (const std::system_error&) {
            ++threw;
        }
    });
    EXPECT_EQ(threw, 2);
    EXPECT_EQ(plain_descriptors_of(root), before) << "the tree's descriptor at the io::watch's throw";
    async::detail::scheduler_start_test_hook.store(nullptr);
    (void)async::scheduler::workers();   // the queued frames run and end
    EXPECT_TRUE(eventually([&] {
        return text_files_tasks() == tasks && plain_descriptors_of(root) == before && descriptors_of(root) == before;
    })) << "tasks " << tasks << " -> " << text_files_tasks() << ", the root's descriptors " << before << " -> " << descriptors_of(root)
        << " once the workers ran";
    stop.request_stop();
}

// RULES 3.13 (DESIGN 1070 F5): a follower whose start fails once its file
// is open lets go of the file at once, never at the state's collection:
// refused for want of a wake (no events, poll 0), its watch's start
// refused (the workers stopped, their start refused: async::go throws),
// its own stop task's start refused (no watch: the poll alone). The
// followed file's own descriptors counted, exact; then the workers run the
// queued frames and every stop task ends. On the old code the dropped state
// kept the file open until a collection (1, 1 and 2 descriptors at the three
// checks in its run, 1 left once the workers ran)
TEST(IoFollowups_Tests, AFollowerWhoseStartFailsLetsGoOfItsFile) {
    sgcl_test::TempDir dir("sgcl-follow-unstarted");
    const std::string p = dir.str() + "/app.log";
    ASSERT_TRUE(io::write_file(string(p), "x\n"));
    async::stop_source stop;   // requested at the end
    const int64_t tasks = follow_tasks();
    {
        const WithoutEvents quiet;
        off_frame([&] {
            auto f = io::follow(string(p), {.poll = sgcl::duration::zero()}, stop.token());
            ASSERT_FALSE(f);
            EXPECT_EQ(f.error().code(), std::errc::not_supported);
        });
    }
    EXPECT_EQ(descriptors_of(p), 0) << "the file of a follower refused for want of a wake";
    async::scheduler::stop();
    async::detail::scheduler_start_test_hook.store(&refuse_thread);
    int threw = 0;
    off_frame([&] {
        try {
            (void)io::follow(string(p), {}, stop.token());
        } catch (const std::system_error&) {
            ++threw;
        }
    });
    EXPECT_EQ(threw, 1);
    EXPECT_EQ(descriptors_of(p), 0) << "the file of a follower whose watch's start threw";
    {
        const WithoutEvents quiet;
        off_frame([&] {
            try {
                (void)io::follow(string(p), {}, stop.token());
            } catch (const std::system_error&) {
                ++threw;
            }
        });
    }
    EXPECT_EQ(threw, 2);
    EXPECT_EQ(descriptors_of(p), 0) << "the file of a follower whose stop task's start threw";
    async::detail::scheduler_start_test_hook.store(nullptr);
    (void)async::scheduler::workers();   // the queued frames run: the stop tasks find their stop and end
    EXPECT_TRUE(eventually([&] { return follow_tasks() == tasks && descriptors_of(p) == 0; }))
        << "stop tasks " << tasks << " -> " << follow_tasks() << ", the file's descriptors " << descriptors_of(p);
    stop.request_stop();
}

// P2 and RULES §7 "Boundaries": a result let go of without close() (no stop
// requested either), collected with force_collect(true): its task, watch
// and tree go. The task held the result strongly before, so nothing was
// ever collected and every one of them ran for the life of the process
TEST(IoFollowups_Tests, WatchedFilesDroppedWithoutCloseLetGo) {
    WatchedTree t;
    const int64_t tasks = text_files_tasks();
    const int before = descriptors();
    off_frame([&] {
        for (int i = 0; i < 16; ++i) {
            off_frame([&] {
                auto w = io::watch_text_files(t.path(), "*.txt");
                ASSERT_TRUE(w) << w.error().message();
                EXPECT_EQ(w->load()->size(), 1u);
            });
        }
    });
    EXPECT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        return text_files_tasks() == tasks && descriptors() <= before + 4;
    })) << "tasks " << tasks << " -> " << text_files_tasks() << ", descriptors " << before << " -> " << descriptors();
}

namespace {
    // An object of the program that holds the result, and whose callback
    // (on_error, which the library keeps) holds the object: a cycle
    struct Reloader {
        sgcl::optional<async::watch<sgcl::sorted_map<string, string>>> files;
        int errors = 0;
    };
}

// RULES 11.10 for watch_text_files' result: the program's object holds the
// watch and the watch's link holds the callback, which holds the object.
// Dropped: after force_collect(true) the object and the task are gone
TEST(IoFollowups_Tests, AWatchedFilesCycleThroughTheCallbackIsCollected) {
    WatchedTree t;
    const int64_t tasks = text_files_tasks();
    const int before = descriptors();
    sgcl::weak_ptr<Reloader> gone;
    off_frame([&] {
        sgcl::tracked_ptr<Reloader> r = sgcl::make_tracked<Reloader>();
        io::watched_files_options o;
        o.on_error = [r](const io::error&) { ++r->errors; };
        auto w = io::watch_text_files(t.path(), "*.txt", o);
        ASSERT_TRUE(w) << w.error().message();
        r->files = *w;
        gone = r;
    });
    EXPECT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        return gone.expired() && text_files_tasks() == tasks && descriptors() <= before + 4;
    })) << "alive " << !gone.expired() << ", tasks " << tasks << " -> " << text_files_tasks() << ", descriptors " << before << " -> "
        << descriptors();
}

// A follower stopped by the program's token kept its file open until its
// next read (or its collection): released at the stop now, with no read.
// The followed file's own descriptors are counted (exact: 1, then 0)
TEST(IoFollowups_Tests, AFollowerStoppedByItsTokenLetsGoOfItsFileAtTheStop) {
    sgcl_test::TempDir dir("sgcl-follow-stop");
    const std::string p = dir.str() + "/app.log";
    ASSERT_TRUE(io::write_file(string(p), "x\n"));
    async::stop_source stop;
    auto f = io::follow(string(p), {}, stop.token());
    ASSERT_TRUE(f) << f.error().message();
    EXPECT_EQ(descriptors_of(p), 1);
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return descriptors_of(p) == 0; })) << "the followed file's descriptors: " << descriptors_of(p);
    // a read after the stop is the end
    sgcl::byte b[8];
    auto r = f->read(b);
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 0u);
    // and one let go of with its source, neither stopped nor closed: the
    // state's collection (its destructor's stop) ends the task waiting on
    // the stop, the file closed with it, nothing left
    off_frame([&] {
        async::stop_source s;
        auto g = io::follow(string(p), {}, s.token());
        ASSERT_TRUE(g) << g.error().message();
    });
    EXPECT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        return descriptors_of(p) == 0;
    }));
}

// review D2 of DESIGN 1034: the follower's stop task (follow_stop) counted,
// on the event-free path (the poll alone, so that no stream of the system's
// daemon is made), however the follower ends: let go of with no token, let
// go of as a child of a source the program keeps and never stops, closed (a
// child of that source), stopped by the program's token, closed with no
// token. Eight followers a way, their tasks seen running first; then every
// task ends (closed, stopped: at once; let go of: at the state's collection)
// and the followed file's descriptors are 0
TEST(IoFollowups_Tests, AFollowersStopTaskEndsHoweverTheFollowerEnds) {
    sgcl_test::TempDir dir("sgcl-follow-task");
    const std::string p = dir.str() + "/app.log";
    ASSERT_TRUE(io::write_file(string(p), "x\n"));
    const WithoutEvents quiet;
    constexpr int Followers = 8;
    enum class End { dropped, dropped_child, closed_child, stopped, closed };
    const char* const names[] = {"let go of, no token", "let go of, a child of a live source", "closed, a child of a live source",
                                 "stopped by the token", "closed, no token"};
    async::stop_source program;   // kept, never stopped
    for (End end : {End::dropped, End::dropped_child, End::closed_child, End::stopped, End::closed}) {
        const char* name = names[int(end)];
        const int64_t base = follow_tasks();
        async::stop_source stopping;   // the token of the stopped ones
        off_frame([&] {
            sgcl::vector<io::follower> made;
            for (int i = 0; i < Followers; ++i) {
                auto f = end == End::dropped || end == End::closed ? io::follow(string(p))
                                                                   : io::follow(string(p), {}, end == End::stopped ? stopping.token() : program.token());
                ASSERT_TRUE(f) << name << ": " << f.error().message();
                made.push_back(*f);
            }
            ASSERT_TRUE(eventually([&] { return follow_tasks() == base + Followers; })) << name << ": tasks " << base << " -> " << follow_tasks();
            if (end == End::closed_child || end == End::closed) {
                for (auto& f : made) {
                    f.close();
                }
            }
        });
        if (end == End::stopped) {
            stopping.request_stop();
        }
        EXPECT_TRUE(eventually([&] {
            sgcl::collector::force_collect(true);
            return follow_tasks() == base;
        })) << name << ": tasks " << base << " -> " << follow_tasks();
        EXPECT_TRUE(eventually([&] { return descriptors_of(p) == 0; })) << name << ": the followed file's descriptors " << descriptors_of(p);
    }
    EXPECT_FALSE(program.stop_requested());
}

#endif

// RULES 3.13 (DESIGN 1082 G): read_text closes its file on every way out of
// the reading. A directory with an entry (fstat gives it a size), opened as
// read_text opens a file, refuses the read (EISDIR): the call fails and no
// descriptor of it is left, with no collection, in both forms. On the old
// code the read's error returned without the close: the file left to the
// collector (1 descriptor after each call)
TEST(IoFollowups_Tests, ReadTextClosesItsFileWhenTheReadFails) {
    sgcl_test::TempDir dir("sgcl-read-text-fails");
    const std::string d = dir.str() + "/d";
    ASSERT_EQ(::mkdir(d.c_str(), 0755), 0);
    ASSERT_TRUE(io::write_file(string(d + "/entry.txt"), "an entry: the directory's size not 0"));
    struct stat st;
    ASSERT_EQ(::stat(d.c_str(), &st), 0);
    ASSERT_GT(st.st_size, 0) << "the test's premise: the read path, not the size-0 one";
    off_frame([&] {
        auto r = io::read_text(d);
        EXPECT_FALSE(r);
    });
    EXPECT_EQ(descriptors_of(d), 0) << "read_text";
    off_frame([&] {
        auto r = async::spawn(io::async_read_text(string(d))).wait();
        EXPECT_FALSE(r);
    });
    EXPECT_EQ(descriptors_of(d), 0) << "async_read_text";
}
