//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A thread blocked in a system call of io publishes its stack pointer for
// the call (DESIGN 598, sgcl/core/detail/park.h): the collector reads its
// stack from there to the top, and a word an earlier deep call left far
// below is dead and keeps nothing. Each test: a thread makes a deep call
// that leaves the only pointer to an object 64 KB below, returns and blocks
// in one call (a read of a pipe, a write to a full pipe, the wait for a
// child, a whole-file lock and a range lock another open holds, the open of
// a FIFO no writer has opened), and the test collects until the object goes.
// On the old code these calls blocked outside park, every touched page of
// the stack was read, and the word kept the object until the 30 s net. The
// control: an object held by a live local of the blocked frame stays and is
// whole after the call. Each test waits for the collector by collections
// and for the thread by a counter, never by time (the time only ends a hung
// run); the release comes after the object is gone, and no test asserts
// when the thread reached its call.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <src/io/exec_state.h>   // spawn_child_test_hook

#include <atomic>
#include <chrono>
#include <cstdint>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    using namespace std::chrono_literals;

    struct Deep {
        explicit Deep(int v) noexcept
        : value(v) {
        }
        ~Deep() {
            gone[value].store(true);
        }
        int value;   // the test's own number: a Deep left by another test is not this one
        inline static std::atomic<bool> gone[10] = {};
    };

    // The deepest of 64 frames of 1 KB each makes the object and keeps its
    // address in a word of its own frame; the tracked_ptr goes, the word
    // stays, 64 KB below the caller, and nothing above holds the address
    SGCL_NOINLINE void leave_deep(int level, int tag) {
        volatile unsigned char room[1024];
        room[0] = (unsigned char)level;
        if (level > 0) {
            leave_deep(level - 1, tag);
        } else {
            tracked_ptr<Deep> p = make_tracked<Deep>(tag);
            volatile uintptr_t word = reinterpret_cast<uintptr_t>(p.get());
            (void)word;
        }
        (void)room[0];
    }

    // Full collections until pred holds, each waited for (the sweep and
    // its destructors done by its return); 30 s only ends a hung run
    template<class P>
    bool collect_until(P pred) {
        const auto net = std::chrono::steady_clock::now() + 30s;
        while (!pred() && std::chrono::steady_clock::now() < net) {
            sgcl::collector::clear_stack();
            sgcl::collector::force_collect(true);
        }
        return pred();
    }

    void wait_for(const std::atomic<int>& counter, int n) {
        const auto net = std::chrono::steady_clock::now() + 30s;
        while (counter.load() < n && std::chrono::steady_clock::now() < net) {
            std::this_thread::sleep_for(1ms);
        }
        ASSERT_GE(counter.load(), n) << "the thread never got there";
    }

    // The child of a forked start (a pty's on macOS) held before its exec
    // (stage 0) or before its exit after a failed exec (stage 1): it says
    // it has arrived on one pipe and waits for a byte on another, system
    // calls only, as the child of a fork may make
    std::atomic<int> child_stage = -1;
    std::atomic<int> child_arrived = -1;   // the write end the child says it on
    std::atomic<int> child_gate = -1;      // the read end the child waits on

    void hold_child(int stage) {
        if (stage != child_stage.load(std::memory_order_relaxed)) {
            return;
        }
        char c = 1;
        (void)!::write(child_arrived.load(std::memory_order_relaxed), &c, 1);
        (void)!::read(child_gate.load(std::memory_order_relaxed), &c, 1);
    }

    // The pipes and the hook for one start, all gone with the object
    struct HeldChild {
        int arrived[2] = {-1, -1};
        int gate[2] = {-1, -1};

        explicit HeldChild(int stage) {
            if (::pipe(arrived) != 0 || ::pipe(gate) != 0) {
                return;
            }
            for (int fd : {arrived[0], arrived[1], gate[0], gate[1]}) {
                ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            }
            child_arrived = arrived[1];
            child_gate = gate[0];
            child_stage = stage;
            sgcl::io::detail::spawn_child_test_hook.store(&hold_child);
        }

        ~HeldChild() {
            sgcl::io::detail::spawn_child_test_hook.store(nullptr);
            child_stage = -1;
            release();
            for (int fd : {arrived[0], arrived[1], gate[0], gate[1]}) {
                if (fd >= 0) {
                    ::close(fd);
                }
            }
        }

        // The child at its hook: true once it said so (30 s only ends a
        // hung run)
        bool wait_arrived() const {
            struct pollfd p = {arrived[0], POLLIN, 0};
            char c;
            return ::poll(&p, 1, 30000) == 1 && ::read(arrived[0], &c, 1) == 1;
        }

        // A byte for the child's read (closing this end would not end it:
        // the fork gave the child a copy of the write end)
        void release() {
            if (gate[1] >= 0 && !released) {
                const char c = 1;
                released = ::write(gate[1], &c, 1) == 1;
            }
        }

        bool released = false;
    };

    // The held child let go and the thread that started it joined on every
    // way out of the test, a failed ASSERT's return included: a joinable
    // std::thread's destructor would end the program instead of reporting
    // the failure. Declared after the thread, so it runs before the
    // thread's destructor; after the test's own release and join it does
    // nothing
    struct ReleaseAndJoin {
        HeldChild& held;
        std::thread& th;

        ~ReleaseAndJoin() {
            held.release();
            if (th.joinable()) {
                th.join();
            }
        }
    };

    struct IoParked_Tests : testing::Test {
        sgcl_test::TempDir dir{"sgcl-parked"};

        sgcl::string at(const char* name) const {
            return sgcl::string((dir / name).string());
        }
    };
}

// A pipe given as a blocking descriptor: its read waits in the call until
// the writer writes
TEST_F(IoParked_Tests, ABlockingReadKeepsNothingFromBelowItsCall) {
    Deep::gone[1] = false;
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    io::file r = io::from_fd(fds[0], "pipe");
    ASSERT_FALSE(r.is_nonblocking());
    std::atomic<int> reached = 0;
    std::atomic<long> got = -1;
    std::thread th([&] {
        leave_deep(64, 1);
        ++reached;
        std::byte b[8];
        auto n = r.read(span<byte>(b, sizeof b));
        got = n ? long(*n) : -2;
    });
    wait_for(reached, 1);
    EXPECT_TRUE(collect_until([] { return Deep::gone[1].load(); })) << "the word below the blocked read kept the object";
    ASSERT_EQ(::write(fds[1], "x", 1), 1);
    th.join();
    EXPECT_EQ(got.load(), 1);
    (void)r.close();
    ::close(fds[1]);
}

// A pipe filled to the brim, its write end then made blocking: a write of
// one byte waits in the call until the reader takes some
TEST_F(IoParked_Tests, ABlockingWriteKeepsNothingFromBelowItsCall) {
    Deep::gone[2] = false;
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    const int flags = ::fcntl(fds[1], F_GETFL);
    ASSERT_EQ(::fcntl(fds[1], F_SETFL, flags | O_NONBLOCK), 0);
    char chunk[4096] = {};
    while (::write(fds[1], chunk, sizeof chunk) > 0) {
    }
    while (::write(fds[1], chunk, 1) > 0) {
    }
    ASSERT_EQ(::fcntl(fds[1], F_SETFL, flags & ~O_NONBLOCK), 0);
    io::file w = io::from_fd(fds[1], "pipe");
    ASSERT_FALSE(w.is_nonblocking());
    std::atomic<int> reached = 0;
    std::atomic<long> put = -1;
    std::thread th([&] {
        leave_deep(64, 2);
        ++reached;
        const std::byte one[1] = {std::byte(1)};
        auto n = w.write(span<const byte>(one, 1));
        put = n ? long(*n) : -2;
    });
    wait_for(reached, 1);
    EXPECT_TRUE(collect_until([] { return Deep::gone[2].load(); })) << "the word below the blocked write kept the object";
    // room for the byte: the pipe drained without blocking (the byte itself
    // may be read too) until the write is through
    ASSERT_EQ(::fcntl(fds[0], F_SETFL, ::fcntl(fds[0], F_GETFL) | O_NONBLOCK), 0);
    const auto net = std::chrono::steady_clock::now() + 30s;
    while (put.load() < 0 && std::chrono::steady_clock::now() < net) {
        if (::read(fds[0], chunk, sizeof chunk) <= 0) {
            std::this_thread::sleep_for(1ms);
        }
    }
    th.join();
    EXPECT_EQ(put.load(), 1);
    (void)w.close();
    ::close(fds[0]);
}

// process::wait from a thread: wait4 on a child that runs until it is killed
TEST_F(IoParked_Tests, AThreadWaitingForAChildKeepsNothingFromBelowItsCall) {
    Deep::gone[3] = false;
    io::command c("sleep", "60");
    ASSERT_TRUE(c.start());
    io::process p = c.process;
    std::atomic<int> reached = 0;
    std::atomic<int> ended = 0;
    std::thread th([&] {
        leave_deep(64, 3);
        ++reached;
        auto st = p.wait();
        ended = st ? 1 : -1;
    });
    wait_for(reached, 1);
    EXPECT_TRUE(collect_until([] { return Deep::gone[3].load(); })) << "the word below the wait for the child kept the object";
    ASSERT_TRUE(p.kill());
    th.join();
    EXPECT_EQ(ended.load(), 1);
}

// lock_file without a timeout on a second open of a file the first holds:
// flock waits in the call until the holder lets go
TEST_F(IoParked_Tests, AThreadWaitingForAFileLockKeepsNothingFromBelowItsCall) {
    Deep::gone[4] = false;
    const auto rw = io::open_flags::read | io::open_flags::write | io::open_flags::create;
    io::file a = io::open(at("f.lock"), rw).value();
    io::file b = io::open(at("f.lock"), rw).value();
    auto held = io::lock_file(a);
    ASSERT_TRUE(held);
    std::atomic<int> reached = 0;
    std::atomic<int> locked = 0;
    std::thread th([&] {
        leave_deep(64, 4);
        ++reached;
        auto l = io::lock_file(b);
        locked = l ? 1 : -1;
        if (l) {
            (void)l->unlock();
        }
    });
    wait_for(reached, 1);
    EXPECT_TRUE(collect_until([] { return Deep::gone[4].load(); })) << "the word below the lock's wait kept the object";
    ASSERT_TRUE(held->unlock());
    th.join();
    EXPECT_EQ(locked.load(), 1);
    (void)a.close();
    (void)b.close();
}

// The same for a range (an open-file-description lock, F_OFD_SETLKW)
TEST_F(IoParked_Tests, AThreadWaitingForARangeLockKeepsNothingFromBelowItsCall) {
    Deep::gone[5] = false;
    const auto rw = io::open_flags::read | io::open_flags::write | io::open_flags::create;
    io::file a = io::open(at("r.lock"), rw).value();
    io::file b = io::open(at("r.lock"), rw).value();
    const io::lock_options range = {.offset = 0, .length = 16};
    auto held = io::lock_file(a, range);
    if (!held && held.error().code() == std::errc::not_supported) {
        GTEST_SKIP() << "no open-file-description locks on this system";
    }
    ASSERT_TRUE(held);
    std::atomic<int> reached = 0;
    std::atomic<int> locked = 0;
    std::thread th([&] {
        leave_deep(64, 5);
        ++reached;
        auto l = io::lock_file(b, range);
        locked = l ? 1 : -1;
        if (l) {
            (void)l->unlock();
        }
    });
    wait_for(reached, 1);
    EXPECT_TRUE(collect_until([] { return Deep::gone[5].load(); })) << "the word below the range lock's wait kept the object";
    ASSERT_TRUE(held->unlock());
    th.join();
    EXPECT_EQ(locked.load(), 1);
    (void)a.close();
    (void)b.close();
}

// io::open of a FIFO for reading waits in open(2) until a writer opens it
TEST_F(IoParked_Tests, AnOpenOfAFifoKeepsNothingFromBelowItsCall) {
    Deep::gone[6] = false;
    const sgcl::string fifo = at("fifo");
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    std::atomic<int> reached = 0;
    std::atomic<int> opened = 0;
    std::thread th([&] {
        leave_deep(64, 6);
        ++reached;
        auto f = io::open(fifo, io::open_flags::read);
        opened = f ? 1 : -1;
        if (f) {
            (void)f->close();
        }
    });
    wait_for(reached, 1);
    EXPECT_TRUE(collect_until([] { return Deep::gone[6].load(); })) << "the word below the FIFO's open kept the object";
    // the writer's end: a non-blocking open succeeds once a reader is in
    // its open (ENXIO before), and lets that open return
    int w = -1;
    const auto net = std::chrono::steady_clock::now() + 30s;
    while (w < 0 && opened.load() == 0 && std::chrono::steady_clock::now() < net) {
        w = ::open(fifo.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (w < 0) {
            std::this_thread::sleep_for(1ms);
        }
    }
    th.join();
    EXPECT_EQ(opened.load(), 1);
    if (w >= 0) {
        ::close(w);
    }
}

#if defined(__APPLE__)
// pty::start forks on macOS (DESIGN 496): the parent waits on the report
// pipe until the child's exec closes it. The child held before its exec,
// the thread that started it waits in that read
TEST_F(IoParked_Tests, AStartWaitingForItsChildsExecKeepsNothingFromBelowItsCall) {
    Deep::gone[8] = false;
    io::pty p = io::open_pty().value();
    io::command c("/bin/sh", "-c", "exit 3");
    HeldChild held(0);
    std::atomic<int> reached = 0;
    std::atomic<int> started = 0;
    std::thread th([&] {
        leave_deep(64, 8);
        ++reached;
        started = p.start(c) ? 1 : -1;
    });
    ReleaseAndJoin guard{held, th};
    wait_for(reached, 1);
    ASSERT_TRUE(held.wait_arrived()) << "the forked child never reached its exec";
    EXPECT_TRUE(collect_until([] { return Deep::gone[8].load(); })) << "the word below the wait for the child's exec kept the object";
    held.release();
    th.join();
    ASSERT_EQ(started.load(), 1);
    auto st = c.wait();
    ASSERT_FALSE(st);
    ASSERT_TRUE(c.state);
    EXPECT_EQ(c.state->exit_code(), 3);
}

// A failed exec in the forked child: the parent reads the error from the
// report pipe, then reaps the child. The child held after its report, the
// thread that started it waits in that reap
TEST_F(IoParked_Tests, AStartReapingAFailedChildKeepsNothingFromBelowItsCall) {
    Deep::gone[9] = false;
    const sgcl::string script = at("bad-interpreter");
    ASSERT_TRUE(io::write_file(script, "#!/no/such/interpreter-sgcl\n", io::permissions(0755)));
    io::pty p = io::open_pty().value();
    io::command c(script);
    HeldChild held(1);
    std::atomic<int> reached = 0;
    std::atomic<int> started = 0;
    std::thread th([&] {
        leave_deep(64, 9);
        ++reached;
        auto r = p.start(c);
        started = r ? 1 : (r.error().is_not_found() ? -1 : -2);
    });
    ReleaseAndJoin guard{held, th};
    wait_for(reached, 1);
    ASSERT_TRUE(held.wait_arrived()) << "the forked child never reported its failure";
    EXPECT_TRUE(collect_until([] { return Deep::gone[9].load(); })) << "the word below the reap of the failed child kept the object";
    held.release();
    th.join();
    EXPECT_EQ(started.load(), -1);
    EXPECT_FALSE(c.process);
}
#endif

// The control: an object held by a live local of the thread blocked in the
// read, above the published pointer, stays through the collections and is
// whole when the read returns
TEST_F(IoParked_Tests, ALiveLocalOfTheBlockedReadStays) {
    Deep::gone[7] = false;
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    io::file r = io::from_fd(fds[0], "pipe");
    std::atomic<int> reached = 0;
    std::atomic<int> seen = 0;
    std::thread th([&] {
        tracked_ptr<Deep> kept = make_tracked<Deep>(7);
        ++reached;
        std::byte b[8];
        (void)r.read(span<byte>(b, sizeof b));
        seen = kept->value;
    });
    wait_for(reached, 1);
    for (int i = 0; i < 4; ++i) {
        sgcl::collector::clear_stack();
        sgcl::collector::force_collect(true);
    }
    EXPECT_FALSE(Deep::gone[7].load());
    ASSERT_EQ(::write(fds[1], "x", 1), 1);
    th.join();
    EXPECT_EQ(seen.load(), 7);
    (void)r.close();
    ::close(fds[1]);
    // gone with its thread, before the test ends (a later run's control
    // must not see this one's object die)
    EXPECT_TRUE(collect_until([] { return Deep::gone[7].load(); }));
}
