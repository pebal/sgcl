//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::follow (DESIGN 625), tail -F: a file read as it grows, through a
// rename + create (logrotate) and a truncation (copytruncate), a file waited
// for, a file removed and never made again, the close from another thread,
// the event-free path (the poll alone), a task's reads; and /usr/bin/tail -F
// as the oracle of one scenario. Every test waits on a condition (a line
// received), never on a time (RULES, tests under load).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/common/memory_meter.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    namespace fsys = std::filesystem;
    using sgcl::string;
    using namespace std::chrono_literals;

    std::string line_of(io::buffered_reader& r) {
        auto l = r.read_line();
        return l && *l ? std::string((*l)->data(), (*l)->size()) : "<none>";
    }

    void append(const fsys::path& p, const std::string& text) {
        std::ofstream(p, std::ios::app | std::ios::binary) << text;
    }

    // The lines a follower gives, read on a thread of their own and kept.
    // The follower is the test's, on its stack, declared before the Lines
    // and so outliving the thread (joined in ~Lines): the thread takes it
    // by reference and copies it onto its own stack. A copy in the lambda
    // would sit in std::thread's heap state, where the collector does not
    // see the tracked word (lint_handles: thread).
    struct Lines {
        std::mutex m;
        std::vector<std::string> got;
        std::thread t;
        std::atomic<bool> ended{false};

        explicit Lines(const io::follower& f) {
            t = std::thread([this, &f] {
                io::follower mine = f;
                io::buffered_reader r(mine);
                for (;;) {
                    auto line = r.read_line();
                    if (!line || !*line) {
                        break;
                    }
                    std::lock_guard g(m);
                    got.emplace_back((*line)->data(), (*line)->size());
                }
                ended = true;
            });
        }

        ~Lines() {
            if (t.joinable()) {
                t.join();
            }
        }

        std::string all() {
            std::lock_guard g(m);
            std::string out;
            for (auto& l : got) {
                out += l + "\n";
            }
            return out;
        }

        bool has(size_t n) {
            std::lock_guard g(m);
            return got.size() >= n;
        }
    };
}

TEST(IoFollow_Tests, FromTheEndAndFromTheStart) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "before\n");
    auto f = io::follow(string(p.string()));
    ASSERT_TRUE(f) << f.error().message().str();
    EXPECT_EQ(f->offset(), 7u);   // from the end now
    EXPECT_EQ(f->path().str(), p.string());
    {
        Lines l(*f);
        append(p, "after\n");
        ASSERT_TRUE(test_wait::eventually([&] { return l.has(1); }));
        f->close();
        ASSERT_TRUE(test_wait::eventually([&] { return l.ended.load(); }));
        EXPECT_EQ(l.all(), "after\n");
    }
    auto s = io::follow(string(p.string()), {.from_start = true});
    ASSERT_TRUE(s);
    Lines l(*s);
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(2); }));
    s->close();
    ASSERT_TRUE(test_wait::eventually([&] { return l.ended.load(); }));
    EXPECT_EQ(l.all(), "before\nafter\n");
}

// fix-watch-load D5: follow reads again at any overflow, so its watch keeps
// no listing of the file's directory (io::detail::watch_unlisted): the start
// costs nothing an entry of that directory (0 bytes measured, 4 of peak and
// 8 allocated allowed). On ae5c32e67 io::watch listed the
// directory in the call and kept about 41 bytes an entry while the follower
// lived (a log among 50 000 files: 2 MB and 40 to 100 ms at the start)
TEST(IoFollow_Tests, AStartInABigDirectoryListsNothing) {
    sgcl_test::TempDir dir("sgcl-follow");
    std::map<size_t, std::string> made;
    auto gen = [&](size_t n) {
        auto& log = made[n];
        if (log.empty()) {
            const auto sub = dir.path() / ("d" + std::to_string(n));
            fsys::create_directory(sub);
            for (size_t i = 0; i < n; ++i) {
                std::ofstream(sub / ("f-" + std::to_string(i)));
            }
            log = (sub / "app.log").string();
            append(log, "x\n");
        }
        return log;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const std::string& log) {
        auto f = io::follow(string(log));
        EXPECT_TRUE(f);
        if (f) {
            f->close();
        }
        return size_t(f ? 1 : 0);
    }, memory_linearity::Options{.n = 1024, .peak_per_unit = 4, .allocated_per_unit = 8, .which = memory_linearity::memory::unmanaged});
}

// A line written in parts: the reader waits for its end
TEST(IoFollow_Tests, ALineInParts) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "");
    auto f = io::follow(string(p.string())).value();
    Lines l(f);
    append(p, "par");
    std::this_thread::sleep_for(20ms);   // a line given early would show by now (not the assertion)
    EXPECT_FALSE(l.has(1));
    append(p, "tial\n");
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(1); }));
    f.close();
    EXPECT_EQ(l.all(), "partial\n");
}

TEST(IoFollow_Tests, AMissingFile) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "later.log";
    auto now = io::follow(string(p.string()), {.wait_for_file = false});
    ASSERT_FALSE(now);
    EXPECT_TRUE(now.error().is_not_found());
    auto f = io::follow(string(p.string()));
    ASSERT_TRUE(f);
    Lines l(*f);
    append(p, "first\nsecond\n");   // a file come at the path: from its start
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(2); }));
    EXPECT_EQ(f->rotations(), 0u);
    f->close();
    EXPECT_EQ(l.all(), "first\nsecond\n");
    EXPECT_EQ(io::follow(string(dir.path().string())).error().code(), std::errc::is_a_directory);
}

// logrotate: the file renamed, lines still written to it by the writer that
// holds it, a new file made at the path: the old one's lines first
TEST(IoFollow_Tests, RenameAndCreate) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "");
    auto f = io::follow(string(p.string())).value();
    std::ofstream writer(p, std::ios::app | std::ios::binary);
    writer << "one\n" << std::flush;
    Lines l(f);
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(1); }));
    fsys::rename(p, dir.path() / "app.log.1");
    writer << "two\n" << std::flush;   // after the rename, into the old file
    writer.close();
    append(p, "three\n");              // the new file
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(3); }));
    f.close();
    EXPECT_EQ(l.all(), "one\ntwo\nthree\n");
    EXPECT_EQ(f.rotations(), 1u);
}

// copytruncate: the file cut below what was read, written again from 0
TEST(IoFollow_Tests, CopyTruncate) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "");
    auto f = io::follow(string(p.string())).value();
    Lines l(f);
    append(p, "a long first line\n");
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(1); }));
    { std::ofstream(p, std::ios::trunc); }
    append(p, "short\n");
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(2); }));
    f.close();
    EXPECT_EQ(l.all(), "a long first line\nshort\n");
    EXPECT_EQ(f.rotations(), 1u);
}

// Removed and never made again: the read waits; the close from another
// thread ends it with 0 (the end of the stream)
TEST(IoFollow_Tests, RemovedAndClosed) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "x\n");
    auto f = io::follow(string(p.string())).value();
    fsys::remove(p);
    std::atomic<int> result{-1};
    std::thread t([&] {
        char buf[16];
        auto r = f.read(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(buf), sizeof buf));
        result = r ? int(*r) : -2;
    });
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(result.load(), -1);
    f.close();
    ASSERT_TRUE(test_wait::eventually([&] { return result.load() != -1; }));
    t.join();
    EXPECT_EQ(result.load(), 0);
    char buf[4];
    EXPECT_EQ(f.read(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(buf), 4)).value(), 0u);   // every later read
}

// Two rotations before the follower looks: the first file's tail (its
// descriptor held) and the last file read; the middle file is the one gap
// of tail -F — nothing names it once the path moved on
TEST(IoFollow_Tests, TwoRotationsBeforeALook) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "a1\n");
    auto f = io::follow(string(p.string()), {.from_start = true}).value();
    io::buffered_reader r(f);
    EXPECT_EQ(line_of(r), "a1");
    append(p, "a2\n");
    fsys::rename(p, dir.path() / "app.log.1");
    append(p, "b\n");
    fsys::rename(dir.path() / "app.log.1", dir.path() / "app.log.2");
    fsys::rename(p, dir.path() / "app.log.1");
    append(p, "c\n");
    EXPECT_EQ(line_of(r), "a2");
    EXPECT_EQ(line_of(r), "c");   // "b" lost: the gap
    EXPECT_EQ(f.rotations(), 1u);
    f.close();
}

// Without events (a system without io::watch, a network file system): the
// poll alone finds the growth and the rotation; poll 0 there is ENOTSUP
TEST(IoFollow_Tests, ThePollAlone) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "");
    io::detail::follow_without_events = true;
    auto none = io::follow(string(p.string()), {.poll = sgcl::duration::zero()});
    auto f = io::follow(string(p.string()), {.poll = sgcl::duration(10ms)});
    io::detail::follow_without_events = false;
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), std::errc::not_supported);
    ASSERT_TRUE(f);
    Lines l(*f);
    append(p, "one\n");
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(1); }));
    fsys::rename(p, dir.path() / "old");
    append(p, "two\n");
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(2); }));
    f->close();
    EXPECT_EQ(l.all(), "one\ntwo\n");
}

TEST(IoFollow_Tests, InATask) {
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    append(p, "");
    auto f = io::follow(string(p.string())).value();
    auto reading = async::spawn([](io::follower f) -> async::task<std::string> {
        io::buffered_reader r(f);
        std::string out;
        while (auto line = co_await r.async_read_line()) {
            if (!*line) {
                break;
            }
            out += std::string((*line)->data(), (*line)->size()) + "\n";
        }
        co_return out;
    }(f));
    append(p, "x\ny\n");
    ASSERT_TRUE(test_wait::eventually([&] { return f.offset() == 4; }));
    f.close();
    EXPECT_EQ(reading.wait(), "x\ny\n");
}

// The oracle: /usr/bin/tail -F over the same scenario (a growth, a rename +
// create, a growth of the new file), its output and the follower's equal.
// tail -F runs until it is stopped: under the tests' time cap of 120 s
// (tests/io/capped_command.h; DESIGN 1604), stopped by SIGTERM to the
// wrapper, which ends tail's group, on every way out of the test; the
// wrapper also ends it when the test process dies
TEST(IoFollow_Tests, AsTailDoes) {
    if (::access("/usr/bin/tail", X_OK) != 0) {
        GTEST_SKIP() << "no /usr/bin/tail";
    }
    sgcl_test::TempDir dir("sgcl-follow");
    const auto p = dir.path() / "app.log";
    const auto tail_out = dir.path() / "tail.out";
    append(p, "start\n");
    io::command tail = io_capped::command(io_capped::query_cap, "/usr/bin/tail", "-F", "-n", "+1", string(p.string()));
    tail.out = io::writer(io::create(string(tail_out.string())).value());
    tail.err = io::writer(io::create(string((dir.path() / "tail.err").string())).value());
    ASSERT_TRUE(tail.start());
    struct Stop {
        io::command& tail;
        explicit Stop(io::command& t)
        : tail(t) {
        }
        ~Stop() {
            (void)tail.process.signal(SIGTERM);   // never SIGKILL: the wrapper ends the group
            (void)tail.wait();
        }
    };
    std::optional<Stop> stop;
    stop.emplace(tail);
    auto f = io::follow(string(p.string()), {.from_start = true}).value();
    Lines l(f);
    auto tail_text = [&] {
        std::ifstream in(tail_out, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(1) && tail_text() == "start\n"; }));
    append(p, "grown\n");
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(2) && tail_text().size() >= 12; }));
    fsys::rename(p, dir.path() / "app.log.1");
    append(p, "rotated\n");
    ASSERT_TRUE(test_wait::eventually([&] { return l.has(3) && tail_text().find("rotated\n") != std::string::npos; }));
    f.close();
    stop.reset();
    EXPECT_FALSE(io_capped::dropped(tail, io_capped::query_cap));
    EXPECT_EQ(l.all(), tail_text());
}

#endif
