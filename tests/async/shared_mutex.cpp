//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    // What every holder checks: readers see no writer, a writer sees
    // nobody else
    struct Guarded {
        sgcl::async::shared_mutex m;
        std::atomic<int> readers = {0};
        std::atomic<int> writers = {0};
        std::atomic<int> violations = {0};
        std::atomic<int> peak = {0};

        void reader_in() {
            int now = ++readers;
            if (writers.load() != 0) {
                ++violations;
            }
            int p = peak.load();
            while (now > p && !peak.compare_exchange_weak(p, now)) {
            }
        }

        void reader_out() {
            if (writers.load() != 0) {
                ++violations;
            }
            --readers;
        }

        void writer_in() {
            if (++writers != 1 || readers.load() != 0) {
                ++violations;
            }
        }

        void writer_out() {
            if (writers.load() != 1 || readers.load() != 0) {
                ++violations;
            }
            --writers;
        }
    };

    // The lock's word, read where the header's layout puts it (offset 0,
    // asserted under SGCL_ABI_LAYOUT): a writer holding or waiting in bit
    // 0, the readers holding or waiting from bit 1. A test that orders
    // waiters waits on it instead of sleeping for them to arrive
    struct LockWord {
        uint64_t w;

        bool writer() const {
            return w & 1;
        }

        uint64_t readers() const {
            return (w & 0xffffffff) / 2;
        }
    };

    LockWord word_of(const sgcl::async::shared_mutex& m) {
        static_assert(sizeof(std::atomic<uint64_t>) == sizeof(uint64_t));
        return LockWord{reinterpret_cast<const std::atomic<uint64_t>*>(&m)->load()};
    }
}

TEST(SharedMutex_Test, SixteenReadersHoldTheLockAtOnce) {
    Guarded g;
    sgcl::async::event all_in;
    std::vector<sgcl::async::task<>> tasks;
    for (int i = 0; i < 16; ++i) {
        tasks.push_back(sgcl::async::spawn([](Guarded& g, sgcl::async::event& all_in) -> sgcl::async::task<> {
            auto lock = co_await g.m.scoped_lock_shared();
            g.reader_in();
            co_await all_in;   // held until every reader is in
            g.reader_out();
        }(g, all_in)));
    }
    ASSERT_TRUE(test_wait::eventually([&] { return g.readers.load() == 16; }));   // a hang net (no bound before)
    EXPECT_FALSE(g.m.try_lock());        // a writer cannot get in
    all_in.set();
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_EQ(g.peak, 16);
    EXPECT_EQ(g.readers, 0);
    EXPECT_EQ(g.violations, 0);
    EXPECT_TRUE(g.m.try_lock());
    EXPECT_FALSE(g.m.try_lock_shared());
    g.m.unlock();
    EXPECT_TRUE(g.m.try_lock_shared());
    EXPECT_TRUE(g.m.try_lock_shared());
    g.m.unlock_shared();
    g.m.unlock_shared();
    sgcl::async::scheduler::stop();
}

TEST(SharedMutex_Test, AWriterExcludesReadersAndReadersTheWriter) {
    Guarded g;
    // a writer holds: readers wait, a thread's and a task's
    g.m.lock();
    g.writer_in();
    std::atomic<int> in = {0};
    std::thread reader([&] {
        std::shared_lock lock(g.m);      // a SharedLockable
        g.reader_in();
        ++in;
        g.reader_out();
    });
    auto task = sgcl::async::spawn([](Guarded& g, std::atomic<int>& in) -> sgcl::async::task<> {
        (void)(co_await g.m.scoped_lock_shared()).release();
        g.reader_in();
        ++in;
        g.reader_out();
        g.m.unlock_shared();
    }(g, in));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(in, 0);
    g.writer_out();
    g.m.unlock();
    reader.join();
    task.wait();
    EXPECT_EQ(in, 2);
    // readers hold: the writer waits, a task's and a thread's
    g.m.lock_shared();
    g.reader_in();
    std::atomic<int> written = {0};
    auto writer = sgcl::async::spawn([](Guarded& g, std::atomic<int>& written) -> sgcl::async::task<> {
        auto lock = co_await g.m.scoped_lock();
        g.writer_in();
        ++written;
        g.writer_out();
    }(g, written));
    std::thread writer_thread([&] {
        std::lock_guard lock(g.m);       // a Lockable
        g.writer_in();
        ++written;
        g.writer_out();
    });
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(written, 0);
    g.reader_out();
    g.m.unlock_shared();
    writer.wait();
    writer_thread.join();
    EXPECT_EQ(written, 2);
    EXPECT_EQ(g.violations, 0);
    sgcl::async::scheduler::stop();
}

TEST(SharedMutex_Test, AWaitingWriterGoesBeforeTheReadersAfterIt) {
    Guarded g;
    std::vector<int> order;                // guarded by the lock itself: every entry is made with the lock held
    // a reader holds; a writer arrives and waits; a reader arriving after
    // the writer is held back; the writer goes first, then that reader,
    // then a writer that arrived after the held-back reader (which was
    // counted, so the second writer waits for it)
    // Each arrival waited for on the lock's word, not slept for (20 ms
    // before each, which a task not yet run did not meet: the order of
    // arrival is what the test is about)
    g.m.lock_shared();
    auto w1 = sgcl::async::spawn([](Guarded& g, std::vector<int>& order) -> sgcl::async::task<> {
        auto lock = co_await g.m.scoped_lock();
        order.push_back(1);
        co_await sgcl::async::sleep(10ms);
    }(g, order));
    ASSERT_TRUE(test_wait::eventually([&] { return word_of(g.m).writer(); }));
    EXPECT_FALSE(g.m.try_lock_shared());   // the writer waits: no new reader
    auto r2 = sgcl::async::spawn([](Guarded& g, std::vector<int>& order) -> sgcl::async::task<> {
        auto lock = co_await g.m.scoped_lock_shared();
        order.push_back(2);
        co_await sgcl::async::sleep(10ms);
    }(g, order));
    ASSERT_TRUE(test_wait::eventually([&] { return word_of(g.m).readers() == 2; }));   // this reader and r2, counted
    auto w3 = sgcl::async::spawn([](Guarded& g, std::vector<int>& order) -> sgcl::async::task<> {
        auto lock = co_await g.m.scoped_lock();
        order.push_back(3);
    }(g, order));
    std::this_thread::sleep_for(20ms);
    EXPECT_TRUE(order.empty());            // all of them wait for this reader
    g.m.unlock_shared();
    w1.wait();
    r2.wait();
    w3.wait();
    ASSERT_EQ(order.size(), 3u);
    EXPECT_EQ(order[0], 1);
    EXPECT_EQ(order[1], 2);
    EXPECT_EQ(order[2], 3);
    sgcl::async::scheduler::stop();
}

// Readers and writers, threads and tasks, at once: no writer beside anyone,
// every lock taken and given back. Whether readers happened to overlap in
// the storm is the scheduling's, not the lock's (the peak once read 1 under
// load), so their sharing is shown first, deterministically: a thread holds
// a read lock while a task takes one and holds it until both are in
TEST(SharedMutex_Test, ThreadsAndTasksMixed) {
    Guarded g;
    {
        sgcl::async::event both_in;
        g.m.lock_shared();
        g.reader_in();
        auto task_reader = sgcl::async::spawn([](Guarded& g, sgcl::async::event& both_in) -> sgcl::async::task<> {
            auto lock = co_await g.m.scoped_lock_shared();   // beside the thread's read lock
            g.reader_in();
            co_await both_in;
            g.reader_out();
        }(g, both_in));
        auto until = std::chrono::steady_clock::now() + test_wait::hang_net();   // a safety net only: the task's lock is due at once
        while (g.readers.load() < 2 && std::chrono::steady_clock::now() < until) {
            std::this_thread::yield();
        }
        EXPECT_EQ(g.readers.load(), 2) << "a task's read lock waited for a thread's";
        both_in.set();
        g.reader_out();
        g.m.unlock_shared();                // before the wait: a task that did not get in gets in now
        task_reader.wait();
        EXPECT_EQ(g.peak, 2);
    }
    std::atomic<long> reads = {0}, writes = {0};
    std::vector<sgcl::async::task<>> tasks;
    for (int i = 0; i < 8; ++i) {
        tasks.push_back(sgcl::async::spawn([](Guarded& g, std::atomic<long>& reads) -> sgcl::async::task<> {
            for (int k = 0; k < 2000; ++k) {
                auto lock = co_await g.m.scoped_lock_shared();
                g.reader_in();
                ++reads;
                g.reader_out();
            }
        }(g, reads)));
    }
    for (int i = 0; i < 2; ++i) {
        tasks.push_back(sgcl::async::spawn([](Guarded& g, std::atomic<long>& writes) -> sgcl::async::task<> {
            for (int k = 0; k < 500; ++k) {
                (void)(co_await g.m.scoped_lock()).release();
                g.writer_in();
                ++writes;
                g.writer_out();
                g.m.unlock();
                if (k % 50 == 0) {
                    co_await sgcl::async::yield();
                }
            }
        }(g, writes)));
    }
    std::vector<std::thread> threads;
    for (int i = 0; i < 2; ++i) {
        threads.emplace_back([&] {
            for (int k = 0; k < 2000; ++k) {
                g.m.lock_shared();
                g.reader_in();
                ++reads;
                g.reader_out();
                g.m.unlock_shared();
            }
        });
        threads.emplace_back([&] {
            for (int k = 0; k < 500; ++k) {
                g.m.lock();
                g.writer_in();
                ++writes;
                g.writer_out();
                g.m.unlock();
            }
        });
    }
    for (auto& t : tasks) {
        t.wait();
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(reads, 20000);
    EXPECT_EQ(writes, 2000);
    EXPECT_EQ(g.violations, 0);
    EXPECT_EQ(g.readers, 0);
    EXPECT_EQ(g.writers, 0);
    EXPECT_TRUE(g.m.try_lock());
    g.m.unlock();
    sgcl::async::scheduler::stop();
}

namespace {
    // The start of a worker's thread refused, as std::thread refuses one
    // (the scheduler's test hook)
    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    template<class F>
    bool soon(F&& f) {
        auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (!f()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    sgcl::async::task<> read_once(sgcl::async::shared_mutex& m, std::atomic<int>& n) {
        auto g = co_await m.scoped_lock_shared();
        ++n;
    }

    sgcl::async::task<> write_once(sgcl::async::shared_mutex& m, std::atomic<int>& n) {
        auto g = co_await m.scoped_lock();
        ++n;
    }
}

// The writer's guard ends with two readers waiting for it and the workers
// stopped, which their wakes cannot start: the destructor throws nothing,
// wakes both (not the first alone) and lets the next writer in; the
// readers run when the workers next start
TEST(SharedMutex_Test, AWritersGuardWhoseWakesCannotStartTheWorkersLosesNoReader) {
    sgcl::async::shared_mutex m;
    std::atomic<int> read = {0};
    auto r1 = read_once(m, read);
    auto r2 = read_once(m, read);
    {
        auto g = m.scoped_lock().wait();
        r1.resume();                                           // by hand: their waits are tasks on the workers
        r2.resume();
        sgcl::async::detail::wait_for_idle_workers();          // both waiting for the writer
        sgcl::async::scheduler::stop();
        sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(read.load(), 0);
    (void)sgcl::async::scheduler::workers();
    ASSERT_TRUE(soon([&] { return r1.done() && r2.done(); }));
    EXPECT_EQ(read.load(), 2);
    EXPECT_TRUE(m.try_lock());                                 // the writers' mutex let go of too
    m.unlock();
    sgcl::async::scheduler::stop();
}

// A reader's guard ends with a writer waiting for it and the workers
// stopped: the same for the one wake of the writer
TEST(SharedMutex_Test, AReadersGuardWhoseWakeCannotStartTheWorkersLosesNoWriter) {
    sgcl::async::shared_mutex m;
    std::atomic<int> written = {0};
    auto w = write_once(m, written);
    {
        auto g = m.scoped_lock_shared().wait();
        w.resume();                                            // by hand: its wait for the reader is a task on the workers
        sgcl::async::detail::wait_for_idle_workers();
        sgcl::async::scheduler::stop();
        sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(written.load(), 0);
    (void)sgcl::async::scheduler::workers();
    ASSERT_TRUE(soon([&] { return w.done(); }));
    EXPECT_EQ(written.load(), 1);
    EXPECT_TRUE(m.try_lock_shared());
    m.unlock_shared();
    sgcl::async::scheduler::stop();
}

// The guards have the members of mutex::guard: owner() is the mutex held,
// release() lets go of it still locked, and both give nothing for an
// empty guard (moved from or released). A shared mutex is an object, not
// a handle, so the mutex is given by its address
TEST(SharedMutex_Test, TheGuardsHaveOwnerAndReleaseAsMutexGuard) {
    sgcl::async::shared_mutex m;
    {
        auto g = m.scoped_lock().wait();
        auto h = std::move(g);
        EXPECT_EQ(g.owner(), nullptr);
        EXPECT_EQ(g.release(), nullptr);
        EXPECT_EQ(h.owner(), &m);
        auto held = h.release();
        EXPECT_EQ(held, &m);
        EXPECT_EQ(h.owner(), nullptr);
        EXPECT_FALSE(m.try_lock_shared());                     // still locked, the caller's to unlock
        held->unlock();
    }
    {
        auto g = m.scoped_lock_shared().wait();
        auto h = std::move(g);
        EXPECT_EQ(g.owner(), nullptr);
        EXPECT_EQ(g.release(), nullptr);
        EXPECT_EQ(h.owner(), &m);
        auto held = h.release();
        EXPECT_EQ(held, &m);
        EXPECT_EQ(h.owner(), nullptr);
        EXPECT_FALSE(m.try_lock());                            // a reader still in
        held->unlock_shared();
    }
    EXPECT_TRUE(m.try_lock());
    m.unlock();
    static_assert(noexcept(std::declval<const sgcl::async::shared_mutex::guard&>().owner()));
    static_assert(noexcept(std::declval<const sgcl::async::shared_mutex::shared_guard&>().owner()));
}
