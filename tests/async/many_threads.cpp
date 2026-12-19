//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The waits of the async module under more threads than cores (RULES 7
// "Concurrent algorithms", DESIGN 1122, 1123): a wait for another thread
// between two of its steps is held up, now and then, by a thread the system
// took off its processor. A waiter that only pauses burns whole quanta then;
// the measure is the process's CPU time per operation, every thread's,
// against one thread doing the same operations (instructions do not show
// it: a pause retires few of them for the time it holds the core). The
// ratio of one run, the best of three; the figures are printed with
// SGCL_LINEARITY_VERBOSE. The singleflight scenario is of correctness, its
// lock's signal tested on the lock itself (tests/concurrent/many_threads.cpp).
// So is the descriptor's: the reactor's slot under more waiters in one
// direction than cores (its overflow list, its list of plain threads, each
// in a kernel queue of its own, and the slot's lock), under deadlines moved,
// stops of the reactor and closes while they wait, and under more
// connections than cores, each a reader task and a caller task against an
// answering plain thread, or plain threads on both ends (DESIGN 1432, 1443).
#include <sgcl/async/broadcast.h>
#include <sgcl/async/channel.h>   // the readers' hand-over to their callers
#include <sgcl/async/reactor.h>   // the slot's state after the close
#include <sgcl/async/scheduler.h>
#include <sgcl/async/singleflight.h>
#include <sgcl/async/coroutine.h>   // task, spawn
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/descriptor.h>   // the waits of io's descriptors: the users of the reactor's slot
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/linearity.h>   // process_cpu_seconds, report

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    // Twice the cores: the many side of every scenario
    unsigned many_threads() {
        return 2 * std::max(1u, std::thread::hardware_concurrency());
    }

    // k threads sending `sends` values in all into b, as many as they send
    // before `net` passes (a stall ends there, its sends counted short);
    // the values sent
    long broadcast_senders(sgcl::async::broadcast<long>& b, unsigned k, long sends, std::chrono::seconds net) {
        const auto end = std::chrono::steady_clock::now() + net;
        std::atomic<long> sent = {0};
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&b, &sent, end, k, sends] {
                long mine = 0;
                for (long i = 0; i < sends / long(k); ++i) {
                    if ((i & 255) == 0 && std::chrono::steady_clock::now() > end) {
                        break;
                    }
                    mine += b.send(i);
                }
                sent.fetch_add(mine);
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        return sent.load();
    }

    sgcl::async::task<long> broadcast_reader(sgcl::async::broadcast<long>::subscription s) {
        long got = 0;
        while (co_await s.receive()) {
            ++got;
        }
        co_return got;
    }
    // k threads, each `calls` / k runs of one key whose f returns at once;
    // the sum of what they got
    long flights_on_threads(sgcl::async::singleflight& flights, unsigned k, long calls) {
        std::atomic<long> total = {0};
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&flights, &total, k, calls] {
                sgcl::async::singleflight mine = flights;   // on this thread's stack
                sgcl::string key("key");
                long s = 0;
                for (long i = 0; i < calls / long(k); ++i) {
                    s += mine.run(key, [] { return 1L; }).wait();
                }
                total.fetch_add(s);
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        return total.load();
    }
}

// More threads than cores and than the ring's slots sending into a
// broadcast at once, a task reading: a sender a lap ahead waits for the
// commit of the position a lap behind it, the reader for the commit of the
// next one. A sender took its position first and waited for the lap after,
// so every commit behind it waited for that one thread, which the system
// had taken off its processor among more threads than cores: a convoy, a
// commit per scheduling of one given thread. With waits that only paused,
// the old code's run here under load 113: 40 544 of 192 000 sends in the 20
// s net, 289 s of CPU, a ratio of 54 568 at best; with waits that yield and
// the position still taken first, 52 224 to 104 832 sends, 13 s of CPU, a
// ratio of 762 at best. Now a sender waits holding no position and the
// waits yield (StepWait): every send ends within a second under load 114,
// at 1.8 to 27 times one thread's CPU per send (each attempt's ratio of the
// first version of this test, 192 000 sends; DESIGN 1123). The bound, 50,
// lies a factor of 15 below the yielding convoy and twice above the worst
// attempt seen; the 20 s net is the stall's own signal, 40 times the time
// the sends take under that load
TEST(ManyThreads_Test, ManySendersPastTheRingOfABroadcastEndWithoutStalling) {
    const double bound = sanitizer::slowdown > 1 ? 100.0 : 50.0;
    const unsigned k = many_threads();
    const long sends = long(k) * 10000 / long(sanitizer::work_factor);
    double best = 1e300;
    for (int attempt = 0; attempt < 3 && best > bound; ++attempt) {
        sgcl::async::broadcast<long> b(16);
        auto reader = sgcl::async::spawn(broadcast_reader(b.subscribe()));
        const double c0 = linearity::process_cpu_seconds();
        const long one = broadcast_senders(b, 1, sends, std::chrono::seconds(20));
        const double c1 = linearity::process_cpu_seconds();
        const long many = broadcast_senders(b, k, sends, std::chrono::seconds(20));
        const double c2 = linearity::process_cpu_seconds();
        b.close();
        EXPECT_GT(reader.wait(), 0);
        EXPECT_EQ(one, sends);
        const double ratio = ((c2 - c1) / double(std::max(many, 1L))) / (std::max(c1 - c0, 1e-3) / double(std::max(one, 1L)));
        linearity::report("one thread " + std::to_string(c1 - c0) + " s of CPU for " + std::to_string(one) + " sends, " + std::to_string(k) +
                          " threads " + std::to_string(c2 - c1) + " s for " + std::to_string(many) + ": ratio " + std::to_string(ratio));
        EXPECT_EQ(many, sends - sends % long(k));   // the stall: the sends cut short by the net
        best = std::min(best, ratio);
        if (many != sends - sends % long(k)) {
            break;
        }
    }
    EXPECT_LE(best, bound);
    sgcl::async::scheduler::stop();
}

// Twice as many threads as cores on one key of a singleflight: its shard's
// lock, the library's lock of a short hold (core/detail/park_lock.h, whose
// waiters park after a bounded spin: tests/concurrent/many_threads.cpp), is
// held now and then by a thread taken off its processor. A scenario of
// correctness: every call ends with f's value. Its CPU per call against one
// thread is printed, not asserted (the line's contention, which moves with
// the machine's load: 29 for the old exchange loop and 46 for the new lock
// at load 32, 2 x 4 000 calls a thread); the old form's cost is in the
// package's A/B (bench_coordination sfmany, DESIGN 1123)
TEST(ManyThreads_Test, ManyThreadsOnOneSingleflightKeyGetEveryValue) {
    const unsigned k = many_threads();
    const long calls = long(k) * 4000 / long(sanitizer::work_factor);
    sgcl::async::singleflight flights;
    flights_on_threads(flights, k, long(k) * 100);   // the threads' first calls, the shard's buckets
    const double c0 = linearity::process_cpu_seconds();
    EXPECT_EQ(flights_on_threads(flights, 1, calls), calls);
    const double c1 = linearity::process_cpu_seconds();
    EXPECT_EQ(flights_on_threads(flights, k, calls), calls - calls % long(k));
    const double c2 = linearity::process_cpu_seconds();
    linearity::report("one thread " + std::to_string(c1 - c0) + " s of CPU, " + std::to_string(k) + " threads " + std::to_string(c2 - c1) +
                      " s: ratio " + std::to_string((c2 - c1) / std::max(c1 - c0, 1e-3)));
    sgcl::async::scheduler::stop();
}

namespace {
    using Descriptor = sgcl::io::detail::Descriptor;
    using WaitResult = sgcl::io::detail::WaitResult;

    // A descriptor in a managed object, as io's files and net's sockets keep it
    struct DescriptorHolder {
        explicit DescriptorHolder(int fd)
        : d(fd) {
        }

        Descriptor d;
    };

    // What a reader on a plain thread saw: plain data its own thread
    // writes, read after the join (pitfall 11)
    struct ReaderTally {
        long bytes = 0;
        long waits = 0;
        long long slowest_us = 0;   // its longest wait() call
        int wrong = 0;              // a call or a wait that answered what it should not
    };

    // A byte at a time, a wait on every EAGAIN, until the descriptor
    // closes: a ready answered without a byte (another reader took it, or
    // the deadline moved) is tried again, as a read of io does
    void read_on_thread(Descriptor& d, std::atomic<long>& total, std::atomic<unsigned>& ended, ReaderTally& my) {
        for (;;) {
            sgcl::io::detail::Operation op(d);
            if (!op) {
                break;   // closing: no operation starts
            }
            d.prepare(Descriptor::Read);
            char c;
            ssize_t n = ::recv(d.fd(), &c, 1, 0);
            if (n == 1) {
                ++my.bytes;
                total.fetch_add(1);
                continue;
            }
            if (n != -1 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                ++my.wrong;
                break;
            }
            const auto t0 = std::chrono::steady_clock::now();
            WaitResult r = d.wait(Descriptor::Read);
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
            my.slowest_us = std::max<long long>(my.slowest_us, us);
            ++my.waits;
            if (r == WaitResult::closed) {
                break;
            }
            if (r != WaitResult::ready) {
                ++my.wrong;
                break;
            }
        }
        ended.fetch_add(1);
    }

    // The same in a task: the bytes it read
    sgcl::async::task<long> read_in_task(sgcl::tracked_ptr<DescriptorHolder> h, std::atomic<long>* total, std::atomic<int>* wrong) {
        long bytes = 0;
        for (;;) {
            sgcl::io::detail::Operation op(h->d);
            if (!op) {
                break;
            }
            h->d.prepare(Descriptor::Read);
            char c;
            ssize_t n = ::recv(h->d.fd(), &c, 1, 0);
            if (n == 1) {
                ++bytes;
                total->fetch_add(1);
                continue;
            }
            if (n != -1 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                wrong->fetch_add(1);
                break;
            }
            WaitResult r = co_await h->d.async_wait(Descriptor::Read);
            if (r == WaitResult::closed) {
                break;
            }
            if (r != WaitResult::ready) {
                wrong->fetch_add(1);
                break;
            }
        }
        co_return bytes;
    }
}

// More readers than cores on one direction of one descriptor: plain threads
// (twice the cores) and, beside them, tasks (as many as the workers). Every
// task past the first in the direction goes on the slot's overflow list
// under the slot's lock (PollSlot::push), every byte written wakes the list
// whole under the same lock (_wake_overflow), and the readers that find no
// byte wait again; the plain threads go on the slot's list of threads under
// the same lock, each blocked in its own kernel queue, two of them with the
// number registered (DESIGN 1443, 1452); meanwhile a thread moves the direction's
// deadline over and over, each move waking the waits, whose look after
// their push then takes them back off the list (PollSlot::remove, a walk
// under the lock), and taking the list of threads whole (thread_wake_all).
// A scenario of correctness (DESIGN 1122, 1123): every byte read once,
// every wait answering ready or, at the close, closed, every reader ending
// within the hang net, nothing left on the slot after the close. With the
// slot's lock a compare-exchange loop that only paused, it stalled under the
// thread sanitizer in 3 of 3 runs, each ended at its cap of 120 s: the
// holders' release stores waited for the runtime's hold of the word, which
// the spinners' compare-exchanges kept taking (the scheduler's hand-over's
// mechanism, DESIGN 1430); in the optimized build it passed, a single wait
// for the lock reaching 1.4 and 7.8 ms behind a hold of a few stores in 2 of
// 10 runs under load (a counted probe build; DESIGN 1431)
TEST(ManyThreads_Test, ManyThreadsAndTasksWaitingOnOneDescriptorAllEnd) {
    const unsigned threads = many_threads();
    const unsigned tasks = std::max(2u, sgcl::async::scheduler::workers());
    const long bytes = long(2000 / sanitizer::work_factor);
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    for (int fd : p) {
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    }
    const int peer = p[0];
    sgcl::tracked_ptr<DescriptorHolder> h = sgcl::make_tracked<DescriptorHolder>(p[1]);
    const int fd = h->d.fd();
    std::atomic<long> total = {0};
    std::atomic<int> wrong = {0};
    std::atomic<unsigned> ended = {0};
    std::vector<ReaderTally> tally(threads);
    std::vector<std::thread> readers;
    for (unsigned t = 0; t < threads; ++t) {
        readers.emplace_back([&h, &total, &ended, &my = tally[t]] { read_on_thread(h->d, total, ended, my); });
    }
    std::vector<sgcl::async::task<long>> in_tasks;
    for (unsigned t = 0; t < tasks; ++t) {
        in_tasks.push_back(sgcl::async::spawn(read_in_task(h, &total, &wrong)));
    }
    std::atomic<bool> moving = {true};
    std::atomic<long> moves = {0};
    std::thread mover([&h, &moving, &moves] {
        while (moving.load()) {
            h->d.set_deadline(Descriptor::Read, {});   // none: the waits woken, a generation moved, their look takes them back
            moves.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
    });
    const auto began = std::chrono::steady_clock::now();
    const auto net = std::chrono::steady_clock::now() + test_wait::hang_net();
    bool all_read = true;
    const char b = 'x';
    for (long i = 0; i < bytes && all_read; ++i) {
        while (::send(peer, &b, 1, 0) != 1) {
            std::this_thread::yield();
        }
        while (total.load() < i + 1 && std::chrono::steady_clock::now() < net) {   // read before the next: a wake of the whole list a byte
            std::this_thread::yield();
        }
        all_read = total.load() == i + 1;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    moving = false;
    mover.join();
    sgcl::async::detail::PollSlot* slot = sgcl::async::detail::reactor_instance().find(fd);
    h->d.close();   // every wait ends closed, and no operation starts
    const bool all_ended = test_wait::eventually([&] { return ended.load() == threads; });
    EXPECT_TRUE(all_ended) << ended.load() << " of " << threads << " readers on threads ended within the hang net";
    for (auto& r : readers) {
        r.join();
    }
    long read_in_tasks = 0;
    for (auto& t : in_tasks) {
        read_in_tasks += t.wait();
    }
    long read_on_threads = 0;
    long waits = 0;
    long long slowest = 0;
    int wrong_on_threads = 0;
    for (const ReaderTally& my : tally) {
        read_on_threads += my.bytes;
        waits += my.waits;
        slowest = std::max(slowest, my.slowest_us);
        wrong_on_threads += my.wrong;
    }
    EXPECT_TRUE(all_read) << total.load() << " of " << bytes << " bytes read within the hang net";
    EXPECT_EQ(total.load(), bytes);
    EXPECT_EQ(read_on_threads + read_in_tasks, bytes);
    EXPECT_EQ(wrong.load() + wrong_on_threads, 0);
    ASSERT_NE(slot, nullptr);
    EXPECT_FALSE(slot->overflow(Descriptor::Read)) << "a waiter left on the slot's list";
    EXPECT_FALSE(slot->waiter(Descriptor::Read));
    EXPECT_FALSE(slot->frame(Descriptor::Read));
    EXPECT_EQ(slot->threads[Descriptor::Read].load(), 0u) << "a thread left on the slot's list of threads";
    ::close(peer);
    std::printf("[ waits  ] %u threads and %u tasks on one descriptor: %ld bytes in %lld ms, %ld on threads; %ld waits on "
                "threads, the longest %lld us; %ld deadline moves\n",
                threads, tasks, bytes, (long long)ms, read_on_threads, waits, slowest, moves.load());
    sgcl::async::scheduler::stop();
}

namespace {
    // The answering end of a connection on a plain thread: what it reads
    // it writes back, a wait on every EAGAIN, until the other end closes;
    // false for a call or a wait that answered what it should not
    bool echo_on_thread(Descriptor& d) {
        for (;;) {
            sgcl::io::detail::Operation op(d);
            if (!op) {
                return true;
            }
            d.prepare(Descriptor::Read);
            char b[64];
            ssize_t n = ::recv(d.fd(), b, sizeof b, 0);
            if (n == 0) {
                return true;   // the client's end closed
            }
            if (n > 0) {
                for (ssize_t off = 0; off < n;) {   // a few bytes into an empty buffer: EAGAIN only for a moment
                    ssize_t w = ::send(d.fd(), b + off, size_t(n - off), 0);
                    if (w > 0) {
                        off += w;
                    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        std::this_thread::yield();
                    } else {
                        return false;
                    }
                }
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                return false;
            }
            WaitResult r = d.wait(Descriptor::Read);
            if (r == WaitResult::closed) {
                return true;
            }
            if (r != WaitResult::ready) {
                return false;
            }
        }
    }

    // The client's reader: every byte of the connection handed to the
    // caller through the channel, the channel closed when the descriptor
    // closes (the structure of net's clients: one reader a connection, the
    // operation waiting on what it hands over)
    sgcl::async::task<> reader_task(sgcl::tracked_ptr<DescriptorHolder> h, sgcl::async::channel<char> answers, std::atomic<int>* wrong) {
        for (;;) {
            char c = 0;
            bool got = false;
            {
                sgcl::io::detail::Operation op(h->d);
                if (!op) {
                    break;
                }
                h->d.prepare(Descriptor::Read);
                ssize_t n = ::recv(h->d.fd(), &c, 1, 0);
                if (n == 1) {
                    got = true;
                } else if (n != -1 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    wrong->fetch_add(1);
                    break;
                } else {
                    WaitResult r = co_await h->d.async_wait(Descriptor::Read);
                    if (r == WaitResult::closed) {
                        break;
                    }
                    if (r != WaitResult::ready) {
                        wrong->fetch_add(1);
                        break;
                    }
                }
            }
            if (got && !co_await answers.send(c)) {
                break;
            }
        }
        answers.close();
    }

    // The client's operations: a byte written, its answer awaited from the
    // reader, `rounds` times; the answers that came back right
    sgcl::async::task<long> caller_task(sgcl::tracked_ptr<DescriptorHolder> h, sgcl::async::channel<char> answers, long rounds, std::atomic<unsigned>* done) {
        long right = 0;
        for (long i = 0; i < rounds; ++i) {
            const char b = char('a' + i % 26);
            while (::send(h->d.fd(), &b, 1, 0) != 1) {
                if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    done->fetch_add(1);
                    co_return right;
                }
            }
            auto a = co_await answers.receive();
            if (!a) {
                break;   // the reader ended: a close past the net
            }
            right += *a == b;
        }
        done->fetch_add(1);
        co_return right;
    }
}

// Twice as many connections as cores, each a client of net's structure, a
// reader task handing every answer to a caller task that waits for it, and
// on the other end a plain thread answering through io's descriptor wait:
// more plain threads than cores waiting on descriptors of their own beside
// twice as many tasks, every answer a wake of the reactor's slot, of a plain
// thread or of a task, and of the caller by its reader. A scenario of
// correctness (DESIGN 1122) for the paths package 1432 measured and left as
// they are: every answer back to its caller and right, every caller ending
// within the hang net, every reader and answering thread ending at the
// close, nothing left on a slot
TEST(ManyThreads_Test, ManyConnectionsEachWithAReaderTaskAnswerEveryCall) {
    using sgcl::async::detail::PollSlot;
    const unsigned k = many_threads();
    const long rounds = long(400 / sanitizer::work_factor) + 1;
    sgcl::vector<sgcl::tracked_ptr<DescriptorHolder>> clients;   // on this stack: a library container (RULES 3.1)
    sgcl::vector<sgcl::tracked_ptr<DescriptorHolder>> servers;
    for (unsigned i = 0; i < k; ++i) {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        for (int fd : p) {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        }
        clients.push_back(sgcl::make_tracked<DescriptorHolder>(p[1]));
        servers.push_back(sgcl::make_tracked<DescriptorHolder>(p[0]));
    }
    std::atomic<int> wrong = {0};
    std::atomic<unsigned> echoes_ended = {0};
    std::vector<std::thread> echoes;
    for (unsigned i = 0; i < k; ++i) {
        echoes.emplace_back([&servers, i, &wrong, &echoes_ended] {   // the vector on this stack outlives the joins
            if (!echo_on_thread(servers[i]->d)) {
                wrong.fetch_add(1);
            }
            echoes_ended.fetch_add(1);
        });
    }
    std::atomic<unsigned> callers_done = {0};
    sgcl::vector<sgcl::async::task<>> readers;
    sgcl::vector<sgcl::async::task<long>> callers;
    const auto began = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < k; ++i) {
        sgcl::async::channel<char> answers;
        readers.push_back(sgcl::async::spawn(reader_task(clients[i], answers, &wrong)));
        callers.push_back(sgcl::async::spawn(caller_task(clients[i], answers, rounds, &callers_done)));
    }
    const bool all_done = test_wait::eventually([&] { return callers_done.load() == k; });
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    EXPECT_TRUE(all_done) << callers_done.load() << " of " << k << " callers ended within the hang net";
    std::vector<PollSlot*> slots;
    for (auto& c : clients) {
        slots.push_back(sgcl::async::detail::reactor_instance().find(c->d.fd()));
        c->d.close();   // the reader's wait ends closed and the reader closes its channel; the answering end reads the end
    }
    long right = 0;
    for (auto& t : callers) {
        right += t.wait();
    }
    for (auto& t : readers) {
        t.wait();
    }
    EXPECT_TRUE(test_wait::eventually([&] { return echoes_ended.load() == k; })) << echoes_ended.load() << " of " << k << " answering threads ended";
    for (auto& t : echoes) {
        t.join();
    }
    for (auto& s : servers) {
        s->d.close();
    }
    EXPECT_EQ(right, long(k) * rounds);
    EXPECT_EQ(wrong.load(), 0);
    for (PollSlot* slot : slots) {
        ASSERT_NE(slot, nullptr);
        EXPECT_FALSE(slot->overflow(Descriptor::Read)) << "a waiter left on a slot's list";
        EXPECT_FALSE(slot->waiter(Descriptor::Read));
        EXPECT_FALSE(slot->frame(Descriptor::Read));
    }
    std::printf("[ calls  ] %u connections, a reader task and a caller task each, answered by %u plain threads: %ld calls in %lld ms\n",
                k, k, long(k) * rounds, (long long)ms);
    sgcl::async::scheduler::stop();
}

namespace {
    // The slot's lock taken and let go of by the test, in the form the
    // library has: the park lock (lock, unlock) or, before it, the word
    // itself (the old-code check builds this test over the old header)
    template<class L>
    void hold_slot_lock(L& l) {
        if constexpr (requires { l.lock(); }) {
            l.lock();
        } else {
            uint32_t e = 0;
            while (!l.compare_exchange_weak(e, 1, std::memory_order_acquire)) {
                e = 0;
                std::this_thread::yield();
            }
        }
    }

    template<class L>
    void let_go_of_slot_lock(L& l) {
        if constexpr (requires { l.unlock(); }) {
            l.unlock();
        } else {
            l.store(0, std::memory_order_release);
        }
    }
}

// Twice as many threads as cores wait on one direction of one descriptor
// behind a waiter that holds it, while the test holds the slot's lock for
// half a second: each waiter goes for the lock in its join to the slot's
// list of threads (in its push to the overflow list, before DESIGN 1443), spins its
// bounded while (64 rounds of the backoff, about 2 ms of a core) and parks,
// so the waiters' CPU time while the holder is away is about 2 ms each,
// whatever the hold. The compare-exchange loop the slot had only paused:
// its waiters spent the whole hold on a core, and under the thread
// sanitizer a holder's release waited for them for minutes
// (ManyThreadsAndTasksWaitingOnOneDescriptorAllEnd stalled past its cap of
// 120 s in 3 of 3 runs; DESIGN 1431). The bound, 10 ms a waiter, as for the
// park lock itself (tests/concurrent/many_threads.cpp); once the lock is let
// go of, the close ends every wait, listed or still at the lock
TEST(ManyThreads_Test, WaitersBehindAHeldSlotLockStopTakingProcessorTime) {
    const unsigned k = many_threads();
    const double bound = 0.010 * k * double(sanitizer::slowdown);
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    for (int fd : p) {
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    }
    sgcl::tracked_ptr<DescriptorHolder> h = sgcl::make_tracked<DescriptorHolder>(p[1]);
    std::atomic<unsigned> ended = {0};
    std::atomic<int> wrong = {0};
    auto one_wait = [&h, &ended, &wrong] {
        sgcl::io::detail::Operation op(h->d);
        if (!op || h->d.wait(Descriptor::Read) != WaitResult::closed) {
            wrong.fetch_add(1);   // nothing is sent: the close ends every wait
        }
        ended.fetch_add(1);
    };
    std::thread ahead(one_wait);   // holds the direction: the others go behind it, through the lock
    sgcl::async::detail::PollSlot* slot = nullptr;
    ASSERT_TRUE(test_wait::eventually([&] {
        slot = sgcl::async::detail::reactor_instance().find(h->d.fd());
        return slot && ((slot->state[Descriptor::Read].load() & sgcl::async::detail::PollSlot::Parked) || slot->threads[Descriptor::Read].load() != 0);
    }));
    hold_slot_lock(slot->lock);
    std::atomic<unsigned> started = {0};
    const double c0 = linearity::process_cpu_seconds();
    std::vector<std::thread> behind;
    for (unsigned t = 0; t < k; ++t) {
        behind.emplace_back([&one_wait, &started] {
            started.fetch_add(1);
            one_wait();
        });
    }
    while (started.load() < k) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));   // the holder away: the scenario's length, not a wait for a condition
    const double c1 = linearity::process_cpu_seconds();
    EXPECT_EQ(ended.load(), 0u);
    let_go_of_slot_lock(slot->lock);
    h->d.close();   // a wait listed is woken, one still at the lock looks after its push and takes itself back: closed either way
    EXPECT_TRUE(test_wait::eventually([&] { return ended.load() == k + 1; })) << ended.load() << " of " << k + 1 << " waits ended";
    ahead.join();
    for (auto& t : behind) {
        t.join();
    }
    ::close(p[0]);
    EXPECT_EQ(wrong.load(), 0);
    linearity::report(std::to_string(k) + " waiters behind a slot lock held 0.5 s: " + std::to_string(c1 - c0) + " s of CPU, bound " + std::to_string(bound));
    EXPECT_LE(c1 - c0, bound);
    sgcl::async::scheduler::stop();
}

namespace {
    // What the readers of the scenario below saw, over every round
    struct ScenarioCounts {
        std::atomic<long> got = {0};
        std::atomic<long> results[5] = {};   // by WaitResult
        std::atomic<long> ended = {0};
    };

    // The settled stop of the scenario below: the deadline moves the mover
    // has made (in every round, never going back), the round's slot, and
    // the most moves a wait on that slot saw before it began and then was
    // in the kernel or parked. A wait begun after the mover's last move
    // has a deadline that neither passes nor moves again, so a stop
    // answers it cancelled (Descriptor::_result answers a closed descriptor
    // first, then a passed deadline, then a moved one, which says look
    // again, then a stop)
    std::atomic<long> scenario_moves = {0};
    std::atomic<sgcl::async::detail::PollSlot*> scenario_slot = {nullptr};
    std::atomic<long> scenario_waited_from = {-1};
    thread_local long scenario_wait_from = -2;   // the moves this thread saw before its wait (a task's: read on its worker before its co_await, no suspension between)

    void scenario_settled_wait(sgcl::async::detail::PollSlot& s) noexcept {
        if (&s != scenario_slot.load()) {
            return;
        }
        const long from = scenario_wait_from;
        long seen = scenario_waited_from.load();
        while (seen < from && !scenario_waited_from.compare_exchange_weak(seen, from)) {
        }
    }

    // A reader of the scenario on a plain thread, a byte at a time. `held`:
    // the wait made inside the try's operation, as net's sockets make it;
    // else outside any, a wait that holds nothing of its own. A timeout and
    // a cancellation are answers the scenario makes: the reader tries again
    void scenario_reader(Descriptor& d, ScenarioCounts& c, bool held) {
        for (;;) {
            WaitResult r = WaitResult::ready;
            bool outside = false;
            {
                sgcl::io::detail::Operation op(d);
                if (!op) {
                    break;
                }
                d.prepare(Descriptor::Read);
                char b;
                ssize_t n = ::recv(d.fd(), &b, 1, 0);
                if (n == 1) {
                    c.got.fetch_add(1);
                    continue;
                }
                if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    break;
                }
                if (held) {
                    scenario_wait_from = scenario_moves.load();
                    r = d.wait(Descriptor::Read);
                } else {
                    outside = true;
                }
            }
            if (outside) {
                scenario_wait_from = scenario_moves.load();
                r = d.wait(Descriptor::Read);
            }
            c.results[int(r)].fetch_add(1);
            if (r == WaitResult::closed || r == WaitResult::failed) {
                break;
            }
        }
        c.ended.fetch_add(1);
    }

    sgcl::async::task<> scenario_task_reader(sgcl::tracked_ptr<DescriptorHolder> h, ScenarioCounts* c) {
        for (;;) {
            sgcl::io::detail::Operation op(h->d);
            if (!op) {
                break;
            }
            h->d.prepare(Descriptor::Read);
            char b;
            ssize_t n = ::recv(h->d.fd(), &b, 1, 0);
            if (n == 1) {
                c->got.fetch_add(1);
                continue;
            }
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                break;
            }
            scenario_wait_from = scenario_moves.load();
            WaitResult r = co_await h->d.async_wait(Descriptor::Read);
            c->results[int(r)].fetch_add(1);
            if (r == WaitResult::closed || r == WaitResult::failed) {
                break;
            }
        }
        c->ended.fetch_add(1);
    }

    // The steps of the plain threads' waits the scenario counts, on every
    // slot (src/async/thread_wait.h): a wake that named nothing of its wait
    // (a stray user event, an event of another number) must never come
    std::atomic<long> scenario_steps[int(sgcl::async::detail::ThreadWaitStep::settled) + 1] = {};

    bool scenario_hook(sgcl::async::detail::PollSlot& slot, int, sgcl::async::detail::ThreadWaitStep s) {
        scenario_steps[int(s)].fetch_add(1, std::memory_order_relaxed);
        if (s == sgcl::async::detail::ThreadWaitStep::blocking) {
            scenario_settled_wait(slot);   // a plain thread's wait in its own kernel queue, after its look at the causes
        }
        return false;
    }

    // A wait in the slot's word (a task's; a thread's where it has no queue
    // of its own), after its look at the causes, parked
    void scenario_look_hook(sgcl::async::detail::PollSlot& slot, int, bool after, bool taken) {
        if (after && !taken) {
            scenario_settled_wait(slot);
        }
    }
}

// The scenario of many threads for the plain threads' waits in kernel
// queues of their own (RULES 7 "Concurrent algorithms"; DESIGN 1443, 1452): each
// round twice the cores of plain threads and 8 tasks read one socket a byte
// at a time, half of the threads waiting outside any operation, while
// another thread moves the read deadline (far; into the past, so the waits
// time out; a little ahead, so the deadline's timer wakes them); the round
// ends with a close made while most readers are blocked, every fifth round
// first with two stops of the reactor (the waits ended, the next one
// starts it again): one while the deadline moves, whose waits answer as
// Descriptor::_result orders the causes, a moved or passed deadline before
// the stop, so that few or none of them answer cancelled (DESIGN 1668: none
// in a pass under the address sanitizer); and one after the mover has
// ended, once a wait begun after its last move is in the kernel or parked,
// which that wait answers cancelled. Each round takes a new socket pair, so the numbers of
// the round before come again. Every byte is read (no wake lost), every
// reader ends, the descriptor is released, no slot keeps a waiter, and no
// thread's wait is woken for anything not its own; the timeouts and the
// cancellations the scenario makes are seen, and so is the handover of the
// registration (two threads of a list registered, the last that leaves
// handing on). Also the measured pair of packages 1443 and 1452
// (benchmarks: `async descmany` at twice the cores, `net
// pingpong_threadmany`)
TEST(ManyThreads_Test, ManyThreadsOnOneDescriptorWithDeadlinesStopsAndClosesAllEnd) {
    using sgcl::async::detail::PollSlot;
    using Step = sgcl::async::detail::ThreadWaitStep;
    const unsigned threads = many_threads();
    const unsigned tasks = 8;
    const long rounds = std::max(10L, long(40 / sanitizer::work_factor));
    const long bytes = 96;
    for (auto& n : scenario_steps) {
        n = 0;
    }
    scenario_moves = 0;
    scenario_waited_from = -1;
    sgcl::async::detail::poll_thread_test_hook.store(&scenario_hook);
    sgcl::async::detail::poll_look_test_hook.store(&scenario_look_hook);
    struct HookOff {
        ~HookOff() {
            sgcl::async::detail::poll_thread_test_hook.store(nullptr);
            sgcl::async::detail::poll_look_test_hook.store(nullptr);
            scenario_slot.store(nullptr);
        }
    } off;
    ScenarioCounts total;
    const auto began = std::chrono::steady_clock::now();
    for (long round = 0; round < rounds; ++round) {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        for (int fd : p) {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        }
        const int number = p[1];
        sgcl::tracked_ptr<DescriptorHolder> h = sgcl::make_tracked<DescriptorHolder>(p[1]);
        scenario_slot = sgcl::async::detail::reactor_instance().slot(number);
        ScenarioCounts c;
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < threads; ++t) {
            ts.emplace_back([&h, &c, t] { scenario_reader(h->d, c, t % 2 == 0); });
        }
        sgcl::vector<sgcl::async::task<>> jobs;
        for (unsigned t = 0; t < tasks; ++t) {
            jobs.push_back(sgcl::async::spawn(scenario_task_reader(h, &c)));
        }
        std::atomic<bool> moving = {true};
        std::thread mover([&h, &moving, round] {
            for (long i = 0; moving.load(); ++i) {
                // far, then (every fourth move) a deadline already passed: the waits time out and look again
                const auto t = sgcl::clock::now() + (i % 4 == 3 ? -std::chrono::milliseconds(1) : std::chrono::milliseconds(3600000));
                h->d.set_deadline(Descriptor::Read, t);
                if ((i + round) % 8 == 5) {
                    h->d.set_deadline(Descriptor::Read, sgcl::clock::now() + std::chrono::microseconds(200));   // passes while they wait: its timer wakes them
                }
                scenario_moves.fetch_add(1);   // after the moves: a wait that reads the count after it reads their generation
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
            h->d.set_deadline(Descriptor::Read, {});
            scenario_moves.fetch_add(1);
        });
        bool all_read = true;
        for (long i = 0; i < bytes && all_read; ++i) {
            const char b = 'x';
            while (::send(p[0], &b, 1, 0) != 1) {
                std::this_thread::yield();
            }
            if (i % 16 == 15) {
                all_read = test_wait::eventually([&] { return c.got.load() == i + 1; });   // every byte read: no wake lost
            }
        }
        all_read = all_read && test_wait::eventually([&] { return c.got.load() == bytes; });
        EXPECT_TRUE(all_read) << "round " << round << ": " << c.got.load() << " of " << bytes << " bytes read";
        if (round % 5 == 4) {
            sgcl::async::detail::reactor_instance().stop();   // the waits end; the readers wait again, and the next wait starts the reactor
        }
        moving = false;
        mover.join();
        if (round % 5 == 4) {
            // the settled stop: a wait begun after the last move in the
            // kernel or parked (the readers have no byte and no deadline
            // left, so it waits until something ends it), then the stop,
            // which it answers cancelled. The mover's last move wakes every
            // wait before it adds to the count, so the readers may all have
            // read the count before its add and parked again with nothing
            // to wake them (a mover held there: DESIGN 1668, review D1):
            // when no such wait comes within 20 ms, the test makes the move
            // again, which wakes every wait to read the count after its add
            long last = scenario_moves.load();
            auto poked = std::chrono::steady_clock::now();
            EXPECT_TRUE(test_wait::eventually([&] {
                if (scenario_waited_from.load() >= last) {
                    return true;
                }
                if (std::chrono::steady_clock::now() - poked >= std::chrono::milliseconds(20)) {
                    h->d.set_deadline(Descriptor::Read, {});
                    last = scenario_moves.fetch_add(1) + 1;
                    poked = std::chrono::steady_clock::now();
                }
                return scenario_waited_from.load() >= last;
            })) << "round " << round << ": no wait begun after the last move";
            const long cancelled = c.results[int(WaitResult::cancelled)].load();   // read right before the settled stop, after the readers came back from the stop above (review O1)
            sgcl::async::detail::reactor_instance().stop();
            EXPECT_TRUE(test_wait::eventually([&] { return c.results[int(WaitResult::cancelled)].load() > cancelled; }))
                << "round " << round << ": a wait begun after the last move did not answer the stop cancelled";
        }
        std::this_thread::sleep_for(std::chrono::microseconds(300));   // most readers blocked again: the scenario's shape, not a wait for a condition
        h->d.close();
        const bool all_ended = test_wait::eventually([&] { return c.ended.load() == long(threads + tasks); });
        if (!all_ended) {
            ADD_FAILURE() << "round " << round << ": " << c.ended.load() << " of " << threads + tasks << " readers ended within the hang net";
            std::abort();   // a reader left blocked: its thread cannot be joined
        }
        for (auto& t : ts) {
            t.join();
        }
        for (auto& j : jobs) {
            j.wait();
        }
        EXPECT_TRUE(h->d.released()) << "round " << round;
        if (PollSlot* s = sgcl::async::detail::reactor_instance().find(number)) {
            for (int dir = 0; dir < 2; ++dir) {
                // Claim and Parked: a waiter in the word. Not Overflow: a task's wait that holds nothing and pushes
                // after the close cleared the word leaves the bit (PollSlot's own comment)
                EXPECT_EQ(s->threads[dir].load(), 0u) << "round " << round;
                EXPECT_EQ(s->state[dir].load() & (PollSlot::Claim | PollSlot::Parked), 0u) << "round " << round;
            }
        }
        ::close(p[0]);
        total.got.fetch_add(c.got.load());
        for (int i = 0; i < 5; ++i) {
            total.results[i].fetch_add(c.results[i].load());
        }
        if (HasFailure()) {
            break;
        }
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    EXPECT_EQ(scenario_steps[int(Step::stray)].load(), 0) << "a thread's wait woken for nothing of its own";
#if SGCL_REACTOR_KQUEUE
    // the handover, made only when the last registered thread leaves with a
    // thread behind it: two registered threads woken by one byte both leave,
    // and the interrupts take every list whole for the threads to join
    // again, so it is made in every run (DESIGN 1452); elsewhere a thread
    // waits in the slot's word and nothing is handed on
    EXPECT_GT(scenario_steps[int(Step::handing)].load(), 0) << "no registration handed on: the scenario did not test the handover";
#endif
    EXPECT_EQ(total.results[int(WaitResult::failed)].load(), 0);
    EXPECT_GT(total.results[int(WaitResult::timed_out)].load(), 0) << "the scenario made no timeout: it did not test them";
    EXPECT_GT(total.results[int(WaitResult::cancelled)].load(), 0) << "the scenario made no cancellation: it did not test them";
    auto step = [](Step s) { return scenario_steps[int(s)].load(); };
    std::printf("[ thread ] %ld rounds of %u threads and %u tasks on one descriptor: %ld bytes in %lld ms; ready %ld, closed %ld, "
                "timed out %ld, cancelled %ld; kernel waits %ld, by the descriptor %ld, taken %ld, handed on %ld, "
                "nudged %ld, settled %ld, stray %ld\n",
                rounds, threads, tasks, total.got.load(), (long long)ms, total.results[0].load(), total.results[1].load(),
                total.results[2].load(), total.results[3].load(), step(Step::blocking), step(Step::fired), step(Step::taken),
                step(Step::handing), step(Step::made_head), step(Step::settled), step(Step::stray));
    sgcl::async::scheduler::stop();
}

namespace {
    // A client's calls on a plain thread: a byte written, its answer read,
    // a wait on every EAGAIN; the answers that came back right
    long calls_on_thread(Descriptor& d, long rounds) {
        long right = 0;
        for (long i = 0; i < rounds; ++i) {
            const char b = char('a' + i % 26);
            while (::send(d.fd(), &b, 1, 0) != 1) {
                if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    return right;
                }
                std::this_thread::yield();
            }
            for (;;) {
                sgcl::io::detail::Operation op(d);
                if (!op) {
                    return right;
                }
                d.prepare(Descriptor::Read);
                char a;
                ssize_t n = ::recv(d.fd(), &a, 1, 0);
                if (n == 1) {
                    right += a == b;
                    break;
                }
                if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    return right;
                }
                if (d.wait(Descriptor::Read) != WaitResult::ready) {
                    return right;
                }
            }
        }
        return right;
    }
}

// Twice as many connections as cores, a plain thread on each end: a client
// that writes a byte and waits for its answer, an answering thread that
// writes back what it reads, every wait a plain thread's in its own kernel
// queue (DESIGN 1443). A scenario of correctness (RULES 7) and the shape of
// the package's measured client loop: every answer back and right, every
// thread ending, nothing left on a slot
TEST(ManyThreads_Test, ManyConnectionsOfPlainThreadsAnswerEveryCall) {
    using sgcl::async::detail::PollSlot;
    const unsigned k = many_threads();
    const long rounds = long(2000 / sanitizer::work_factor) + 1;
    sgcl::vector<sgcl::tracked_ptr<DescriptorHolder>> clients;
    sgcl::vector<sgcl::tracked_ptr<DescriptorHolder>> servers;
    for (unsigned i = 0; i < k; ++i) {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        for (int fd : p) {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        }
        clients.push_back(sgcl::make_tracked<DescriptorHolder>(p[1]));
        servers.push_back(sgcl::make_tracked<DescriptorHolder>(p[0]));
    }
    std::atomic<int> wrong = {0};
    std::atomic<unsigned> echoes_ended = {0};
    std::atomic<unsigned> callers_ended = {0};
    std::vector<long> right(k, 0);   // each written by its own thread, read after the joins
    std::vector<std::thread> echoes;
    std::vector<std::thread> callers;
    const auto began = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < k; ++i) {
        echoes.emplace_back([&servers, i, &wrong, &echoes_ended] {
            if (!echo_on_thread(servers[i]->d)) {
                wrong.fetch_add(1);
            }
            echoes_ended.fetch_add(1);
        });
        callers.emplace_back([&clients, &right, i, rounds, &callers_ended] {
            right[i] = calls_on_thread(clients[i]->d, rounds);
            callers_ended.fetch_add(1);
        });
    }
    const bool all_done = test_wait::eventually([&] { return callers_ended.load() == k; });
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    EXPECT_TRUE(all_done) << callers_ended.load() << " of " << k << " callers ended within the hang net";
    std::vector<PollSlot*> slots;
    for (auto& c : clients) {
        slots.push_back(sgcl::async::detail::reactor_instance().find(c->d.fd()));
        c->d.close();   // a caller still waiting ends; the answering end reads the end
    }
    for (auto& t : callers) {
        t.join();
    }
    EXPECT_TRUE(test_wait::eventually([&] { return echoes_ended.load() == k; })) << echoes_ended.load() << " of " << k << " answering threads ended";
    for (auto& t : echoes) {
        t.join();
    }
    for (auto& s : servers) {
        slots.push_back(sgcl::async::detail::reactor_instance().find(s->d.fd()));
        s->d.close();
    }
    long all_right = 0;
    for (long r : right) {
        all_right += r;
    }
    EXPECT_EQ(all_right, long(k) * rounds);
    EXPECT_EQ(wrong.load(), 0);
    for (PollSlot* slot : slots) {
        if (slot) {
            EXPECT_EQ(slot->threads[Descriptor::Read].load(), 0u);
            EXPECT_FALSE(slot->waiter(Descriptor::Read));
        }
    }
    std::printf("[ calls  ] %u connections of plain threads on both ends: %ld calls in %lld ms\n", k, long(k) * rounds, (long long)ms);
    sgcl::async::scheduler::stop();
}
