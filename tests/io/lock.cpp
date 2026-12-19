//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::lock_file and io::file_lock: a whole file (flock) and byte ranges
// (open-file-description locks), shared and exclusive, a wait, a try, a
// timeout, the async form, the guard; two opens of one file in this process
// exclude each other as two processes do, and Python's fcntl in another
// process is the other side of the cross-process cases.
#include <tests/types.h>
#include <tests/io/capped_command.h>   // empty on Windows
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/file.h>
#include <thread>

namespace {
    namespace io = sgcl::io;
    using namespace std::chrono_literals;
    using sgcl::string;

    struct IoLock_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-lock-*").value().str();
        }

        void TearDown() override {
            io::remove_all(string(_dir));
        }

        string at(const char* name) const {
            return string(_dir + "/" + name);
        }

        io::file opened(const char* name) const {
            return io::open(at(name), io::open_flags::read | io::open_flags::write | io::open_flags::create).value();
        }
    };

    const io::lock_options Try = {.timeout = sgcl::duration::zero()};

    io::lock_options try_as(io::lock_mode m, uint64_t offset = 0, uint64_t length = 0) {
        return {.mode = m, .offset = offset, .length = length, .timeout = sgcl::duration::zero()};
    }

    bool busy(const sgcl::expected<io::file_lock, io::error>& r) {
        return !r && r.error().code() == std::errc::operation_would_block && r.error().is_timeout();
    }
}

TEST_F(IoLock_Tests, TheWholeFile) {
    io::file a = opened("f.lock");
    io::file b = opened("f.lock");
    {
        auto held = io::lock_file(a);
        ASSERT_TRUE(held) << held.error().message();
        EXPECT_TRUE(*held);
        EXPECT_EQ(held->mode(), io::lock_mode::exclusive);
        EXPECT_EQ(held->offset(), 0u);
        EXPECT_EQ(held->length(), 0u);
        EXPECT_TRUE(held->file() == a);
        EXPECT_TRUE(busy(io::lock_file(b, Try)));
        EXPECT_TRUE(busy(io::lock_file(b, try_as(io::lock_mode::shared))));
        auto refused = io::lock_file(b, Try);
        EXPECT_EQ(refused.error().op(), "lock");
        EXPECT_EQ(refused.error().path(), at("f.lock"));
    }   // the guard's end unlocks
    auto mine = io::lock_file(b, Try);
    ASSERT_TRUE(mine);
    ASSERT_TRUE(mine->unlock());
    // shared beside shared, exclusive refused while either is held
    auto r1 = io::lock_file(a, try_as(io::lock_mode::shared));
    auto r2 = io::lock_file(b, try_as(io::lock_mode::shared));
    ASSERT_TRUE(r1 && r2);
    io::file c = opened("f.lock");
    EXPECT_TRUE(busy(io::lock_file(c, Try)));
    ASSERT_TRUE(r1->unlock());
    EXPECT_TRUE(busy(io::lock_file(c, Try)));
    ASSERT_TRUE(r2->unlock());
    EXPECT_TRUE(io::lock_file(c, Try));
}

TEST_F(IoLock_Tests, ByteRanges) {
    io::file a = opened("r.db");
    io::file b = opened("r.db");
    auto first = io::lock_file(a, try_as(io::lock_mode::exclusive, 0, 100));
    ASSERT_TRUE(first) << first.error().message();
    EXPECT_EQ(first->offset(), 0u);
    EXPECT_EQ(first->length(), 100u);
    auto beside = io::lock_file(b, try_as(io::lock_mode::exclusive, 100, 100));
    EXPECT_TRUE(beside) << beside.error().message();
    EXPECT_TRUE(busy(io::lock_file(b, try_as(io::lock_mode::exclusive, 50, 100))));
    EXPECT_TRUE(busy(io::lock_file(b, try_as(io::lock_mode::shared, 99, 1))));
    // shared ranges overlap
    auto s1 = io::lock_file(a, try_as(io::lock_mode::shared, 1000, 10));
    auto s2 = io::lock_file(b, try_as(io::lock_mode::shared, 1005, 10));
    EXPECT_TRUE(s1 && s2);
    // a length of 0: to the end of the file and past it
    auto tail = io::lock_file(a, try_as(io::lock_mode::exclusive, 5000, 0));
    ASSERT_TRUE(tail);
    EXPECT_TRUE(busy(io::lock_file(b, try_as(io::lock_mode::exclusive, 1ull << 40, 1))));
    ASSERT_TRUE(tail->unlock());
    EXPECT_TRUE(io::lock_file(b, try_as(io::lock_mode::exclusive, 1ull << 40, 1)));
    // unlocked, the range is free
    ASSERT_TRUE(first->unlock());
    EXPECT_TRUE(io::lock_file(b, try_as(io::lock_mode::exclusive, 50, 50)));
    // past INT64_MAX: refused
    auto huge = io::lock_file(a, try_as(io::lock_mode::exclusive, ~0ull, 1));
    ASSERT_FALSE(huge);
    EXPECT_EQ(huge.error().code(), std::errc::invalid_argument);
}

TEST_F(IoLock_Tests, TheGuard) {
    io::file a = opened("g.lock");
    io::file b = opened("g.lock");
    io::file_lock none;
    EXPECT_FALSE(none);
    EXPECT_TRUE(none.unlock());
    io::file_lock held = io::lock_file(a).value();
    io::file_lock moved = std::move(held);
    EXPECT_FALSE(held);
    EXPECT_TRUE(moved);
    EXPECT_TRUE(held.unlock());   // the moved-from unlocks nothing
    EXPECT_TRUE(busy(io::lock_file(b, Try)));
    ASSERT_TRUE(moved.unlock());
    EXPECT_FALSE(moved);
    EXPECT_TRUE(moved.unlock());  // a second does nothing
    // an assignment unlocks what the target held
    io::file_lock x = io::lock_file(a).value();
    x = io::file_lock();
    EXPECT_TRUE(io::lock_file(b, Try));
    // a file closed under the guard has given the lock back with its descriptor
    io::file c = opened("h.lock");
    io::file_lock y = io::lock_file(c).value();
    ASSERT_TRUE(c.close());
    auto u = y.unlock();
    ASSERT_FALSE(u);
    EXPECT_EQ(u.error().code(), io::errc::closed);
    EXPECT_TRUE(io::lock_file(at("h.lock"), Try));
    // a closed file is not locked
    auto closed = io::lock_file(c);
    ASSERT_FALSE(closed);
    EXPECT_EQ(closed.error().code(), io::errc::closed);
}

TEST_F(IoLock_Tests, ATimeout) {
    io::file a = opened("t.lock");
    io::file b = opened("t.lock");
    for (bool range : {false, true}) {
        io::lock_options hold;
        if (range) {
            hold.offset = 10;
            hold.length = 10;
        }
        io::file_lock held = io::lock_file(a, hold).value();
        io::lock_options wait = hold;
        wait.timeout = 100 * sgcl::millisecond;
        auto started = std::chrono::steady_clock::now();
        auto r = io::lock_file(b, wait);
        auto took = std::chrono::steady_clock::now() - started;
        ASSERT_FALSE(r) << range;
        EXPECT_EQ(r.error().code(), std::errc::timed_out);
        EXPECT_TRUE(r.error().is_timeout());
        EXPECT_GE(took, 90ms);
        EXPECT_LT(took, 30s);   // timed_out is the signal; held for good without the timeout: a net (RULES, tests under load)
    }
}

TEST_F(IoLock_Tests, AWaitEndsWhenTheHolderLetsGo) {
    io::file a = opened("w.lock");
    io::file b = opened("w.lock");
    for (bool range : {false, true}) {
        io::lock_options o;
        if (range) {
            o.offset = 0;
            o.length = 8;
        }
        io::file_lock held = io::lock_file(a, o).value();
        const int fd = a.fd();
        // the order told by a flag set before the release and not by the
        // time (at least 90 ms, measured from a moment after the thread
        // began its 100 ms, which a slow start of the measure cut short):
        // a lock got before the release finds it unset
        std::atomic<bool> releasing = false;
        std::thread letting_go([fd, range, &releasing] {   // a descriptor and a flag: nothing of the library's
            std::this_thread::sleep_for(100ms);
            releasing = true;
            if (range) {
                struct flock fl = {};
                fl.l_type = F_UNLCK;
                fl.l_whence = SEEK_SET;
                fl.l_start = 0;
                fl.l_len = 8;
                ::fcntl(fd, F_OFD_SETLK, &fl);
            } else {
                ::flock(fd, LOCK_UN);
            }
        });
        auto mine = io::lock_file(b, o);
        const bool after_the_release = releasing.load();
        letting_go.join();
        ASSERT_TRUE(mine) << mine.error().message();
        EXPECT_TRUE(after_the_release);
        ASSERT_TRUE(mine->unlock());
    }
}

namespace {
    sgcl::async::task<std::string> lock_in_a_task(io::file f, io::lock_options o) {
        auto r = co_await io::async_lock_file(f, o);
        if (!r) {
            co_return std::string(r.error().message().as_string_view());
        }
        co_return r->unlock() ? "locked" : "unlock failed";
    }
}

TEST_F(IoLock_Tests, FromATask) {
    io::file a = opened("a.lock");
    io::file b = opened("a.lock");
    io::file_lock held = io::lock_file(a).value();
    std::string path = at("a.lock").str();
    EXPECT_EQ(sgcl::async::spawn(lock_in_a_task(b, Try)).wait(), "lock " + path + ": Resource temporarily unavailable");
    io::lock_options within;
    within.timeout = 60 * sgcl::millisecond;
    EXPECT_EQ(sgcl::async::spawn(lock_in_a_task(b, within)).wait(), "lock " + path + ": Operation timed out");
    const int fd = a.fd();
    std::thread letting_go([fd] {
        std::this_thread::sleep_for(100ms);
        ::flock(fd, LOCK_UN);
    });
    EXPECT_EQ(sgcl::async::spawn(lock_in_a_task(b, {})).wait(), "locked");   // waited on the timers
    letting_go.join();
    // the path form
    auto locking = sgcl::async::spawn(io::async_lock_file(at("new.lock")));
    auto t = std::move(locking.wait());   // a guard: moved out of the task's result
    ASSERT_TRUE(t);
    EXPECT_TRUE(io::exists(at("new.lock")));
    EXPECT_TRUE(busy(io::lock_file(at("new.lock"), Try)));
    io::file_lock taken = std::move(*t);
    ASSERT_TRUE(taken.unlock());
    auto failing = sgcl::async::spawn(io::async_lock_file(string(_dir + "/no/such/dir/x.lock")));
    auto& bad = failing.wait();
    ASSERT_FALSE(bad);
    EXPECT_TRUE(bad.error().is_not_found());
}

TEST_F(IoLock_Tests, ThePathForm) {
    auto held = io::lock_file(at("p.lock"));
    ASSERT_TRUE(held);
    EXPECT_TRUE(io::exists(at("p.lock")));
    EXPECT_TRUE(busy(io::lock_file(at("p.lock"), Try)));
    EXPECT_FALSE(io::lock_file(string(_dir + "/missing/p.lock")));
}

// Another process, Python's fcntl: its flock against the whole file, its
// lockf (a classic fcntl lock, bytes 10 to 110) against a range. python3
// under the tests' time cap (tests/io/capped_command.h; DESIGN 1604): 30 s
// for the probe; the holder, which ends a minute after it started when
// the test never lets it go, 120 s, and it is let go and waited for on
// every way out of the test
TEST_F(IoLock_Tests, AcrossProcesses) {
#if defined(_WIN32)
    GTEST_SKIP() << "no fcntl on Windows; the capped run is POSIX-only";
#else
    {
        io::command probe = io_capped::command(io_capped::probe_cap, "python3", "-c", "import fcntl");
        const bool found = bool(probe.run());
        ASSERT_FALSE(io_capped::dropped(probe, io_capped::probe_cap));
        if (!found) {
            GTEST_SKIP() << "no python3";
        }
    }
    for (bool range : {false, true}) {
        string file = at(range ? "x.range" : "x.whole");
        string ready = string(file.str() + ".ready");
        string release = string(file.str() + ".release");
        // the holder holds until the test lets it go (a file it waits for,
        // a minute at most), not for 0.4 s: a test slower than that found
        // the lock free
        std::string script = "import fcntl, os, time\n"
                             "f = open('" + file.str() + "', 'a+')\n" +
                             (range ? "fcntl.lockf(f, fcntl.LOCK_EX, 100, 10)\n" : "fcntl.flock(f, fcntl.LOCK_EX)\n") +
                             "open('" + ready.str() + "', 'w').close()\n"
                             "end = time.time() + 60\n"
                             "while not os.path.exists('" + release.str() + "') and time.time() < end:\n"
                             "    time.sleep(0.01)\n";
        io::write_file(at("hold.py"), string(script)).value();
        io::command holder = io_capped::command(io_capped::query_cap, "python3", at("hold.py"));
        ASSERT_TRUE(holder.start());
        // the holder let go and waited for on every way out, an ASSERT's too
        struct LetGo {
            io::command& holder;
            const string& release;
            bool done = false;
            ~LetGo() {
                if (!done) {
                    (void)io::write_file(release, string(""));
                    (void)holder.wait();
                }
            }
        } let_go{holder, release};
        (void)test_wait::eventually([&] { return io::exists(ready); });   // a hang net (5 s before)
        ASSERT_TRUE(io::exists(ready));
        io::lock_options o = range ? try_as(io::lock_mode::exclusive, 50, 10) : Try;
        EXPECT_TRUE(busy(io::lock_file(file, o))) << range;
        ASSERT_TRUE(io::write_file(release, string("")));
        io::lock_options later = o;
        later.timeout = sgcl::duration(test_wait::hang_net());   // a net (5 s before)
        auto mine = io::lock_file(file, later);   // the holder ends, its lock with it
        EXPECT_TRUE(mine) << range << ": " << (mine ? "" : mine.error().message().as_string_view());
        (void)holder.wait();
        let_go.done = true;
        io_capped::dropped(holder, io_capped::query_cap);
    }
#endif
}

// A task that holds a lock across a wait on what was dropped with it, its
// file opened by the task and held by nothing else (DESIGN 597): the frame,
// the guard and the file die in one sweep, which destroys the coroutine; the
// guard's destructor leaves the dying file alone (rule 5), and the file's
// own destructor closes the descriptor, which gives the lock back. Through
// the destroyed file, the guard would unlock a closed number, which another
// file may have taken in between: here the strangers, files locked by
// another thread while the collections run. What the test checks is the
// guarantee: every abandoned file can be locked again through a new
// descriptor, and every stranger's lock is still held. It cannot be made to
// fail on the code without the check every run: the sweep destroys the
// guard's frame and the file's state in an order of its own, and a number
// is reused inside the sweep only if a stranger's open lands in that
// window; the unchecked unlock is then an EBADF nobody sees
namespace {
    sgcl::async::task<> holds_a_lock(string path, sgcl::async::channel<int> ch, std::atomic<int>* reached) {
        io::file f = io::open(path, io::open_flags::read | io::open_flags::write | io::open_flags::create).value();
        auto held = io::lock_file(f).value();
        ++*reached;
        (void)co_await ch.receive();   // never: the channel is dropped, the task abandoned with the lock held
    }

    SGCL_NOINLINE void abandon_holder(const string& path, std::atomic<int>* reached) {
        sgcl::async::channel<int> ch;
        sgcl::async::go(holds_a_lock(path, ch, reached));
    }
}

TEST_F(IoLock_Tests, AnAbandonedTasksLockOfAFileThatDiesWithIt) {
    constexpr int N = 32;
    std::atomic<int> reached = 0;
    for (int i = 0; i < N; ++i) {
        abandon_holder(at(("abandoned-" + std::to_string(i)).c_str()), &reached);
    }
    for (int i = 0; i < 30000 && reached.load() < N; ++i) {   // a net of 30 s: the wait is on the count
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_EQ(reached.load(), N);
    // a stranger thread opens and locks files while the collections run
    std::atomic<bool> stop = false;
    std::atomic<int> strangers = 0;
    std::thread stranger([&] {
        sgcl::vector<io::file_lock> held;   // managed: the guards hold their files
        while (!stop) {
            auto lock = io::lock_file(at(("stranger-" + std::to_string(strangers.load())).c_str()));
            if (lock) {
                held.push_back(std::move(*lock));
                ++strangers;
            }
        }
        for (auto& l : held) {
            EXPECT_TRUE(busy(io::lock_file(io::open(l.file().path(), io::open_flags::read | io::open_flags::write).value(), Try)))
                << "a stranger's lock was released: " << l.file().path().str();
        }
    });
    auto all_free = [&] {
        for (int i = 0; i < N; ++i) {
            auto again = io::lock_file(opened(("abandoned-" + std::to_string(i)).c_str()), Try);
            if (!again) {
                return false;
            }
        }
        return true;
    };
    bool freed = false;
    for (int i = 0; i < 30 && !(freed = all_free()); ++i) {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }
    while (strangers.load() < 8) {   // the check below always has strangers to look at
        std::this_thread::yield();
    }
    stop = true;
    stranger.join();
    EXPECT_TRUE(freed) << "an abandoned task's file kept its lock";
}
