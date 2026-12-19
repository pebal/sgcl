//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async: plain memory refused where the module starts its threads and grows
// its tables ends the program through os::memory_refused, with one line
// naming it, as managed memory does (RULES §5 "Exceptions"; DESIGN 1145).
// std::thread allocates its state with operator new and std containers grow
// through it, so a refusal is std::bad_alloc: it left the wake that started
// the workers (Scheduler::_start_for answers a refused thread,
// std::system_error, alone) and the reactor's start; in the signals' noexcept
// save of a disposition it ended the program with no word, and on the
// signals' thread it left _run the same way. The refusal is the test
// meter's operator new (tests/common/memory_meter_new.cpp: refuse_probe),
// which reaches only a library linked into the program, as heap_refused.cpp's
// realloc: a white-box source in a shared build (tests/CMakeLists.txt:
// sgcl_white_box_sources). Not under ASan or TSan, whose operator new is
// their own
#include <tests/types.h>
#include <tests/common/memory_meter_internal.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/reactor.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/signal.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <thread>
#include <unistd.h>
#include <vector>

#if defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define SGCL_TEST_REFUSED_NEW 1
#endif
#elif defined(__APPLE__) || defined(__linux__)
#define SGCL_TEST_REFUSED_NEW 1
#endif

namespace {
    namespace async = sgcl::async;

    // Refused: every request of the thread that set it, every request of
    // one size on that thread, or every request of one size on any thread
    // (a block another thread asks for)
    thread_local bool refuse_here = false;
    thread_local size_t refuse_size_here = 0;
    std::atomic<size_t> refuse_size = {0};

    bool refuse(size_t bytes) noexcept {
        return refuse_here || (bytes != 0 && (bytes == refuse_size_here || bytes == refuse_size.load(std::memory_order_relaxed)));
    }

    void refuse_from_now() {
        memory_meter_detail::refuse_probe().store(&refuse, std::memory_order_release);
        refuse_here = true;
    }

    async::task<int> one() {
        co_return 1;
    }
}

// The workers' start whose thread's state is refused
TEST(AsyncPlainRefused_Tests, AWorkersThreadRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a child that allocates managed memory
    EXPECT_DEATH({
        (void)async::spawn(one()).wait();   // the workers made once: their rings and their list
        async::detail::scheduler_instance().stop();
        refuse_from_now();
        auto t = async::spawn(one());   // its start of the workers: a std::thread refused
        refuse_here = false;
        std::fprintf(stderr, "the spawn returned\n");
    }, "sgcl: out of memory: a worker's thread was refused");
#endif
}

// The reactor's start whose thread's state is refused
TEST(AsyncPlainRefused_Tests, TheReactorsThreadRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        int fds[2];
        if (::pipe(fds) != 0) {
            std::_Exit(2);
        }
        async::writable(fds[1]).wait();   // the reactor made once
        async::scheduler::stop();         // and stopped, with the workers
        refuse_from_now();
        async::writable(fds[1]).wait();   // a wait that starts it again: a std::thread refused
        refuse_here = false;
        std::fprintf(stderr, "the wait returned\n");
    }, "sgcl: out of memory: the reactor's thread was refused");
#endif
}

// The signals' first registration whose thread's state is refused
TEST(AsyncPlainRefused_Tests, TheSignalsThreadRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        async::detail::signals_instance().stop();
        // the child's first channel and first root of the registrations'
        // type made before the refusal: the collector's start and this
        // thread's cells of roots of a type (a channel's state holds one)
        // are the engine's plain memory, not the signals'
        auto warm_channel = async::channel<int>(1);
        sgcl::root_ptr<async::detail::SignalWait> warm_root = sgcl::make_tracked<async::detail::SignalWait>();
        refuse_from_now();
        auto ch = async::signals({SIGUSR2});
        refuse_here = false;
        std::fprintf(stderr, "the registration returned\n");
    }, "sgcl: out of memory: the signals' thread was refused");
#endif
}

// A registration whose saved disposition is refused: _save is noexcept,
// and its std::bad_alloc ended the program with std::terminate's word alone
TEST(AsyncPlainRefused_Tests, ASavedDispositionRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        auto first = async::signals({SIGUSR1});   // the thread and the pipe made
        refuse_from_now();
        auto ch = async::signals({SIGUSR2});      // SIGUSR2's disposition saved: a node of the table refused
        refuse_here = false;
        std::fprintf(stderr, "the registration returned\n");
    }, "sgcl: out of memory: the signals' saved dispositions was refused");
#endif
}

// A delivery whose copy of the registrations is refused, on the signals'
// thread: 37 channels for SIGUSR2, a copy of 37 roots (296 bytes), a size
// the test refuses on every thread
TEST(AsyncPlainRefused_Tests, ADeliveryRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    static_assert(sizeof(sgcl::root_ptr<async::detail::SignalWait>) == sizeof(void*));
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        constexpr size_t n = 37;
        sgcl::vector<async::channel<int>> chs;
        for (size_t i = 0; i < n; ++i) {
            chs.push_back(async::signals({SIGUSR2}));
        }
        refuse_size = n * sizeof(void*);
        memory_meter_detail::refuse_probe().store(&refuse, std::memory_order_release);
        ::raise(SIGUSR2);
        std::this_thread::sleep_for(std::chrono::seconds(30));   // a net: the signals' thread ends the program first
        std::fprintf(stderr, "the delivery came through\n");
    }, "sgcl: out of memory: a signal's delivery was refused");
#endif
}

// The first start of the workers whose list of rings (64 words, reserved
// once a process: Scheduler::_make_queues) is refused. It is made before
// the first spawn, so the test refuses its size on every thread before it;
// 4 workers make the rings' own list grow to 4 words at most and the
// workers' list 4 words, so no other request of the start has that size
static_assert(sizeof(std::thread) == sizeof(void*));

TEST(AsyncPlainRefused_Tests, TheFirstStartsListOfRingsRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        async::scheduler::set_workers(4);
        auto warm_channel = async::channel<int>(1);   // the collector's start: the engine's plain memory, not the scheduler's
        refuse_size = 64 * sizeof(void*);
        memory_meter_detail::refuse_probe().store(&refuse, std::memory_order_release);
        auto t = async::spawn(one());
        refuse_size = 0;
        std::fprintf(stderr, "the spawn returned\n");
    }, "sgcl: out of memory: the scheduler's list of rings was refused");
#endif
}

// A start whose growing list of the rings it makes before its lock is
// refused: one worker started, then 20 asked, so the start set_workers
// makes on this thread keeps the one ring and makes 19 before its lock,
// the list's growth to 32 words (256 bytes) at the 17th; the workers'
// list is 20 words, the reserved one 64. The size is refused on this
// thread alone, after the start of one worker made this thread's first
// objects of the types a start makes (the queues, a ring): a thread's
// first object of a type or a size class makes that pool's
// allocator by operator new, 256 bytes where a cache line is 128
// (object_pool_allocator_base.h), the engine's plain memory, which the
// size refused on every thread met first (DESIGN 1661)
TEST(AsyncPlainRefused_Tests, TheRingsMadeBeforeTheLockRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        async::scheduler::set_workers(1);
        (void)async::spawn(one()).wait();   // the queues and one ring made on this thread
        refuse_size_here = 32 * sizeof(void*);
        memory_meter_detail::refuse_probe().store(&refuse, std::memory_order_release);
        async::scheduler::set_workers(20);   // the workers stopped and started again with 20
        refuse_size_here = 0;
        std::fprintf(stderr, "the start returned\n");
    }, "sgcl: out of memory: the scheduler's list of rings was refused");
#endif
}

// The first start whose list of 13 workers' threads (104 bytes, a size
// none of the rings' lists has) is refused
TEST(AsyncPlainRefused_Tests, TheListOfWorkersRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        async::scheduler::set_workers(13);
        auto warm_channel = async::channel<int>(1);
        refuse_size = 13 * sizeof(std::thread);
        memory_meter_detail::refuse_probe().store(&refuse, std::memory_order_release);
        auto t = async::spawn(one());
        refuse_size = 0;
        std::fprintf(stderr, "the spawn returned\n");
    }, "sgcl: out of memory: the scheduler's list of workers was refused");
#endif
}

// A registration whose signal's list of registrations grows and is
// refused: 16 registrations of SIGUSR2, the 17th grows the list to 32
// roots (256 bytes)
TEST(AsyncPlainRefused_Tests, TheSignalsTableRefusedEnds) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        sgcl::vector<async::channel<int>> chs;
        for (int i = 0; i < 16; ++i) {
            chs.push_back(async::signals({SIGUSR2}));
        }
        refuse_size = 32 * sizeof(void*);
        memory_meter_detail::refuse_probe().store(&refuse, std::memory_order_release);
        chs.push_back(async::signals({SIGUSR2}));
        refuse_size = 0;
        std::fprintf(stderr, "the registration returned\n");
    }, "sgcl: out of memory: the signals' table was refused");
#endif
}

// The blocking pool's entry for a new thread refused (DESIGN 1500, the
// review of package 1495, L2): a refused start as the thread's own refusal
// is. The submit throws std::bad_alloc, which its caller may answer (slog's
// maintenance does), the job dropped and never run, the threads that had
// left joined. The entry was made outside the start's try: the job stayed
// queued with no thread to take it (wait_idle waited for it for good, the
// next start ran it after its submit had thrown), and the handles of the
// threads that had left, moved out to be joined, were destroyed joinable,
// which ends the program (std::terminate)
TEST(AsyncPlainRefused_Tests, ThePoolsEntryForAThreadRefusedDropsTheJob) {
#if !defined(SGCL_TEST_REFUSED_NEW)
    GTEST_SKIP() << "operator new is the sanitizer's";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        async::blocking_pool::stop();
        async::blocking_pool::set_idle_time(std::chrono::milliseconds(1));
        // the job's type made once before the refusal, by the same callable:
        // its first object's pages and this thread's cells are the engine's
        // plain memory, not the pool's
        std::atomic<bool> ran = {false};
        auto mark = [&ran] { ran = true; };
        async::spawn_blocking(mark).wait();
        ran = false;
        for (int i = 0; i < 20000 && async::blocking_pool::get_statistics().threads != 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));   // its idle time out: the thread left, its handle to be joined
        }
        if (async::blocking_pool::get_statistics().threads != 0) {
            std::_Exit(3);
        }
        bool threw = false;
        refuse_from_now();
        try {
            (void)async::spawn_blocking(mark);   // the pool's start: its entry refused
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        refuse_here = false;
        memory_meter_detail::refuse_probe().store(nullptr, std::memory_order_release);
        if (!threw) {
            std::_Exit(4);
        }
        if (async::blocking_pool::get_statistics().queued != 0) {
            std::_Exit(5);   // the job left queued, owed to nobody
        }
        if (async::spawn_blocking([] { return 2; }).wait() != 2) {
            std::_Exit(6);
        }
        async::blocking_pool::wait_idle();
        std::_Exit(ran.load() ? 7 : 0);   // a job whose submit threw never runs
    }, ::testing::ExitedWithCode(0), "");
#endif
}
