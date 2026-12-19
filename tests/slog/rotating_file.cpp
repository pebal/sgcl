//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog::rotating_file: opened for appending (the size of what is there),
// rotated by size before the write that would pass it (no line split,
// every byte in one file, in order), by a cron's times under a manual
// clock, by hand; the names and their order; keep; the gzip of a rotated
// file and its bytes back; reopen after an outside move, at SIGHUP too;
// close and the writes after it; an open that fails; a logger over it;
// eight threads writing through rotations, every line once, whole. The
// audit's io-slog 8, 9, 15: eight threads through rotations with gzip,
// every record in the archives; a rotation that fails (the directory
// read-only, no descriptor for the open) keeps the records and resumes;
// the retention of two logs in one directory, of a log whose name starts
// with a dot, of a file whose gzip was left half done; UTC names. A
// rotation's failure whose stderr line cannot be written (DESIGN 1151). A
// rotation whose gzip and removal cannot be started (the blocking pool
// empty, its thread refused), and their start at the next rotation (DESIGN
// 1495). The rotated files read by gzip(1) and python3's gzip (inventory
// 1273, slog.4).
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <tests/common/refused_start.h>
#include <tests/common/temp_dir.h>
#include <tests/common/waiting_path.h>
#include <sgcl/async.h>
#include <sgcl/compress/gzip.h>

#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
    using namespace std::chrono_literals;

    struct TempDir {
        string path;

        TempDir() : path(io::make_temp_dir(sgcl_test::temp_root_str(), "rotating-*").value()) {}

        ~TempDir() {
            (void)io::remove_all(path);
        }

        string operator/(const char* name) const {
            return io::path::join(path, string(name));
        }
    };

    std::vector<std::string> names(const string& dir) {
        std::vector<std::string> out;
        auto entries = io::read_dir(dir);
        for (auto& e : *entries) {
            out.push_back(std::string(e.name.data(), e.name.size()));
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    std::string text_of(const string& path) {
        auto b = io::read_file(path);
        if (!b) {
            return "<none>";
        }
        std::string_view n(path.data(), path.size());
        if (n.size() > 3 && n.substr(n.size() - 3) == ".gz") {
            auto d = compress::gzip::decompress(*b);
            return std::string(reinterpret_cast<const char*>(d->data()), d->size());
        }
        return std::string(reinterpret_cast<const char*>(b->data()), b->size());
    }

    // Every file of the log, oldest first by the library's own order
    std::string all_text(const string& dir) {
        std::string out;
        std::vector<std::string> ns = names(dir);
        std::vector<std::string> rotated, current;
        for (auto& n : ns) {
            (n == "app.log" ? current : rotated).push_back(n);
        }
        auto key = [](const std::string& n) {
            std::string stamp = n.substr(4, 23);
            size_t k = 0;
            if (n.size() > 27 && n[27] == '-') {
                k = std::stoul(n.substr(28));
            }
            return std::pair(stamp, k);
        };
        std::sort(rotated.begin(), rotated.end(), [&](auto& a, auto& b) { return key(a) < key(b); });
        for (auto& n : rotated) {
            out += text_of(io::path::join(dir, string(n.c_str())));
        }
        for (auto& n : current) {
            out += text_of(io::path::join(dir, string(n.c_str())));
        }
        return out;
    }

    // Until done(), with a hang net (10 s before; 30 s times the
    // sanitizer's slowdown now)
    void wait_for(auto&& done) {
        (void)test_wait::eventually([&] { return bool(done()); });
    }

    // The descriptors open in the process, below its limit (capped at 65536)
    int open_descriptors() {
        struct rlimit l;
        const int top = ::getrlimit(RLIMIT_NOFILE, &l) == 0 && l.rlim_cur < 65536 ? int(l.rlim_cur) : 65536;
        int n = 0;
        for (int fd = 0; fd < top; ++fd) {
            n += ::fcntl(fd, F_GETFD) != -1;
        }
        return n;
    }

    // The tasks ready and not yet run (0 while the workers are stopped: the
    // statistics count a running scheduler's queues)
    size_t queued() {
        auto st = async::scheduler::get_statistics();
        return st.global_queued + st.local_queued;
    }

    std::atomic<int> refused_pool_starts = {0};

    bool refuse_pool_start() noexcept {
        refused_pool_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    // The blocking pool emptied (its threads joined) and the start of a
    // thread of it refused until the end of the scope, as std::thread
    // refuses one in a process at its limit of threads (the pool's test
    // hook): a job that finds no thread is dropped and its go_blocking
    // throws std::system_error. The count of refusals from zero
    class RefusedPoolStart {
    public:
        RefusedPoolStart() {
            async::blocking_pool::stop();
            refused_pool_starts = 0;
            async::detail::blocking_start_test_hook.store(&refuse_pool_start);
        }

        RefusedPoolStart(const RefusedPoolStart&) = delete;
        RefusedPoolStart& operator=(const RefusedPoolStart&) = delete;

        ~RefusedPoolStart() {
            async::detail::blocking_start_test_hook.store(nullptr);
        }
    };

    size_t occurrences(const std::string& text, const std::string& what) {
        size_t n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) {
            ++n;
        }
        return n;
    }

    const std::string Unstarted = "the gzip and the removal of the rotated files could not be started";
}

// Opened for appending: what is there stays, its size counted
TEST(RotatingFile_Test, OpensForAppending) {
    TempDir d;
    ASSERT_TRUE(io::write_file(d / "app.log", string("old\n")));
    auto f = slog::rotating_file::open(d / "app.log");
    ASSERT_TRUE(f);
    EXPECT_EQ(f->size(), 4u);
    EXPECT_EQ(f->path(), d / "app.log");
    ASSERT_TRUE(f->write(string("new\n")));
    EXPECT_EQ(f->size(), 8u);
    EXPECT_EQ(text_of(d / "app.log"), "old\nnew\n");
    auto bad = slog::rotating_file::open(d / "no/such/dir/app.log");
    ASSERT_FALSE(bad);
    EXPECT_TRUE(bad.error().is_not_found());
    // no constructor from a path: open is the one way, its error a value
    static_assert(!std::is_constructible_v<slog::rotating_file, string>);
    static_assert(!std::is_constructible_v<slog::rotating_file, string, slog::rotation>);
    async::scheduler::stop();
}

// By size: rotated before the write that would pass max_size, every line
// in one file, in order; the names
TEST(RotatingFile_Test, BySize) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 100, .keep = 0}).value();
    std::string want;
    for (int i : range(50)) {
        std::string line = "line " + std::to_string(i) + " xxxxxxxxxx\n";   // 17 or 18 bytes
        want += line;
        ASSERT_TRUE(f.write(string(line.c_str())));
        EXPECT_LE(f.size(), 100u);
    }
    std::vector<std::string> ns = names(d.path);
    EXPECT_GE(ns.size(), 9u);
    for (auto& n : ns) {
        if (n == "app.log") {
            continue;
        }
        EXPECT_EQ(n.substr(0, 4), "app-");
        EXPECT_EQ(n.substr(n.size() - 4), ".log");
        EXPECT_EQ(n[8], '-');
        EXPECT_EQ(n[14], 'T');
        EXPECT_EQ(n[23], '.');
        auto info = io::stat(io::path::join(d.path, string(n.c_str())));
        EXPECT_LE(info->size, 100u);
    }
    EXPECT_EQ(all_text(d.path), want);
    // a line longer than the limit goes alone
    std::string big(300, 'z');
    ASSERT_TRUE(f.write(string(big.c_str())));
    EXPECT_EQ(f.size(), 300u);
    ASSERT_TRUE(f.write(string("after\n")));
    EXPECT_EQ(text_of(d / "app.log"), "after\n");
    async::scheduler::stop();
}

// keep: the oldest removed; compress: gzipped, the bytes back
TEST(RotatingFile_Test, KeepAndCompress) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 50, .keep = 3, .compress = true}).value();
    std::string want;
    for (int i : range(40)) {
        std::string line = "entry " + std::to_string(i) + "\n";
        want += line;
        ASSERT_TRUE(f.write(string(line.c_str())));
    }
    ASSERT_TRUE(f.rotate());
    wait_for([&] {
        auto ns = names(d.path);
        return ns.size() == 4 && std::all_of(ns.begin(), ns.end(), [](auto& n) { return n == "app.log" || n.ends_with(".log.gz"); });
    });
    std::vector<std::string> ns = names(d.path);
    ASSERT_EQ(ns.size(), 4u);   // three rotated and the current
    std::string kept = all_text(d.path);
    EXPECT_TRUE(want.ends_with(kept));   // the newest three files: the end of what was written
    EXPECT_GT(kept.size(), 0u);
    EXPECT_EQ(text_of(d / "app.log"), "");
    async::scheduler::stop();
}

// By a cron's times, under a manual clock that moves the wall clock too
TEST(RotatingFile_Test, ByCron) {
    TempDir d;
    async::manual_clock clock;
    clock.install();
    int64_t s = time::now().unix_seconds();
    clock.advance(std::chrono::seconds(60 - s % 60 + 1));   // a second into a minute: the steps below stay where they say
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 0, .at = time::cron("* * * * *", time::zone::utc()), .keep = 0}).value();
    ASSERT_TRUE(f.write(string("first\n")));
    ASSERT_TRUE(f.write(string("still first\n")));
    EXPECT_EQ(names(d.path).size(), 1u);
    clock.advance(60s);
    ASSERT_TRUE(f.write(string("second\n")));
    EXPECT_EQ(names(d.path).size(), 2u);
    EXPECT_EQ(text_of(d / "app.log"), "second\n");
    clock.advance(10s);
    ASSERT_TRUE(f.write(string("same minute\n")));
    clock.advance(60s);
    ASSERT_TRUE(f.write(string("third\n")));
    EXPECT_EQ(names(d.path).size(), 3u);
    EXPECT_EQ(all_text(d.path), "first\nstill first\nsecond\nsame minute\nthird\n");
    clock.uninstall();
    async::scheduler::stop();
}

// reopen after an outside move; close and the writes after it
TEST(RotatingFile_Test, ReopenAndClose) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 0}).value();
    ASSERT_TRUE(f.write(string("before\n")));
    ASSERT_TRUE(io::rename(d / "app.log", d / "moved.log"));
    ASSERT_TRUE(f.write(string("still the moved one\n")));   // the descriptor goes on
    ASSERT_TRUE(f.reopen());
    EXPECT_EQ(f.size(), 0u);
    ASSERT_TRUE(f.write(string("after\n")));
    EXPECT_EQ(text_of(d / "moved.log"), "before\nstill the moved one\n");
    EXPECT_EQ(text_of(d / "app.log"), "after\n");
    ASSERT_TRUE(f.close());
    ASSERT_TRUE(f.close());   // a second does nothing
    auto w = f.write(string("late\n"));
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_closed());
    EXPECT_FALSE(f.rotate());
    EXPECT_FALSE(f.reopen());
    slog::rotating_file g = f;
    EXPECT_TRUE(g == f);
    async::scheduler::stop();
}

// SIGHUP reopens the path
TEST(RotatingFile_Test, Sighup) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 0, .reopen_on_sighup = true}).value();
    ASSERT_TRUE(f.write(string("one\n")));
    ASSERT_TRUE(io::rename(d / "app.log", d / "app.log.1"));
    std::raise(SIGHUP);   // the handler in place since open
    wait_for([&] { return io::exists(d / "app.log"); });
    ASSERT_TRUE(io::exists(d / "app.log"));
    ASSERT_TRUE(f.write(string("two\n")));
    EXPECT_EQ(text_of(d / "app.log"), "two\n");
    EXPECT_EQ(text_of(d / "app.log.1"), "one\n");
    ASSERT_TRUE(f.close());
    async::reset_signals({SIGHUP});
    async::scheduler::stop();
}

// open is noexcept and starts the SIGHUP watch's task (DESIGN 1130): where the
// workers cannot start (rule 5 of async: std::system_error to a waker that is
// not quiet), the start threw through the noexcept and ended the program; now
// open returns and the watch is queued for the workers' next start, where a
// SIGHUP reopens the path as before
TEST(RotatingFile_Test, OpenWhereTheWorkersCannotStartQueuesTheWatch) {
    TempDir d;
    std::optional<slog::rotating_file> f;
    {
        sgcl_test::RefusedStart refused;
        auto o = slog::rotating_file::open(d / "app.log", {.max_size = 0, .reopen_on_sighup = true});
        ASSERT_TRUE(o) << o.error().message();
        f.emplace(*o);
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "open started nothing: the case was not reached";
    }
    (void)async::scheduler::workers();   // the next start: the queued watch runs
    ASSERT_TRUE(f->write(string("one\n")));
    ASSERT_TRUE(io::rename(d / "app.log", d / "app.log.1"));
    std::raise(SIGHUP);
    wait_for([&] { return io::exists(d / "app.log"); });
    ASSERT_TRUE(io::exists(d / "app.log"));
    ASSERT_TRUE(f->close());
    async::reset_signals({SIGHUP});
    async::scheduler::stop();
}

// DESIGN 1139: open with reopen_on_sighup where the signals' pipe cannot
// be made (the process out of descriptors, the log file given the last
// one). async::signals throws std::system_error there, which left the
// noexcept open and ended the program; open answers it through its
// expected now, the file it opened closed, no handler of SIGHUP installed
// and no watch task made. The option off is unchanged in the same state,
// and an open after the refused one starts the signals and its watch.
// Every way out, a failed ASSERT's included, closes the files the test
// opened and gives back SIGHUP's registrations and the workers: before, a
// failure after an open with the watch left the file, its registration and
// the started workers to the tests after it (the review of DESIGN 1139;
// DESIGN 1146)
TEST(RotatingFile_Test, OpenWhoseSignalsCannotStartFailsAndLeavesNothing) {
    TempDir d;   // removed after the guard below has closed the files in it
    struct LeaveNothing {
        std::optional<slog::rotating_file> refused;   // the open that is to fail, where it did not
        std::optional<slog::rotating_file> second;
        ~LeaveNothing() {
            if (refused) {
                (void)refused->close();
            }
            if (second) {
                (void)second->close();
            }
            async::reset_signals({SIGHUP});
            async::scheduler::stop();
        }
    } leave;
    async::detail::signals_instance().stop();   // an earlier test's thread and pipe gone: this registration makes them
    async::scheduler::stop();                   // no worker: a watch task made would start them, or be queued
    (void)time::now();                          // the zone loaded before the descriptors run out
    struct sigaction before = {};
    ASSERT_EQ(::sigaction(SIGHUP, nullptr, &before), 0);
    struct rlimit old;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    std::vector<int> fds;
    struct rlimit low = old;
    low.rlim_cur = 512;
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &low), 0);
    for (;;) {
        int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            break;
        }
        fds.push_back(fd);
    }
    if (fds.empty()) {   // every descriptor below the limit in use before the test: none to free
        ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &old), 0);
        GTEST_SKIP() << "no descriptor free below 512: the case of one free descriptor cannot be made";
    }
    ::close(fds.back());   // one descriptor free: the log file's; the pipe's two refused
    fds.pop_back();
    auto plain = slog::rotating_file::open(d / "plain.log", {.max_size = 0});   // the option off: the signals not asked for
    const bool plain_closed = plain && plain->close();
    auto o = slog::rotating_file::open(d / "app.log", {.max_size = 0, .reopen_on_sighup = true});   // on the old library the program ends here
    if (o) {
        leave.refused.emplace(*o);
    }
    const int spare = ::open("/dev/null", O_RDONLY | O_CLOEXEC);   // the one descriptor back: open let go of the file it opened
    if (spare >= 0) {
        ::close(spare);
    }
    for (int fd : fds) {
        ::close(fd);
    }
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &old), 0);
    ASSERT_TRUE(plain) << plain.error().message();
    EXPECT_TRUE(plain_closed);
    ASSERT_FALSE(o) << "the open with the watch succeeded: the case was not reached";
    EXPECT_EQ(o.error().code(), std::errc::too_many_files_open) << o.error().message();
    EXPECT_EQ(o.error().op(), "signals");
    EXPECT_EQ(o.error().path(), d / "app.log");
    EXPECT_GE(spare, 0) << "a descriptor left open: the log file's, or a half of the signals' pipe";
    struct sigaction after = {};
    ASSERT_EQ(::sigaction(SIGHUP, nullptr, &after), 0);
    EXPECT_TRUE(after.sa_handler == before.sa_handler) << "a handler of SIGHUP left installed";
    auto st = async::scheduler::get_statistics();
    EXPECT_EQ(st.workers, 0u) << "a watch task made: it started the workers";
    EXPECT_EQ(st.global_queued + st.local_queued, 0u) << "a watch task made and queued";
    auto f = slog::rotating_file::open(d / "app.log", {.max_size = 0, .reopen_on_sighup = true});   // a second open: the signals start now
    ASSERT_TRUE(f) << f.error().message();
    leave.second.emplace(*f);
    ASSERT_TRUE(f->write(string("one\n")));
    ASSERT_TRUE(io::rename(d / "app.log", d / "app.log.1"));
    std::raise(SIGHUP);
    wait_for([&] { return io::exists(d / "app.log"); });
    ASSERT_TRUE(io::exists(d / "app.log")) << "the watch of the second open never reopened the file";
    ASSERT_TRUE(f->close());
}

// DESIGN 1139, the review's D1: the SIGHUP registration of a file opened
// with reopen_on_sighup is forgotten at its close (before close returns)
// and, for a file let go of without close, by its watch at the first
// SIGHUP after its state is gone; the last one gives SIGHUP back the
// disposition it had. Before, the registration (a root and the channel's
// state) and the handler stayed for the process's life
TEST(RotatingFile_Test, CloseForgetsItsSighupRegistration) {
    TempDir d;
    auto& signals = async::detail::signals_instance();
    async::reset_signals({SIGHUP});   // an earlier test's registrations gone: SIGHUP's own disposition
    struct sigaction before = {};
    ASSERT_EQ(::sigaction(SIGHUP, nullptr, &before), 0);
    ASSERT_EQ(signals.registered(SIGHUP), 0u);
    auto a = slog::rotating_file::open(d / "a.log", {.max_size = 0, .reopen_on_sighup = true});
    auto b = slog::rotating_file::open(d / "b.log", {.max_size = 0, .reopen_on_sighup = true});
    ASSERT_TRUE(a && b);
    EXPECT_EQ(signals.registered(SIGHUP), 2u);
    ASSERT_TRUE(a->close());
    EXPECT_EQ(signals.registered(SIGHUP), 1u) << "close kept its registration";
    ASSERT_TRUE(b->write(string("one\n")));   // b's watch still there: it reopens at SIGHUP
    ASSERT_TRUE(io::rename(d / "b.log", d / "b.log.1"));
    std::raise(SIGHUP);
    wait_for([&] { return io::exists(d / "b.log"); });
    ASSERT_TRUE(io::exists(d / "b.log"));
    ASSERT_TRUE(b->close());
    EXPECT_EQ(signals.registered(SIGHUP), 0u) << "the last close kept its registration";
    struct sigaction after = {};
    ASSERT_EQ(::sigaction(SIGHUP, nullptr, &after), 0);
    EXPECT_TRUE(after.sa_handler == before.sa_handler) << "the handler of SIGHUP left after the last file closed";
    off_frame([&] {   // a file let go of without close: its state collected, then its watch's end at the next SIGHUP
        auto c = slog::rotating_file::open(d / "c.log", {.max_size = 0, .reopen_on_sighup = true});
        ASSERT_TRUE(c);
    });
    EXPECT_EQ(signals.registered(SIGHUP), 1u);
    settle_heap();
    std::raise(SIGHUP);
    wait_for([&] { return signals.registered(SIGHUP) == 0; });
    EXPECT_EQ(signals.registered(SIGHUP), 0u) << "the watch of a file let go of kept its registration";
    ASSERT_EQ(::sigaction(SIGHUP, nullptr, &after), 0);
    EXPECT_TRUE(after.sa_handler == before.sa_handler) << "the handler of SIGHUP left after the last watch ended";
    async::scheduler::stop();
}

// DESIGN 1139, round 3: close stops the SIGHUP watch, a wake of its task
// suspended in its select. Where the workers cannot start, that wake threw
// std::system_error out of close (rule 5 of async), its page saying
// "Exceptions: None", before the file was closed: the descriptor stayed
// open. close is noexcept now and its stop quiet: it returns, the file
// closed and the registration forgotten, and the watch, queued (rule 5),
// ends at the workers' next start, its select's stop branch: after the
// start the queues empty (the frame's end itself has no window from here)
TEST(RotatingFile_Test, CloseWhereTheWorkersCannotStartClosesTheFile) {
    TempDir d;
    auto& signals = async::detail::signals_instance();
    async::reset_signals({SIGHUP});   // an earlier test's registrations gone
    auto f = slog::rotating_file::open(d / "app.log", {.max_size = 0, .reopen_on_sighup = true});
    ASSERT_TRUE(f) << f.error().message();
    ASSERT_TRUE(io::rename(d / "app.log", d / "app.log.1"));   // a first round of the watch: it has run and waits in its select again
    std::raise(SIGHUP);
    wait_for([&] { return io::exists(d / "app.log"); });
    ASSERT_TRUE(io::exists(d / "app.log"));
    ASSERT_EQ(signals.registered(SIGHUP), 1u);
    io::file current = slog::detail::RotatingAccess::current(*f);
    bool threw = false;
    int open_before = 0;
    {
        sgcl_test::RefusedStart refused;   // the workers joined: the reopen's step done, the watch suspended
        open_before = open_descriptors();
        try {
            EXPECT_TRUE(f->close());
        } catch (const std::system_error& e) {   // the old library: close threw, the file still open
            threw = true;
            ADD_FAILURE() << "close threw: " << e.what();
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the stop woke nothing: the case was not reached";
    }
    EXPECT_FALSE(threw);
    EXPECT_TRUE(current.is_closed()) << "the file left open";
    EXPECT_EQ(open_descriptors(), open_before - 1) << "the file's descriptor left open";
    EXPECT_EQ(signals.registered(SIGHUP), 0u) << "the registration kept";
    EXPECT_FALSE(f->write(string("late\n"))) << "a write after close";
    EXPECT_GE(async::scheduler::workers(), 1u);   // the next start: the queued watch runs and ends
    wait_for([&] { return queued() == 0; });
    EXPECT_EQ(queued(), 0u) << "the queued watch never ran";
    async::reset_signals({SIGHUP});
    async::scheduler::stop();
}

// DESIGN 1139, the review's D1: open and close with reopen_on_sighup keep
// nothing per cycle. Before, each open's registration stayed in the
// signals' table: its root_ptr word in the vector of SIGHUP's channels
// (8 bytes, the vector doubling: 12.3 bytes a cycle of unmanaged peak,
// measured on 835d19351),
// and the root's cell and the channel's state in managed memory. The
// unmanaged memory of this thread is what tells it: everything managed a
// cycle makes is counted as allocated whether it is kept or not (the
// meter's managed peak is its total), so the bound is on the unmanaged
// peak, below the one word a kept registration costs: 4 bytes a cycle.
// Each measured call starts with no registration of SIGHUP (gen resets
// them, unmeasured): a table kept across the repeats would grow inside a
// capacity the vector already has, and the least of them would show 0.
// The unmanaged total of a cycle is the signals' table's two map nodes
// (the channels and the saved disposition of SIGHUP) and the vector's
// buffer, made at the open and freed at the close: measured 144 bytes a
// cycle in three allocations, a peak of 144 bytes at n and at 4n; the
// bound 256
TEST(RotatingFile_Test, OpenAndCloseWithTheWatchKeepNothing) {
    TempDir d;
    async::reset_signals({SIGHUP});
    const string path = d / "app.log";
    EXPECT_MEMORY_LINEAR([](size_t n) {
                             async::reset_signals({SIGHUP});   // not measured: every measured call starts from no registration, so what its cycles keep is its own peak
                             return n;
                         },
                         [&](size_t n) {
                             for (size_t i = 0; i < n; ++i) {
                                 auto f = slog::rotating_file::open(path, {.max_size = 0, .reopen_on_sighup = true});
                                 if (f) {
                                     (void)f->close();
                                 }
                             }
                             return n;
                         },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 4, .allocated_per_unit = 256, .which = memory_linearity::memory::unmanaged});
    EXPECT_EQ(async::detail::signals_instance().registered(SIGHUP), 0u);
    async::reset_signals({SIGHUP});
    async::scheduler::stop();
}

// A logger over it
TEST(RotatingFile_Test, UnderALogger) {
    TempDir d;
    slog::rotating_file out = slog::rotating_file::open(d / "app.log", {.max_size = 200, .keep = 0}).value();
    slog::logger log(slog::options{.out = out, .json = true});
    for (int i : range(20)) {
        log.info("tick", "i", i);
    }
    std::string text = all_text(d.path);
    size_t lines = std::count(text.begin(), text.end(), '\n');
    EXPECT_EQ(lines, 20u);
    EXPECT_NE(text.find("\"i\":19"), std::string::npos);
    EXPECT_GE(names(d.path).size(), 5u);
    async::scheduler::stop();
}

// Eight threads writing through rotations: every line once, whole
TEST(RotatingFile_Test, ManyThreads) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 4096, .keep = 0}).value();
    std::vector<std::thread> ts;
    std::atomic<int> failures{0};
    for (int t : range(8)) {
        ts.emplace_back([&, t] {
            slog::rotating_file mine = f;   // on this thread's stack
            for (int i : range(500)) {
                std::string line = "t" + std::to_string(t) + " i" + std::to_string(i) + "\n";
                if (!mine.write(string(line.c_str()))) {
                    ++failures;
                }
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(failures.load(), 0);
    std::string text = all_text(d.path);
    std::map<std::string, int> seen;
    size_t start = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            ++seen[text.substr(start, i - start)];
            start = i + 1;
        }
    }
    EXPECT_EQ(seen.size(), 4000u);
    for (auto& [line, n] : seen) {
        ASSERT_EQ(n, 1) << line;
        ASSERT_EQ(line[0], 't');
    }
    EXPECT_GT(names(d.path).size(), 5u);
    async::scheduler::stop();
}

// Audit io-slog 8: with compress, a write of a thread that took the file
// before a rotation and wrote after the gzip had read it went with the
// plain file the gzip removed. Eight threads, 10^5 records each, a rotation
// every few hundred: every record in the archives, once
TEST(RotatingFile_Test, CompressLosesNoRecord) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 16384, .keep = 0, .compress = true}).value();
    constexpr int Threads = 8;
    constexpr int Records = 100000;
    std::vector<std::thread> ts;
    std::atomic<int> failures{0};
    for (int t : range(Threads)) {
        ts.emplace_back([&, t] {
            slog::rotating_file mine = f;
            for (int i : range(Records)) {
                std::string line = "t" + std::to_string(t) + " i" + std::to_string(i) + "\n";
                if (!mine.write(string(line.c_str()))) {
                    ++failures;
                }
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(failures.load(), 0);
    ASSERT_TRUE(f.rotate());   // the last records rotated too, then all gzipped
    wait_for([&] {
        auto ns = names(d.path);
        return std::all_of(ns.begin(), ns.end(), [](auto& n) { return n == "app.log" || n.ends_with(".log.gz"); });
    });
    std::this_thread::sleep_for(50ms);
    std::string text = all_text(d.path);
    std::vector<int> next(Threads, 0);
    size_t lines = 0;
    bool in_order = true;
    size_t start = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            std::string line = text.substr(start, i - start);
            start = i + 1;
            ++lines;
            size_t sp = line.find(" i");
            ASSERT_NE(sp, std::string::npos) << line;
            int t = std::stoi(line.substr(1, sp - 1));
            int n = std::stoi(line.substr(sp + 2));
            ASSERT_GE(t, 0);
            ASSERT_LT(t, Threads);
            in_order = in_order && n >= next[t];   // a thread's records in order across the files
            next[t] = n + 1;
        }
    }
    EXPECT_EQ(lines, size_t(Threads) * Records);
    EXPECT_TRUE(in_order);
    EXPECT_GT(names(d.path).size(), 20u);
    async::scheduler::stop();
}

// Audit io-slog 9, the rename refused: the directory read-only. Every
// record still written, to the file there is; the rotation resumes once
// the directory can be written again
TEST(RotatingFile_Test, FailedRenameKeepsRecords) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes a read-only directory";
    }
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 1024, .keep = 0}).value();
    std::string want;
    std::string line(200, 'a');
    line.back() = '\n';
    ASSERT_TRUE(f.write(string(line.c_str())));
    want += line;
    ASSERT_EQ(::chmod(d.path.c_str(), 0555), 0);
    for (int i : range(10)) {
        (void)i;
        auto w = f.write(string(line.c_str()));   // past 1024 from the fifth on: the rotation refused
        EXPECT_TRUE(w);
        want += line;
    }
    ASSERT_EQ(::chmod(d.path.c_str(), 0755), 0);
    EXPECT_EQ(names(d.path).size(), 1u);
    EXPECT_EQ(text_of(d / "app.log"), want);
    EXPECT_EQ(f.size(), want.size());
    ASSERT_TRUE(f.write(string("after\n")));   // rotated now
    EXPECT_EQ(names(d.path).size(), 2u);
    EXPECT_EQ(text_of(d / "app.log"), "after\n");
    EXPECT_EQ(all_text(d.path), want + "after\n");
    async::scheduler::stop();
}

// A rotation's failure said on stderr where stderr's write waits on the
// reactor (descriptor 2 WaitingPath's: a socket on macOS, a FIFO on Linux,
// non-blocking, its buffer full) and the reactor's thread cannot be made: the line dropped,
// the record written. rotation_failed is noexcept, and the throw ended the
// program (DESIGN 1151). In a child of its own (a death test's, the
// threadsafe style: the binary run again for this test alone), whose
// io::stderr is first used there, over the waiting path. Exit codes: 0 the
// record written past a refused start, 2 no start refused (the case not
// reached), 3 the waiting path not made, 4 the write failed
TEST(RotatingFile_Test, AFailedRotationWhoseLineCannotBeWrittenKeepsTheRecord) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes a read-only directory";
    }
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            int code = 0;
            {
                TempDir d;
                slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 100, .keep = 0}).value();
                std::string line(80, 'a');
                line.back() = '\n';
                (void)f.write(string(line.c_str()));
                sgcl_test::WaitingPath waits(std::filesystem::path(std::string(d.path.as_string_view())));
                if (!waits.ok() || ::dup2(waits.fd(), 2) < 0) {
                    std::_Exit(3);
                }
                (void)waits.fill();
                ::fcntl(2, F_SETFL, ::fcntl(2, F_GETFL) | O_NONBLOCK);   // served by the reactor
                ::chmod(d.path.c_str(), 0555);
                {
                    sgcl_test::RefusedReactorStart no_reactor;
                    auto w = f.write(string(line.c_str()));   // past 100: the rotation refused, said on stderr
                    code = !w ? 4 : sgcl_test::refused_starts.load() == 0 ? 2 : 0;
                }
                ::chmod(d.path.c_str(), 0755);
                (void)f.close();
            }
            std::_Exit(code);
        },
        testing::ExitedWithCode(0), "");
}

// A rotation whose work after it (the gzip, the removal past keep) cannot
// start, the blocking pool empty and its thread refused: the record is
// written, the refusal said on stderr, the program goes on. On the base
// start_maintenance (noexcept) let go_blocking's std::system_error out and
// the program ended at the write (DESIGN 1495). In a child of its own (a
// death test's, the threadsafe style: the binary run again for this test
// alone, its pool never started). Exit codes: 0 the record written past a
// refused start, 2 no start refused (the case not reached), 4 the write
// failed
TEST(RotatingFile_Test, ARotationWhoseMaintenanceCannotStartKeepsTheProgram) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            int code = 0;
            {
                TempDir d;
                slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 100, .keep = 1, .compress = true}).value();
                std::string line(80, 'a');
                line.back() = '\n';
                (void)f.write(string(line.c_str()));
                {
                    RefusedPoolStart no_pool;
                    auto w = f.write(string(line.c_str()));   // past 100: rotated, the work's start refused
                    code = !w ? 4 : refused_pool_starts.load() == 0 ? 2 : 0;
                }
                (void)f.close();
            }
            std::_Exit(code);
        },
        testing::ExitedWithCode(0), Unstarted);
}

// After refused starts the next rotation starts the work: every rotated
// file gzipped and those past keep removed, as the options say; the
// refusal said once on stderr however many rotations meet it, and again
// after a start went through. A rotation that asks for no work (keep 0, no
// gzip) starts no job and says nothing
TEST(RotatingFile_Test, AMaintenanceThatCouldNotStartRunsAtTheNextRotation) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 0, .keep = 2, .compress = true}).value();
    std::string err;
    {
        RefusedPoolStart no_pool;
        testing::internal::CaptureStderr();
        for (int i : range(4)) {
            ASSERT_TRUE(f.write(string(("before " + std::to_string(i) + "\n").c_str())));
            ASSERT_TRUE(f.rotate());   // the job's start refused: the flag given back
        }
        err = testing::internal::GetCapturedStderr();
        EXPECT_EQ(refused_pool_starts.load(), 4);   // each rotation tried the start again
        EXPECT_EQ(async::blocking_pool::get_statistics().threads, 0u);
    }
    EXPECT_EQ(occurrences(err, Unstarted), 1u) << err;
    std::vector<std::string> ns = names(d.path);
    EXPECT_EQ(ns.size(), 5u);   // four rotated files, none gzipped or removed, and the current
    EXPECT_EQ(std::count_if(ns.begin(), ns.end(), [](auto& n) { return n.ends_with(".gz"); }), 0);
    EXPECT_EQ(all_text(d.path), "before 0\nbefore 1\nbefore 2\nbefore 3\n");
    ASSERT_TRUE(f.write(string("after\n")));
    ASSERT_TRUE(f.rotate());   // the pool starts: the job takes every rotated file there is
    wait_for([&] {
        auto now = names(d.path);
        return now.size() == 3 && std::all_of(now.begin(), now.end(), [](auto& n) { return n == "app.log" || n.ends_with(".log.gz"); });
    });
    ns = names(d.path);
    ASSERT_EQ(ns.size(), 3u);   // the newest two rotated, gzipped, and the current
    EXPECT_EQ(all_text(d.path), "before 3\nafter\n");
    EXPECT_EQ(text_of(d / "app.log"), "");
    async::blocking_pool::wait_idle();
    // said again after a start went through and another was refused
    {
        RefusedPoolStart no_pool;
        testing::internal::CaptureStderr();
        ASSERT_TRUE(f.write(string("again\n")));
        ASSERT_TRUE(f.rotate());
        err = testing::internal::GetCapturedStderr();
        EXPECT_EQ(refused_pool_starts.load(), 1);
    }
    EXPECT_EQ(occurrences(err, Unstarted), 1u) << err;
    ASSERT_TRUE(f.close());
    // no work asked: no job, so nothing to refuse or to say
    slog::rotating_file g = slog::rotating_file::open(d / "plain.log", {.max_size = 0, .keep = 0}).value();
    {
        RefusedPoolStart no_pool;
        testing::internal::CaptureStderr();
        ASSERT_TRUE(g.write(string("one\n")));
        ASSERT_TRUE(g.rotate());
        err = testing::internal::GetCapturedStderr();
        EXPECT_EQ(refused_pool_starts.load(), 0);
    }
    EXPECT_EQ(occurrences(err, Unstarted), 0u) << err;
    ASSERT_TRUE(g.close());
    async::scheduler::stop();
}

// Audit io-slog 9, the rename made and the open refused (no descriptor
// left): the records go on into the renamed file, and the next rotation
// opens the path instead of renaming a path that is gone (before, every
// write from then on failed)
TEST(RotatingFile_Test, FailedOpenResumes) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 100, .keep = 0}).value();
    ASSERT_TRUE(f.write(string("first line of the first file, some forty\n")));
    ASSERT_TRUE(f.write(string("second line of the first file, forty more\n")));
    (void)time::now();   // the zone loaded before the descriptors run out
    struct rlimit old;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    std::vector<int> fds;
    struct rlimit low = old;
    low.rlim_cur = 512;
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &low), 0);
    for (;;) {
        int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            break;
        }
        fds.push_back(fd);
    }
    auto a = f.write(string("third, past 100: renamed, the open refused\n"));
    auto b = f.write(string("fourth, the open refused again\n"));
    for (int fd : fds) {
        ::close(fd);
    }
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &old), 0);
    EXPECT_TRUE(a);
    EXPECT_TRUE(b);
    EXPECT_FALSE(io::exists(d / "app.log"));   // renamed, not opened again yet
    ASSERT_TRUE(f.write(string("fifth: the path opened\n")));
    EXPECT_EQ(text_of(d / "app.log"), "fifth: the path opened\n");
    ASSERT_TRUE(f.write(string("sixth\n")));
    EXPECT_EQ(text_of(d / "app.log"), "fifth: the path opened\nsixth\n");
    EXPECT_EQ(names(d.path).size(), 2u);   // one rotated file: the path was never renamed twice
    EXPECT_EQ(all_text(d.path),
              "first line of the first file, some forty\nsecond line of the first file, forty more\n"
              "third, past 100: renamed, the open refused\nfourth, the open refused again\n"
              "fifth: the path opened\nsixth\n");
    async::scheduler::stop();
}

// Audit io-slog 15 (a): two logs in one directory, app and app.log, keep
// 1 each: each keeps its own rotated file; before, app's retention took
// app.log's files for its own and removed them
TEST(RotatingFile_Test, RetentionOfTwoLogs) {
    TempDir d;
    slog::rotating_file a = slog::rotating_file::open(d / "app.log", {.keep = 1}).value();
    slog::rotating_file b = slog::rotating_file::open(d / "app", {.keep = 1}).value();
    auto count = [&](bool log) {
        size_t n = 0;
        for (auto& name : names(d.path)) {
            if (name.starts_with("app-") && name.ends_with(".log") == log) {
                ++n;
            }
        }
        return n;
    };
    for (int i : range(3)) {
        (void)i;
        ASSERT_TRUE(a.write(string("a\n")));
        ASSERT_TRUE(a.rotate());
    }
    wait_for([&] { return count(true) == 1; });
    EXPECT_EQ(count(true), 1u);
    for (int i : range(3)) {
        (void)i;
        ASSERT_TRUE(b.write(string("b\n")));
        ASSERT_TRUE(b.rotate());
    }
    wait_for([&] { return count(false) == 1; });
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(count(false), 1u);
    EXPECT_EQ(count(true), 1u);   // app.log's own, still there
    EXPECT_EQ(names(d.path).size(), 4u);
    async::scheduler::stop();
}

// Audit io-slog 15 (b): a log whose name starts with a dot has no
// extension: its rotated files are .app-<time>, and keep holds (before,
// the dot was taken for the extension, the files were named -<time>.app
// and none was ever removed)
TEST(RotatingFile_Test, RetentionOfADotName) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / ".app", {.keep = 1}).value();
    for (int i : range(3)) {
        (void)i;
        ASSERT_TRUE(f.write(string("x\n")));
        ASSERT_TRUE(f.rotate());
    }
    wait_for([&] { return names(d.path).size() == 2; });
    std::vector<std::string> ns = names(d.path);
    ASSERT_EQ(ns.size(), 2u);
    EXPECT_EQ(ns[0], ".app");
    EXPECT_TRUE(ns[1].starts_with(".app-")) << ns[1];
    EXPECT_GE(ns[1].size(), 5u + 23) << ns[1];
    EXPECT_EQ(ns[1][5 + 10], 'T') << ns[1];
    async::scheduler::stop();
}

// Audit io-slog 15 (c): a file whose gzip was left half done (name and
// name.gz both there) counts once toward keep, and goes with both names
TEST(RotatingFile_Test, RetentionOfAHalfDoneGzip) {
    TempDir d;
    ASSERT_TRUE(io::write_file(d / "app-2020-01-01T00-00-00.000.log", string("one\n")));
    ASSERT_TRUE(io::write_file(d / "app-2020-01-01T00-00-00.000.log.gz", string("half")));
    ASSERT_TRUE(io::write_file(d / "app-2020-01-02T00-00-00.000.log", string("two\n")));
    ASSERT_TRUE(io::write_file(d / "app-2020-01-02T00-00-00.000.zip", string("not the log's")));
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.keep = 3}).value();
    ASSERT_TRUE(f.write(string("three\n")));
    ASSERT_TRUE(f.rotate());
    std::this_thread::sleep_for(200ms);   // the job done: three rotated logs kept, nothing removed
    EXPECT_EQ(names(d.path).size(), 6u);
    ASSERT_TRUE(f.write(string("four\n")));
    ASSERT_TRUE(f.rotate());
    wait_for([&] { return !io::exists(d / "app-2020-01-01T00-00-00.000.log") && !io::exists(d / "app-2020-01-01T00-00-00.000.log.gz"); });
    EXPECT_FALSE(io::exists(d / "app-2020-01-01T00-00-00.000.log"));
    EXPECT_FALSE(io::exists(d / "app-2020-01-01T00-00-00.000.log.gz"));
    EXPECT_TRUE(io::exists(d / "app-2020-01-02T00-00-00.000.log"));
    EXPECT_TRUE(io::exists(d / "app-2020-01-02T00-00-00.000.zip"));
    EXPECT_EQ(names(d.path).size(), 5u);
    async::scheduler::stop();
}

// Audit io-slog 15 (d): the time in a rotated file's name is UTC (a local
// time set back in the autumn sorted a newer file before an older one)
TEST(RotatingFile_Test, NamesInUtc) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.keep = 0}).value();
    auto stamp = [] {
        time::datetime u = time::now().in(time::zone::utc());
        char buf[40];
        std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d-%02d", u.year(), int(u.month()), u.day(), u.hour(), u.minute());
        return std::string(buf);
    };
    std::string before = stamp();
    ASSERT_TRUE(f.write(string("x\n")));
    ASSERT_TRUE(f.rotate());
    std::string after = stamp();
    std::vector<std::string> ns = names(d.path);
    ASSERT_EQ(ns.size(), 2u);
    // sorted, the rotated name comes first: '-' (0x2D) before '.' (0x2E)
    const std::string& rotated = ns[0] == "app.log" ? ns[1] : ns[0];
    ASSERT_TRUE(rotated.starts_with("app-")) << rotated;
    std::string minute = rotated.substr(4, 16);
    EXPECT_TRUE(minute == before || minute == after) << rotated << " " << before;
    async::scheduler::stop();
}

// Final review of P27, finding 1: the job took its snapshot of the closed
// descriptors, waited on it, and then gzipped every plain rotated file it
// listed, a file renamed after the snapshot among them, whose descriptor
// still took writes (here: a rename whose open failed, the writes going on
// in the renamed file). A write held on the first rotation's descriptor
// keeps the job waiting while the second rotation renames; the job then
// gzips only the first file, and every record is kept. Fails before: the
// renamed file was gzipped and removed under its writes, "fourth" lost
TEST(RotatingFile_Test, AJobNeverGzipsAFileStillWritten) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 0, .keep = 0, .compress = true}).value();
    ASSERT_TRUE(f.write(string("first\n")));
    std::atomic<bool> held{false};
    std::atomic<bool> let_go{false};
    std::thread writer([&] {
        io::file a = slog::detail::RotatingAccess::current(f);   // on this thread's stack
        (void)io::detail::FileAccess::with_fd(a, [&](int) {
            held = true;
            while (!let_go) {
                std::this_thread::sleep_for(1ms);
            }
        });
    });
    wait_for([&] { return held.load(); });
    ASSERT_TRUE(held.load());
    ASSERT_TRUE(f.rotate());   // the first file renamed, its descriptor held: the job waits
    ASSERT_TRUE(f.write(string("second\n")));
    (void)time::now();
    struct rlimit old;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    struct rlimit low = old;
    low.rlim_cur = 512;
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &low), 0);
    std::vector<int> fds;
    for (;;) {
        int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            break;
        }
        fds.push_back(fd);
    }
    auto refused = f.rotate();   // renamed, the open refused: the writes go on in the renamed file
    for (int fd : fds) {
        ::close(fd);
    }
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &old), 0);
    EXPECT_FALSE(refused);
    ASSERT_TRUE(f.write(string("third\n")));
    let_go = true;
    writer.join();
    auto gzipped = [&] {
        size_t n = 0;
        for (auto& name : names(d.path)) {
            if (name[0] == '.') {
                return size_t(0);   // a gzip under way
            }
            n += name.ends_with(".log.gz");
        }
        return n;
    };
    wait_for([&] { return gzipped() >= 1; });
    std::this_thread::sleep_for(200ms);   // the job done
    EXPECT_EQ(gzipped(), 1u);   // the first file only
    ASSERT_TRUE(f.write(string("fourth\n")));   // still the renamed file's
    ASSERT_TRUE(f.rotate());   // the path opened: the renamed file retired, then gzipped
    ASSERT_TRUE(f.write(string("fifth\n")));
    wait_for([&] {
        auto ns = names(d.path);
        return std::all_of(ns.begin(), ns.end(), [](auto& n) { return n == "app.log" || n.ends_with(".log.gz"); });
    });
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(gzipped(), 2u);
    EXPECT_EQ(all_text(d.path), "first\nsecond\nthird\nfourth\nfifth\n");
    async::scheduler::stop();
}

// Final review of P27, finding 6: a reopen after a rename whose open failed
// retires the renamed file and clears the state, so that the next rotation
// renames the reopened file (before, it only opened the path again, and the
// file grew past max_size for a cycle)
TEST(RotatingFile_Test, AReopenAfterAFailedOpen) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 0, .keep = 0}).value();
    ASSERT_TRUE(f.write(string("one\n")));
    (void)time::now();
    struct rlimit old;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    struct rlimit low = old;
    low.rlim_cur = 512;
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &low), 0);
    std::vector<int> fds;
    for (;;) {
        int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            break;
        }
        fds.push_back(fd);
    }
    auto refused = f.rotate();
    for (int fd : fds) {
        ::close(fd);
    }
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &old), 0);
    EXPECT_FALSE(refused);
    EXPECT_FALSE(io::exists(d / "app.log"));
    ASSERT_TRUE(f.reopen());   // the path opened: the renamed file let go of
    ASSERT_TRUE(f.write(string("two\n")));
    ASSERT_TRUE(f.rotate());   // renamed again, not only opened
    ASSERT_TRUE(f.write(string("three\n")));
    EXPECT_EQ(text_of(d / "app.log"), "three\n");
    EXPECT_EQ(names(d.path).size(), 3u);
    EXPECT_EQ(all_text(d.path), "one\ntwo\nthree\n");
    async::scheduler::stop();
}

namespace {
    // The mixin's async forms in a task, in their order
    async::task<bool> rotating_async_forms(slog::rotating_file f) {
        bool ok = true;
        ok &= bool(co_await f.async_write(string("async string\n")));
        ok &= bool(co_await f.async_write("async literal\n"));
        for (char c : std::string_view("async byte\n")) {
            ok &= bool(co_await f.async_write(byte(c)));
        }
        const string raw("async bytes\n");   // bytes with their owner: the slice holds it
        ok &= bool(co_await f.async_write(slice<const byte>(raw)));
        const std::string two = "async copy 1\nasync copy 2\n";
        auto copied = co_await f.async_copy_from(io::buffer(string(two)));
        ok &= copied && *copied == two.size();
        co_return ok;
    }
}

// The mixin's async forms build and write (review of fix-g1-small, L2: the
// class had no async_write, so they failed when called): async_write of a
// string, a literal, one byte, unowned bytes, and async_copy_from, run on the
// blocking pool, rotating by size as the sync writes do; every line once, in
// order, across the files. On the old code this test does not compile
TEST(RotatingFile_Test, TheAsyncFormsWrite) {
    TempDir d;
    slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 40, .keep = 0}).value();
    ASSERT_TRUE(async::spawn(rotating_async_forms(f)).wait());
    ASSERT_TRUE(f.close());
    EXPECT_EQ(all_text(d.path), "async string\nasync literal\nasync byte\nasync bytes\nasync copy 1\nasync copy 2\n");
    EXPECT_GT(names(d.path).size(), 1u);   // rotated on the way
}

namespace {
    // The rotated files of app.log, oldest first by the library's order of
    // names (the stamp, then the number after it)
    std::vector<std::string> rotated_in_order(const string& dir) {
        std::vector<std::string> rotated;
        for (auto& n : names(dir)) {
            if (n != "app.log") {
                rotated.push_back(n);
            }
        }
        auto key = [](const std::string& n) {
            size_t k = 0;
            if (n.size() > 27 && n[27] == '-') {
                k = std::stoul(n.substr(28));
            }
            return std::pair(n.substr(4, 23), k);
        };
        std::sort(rotated.begin(), rotated.end(), [&](auto& a, auto& b) { return key(a) < key(b); });
        return rotated;
    }

#if !defined(_WIN32)
    // A rotated file read by the two references, each under its cap: what
    // each gave, "" when it refused or did not run (counted)
    struct GzipReads {
        std::string gzip, python;
        size_t dropped = 0, gzip_refused = 0, python_refused = 0;
    };

    void read_by_references(const std::string& path, GzipReads& r, bool gzip, bool python) {
        if (gzip) {
            auto g = sgcl_test::run_capped("gzip -dc '" + path + "'", 60);
            r.dropped += g.capped;
            r.gzip_refused += !g.capped && g.status != 0;
            r.gzip = g.status == 0 ? g.out : std::string();
        }
        if (python) {
            auto p = sgcl_test::run_capped("python3 -I -c 'import gzip, sys; sys.stdout.buffer.write(gzip.open(sys.argv[1]).read())' '" + path + "'", 60);
            r.dropped += p.capped;
            r.python_refused += !p.capped && p.status != 0;
            r.python = p.status == 0 ? p.out : std::string();
        }
    }
#endif
}

// Every rotated file gzipped by the library, read whole by gzip(1) and by
// python3's gzip module (each checks the CRC-32 and the length of the
// member): its text the lines written into it, every file whole lines, and
// all of them in order with the current file the lines written. A file of
// one line, rotations by size and by hand in the middle of a burst, lines
// of high-entropy bytes; then four threads writing while the file is
// rotated under them, every line once
TEST(RotatingFile_Test, RotatedFilesReadByGzipAndPython) {
#if defined(_WIN32)
    GTEST_SKIP() << "the references run through tests/common/capped_run.h, POSIX only";
#else
    const bool gzip = std::system("command -v gzip > /dev/null 2>&1") == 0;
    const bool python = std::system("command -v python3 > /dev/null 2>&1") == 0;
    if (!gzip && !python) {
        GTEST_SKIP() << "neither gzip nor python3 on this machine";
    }
    size_t files = 0, dropped = 0;
    // one thread: the text of every file known
    {
        TempDir d;
        slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 16384, .keep = 0, .compress = true}).value();
        std::string want;
        auto put = [&](const std::string& line) {
            want += line;
            EXPECT_TRUE(f.write(string(std::string_view(line))));   // a NUL among the bytes too
        };
        put("the one line of its file\n");
        ASSERT_TRUE(f.rotate());
        std::mt19937 g(1597);
        for (int i : range(3000)) {
            std::string line = "burst " + std::to_string(i) + " ";
            if (i % 7 == 0) {
                for (size_t k = g() % 300; k > 0; --k) {   // high-entropy bytes, no line feed among them
                    char c = char(g());
                    line += c == '\n' ? '\r' : c;
                }
            } else {
                line += std::string(g() % 200, char('a' + i % 26));
            }
            put(line + "\n");
            if (i == 1000 || i == 1001 || i == 2222) {
                ASSERT_TRUE(f.rotate());   // by hand, between two writes of the burst
            }
        }
        ASSERT_TRUE(f.rotate());
        wait_for([&] {
            auto ns = names(d.path);
            return std::all_of(ns.begin(), ns.end(), [](auto& n) { return n == "app.log" || n.ends_with(".log.gz"); });
        });
        std::string read, first;
        for (const auto& n : rotated_in_order(d.path)) {
            const string path = io::path::join(d.path, string(n.c_str()));
            const std::string ours = text_of(path);
            GzipReads r;
            read_by_references(std::string(path.data(), path.size()), r, gzip, python);
            dropped += r.dropped;
            ++files;
            EXPECT_EQ(r.gzip_refused + r.python_refused, 0u) << n;
            if (gzip) {
                EXPECT_TRUE(r.gzip == ours) << n << ": gzip(1) read another text";
            }
            if (python) {
                EXPECT_TRUE(r.python == ours) << n << ": python3's gzip read another text";
            }
            EXPECT_FALSE(ours.empty()) << n;
            EXPECT_TRUE(ours.ends_with('\n')) << n << ": a line cut between two files";
            read += gzip ? r.gzip : r.python;
            if (first.empty()) {
                first = gzip ? r.gzip : r.python;
            }
        }
        EXPECT_EQ(text_of(d / "app.log"), "");
        EXPECT_TRUE(read == want) << "the files read by the references are not the lines written";
        EXPECT_EQ(first, "the one line of its file\n");   // the file of one line
        async::scheduler::stop();
    }
    // four threads, the file rotated under them: every line once
    {
        TempDir d;
        slog::rotating_file f = slog::rotating_file::open(d / "app.log", {.max_size = 1 << 20, .keep = 0, .compress = true}).value();
        std::atomic<int> running{4};
        std::vector<std::thread> ts;
        for (int t : range(4)) {
            ts.emplace_back([&, t] {
                slog::rotating_file mine = f;
                for (int i : range(2000)) {
                    EXPECT_TRUE(mine.write(string(("t" + std::to_string(t) + " line " + std::to_string(i) + "\n").c_str())));
                }
                --running;
            });
        }
        int rotations = 0;
        while ((running.load() > 0 && rotations < 8) || rotations < 3) {
            ASSERT_TRUE(f.rotate());
            ++rotations;
            std::this_thread::sleep_for(1ms);
        }
        for (auto& t : ts) {
            t.join();
        }
        ASSERT_TRUE(f.rotate());
        wait_for([&] {
            auto ns = names(d.path);
            return std::all_of(ns.begin(), ns.end(), [](auto& n) { return n == "app.log" || n.ends_with(".log.gz"); });
        });
        std::multiset<std::string> lines;
        for (const auto& n : rotated_in_order(d.path)) {
            const string path = io::path::join(d.path, string(n.c_str()));
            const std::string ours = text_of(path);
            GzipReads r;
            read_by_references(std::string(path.data(), path.size()), r, gzip, python);
            dropped += r.dropped;
            ++files;
            EXPECT_EQ(r.gzip_refused + r.python_refused, 0u) << n;
            if (gzip) {
                EXPECT_TRUE(r.gzip == ours) << n;
            }
            if (python) {
                EXPECT_TRUE(r.python == ours) << n;
            }
            const std::string& text = gzip ? r.gzip : r.python;
            EXPECT_TRUE(text.empty() || text.ends_with('\n')) << n;
            size_t b = 0;
            for (size_t e = text.find('\n'); e != std::string::npos; e = text.find('\n', b)) {
                lines.insert(text.substr(b, e - b));
                b = e + 1;
            }
        }
        EXPECT_EQ(lines.size(), 8000u);
        for (int t : range(4)) {
            for (int i : range(2000)) {
                EXPECT_EQ(lines.count("t" + std::to_string(t) + " line " + std::to_string(i)), 1u);
            }
        }
        async::scheduler::stop();
    }
    std::printf("[ rotated gzip ] %zu rotated files read by%s%s; %zu dropped queries\n", files, gzip ? " gzip(1)" : "",
                python ? " python3's gzip" : "", dropped);
    EXPECT_EQ(dropped, 0u) << "a reference past its cap of 60 s";
#endif
}
