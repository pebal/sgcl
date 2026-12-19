//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The async module: what a hop, a wait and a race cost on the scheduler.
// One case per run, the tasks on the scheduler's workers unless the case
// says; prints one line, ns per operation, for compare.sh (CASES=async).
//
//   async yield sgcl [n]        co_await yield() on a worker
//   async exyield sgcl [n]      co_await yield() on an executor's thread
//   async strand sgcl [n]       on_workers() then on(strand): a round trip
//   async exhop sgcl [n]        on_workers() then on(ex): a round trip between an executor's thread and a worker
//   async expost sgcl [n]       ex.go() of a task from a foreign thread into a running executor, per task
//   async exmany sgcl [n]       ex.go() from four foreign threads at once into one executor, per task
//   async exmanyhop sgcl [n]    eight tasks hopping on(ex) and back at once: many producers, per hop
//   async strandmany sgcl [n]   eight tasks hopping on(strand) and back at once, per hop
//   async excreate sgcl [n]     an executor made and destroyed on the stack, nothing queued, per executor
//   async strandpost sgcl [n]   s.go() of a task from the main thread onto a strand, the tasks run by the workers, per task
//   async blocking sgcl [n]     spawn_blocking(f).wait() from the main thread, f returning at once, per call
//   async blockingco sgcl [n]   co_await spawn_blocking(f) in a task, one at a time, per call
//   async blockingpaced sgcl [n]  spawn_blocking(f).wait() from the main thread once a millisecond: the pool's
//                               spin after each job is the cost to read in cpu=, per call (the 1 ms included)
//   async blockingburst sgcl [n]  64 jobs submitted at once from the main thread, then waited for, n rounds; per job
//   async goblocking sgcl [n]  64 go_blocking jobs at once from the main thread, each counting itself, the main thread
//                              yielding until the count says they ran, n rounds; per job (DESIGN 1432: the closure's end)
//   async blockingmany sgcl [n] [k]  k tasks (8) on the workers, each submitting 64 jobs at once and awaiting them,
//                               n rounds in all: k * 64 jobs in flight, past the pool's cap; per job
//   async await sgcl [n]        co_await of a task that returns at once, in a chain
//   async spawn sgcl [n]        co_await of a task spawned on the scheduler, one at a time
//   async fanout sgcl [n] [k]   a task spawns k tasks (64) that return at once, then awaits each, n rounds; per task
//   async fanoutmany sgcl [n] [k]  k tasks (the machine's cores) each spawning 64 tasks at once and awaiting them,
//                               n rounds in all: the children wait on their spawner's ring and the other workers
//                               steal them (DESIGN 1122, 1132); per task
//   async extwake sgcl [n]      the main thread wakes a task waiting on a channel (try_send into a channel of one),
//                               the task stores what it got into an atomic the thread spins on: the scheduler's wake
//                               of a task from a thread outside it, and the run that follows, per wake
//   async startstop sgcl [n]    a task spawned and waited for, then scheduler::stop(): the workers started and joined, per cycle
//   async whenall sgcl [n]      when_all of two tasks that return at once, per task
//   async timeout sgcl [n]      with_timeout(t, 1h) of a task that returns at once: a race per iteration
//   async timeoutpar sgcl [n]   the timeout case in eight tasks at once on the workers, per race (the timers' shards)
//   async stopafter sgcl [n]    stop_source, stop_after(1h), request_stop, on the main thread: a deadline armed and stopped by hand, per source
//   async sleep sgcl [n]        co_await sleep(1us) one after another: a timer that is the earliest, per sleep
//   async after sgcl [n]        n events after(d) on the main thread, d an hour and up to 18 minutes more, each timer
//                               kept in its heap: the wheel under many timers, growing from none to n; per add
//   async at sgcl [n]           the same through at(now + d), per add
//   async every sgcl [n]        every(1h, f) and its source's request_stop() on the main thread: a ticker's loop
//                               started and stopped, its tick's timer armed and let go of, per pair
//   async timersmany sgcl [n] [k]  k plain threads (twice the cores), all on the one shard of the threads that are no
//                               worker, each arming a deadline an hour ahead and stopping it (stop_after,
//                               request_stop) n times in all: per pair, the wall time of the whole run
//   async timersgrow sgcl [n] [k]  k plain threads (twice the cores) on that one shard, each arming n/k deadlines an
//                               hour ahead at once and keeping them, then stopping them all: the shard's heap grows
//                               from none to n under all the threads (one growth at a time); per deadline, the wall
//                               time of the whole run
//   async sleeplat sgcl [n] [us] [tasks]  co_await sleep_until(now + us) n times in each of `tasks` tasks (1000 us, 1):
//                               how late the wake is, the time read after the resume less the deadline; ns/op is the
//                               median, p90 and p99 beside it
//   async select sgcl [n]       select of a channel with an element and a timeout case of an hour
//   async cv sgcl [n]           two tasks handing a turn to each other through a condition variable, per hand-off
//   async pingpong sgcl [n]     two tasks over two rendezvous channels, per hop
//   async buffered sgcl [n]     a channel of 64 filled by try_send and emptied by try_receive, nobody waiting: per element (a send and a receive)
//   async generator sgcl [n]    an async::generator yielding n values to a task, per value
//   async mutex sgcl [n]        scoped_lock and its release, uncontended
//   async mutexth sgcl [n]      scoped_lock().wait() and the guard's end on a thread, uncontended
//   async bcast sgcl [n] [k] [gap]  a broadcast of n values, k task subscribers (16), the sender a task waiting for the k per value; per value
//                               (gap: microseconds the sender sleeps before each value, the workers asleep by then; the median round,
//                               and from-deadline=, the median from the sleep's deadline to the round's end)
//   async bcastth sgcl [n] [k]  a broadcast of n values into a ring of 1024, k task subscribers, the sender the main thread, never waiting
//   async notifyall sgcl [n] [k]  k tasks woken together by condition_variable::notify_all, n rounds; per round
//   async wgclose sgcl [n] [k]  k tasks woken together by the close of a wait_group's round, n rounds; per round
//   async wgcloseth sgcl [n] [k]  the same, the round closed by the main thread
//   async extwakemany sgcl [n] [k]  extwake from k threads at once (2 x the cores), each with a task of its own
//                               waiting on a channel of one, the thread waiting for the task's answer on an atomic:
//                               the hand-overs from outside the pool into the inboxes of the workers looking
//                               (SGCL_WORKERS=2 puts every hand-over on two inboxes); per wake
//   async pollmany sgcl [n] [k]  k tasks (2 x the cores) waiting at once on readable() of one pipe, n rounds: the
//                               tasks arm together, the main thread writes a byte, every wait ends, the byte is
//                               read back. readable() is a one-shot registration: on kqueue (macOS) every wait
//                               is an entry of the descriptor's list under the reactor's mutex (Reactor::_watch),
//                               never the slot of io's descriptors; on epoll it parks on the slot's list under
//                               the slot's lock (_watch_level); per round, per-wait= and cpu-per-wait= (the
//                               process's CPU over the waits)
//   async descmany sgcl [n] [k]  k plain threads (2 x the cores) reading one byte at a time from one socket through
//                               io's descriptor, as io's files and net's sockets wait: on kqueue each thread in a
//                               kernel queue of its own, on the slot's list of threads under the slot's lock, two
//                               of them with the number registered (elsewhere the first in the slot's word, the
//                               others on its list); n rounds, the main thread writes a byte and waits until a
//                               reader took it, every reader that finds nothing waits again; per round, its
//                               median, p90 and p99, and cpu-per-round=
//   async descaway sgcl [n] [k] [away]  descmany's readers (k, 2 x the cores), but a thread that read a byte stays
//                               away until `away` (12) more bytes were read by the others, asleep on a word of its
//                               own: the shape of a pool of threads on one descriptor, the reader not coming back
//                               at once (DESIGN 1452); per round, its median, p90 and p99, and cpu-per-round=. The
//                               thread away is woken through the kernel where Go's twin wakes a goroutine
//   async descsend sgcl [n]     a plain thread writing n MiB into a socket through io's descriptor, 64 KiB a call,
//                               a wait for room on every EAGAIN, against a reader on a thread of its own taking 4
//                               KiB a call (the writer bound by the reader); per MiB, and cpu-per-mib=
//   async descturn sgcl [n] [m] one plain thread reading m sockets (16) in turn through io's descriptors, a byte a
//                               round from the main thread to the next socket, n rounds: the thread's wait moves
//                               from number to number each round; per round, and cpu-per-round=
//   async pollcancel sgcl [n]   readable() of a pipe with nothing to read, cancel_waits of the pipe, the event
//                               waited for, on the main thread: a one-shot registration with the kernel and its
//                               end with nothing, per wait (no reference: Go's poller has no cancel of a wait)
//   async blockingth sgcl [n] [k]  spawn_blocking(f).wait() from k threads at once (2 x the cores; past the pool's
//                               cap with k > 96), each thread's wait spinning its window before the kernel: per job
//   async bcastmany sgcl [n] [k]  k threads (2 x the cores) sending n values in all at once into a broadcast with a
//                               ring of 16 and a task subscriber: per send; the senders a lap ahead and the
//                               subscriber wait for a sender between its reservation and its store
//   async sweeps sgcl [n] [g]   a task locking and unlocking a mutex and passing an element through a channel of 64
//                               (try_send, try_receive), per round, while g threads (2) make garbage with destructors:
//                               the collector's sweeps run destructors most of the time (the dying checks' cost during
//                               a sweep, DESIGN 599); the gc line (SGCL_BENCH_GC=1) counts the cycles
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <benchmarks/placement.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/io/detail/descriptor.h>   // descmany: the waits of io's descriptors

using namespace sgcl::async;

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace std::chrono_literals;

namespace {
    sgcl::async::task<int> leaf(int v) {
        co_return v;
    }

    sgcl::async::task<> yields(long n) {
        for (long i = 0; i < n; ++i) {
            co_await sgcl::async::yield();
        }
    }

    sgcl::async::task<> strand_hops(sgcl::async::strand& s, long n) {
        for (long i = 0; i < n; ++i) {
            co_await sgcl::async::on_workers();
            co_await sgcl::async::on(s);
        }
    }

    // The executor's queue: a round trip through it, from the executor's
    // thread to a worker and back
    sgcl::async::task<> ex_hops(sgcl::async::executor& ex, long n) {
        for (long i = 0; i < n; ++i) {
            co_await sgcl::async::on_workers();
            co_await sgcl::async::on(ex);
        }
    }

    // A task posted into an executor: counts itself, and the last stops it
    sgcl::async::task<> ex_posted(sgcl::async::executor& ex, std::atomic<long>& left) {
        if (left.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            ex.stop();
        }
        co_return;
    }

    // Tasks posted into a running executor from `threads` foreign threads,
    // n in all; the time from the first post to the run's end
    double ex_post(long n, unsigned threads) {
        sgcl::async::executor ex;
        std::atomic<long> left = {n};
        std::atomic<bool> go = {false};
        std::vector<std::thread> producers;
        for (unsigned k = 0; k < threads; ++k) {
            producers.emplace_back([&, k] {
                while (!go.load(std::memory_order_acquire)) {
                }
                for (long i = k; i < n; i += threads) {
                    ex.go(ex_posted(ex, left));
                }
            });
        }
        auto t0 = bench::Clock::now();
        go.store(true, std::memory_order_release);
        ex.run();
        auto wall = bench::seconds_since(t0);
        for (auto& p : producers) {
            p.join();
        }
        return wall;
    }

    // Many producers into one executor or strand: `tasks` tasks each
    // hopping onto it and back to the workers n / tasks times
    template<class Executor>
    sgcl::async::task<> hops_on(Executor& ex, long n) {
        for (long i = 0; i < n; ++i) {
            co_await sgcl::async::on(ex);
            co_await sgcl::async::on_workers();
        }
    }

    template<class Executor>
    sgcl::async::task<> many_hops(Executor& ex, long n, unsigned tasks) {
        std::vector<sgcl::async::task<>> ts;
        for (unsigned k = 0; k < tasks; ++k) {
            ts.push_back(sgcl::async::spawn(hops_on(ex, n / tasks)));
        }
        for (auto& t : ts) {
            co_await t;
        }
    }

    // Executors made and destroyed one after another: the queue's allocation
    // and the handle's word; the running() read keeps each one used
    SGCL_NOINLINE long make_executors(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            sgcl::async::executor ex;
            s += ex.running() ? 1 : 0;
        }
        return s;
    }

    // A task posted onto a strand: counts itself, and the last sets the event
    sgcl::async::task<> strand_posted(std::atomic<long>& left, sgcl::async::event done) {
        if (left.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            done.set();
        }
        co_return;
    }

    // n tasks posted onto one strand from the main thread: the time from the
    // first post to the last task's end (ns/op), and of the posts alone
    // (post-ns, the main thread's loop while the workers run the tasks)
    void strand_post(long n) {
        sgcl::async::strand s;
        std::atomic<long> left = {n};
        sgcl::async::event done;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            s.go(strand_posted(left, done));
        }
        double posts = bench::seconds_since(t0);
        done.wait();
        double wall = bench::seconds_since(t0);
        std::printf("async strandpost ns/op=%.1f post-ns=%.1f wall=%.2fs cpu=%.2fs\n", wall * 1e9 / n, posts * 1e9 / n, wall, bench::cpu_seconds());
    }

    SGCL_NOINLINE long blocking_waits(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += sgcl::async::spawn_blocking([i] { return int(i & 7); }).wait();
        }
        return s;
    }

    SGCL_NOINLINE long blocking_paced(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += sgcl::async::spawn_blocking([i] { return int(i & 7); }).wait();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return s;
    }

    SGCL_NOINLINE long blocking_bursts(long n) {
        long s = 0;
        sgcl::vector<sgcl::async::blocking_task<int>> jobs;   // on the stack: the handles' tracked words in a managed buffer
        jobs.reserve(64);
        for (long r = 0; r < n; ++r) {
            for (int k = 0; k < 64; ++k) {
                jobs.push_back(sgcl::async::spawn_blocking([k] { return k; }));
            }
            for (auto& j : jobs) {
                s += j.wait();
            }
            jobs.clear();
        }
        return s;
    }

    // goblocking: go_blocking's jobs, no handle, their runs seen through a
    // count (each closure holds a pointer and a value: what its end costs)
    SGCL_NOINLINE long go_blocking_bursts(long n) {
        std::atomic<long> ran = {0};
        for (long r = 0; r < n; ++r) {
            for (int k = 0; k < 64; ++k) {
                sgcl::async::go_blocking([&ran, k] { ran.fetch_add(k >= 0 ? 1 : 0, std::memory_order_relaxed); });
            }
            while (ran.load(std::memory_order_acquire) < 64 * (r + 1)) {
                std::this_thread::yield();
            }
        }
        sgcl::async::blocking_pool::wait_idle();   // the last jobs ended before the count goes
        return ran.load();
    }

    sgcl::async::task<long> blocking_awaits(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += co_await sgcl::async::spawn_blocking([i] { return int(i & 7); });
        }
        co_return s;
    }

    // One submitter of blockingmany: 64 jobs at once, then awaited, n rounds
    sgcl::async::task<long> blocking_burst_rounds(long n) {
        long s = 0;
        sgcl::vector<sgcl::async::blocking_task<int>> jobs;   // in the frame: the handles' tracked words in a managed buffer
        jobs.reserve(64);
        for (long r = 0; r < n; ++r) {
            for (int k = 0; k < 64; ++k) {
                jobs.push_back(sgcl::async::spawn_blocking([k] { return k; }));
            }
            for (auto& j : jobs) {
                s += co_await j;
            }
            jobs.clear();
        }
        co_return s;
    }

    // k submitters at once, each n / k rounds of 64 jobs: k * 64 jobs in
    // flight, past the pool's cap (max(64, 4 x the cores) threads) from k = 2 on, every
    // thread of the pool and every submitter at the queue's lock
    sgcl::async::task<long> blocking_many(long n, unsigned k) {
        sgcl::vector<sgcl::async::task<long>> submitters;
        submitters.reserve(k);
        for (unsigned t = 0; t < k; ++t) {
            submitters.push_back(sgcl::async::spawn(blocking_burst_rounds(n / k)));
        }
        long s = 0;
        for (auto& t : submitters) {
            s += co_await t;
        }
        co_return s;
    }

    sgcl::async::task<long> await_chain(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += co_await leaf(int(i));
        }
        co_return s;
    }

    sgcl::async::task<long> spawn_chain(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += co_await sgcl::async::spawn(leaf(int(i)));
        }
        co_return s;
    }

    // A task spawning k tasks at once and awaiting them, n rounds
    sgcl::async::task<long> fanout_rounds(long n, int k) {
        long s = 0;
        sgcl::vector<sgcl::async::task<int>> children;   // in the frame: the handles' tracked words in a managed buffer
        children.reserve(k);
        for (long r = 0; r < n; ++r) {
            for (int i = 0; i < k; ++i) {
                children.push_back(sgcl::async::spawn(leaf(i)));
            }
            for (auto& c : children) {
                s += co_await c;
            }
            children.clear();
        }
        co_return s;
    }

    // k tasks of fanout rounds at once, n rounds in all
    long fanout_many(long n, unsigned k) {
        sgcl::vector<sgcl::async::task<long>> spawners;   // the handles' tracked words in a managed buffer
        for (unsigned t = 0; t < k; ++t) {
            spawners.push_back(sgcl::async::spawn(fanout_rounds(n / k, 64)));
        }
        long s = 0;
        for (auto& t : spawners) {
            s += t.wait();
        }
        return s;
    }

    // The task woken from the main thread: what it receives into an atomic
    // the thread spins on, so that the thread's side waits for nothing of
    // the scheduler's
    sgcl::async::task<> extwake_receiver(sgcl::async::channel<long> ch, std::atomic<long>& seen, long n) {
        for (long i = 0; i < n; ++i) {
            auto v = co_await ch.receive();
            seen.store(*v, std::memory_order_release);
        }
    }

    SGCL_NOINLINE double extwake(long n) {
        sgcl::async::channel<long> ch(1);
        std::atomic<long> seen = {-1};
        auto t = sgcl::async::spawn(extwake_receiver(ch, seen, n + 1000));
        for (long i = 0; i < 1000; ++i) {   // warm-up: the worker, the channel, the pages of the queues
            (void)ch.try_send(i);
            while (seen.load(std::memory_order_acquire) != i) {
            }
        }
        auto t0 = bench::Clock::now();
        for (long i = 1000; i < n + 1000; ++i) {
            (void)ch.try_send(i);
            while (seen.load(std::memory_order_acquire) != i) {
            }
        }
        double wall = bench::seconds_since(t0);
        t.wait();
        return wall;
    }

    SGCL_NOINLINE long start_stop(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += sgcl::async::spawn(leaf(int(i))).wait();
            sgcl::async::scheduler::stop();
        }
        return s;
    }

    sgcl::async::task<long> whenall_loop(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            auto [a, b] = co_await sgcl::async::when_all(leaf(int(i)), leaf(int(i)));
            s += a + b;
        }
        co_return s;
    }

    sgcl::async::task<long> timeout_loop(long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            auto r = co_await sgcl::async::with_timeout(leaf(int(i)), 1h);
            s += *r;
        }
        co_return s;
    }

    // Sleeps of a microsecond one after another: the add of a timer that is
    // the earliest (the timer thread told), the thread's wake, the frame's
    // enqueue; per sleep
    sgcl::async::task<long> sleep_loop(long n) {
        for (long i = 0; i < n; ++i) {
            co_await sgcl::async::sleep(std::chrono::microseconds(1));
        }
        co_return n;
    }

    // Sleeps to a deadline, each wake's lateness (the time read once the
    // task runs again, less the deadline) into `out`
    sgcl::async::task<> sleeplat_loop(long n, sgcl::duration d, std::vector<long long>* out) {
        for (long i = 0; i < n; ++i) {
            auto deadline = sgcl::clock::now() + d;
            co_await sgcl::async::sleep_until(deadline);
            (*out)[size_t(i)] = std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now() - deadline).count();
        }
    }

    void run_sleeplat(long n, long us, int tasks) {
        sgcl::duration d = std::chrono::microseconds(us);
        if (!n) {
            n = std::clamp(1'000'000L / std::max(us, 1L), 100L, 20'000L);   // about a second
            n = tasks > 1 ? std::max(n / 4, 50L) : n;
        }
        std::vector<std::vector<long long>> lat(size_t(tasks), std::vector<long long>(static_cast<size_t>(n)));
        auto t0 = bench::Clock::now();
        {
            std::vector<sgcl::async::task<>> ts;
            for (int t = 0; t < tasks; ++t) {
                ts.push_back(sgcl::async::spawn(sleeplat_loop(n, d, &lat[size_t(t)])));
            }
            for (auto& t : ts) {
                t.wait();
            }
        }
        double wall = bench::seconds_since(t0);
        std::vector<long long> all;
        for (auto& v : lat) {
            all.insert(all.end(), v.begin(), v.end());
        }
        std::sort(all.begin(), all.end());
        auto at = [&](int p) { return double(all[all.size() * size_t(p) / 100]); };
        std::printf("async sleeplat d=%ldus tasks=%d ns/op=%.0f p50=%.1fus p90=%.1fus p99=%.1fus wall=%.2fs cpu=%.2fs\n", us, tasks, at(50), at(50) / 1e3, at(90) / 1e3, at(99) / 1e3, wall, bench::cpu_seconds());
    }

    sgcl::async::task<long> select_loop(sgcl::async::channel<int>& ch, long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            ch.try_send(int(i));   // an element is there: the channel's case is served at once
            co_await sgcl::async::select(ch.on_receive([&](int v) { s += v; }), sgcl::async::timeout(1h, [] {}));
        }
        co_return s;
    }

    sgcl::async::task<> cv_side(sgcl::async::mutex& m, sgcl::async::condition_variable& cv, int& turn, int mine, long n) {
        for (long i = 0; i < n; ++i) {
            auto g = co_await m.scoped_lock();
            while (turn % 2 != mine) {
                co_await cv.wait(g);
            }
            ++turn;
            cv.notify_one();
        }
    }

    sgcl::async::task<> ping(sgcl::async::channel<int>& a, sgcl::async::channel<int>& b, long n) {
        for (long i = 0; i < n; ++i) {
            co_await a.send(int(i));
            co_await b.receive();
        }
    }

    sgcl::async::task<> pong(sgcl::async::channel<int>& a, sgcl::async::channel<int>& b, long n) {
        for (long i = 0; i < n; ++i) {
            co_await a.receive();
            co_await b.send(int(i));
        }
    }

    void report(const char* what, double wall, long ops);

    // pingpong's hops received through a select of the channel's case and
    // a case that never comes: every receive registers both cases, publishes
    // and parks (the select's registration and publication, package 1518)
    sgcl::async::task<> sel_ping(sgcl::async::channel<int>& a, sgcl::async::channel<int>& b, sgcl::async::channel<int>& never, long n) {
        for (long i = 0; i < n; ++i) {
            co_await a.send(int(i));
            co_await sgcl::async::select(b.on_receive([](sgcl::optional<int>) {}), never.on_receive([](sgcl::optional<int>) {}));
        }
    }

    sgcl::async::task<> sel_pong(sgcl::async::channel<int>& a, sgcl::async::channel<int>& b, sgcl::async::channel<int>& never, long n) {
        for (long i = 0; i < n; ++i) {
            co_await sgcl::async::select(a.on_receive([](sgcl::optional<int>) {}), never.on_receive([](sgcl::optional<int>) {}));
            co_await b.send(int(i));
        }
    }

    // pingpong and selpingpong on two threads: the blocking forms
    // (send().wait(), receive().wait(), select().wait())
    void run_pingpong_threads(bool by_select, long n) {
        sgcl::async::channel<int> a, b, never;
        auto t0 = bench::Clock::now();
        std::thread p([&] {
            for (long i = 0; i < n; ++i) {
                a.send(int(i)).wait();
                if (by_select) {
                    sgcl::async::select(b.on_receive([](sgcl::optional<int>) {}), never.on_receive([](sgcl::optional<int>) {})).wait();
                } else {
                    b.receive().wait();
                }
            }
        });
        std::thread q([&] {
            for (long i = 0; i < n; ++i) {
                if (by_select) {
                    sgcl::async::select(a.on_receive([](sgcl::optional<int>) {}), never.on_receive([](sgcl::optional<int>) {})).wait();
                } else {
                    a.receive().wait();
                }
                b.send(int(i)).wait();
            }
        });
        p.join();
        q.join();
        report(by_select ? "selpingpongth" : "pingpongth", bench::seconds_since(t0), 2 * n);
    }

    // The contended end: k threads receiving by a select of a rendezvous's
    // case and one that never comes, k threads sending n elements in all;
    // per element
    void run_selmany_threads(long n, unsigned k) {
        sgcl::async::channel<int> ch, never;
        std::atomic<long> got{0};
        auto t0 = bench::Clock::now();
        std::vector<std::thread> rs;
        for (unsigned r = 0; r < k; ++r) {
            rs.emplace_back([&] {
                for (;;) {
                    bool closed = false;
                    sgcl::async::select(ch.on_receive([&closed](sgcl::optional<int> v) { closed = !v; }), never.on_receive([](sgcl::optional<int>) {})).wait();
                    if (closed) {
                        return;
                    }
                    got.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        std::vector<std::thread> ss;
        for (unsigned s = 0; s < k; ++s) {
            ss.emplace_back([&, s] {
                for (long i = s; i < n; i += k) {
                    ch.send(int(i)).wait();
                }
            });
        }
        for (auto& t : ss) {
            t.join();
        }
        ch.close();
        for (auto& t : rs) {
            t.join();
        }
        if (got.load() != n) {
            std::printf("async selmanyth FAILED: %ld of %ld received\n", got.load(), n);
            return;
        }
        report("selmanyth", bench::seconds_since(t0), n);
    }

    sgcl::async::generator<int> counting(long n) {
        for (long i = 0; i < n; ++i) {
            co_yield int(i);
        }
    }

    sgcl::async::task<long> consume(long n) {
        long s = 0;
        auto g = counting(n);
        while (auto v = co_await g.next()) {
            s += *v;
        }
        co_return s;
    }

    sgcl::async::task<long> mutex_loop(sgcl::async::mutex& m, long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            auto g = co_await m.scoped_lock();
            s += i;
        }
        co_return s;
    }

    // The sweeps case: garbage whose destructor the sweep runs (a type with
    // a destructor of its own: its pages have a destroy function), made and
    // dropped by plain threads until the traffic ends
    struct Churn {
        long v[6] = {};
        ~Churn() {
            v[0] = 0;
        }
    };

    sgcl::async::task<long> traffic_loop(sgcl::async::mutex& m, sgcl::async::channel<long>& ch, long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            {
                auto g = co_await m.scoped_lock();
                s += i;
            }
            (void)ch.try_send(i);
            s += *ch.try_receive();
        }
        co_return s;
    }

    long run_sweeps(long n, int g) {
        std::atomic<bool> done = {false};
        std::atomic<long> made = {0};
        std::vector<std::thread> churners;
        for (int k = 0; k < g; ++k) {
            churners.emplace_back([&] {
                long c = 0;
                while (!done.load(std::memory_order_relaxed)) {
                    for (int i = 0; i < 1024; ++i) {
                        auto p = sgcl::make_tracked<Churn>();
                        c += p->v[1];
                    }
                    made.fetch_add(1024, std::memory_order_relaxed);
                }
                made.fetch_add(c, std::memory_order_relaxed);
            });
        }
        while (g > 0 && made.load(std::memory_order_relaxed) < 1'000'000) {   // the collector busy before the timed part
            std::this_thread::yield();
        }
        sgcl::async::mutex m;
        sgcl::async::channel<long> ch(64);
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        long sum = sgcl::async::spawn(traffic_loop(m, ch, n)).wait();
        auto wall = bench::seconds_since(t0);
        std::printf("async sweeps ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", wall * 1e9 / n, n / wall, wall, bench::cpu_seconds());
        gc.print("sweeps", double(n));
        done.store(true, std::memory_order_relaxed);
        for (auto& t : churners) {
            t.join();
        }
        return sum;
    }

    // Wake-many: one side waking k tasks at once. bcast: k tasks
    // subscribed to a broadcast of a ring of 1024 receive every value a
    // sender task sends, and the sender waits for the k to have it (a
    // wait group, done() by each) before it sends the next: every value
    // wakes the k, one hand-off per round (with a gap, the sender sleeps
    // before each value and the workers with it, and the time is that of
    // a round alone, the median: the wake of sleeping workers). bcastth:
    // the sender the main thread, which never waits (concurrent.cpp's
    // bcast task case), so that a subscriber is woken for a value only
    // when it caught up and waits (received: the share the subscribers
    // got, a lapped one loses some).
    // notifyall: k tasks wait on a condition variable, and a coordinator
    // task, once all k are registered (counted under the mutex, which the
    // wait lets go of after its registration), moves the generation on
    // and notifies all; each woken task takes the mutex back and counts
    // itself in for the next round. wgclose: k tasks wait on a wait
    // group's round; the coordinator closes it with done() once all k
    // have counted themselves in (a task counted and not yet on the
    // round's channel finds it closed and goes on without a wake), and
    // waits for the k to come back through a second group; wgcloseth:
    // the coordinator the main thread.
    sgcl::async::task<long> bcast_reader(sgcl::async::broadcast<long>& b, std::atomic<int>& subscribed, sgcl::async::wait_group* back) {
        auto s = b.subscribe();
        subscribed.fetch_add(1);
        long got = 0;
        while (auto v = co_await s.receive()) {
            got += *v >= 0;
            if (back) {
                back->done();
            }
        }
        co_return got;
    }

    sgcl::async::task<> bcast_sender(sgcl::async::broadcast<long>& b, sgcl::async::wait_group& back, int k, long n, long gap_us, std::vector<double>& rounds, std::vector<double>& from_deadline) {
        for (long i = 0; i < n; ++i) {
            auto deadline = bench::Clock::now() + std::chrono::microseconds(gap_us);
            if (gap_us) {
                co_await sgcl::async::sleep(std::chrono::microseconds(gap_us));
            }
            auto t0 = bench::Clock::now();
            back.add(k);
            b.send(i);
            co_await back;
            if (gap_us) {
                rounds.push_back(bench::seconds_since(t0));
                from_deadline.push_back(bench::seconds_since(deadline));
            }
        }
        b.close();
    }

    void run_bcast(bool on_thread, long n, int k, long gap_us) {
        sgcl::async::broadcast<long> b(1024);
        sgcl::async::wait_group back;
        std::atomic<int> subscribed = {0};
        sgcl::async::scheduler::workers();   // started before the clock
        std::vector<sgcl::async::task<long>> rs;
        for (int t = 0; t < k; ++t) {
            rs.push_back(sgcl::async::spawn(bcast_reader(b, subscribed, on_thread ? nullptr : &back)));
        }
        while (subscribed.load() < k) {
            std::this_thread::yield();
        }
        std::vector<double> rounds, from_deadline;
        rounds.reserve(gap_us ? n : 0);
        from_deadline.reserve(gap_us ? n : 0);
        auto t0 = bench::Clock::now();
        if (on_thread) {
            for (long i = 0; i < n; ++i) {
                b.send(i);
            }
            b.close();
        } else {
            sgcl::async::spawn(bcast_sender(b, back, k, n, gap_us, rounds, from_deadline)).wait();
        }
        long received = 0;
        for (auto& r : rs) {
            received += r.wait();
        }
        double wall = bench::seconds_since(t0);
        double per = wall / n;
        double late = 0;
        if (gap_us) {   // the median round: a round after a sleep is at the mercy of the cores' idle states, and a mean is its outliers'
            std::sort(rounds.begin(), rounds.end());
            per = rounds[rounds.size() / 2];
            std::sort(from_deadline.begin(), from_deadline.end());   // and the median from the sleep's deadline to the round's end: the timer's wake of the sender, its run and the round
            late = from_deadline[from_deadline.size() / 2];
        }
        std::printf("async %s subscribers=%d ns/op=%.1f from-deadline=%.1f received=%.0f%% wall=%.2fs cpu=%.2fs\n", on_thread ? "bcastth" : "bcast", k, per * 1e9, late * 1e9, 100.0 * received / ((double)n * k), wall, bench::cpu_seconds());
    }

    struct NotifyRounds {
        sgcl::async::mutex m;
        sgcl::async::condition_variable cv;
        sgcl::async::condition_variable back;
        long generation = 0;
        long ready = 0;
    };

    sgcl::async::task<> notify_waiter(NotifyRounds& s, int k, long n) {
        for (long r = 1; r <= n; ++r) {
            auto g = co_await s.m.scoped_lock();
            if (++s.ready == k * r) {
                s.back.notify_one();
            }
            while (s.generation < r) {
                co_await s.cv.wait(g);
            }
        }
    }

    sgcl::async::task<> notify_coordinator(NotifyRounds& s, int k, long n) {
        for (long r = 1; r <= n; ++r) {
            auto g = co_await s.m.scoped_lock();
            while (s.ready < k * r) {
                co_await s.back.wait(g);
            }
            ++s.generation;
            s.cv.notify_all();
        }
    }

    void run_notifyall(long n, int k) {
        NotifyRounds s;
        sgcl::async::scheduler::workers();
        auto t0 = bench::Clock::now();
        std::vector<sgcl::async::task<>> ws;
        for (int t = 0; t < k; ++t) {
            ws.push_back(sgcl::async::spawn(notify_waiter(s, k, n)));
        }
        sgcl::async::spawn(notify_coordinator(s, k, n)).wait();
        for (auto& w : ws) {
            w.wait();
        }
        double wall = bench::seconds_since(t0);
        std::printf("async notifyall waiters=%d ns/op=%.1f per-wake=%.1f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, wall * 1e9 / ((double)n * k), wall, bench::cpu_seconds());
    }

    struct GroupRounds {
        sgcl::async::wait_group gate[2];   // round r waits on gate[r % 2]: the next round's is armed before this one's is closed
        sgcl::async::wait_group back;
        std::atomic<long> arrived = {0};
    };

    sgcl::async::task<> group_waiter(GroupRounds& s, long n) {
        for (long r = 1; r <= n; ++r) {
            s.arrived.fetch_add(1, std::memory_order_acq_rel);
            co_await s.gate[r % 2];
            s.back.done();
        }
    }

    sgcl::async::task<> group_coordinator(GroupRounds& s, int k, long n) {
        for (long r = 1; r <= n; ++r) {
            while (s.arrived.load(std::memory_order_acquire) < k * r) {
                co_await sgcl::async::yield();
            }
            s.gate[(r + 1) % 2].add(1);
            s.back.add(k);
            s.gate[r % 2].done();
            co_await s.back;
        }
    }

    void group_coordinator_thread(GroupRounds& s, int k, long n) {
        for (long r = 1; r <= n; ++r) {
            while (s.arrived.load(std::memory_order_acquire) < k * r) {
                std::this_thread::yield();
            }
            s.gate[(r + 1) % 2].add(1);
            s.back.add(k);
            s.gate[r % 2].done();
            s.back.wait();
        }
    }

    void run_wgclose(bool on_thread, long n, int k) {
        GroupRounds s;
        s.gate[1].add(1);
        sgcl::async::scheduler::workers();
        auto t0 = bench::Clock::now();
        std::vector<sgcl::async::task<>> ws;
        for (int t = 0; t < k; ++t) {
            ws.push_back(sgcl::async::spawn(group_waiter(s, n)));
        }
        if (on_thread) {
            group_coordinator_thread(s, k, n);
        } else {
            sgcl::async::spawn(group_coordinator(s, k, n)).wait();
        }
        for (auto& w : ws) {
            w.wait();
        }
        double wall = bench::seconds_since(t0);
        std::printf("async %s waiters=%d ns/op=%.1f per-wake=%.1f wall=%.2fs cpu=%.2fs\n", on_thread ? "wgcloseth" : "wgclose", k, wall * 1e9 / n, wall * 1e9 / ((double)n * k), wall, bench::cpu_seconds());
    }

    // The many-threads side of the scenarios (RULES 7, DESIGN 1122): twice
    // the cores, unless the case is given its k
    unsigned many_threads(int argc, char** argv, int at) {
        if (argc > at && std::atol(argv[at]) > 0) {
            return unsigned(std::atol(argv[at]));
        }
        unsigned c = std::thread::hardware_concurrency();
        return c ? 2 * c : 16;
    }

    sgcl::async::task<> extwake_answer(sgcl::async::channel<long> ch, std::atomic<long>& seen) {
        for (;;) {
            auto v = co_await ch.receive();
            if (!v) {
                co_return;
            }
            seen.store(*v, std::memory_order_release);
            seen.notify_one();
        }
    }

    // extwakemany: k threads, each waking its own task n / k times through
    // a channel of one and waiting for the answer parked on an atomic
    SGCL_NOINLINE double extwake_many(long n, unsigned k) {
        std::atomic<unsigned> ready = {0};
        std::atomic<bool> go = {false};
        std::vector<std::thread> ts;
        const long per = n / k;
        bench::Clock::time_point t0;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&] {
                sgcl::async::channel<long> ch(1);   // on this thread's stack: a handle never in a std::thread's closure
                std::atomic<long> seen = {-1};
                auto task = sgcl::async::spawn(extwake_answer(ch, seen));
                for (long i = 0; i < 100; ++i) {   // warm-up
                    (void)ch.try_send(i);
                    for (long s = seen.load(std::memory_order_acquire); s != i; s = seen.load(std::memory_order_acquire)) {
                        seen.wait(s, std::memory_order_acquire);
                    }
                }
                ready.fetch_add(1, std::memory_order_acq_rel);
                while (!go.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
                for (long i = 100; i < per + 100; ++i) {
                    (void)ch.try_send(i);
                    for (long s = seen.load(std::memory_order_acquire); s != i; s = seen.load(std::memory_order_acquire)) {
                        seen.wait(s, std::memory_order_acquire);
                    }
                }
                ch.close();
                task.wait();
            });
        }
        while (ready.load(std::memory_order_acquire) != k) {
            std::this_thread::yield();
        }
        t0 = bench::Clock::now();
        go.store(true, std::memory_order_release);
        for (auto& t : ts) {
            t.join();
        }
        return bench::seconds_since(t0);
    }

    // pollmany: k tasks at once on readable() of one pipe, in rounds: every
    // task arms its wait, the main thread writes a byte, every wait ends,
    // the byte is read back, a barrier lets the tasks arm again together
    // (on kqueue every wait an entry of the descriptor's list under the
    // reactor's mutex, Reactor::_watch; on epoll k - 1 of them on the
    // slot's list under the slot's lock, _watch_level). A wait that ends
    // with nothing to read (the readiness an earlier round left, which the
    // first wait of the next one takes: readable.md) waits again
    bool pipe_has_data(int fd) {
        struct pollfd p = {fd, POLLIN, 0};
        return ::poll(&p, 1, 0) == 1 && (p.revents & POLLIN);
    }

    sgcl::async::task<> poll_waiter(int fd, sgcl::async::barrier& bar, std::atomic<long>& armed, std::atomic<long>& woke, std::atomic<bool>& stop) {
        for (;;) {
            co_await bar.arrive_and_wait();
            if (stop.load(std::memory_order_acquire)) {
                co_return;
            }
            bool first = true;
            do {
                auto e = sgcl::async::readable(fd);
                if (first) {
                    first = false;
                    armed.fetch_add(1, std::memory_order_acq_rel);
                    armed.notify_all();
                }
                co_await e;
            } while (!pipe_has_data(fd));
            woke.fetch_add(1, std::memory_order_acq_rel);
            woke.notify_all();
        }
    }

    SGCL_NOINLINE void poll_many(long n, unsigned k) {
        int fds[2];
        if (::pipe(fds) != 0) {
            std::fprintf(stderr, "pollmany: pipe failed\n");
            std::exit(1);
        }
        ::fcntl(fds[0], F_SETFL, ::fcntl(fds[0], F_GETFL) | O_NONBLOCK);
        ::fcntl(fds[1], F_SETFL, ::fcntl(fds[1], F_GETFL) | O_NONBLOCK);
        sgcl::async::barrier bar(k + 1);
        std::atomic<long> armed = {0};
        std::atomic<long> woke = {0};
        std::atomic<bool> stop = {false};
        auto wait_for = [](std::atomic<long>& a, long v) {
            for (long s = a.load(std::memory_order_acquire); s < v; s = a.load(std::memory_order_acquire)) {
                a.wait(s, std::memory_order_acquire);
            }
        };
        std::vector<sgcl::async::task<>> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.push_back(sgcl::async::spawn(poll_waiter(fds[0], bar, armed, woke, stop)));
        }
        const double cpu0 = bench::cpu_seconds();
        auto t0 = bench::Clock::now();
        char b = 'x';
        for (long r = 0; r < n; ++r) {
            (void)bar.arrive_and_wait().wait();
            wait_for(armed, long(k) * (r + 1));
            while (::write(fds[1], &b, 1) != 1) {
            }
            wait_for(woke, long(k) * (r + 1));
            while (::read(fds[0], &b, 1) == 1) {
            }
        }
        double wall = bench::seconds_since(t0);
        double cpu = bench::cpu_seconds() - cpu0;
        stop.store(true, std::memory_order_release);
        (void)bar.arrive_and_wait().wait();
        for (auto& t : ts) {
            t.wait();
        }
        ::close(fds[0]);
        ::close(fds[1]);
        std::printf("async pollmany tasks=%u ns/op=%.1f per-wait=%.1f cpu-per-wait=%.1f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, wall * 1e9 / (double(n) * k), cpu * 1e9 / (double(n) * k), wall, cpu);
    }

    // descmany: k plain threads reading one socket a byte at a time through
    // io's descriptor (sgcl/io/detail/descriptor.h: Descriptor::wait), as
    // io's files and net's sockets wait: on kqueue each thread blocks in a
    // kernel queue of its own, on the slot's list of threads, two of them
    // with the number registered, which an edge wakes, the last of them to
    // leave handing the registration on (src/async/thread_wait.h); elsewhere the
    // first waiter parks in the reactor's slot and every other one goes on
    // the slot's list (PollSlot::push), the edge's wake taking the list
    // whole (_wake_overflow). The main thread writes a byte and waits until
    // a reader took it, n rounds; every reader that finds no byte waits
    // again
    struct DescHolder {
        explicit DescHolder(int fd)
        : d(fd) {
        }

        sgcl::io::detail::Descriptor d;
    };

    void desc_reader(sgcl::io::detail::Descriptor& d, std::atomic<long>& got) {
        using Descriptor = sgcl::io::detail::Descriptor;
        for (;;) {
            sgcl::io::detail::Operation op(d);
            if (!op) {
                return;
            }
            d.prepare(Descriptor::Read);
            char c;
            if (::recv(d.fd(), &c, 1, 0) == 1) {
                got.fetch_add(1, std::memory_order_acq_rel);
                got.notify_all();
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                return;
            }
            if (d.wait(Descriptor::Read) == sgcl::io::detail::WaitResult::closed) {
                return;
            }
        }
    }

    SGCL_NOINLINE void desc_many(long n, unsigned k) {
        int p[2];
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, p) != 0) {
            std::fprintf(stderr, "descmany: socketpair failed\n");
            std::exit(1);
        }
        for (int fd : p) {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        }
        sgcl::tracked_ptr<DescHolder> h = sgcl::make_tracked<DescHolder>(p[1]);
        std::atomic<long> got = {0};
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&h, &got] { desc_reader(h->d, got); });
        }
        auto round = [&](long r) {
            const char b = 'x';
            while (::send(p[0], &b, 1, 0) != 1) {
            }
            for (long s = got.load(std::memory_order_acquire); s < r; s = got.load(std::memory_order_acquire)) {
                got.wait(s, std::memory_order_acquire);
            }
        };
        long r = 0;
        for (long w = 0; w < 1000; ++w) {
            round(++r);   // warm-up: the threads waiting, the slot registered
        }
        // each round's time kept (plain memory, sized before the measured
        // stretch), for its median and its 90th and 99th percentile
        std::vector<uint32_t> times(size_t(n), 0);
        const double cpu0 = bench::cpu_seconds();
        auto t0 = bench::Clock::now();
        auto last = t0;
        for (long i = 0; i < n; ++i) {
            round(++r);
            auto now = bench::Clock::now();
            times[size_t(i)] = uint32_t(std::min<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count(), 0xffffffffll));
            last = now;
        }
        double wall = bench::seconds_since(t0);
        double cpu = bench::cpu_seconds() - cpu0;
        h->d.close();
        for (auto& t : ts) {
            t.join();
        }
        ::close(p[0]);
        std::sort(times.begin(), times.end());
        auto at = [&](double q) { return double(times[std::min(size_t(double(n) * q), size_t(n) - 1)]); };
        std::printf("async descmany threads=%u ns/op=%.1f p50=%.0f p90=%.0f p99=%.0f cpu-per-round=%.1f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, at(0.5), at(0.9),
                    at(0.99), cpu * 1e9 / n, wall, cpu);
    }

    // descsend: a plain thread writing n MiB into one socket of a pair
    // through io's descriptor, 64 KiB a call and a wait for room on every
    // EAGAIN, while a thread of its own reads the other end 4 KiB a call:
    // the writer waits for room once its buffer is full, and the reader's
    // reads make the room. Per MiB
    SGCL_NOINLINE void desc_send(long n) {
        int p[2];
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, p) != 0) {
            std::fprintf(stderr, "descsend: socketpair failed\n");
            std::exit(1);
        }
        ::fcntl(p[1], F_SETFL, ::fcntl(p[1], F_GETFL) | O_NONBLOCK);   // the writer's end; the reader's stays blocking
        sgcl::tracked_ptr<DescHolder> h = sgcl::make_tracked<DescHolder>(p[1]);
        const long total = n << 20;
        std::thread reader([fd = p[0], total] {
            std::vector<char> b(4096);
            for (long got = 0; got < total;) {
                ssize_t m = ::read(fd, b.data(), b.size());
                if (m <= 0) {
                    return;
                }
                got += m;
            }
        });
        std::vector<char> block(65536, 'w');
        long waits = 0;
        auto write_all = [&](long bytes) {
            using Descriptor = sgcl::io::detail::Descriptor;
            for (long sent = 0; sent < bytes;) {
                sgcl::io::detail::Operation op(h->d);
                ssize_t m = ::send(h->d.fd(), block.data(), size_t(std::min<long>(long(block.size()), bytes - sent)), 0);
                if (m > 0) {
                    sent += m;
                    continue;
                }
                if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    std::fprintf(stderr, "descsend: send failed\n");
                    std::exit(1);
                }
                ++waits;
                if (h->d.wait(Descriptor::Write) != sgcl::io::detail::WaitResult::ready) {
                    std::fprintf(stderr, "descsend: wait failed\n");
                    std::exit(1);
                }
            }
        };
        write_all(4 << 20);   // warm-up: the thread's queue and the registration made
        const long measured = total - (4 << 20);
        waits = 0;
        const double cpu0 = bench::cpu_seconds();
        auto t0 = bench::Clock::now();
        write_all(measured);
        double wall = bench::seconds_since(t0);
        double cpu = bench::cpu_seconds() - cpu0;
        reader.join();
        h->d.close();
        ::close(p[0]);
        const double mib = double(measured) / double(1 << 20);
        std::printf("async descsend mib=%.0f ns/op=%.1f waits-per-mib=%.1f cpu-per-mib=%.1f wall=%.2fs cpu=%.2fs\n", mib, wall * 1e9 / mib, double(waits) / mib, cpu * 1e9 / mib, wall, cpu);
    }

    // descturn: one plain thread reading m sockets in turn through io's
    // descriptors, the main thread writing a byte a round to the next one and
    // waiting until the thread took it: each round's wait is on another
    // number than the round before (on kqueue the thread's kept registration
    // of the last number taken out of its queue under that number's slot
    // lock, the next one's made). Per round
    SGCL_NOINLINE void desc_turn(long n, unsigned m) {
        std::vector<int> peers;
        sgcl::vector<sgcl::tracked_ptr<DescHolder>> ds;   // on this stack: a library container (RULES 3.1)
        for (unsigned i = 0; i < m; ++i) {
            int p[2];
            if (::socketpair(AF_UNIX, SOCK_STREAM, 0, p) != 0) {
                std::fprintf(stderr, "descturn: socketpair failed\n");
                std::exit(1);
            }
            ::fcntl(p[1], F_SETFL, ::fcntl(p[1], F_GETFL) | O_NONBLOCK);
            peers.push_back(p[0]);
            ds.push_back(sgcl::make_tracked<DescHolder>(p[1]));
        }
        std::atomic<long> got = {0};
        std::thread server([&ds, &got, m] {
            using Descriptor = sgcl::io::detail::Descriptor;
            for (long r = 0;; ++r) {
                Descriptor& d = ds[size_t(r % m)]->d;
                for (;;) {
                    sgcl::io::detail::Operation op(d);
                    if (!op) {
                        return;
                    }
                    d.prepare(Descriptor::Read);
                    char c;
                    if (::recv(d.fd(), &c, 1, 0) == 1) {
                        break;
                    }
                    if (errno != EAGAIN && errno != EWOULDBLOCK) {
                        return;
                    }
                    if (d.wait(Descriptor::Read) != sgcl::io::detail::WaitResult::ready) {
                        return;
                    }
                }
                got.fetch_add(1, std::memory_order_acq_rel);
                got.notify_all();
            }
        });
        long r = 0;
        auto round = [&] {
            const char b = 'x';
            while (::send(peers[size_t(r % m)], &b, 1, 0) != 1) {
            }
            ++r;
            for (long s = got.load(std::memory_order_acquire); s < r; s = got.load(std::memory_order_acquire)) {
                got.wait(s, std::memory_order_acquire);
            }
        };
        for (long w = 0; w < 1000; ++w) {
            round();   // warm-up: the thread's queue made
        }
        const double cpu0 = bench::cpu_seconds();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            round();
        }
        double wall = bench::seconds_since(t0);
        double cpu = bench::cpu_seconds() - cpu0;
        for (auto& d : ds) {
            d->d.close();
        }
        server.join();
        for (int p : peers) {
            ::close(p);
        }
        std::printf("async descturn numbers=%u ns/op=%.1f cpu-per-round=%.1f wall=%.2fs cpu=%.2fs\n", m, wall * 1e9 / n, cpu * 1e9 / n, wall, cpu);
    }

    // descaway: the shape of a pool of threads on one descriptor (a
    // listener, a pipe, a datagram socket taken from by many threads). k
    // plain threads read one socket a byte at a time through io's
    // descriptor, as descmany's do, but a thread that has read a byte stays
    // away, outside any operation, until `away` more bytes were read by the
    // others, and only then tries again: the reader does not come back at
    // once, so the threads waiting when a byte comes are mostly others (on
    // kqueue the two registered threads of the slot's list are woken and the
    // last of them to leave hands the registration on; DESIGN 1452). The
    // thread away sleeps on a word of its own, woken by the one read that
    // ends its absence (a wake of them all at every read would be the
    // harness's herd, not the library's): a thread's wake through the
    // kernel, which Go's twin pays as a goroutine's. The main thread writes
    // a byte and waits until a reader took it, n rounds. Per round
    struct DescAway {
        using Word = std::atomic<uint32_t>;
        struct alignas(sgcl::config::cache_line_size) Line {
            Word w = {0};   // a thread's word on a line of its own: the threads' stores share none
        };
        std::vector<std::atomic<Word*>> tickets;   // tickets[r]: the word of the thread that read byte r, or `released`
        std::vector<Line> words;                   // each thread's word, here so that the end may wake any of them at any time
        Word released_mark = {0};
        std::atomic<bool> stop = {false};

        DescAway(size_t rounds, unsigned k)
        : tickets(rounds)
        , words(k) {
        }

        Word* released() noexcept {
            return &released_mark;
        }

        // The reader of byte r + away ends the absence of the reader of byte
        // r: its word set and woken, or the ticket marked for it to see
        void release(long r) noexcept {
            auto& t = tickets[size_t(r)];
            Word* p = t.load(std::memory_order_acquire);
            for (;;) {
                if (!p) {
                    if (t.compare_exchange_weak(p, released(), std::memory_order_acq_rel)) {
                        return;
                    }
                } else {
                    p->store(1, std::memory_order_release);
                    p->notify_one();
                    return;
                }
            }
        }
    };

    void desc_away_reader(sgcl::io::detail::Descriptor& d, std::atomic<long>& got, DescAway& a, long away, unsigned t) {
        using Descriptor = sgcl::io::detail::Descriptor;
        DescAway::Word& own = a.words[t].w;
        for (;;) {
            long mine = 0;
            {
                sgcl::io::detail::Operation op(d);
                if (!op) {
                    return;
                }
                d.prepare(Descriptor::Read);
                char c;
                if (::recv(d.fd(), &c, 1, 0) == 1) {
                    mine = got.fetch_add(1, std::memory_order_acq_rel) + 1;
                    got.notify_all();   // the main thread alone waits on it
                    if (mine > away) {
                        a.release(mine - away);
                    }
                } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    return;
                } else if (d.wait(Descriptor::Read) == sgcl::io::detail::WaitResult::closed) {
                    return;
                }
            }
            if (mine) {   // away, outside any operation, until `away` more bytes were read
                own.store(0, std::memory_order_seq_cst);
                DescAway::Word* none = nullptr;
                if (a.tickets[size_t(mine)].compare_exchange_strong(none, &own, std::memory_order_acq_rel)) {
                    // the end's stop is stored before it sets and wakes every
                    // word (all sequentially consistent): a thread that read
                    // no stop here stored its 0 before the end's 1
                    while (own.load(std::memory_order_seq_cst) == 0 && !a.stop.load(std::memory_order_seq_cst)) {
                        own.wait(0, std::memory_order_seq_cst);
                    }
                    if (a.stop.load(std::memory_order_seq_cst)) {
                        return;   // the run is over: nobody releases any more
                    }
                }
            }
        }
    }

    SGCL_NOINLINE void desc_away(long n, unsigned k, long away) {
        if (k < 2 || away < 1 || away >= long(k)) {
            std::fprintf(stderr, "descaway: k >= 2 threads and 1 <= away < k\n");
            std::exit(2);
        }
        int p[2];
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, p) != 0) {
            std::fprintf(stderr, "descaway: socketpair failed\n");
            std::exit(1);
        }
        for (int fd : p) {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        }
        const long warm = 1000;
        DescAway a(size_t(warm + n + 2), k);   // a ticket a byte read, its index the byte's number from 1
        sgcl::tracked_ptr<DescHolder> h = sgcl::make_tracked<DescHolder>(p[1]);
        std::atomic<long> got = {0};
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&h, &got, &a, away, t] { desc_away_reader(h->d, got, a, away, t); });
        }
        long r = 0;
        auto round = [&] {
            const char b = 'x';
            while (::send(p[0], &b, 1, 0) != 1) {
            }
            ++r;
            for (long s = got.load(std::memory_order_acquire); s < r; s = got.load(std::memory_order_acquire)) {
                got.wait(s, std::memory_order_acquire);
            }
        };
        for (long w = 0; w < warm; ++w) {
            round();   // warm-up: every thread has read and been away
        }
        std::vector<uint32_t> times(size_t(n), 0);
        const double cpu0 = bench::cpu_seconds();
        auto t0 = bench::Clock::now();
        auto last = t0;
        for (long i = 0; i < n; ++i) {
            round();
            auto now = bench::Clock::now();
            times[size_t(i)] = uint32_t(std::min<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count(), 0xffffffffll));
            last = now;
        }
        double wall = bench::seconds_since(t0);
        double cpu = bench::cpu_seconds() - cpu0;
        a.stop.store(true, std::memory_order_seq_cst);
        h->d.close();   // the threads waiting for a byte end closed
        for (auto& l : a.words) {   // the threads away: woken to see the stop
            l.w.store(1, std::memory_order_seq_cst);
            l.w.notify_all();
        }
        for (auto& t : ts) {
            t.join();
        }
        ::close(p[0]);
        std::sort(times.begin(), times.end());
        auto at = [&](double q) { return double(times[std::min(size_t(double(n) * q), size_t(n) - 1)]); };
        std::printf("async descaway threads=%u away=%ld ns/op=%.1f p50=%.0f p90=%.0f p99=%.0f cpu-per-round=%.1f wall=%.2fs cpu=%.2fs\n", k, away, wall * 1e9 / n,
                    at(0.5), at(0.9), at(0.99), cpu * 1e9 / n, wall, cpu);
    }

    // pollcancel: one wait registered and ended with nothing, in a loop on
    // the main thread: the reactor's table entered and left under its lock
    // (DESIGN 1233), the kernel's one-shot entry added and deleted
    SGCL_NOINLINE void poll_cancel(long n) {
        int fds[2];
        if (::pipe(fds) != 0) {
            std::fprintf(stderr, "pollcancel: pipe failed\n");
            std::exit(1);
        }
        ::fcntl(fds[0], F_SETFL, ::fcntl(fds[0], F_GETFL) | O_NONBLOCK);
        for (long i = 0; i < n / 10; ++i) {   // warm: the reactor's thread, the table's buckets, the thread's cells
            auto e = sgcl::async::readable(fds[0]);
            sgcl::async::cancel_waits(fds[0]);
            e.wait();
        }
        const double cpu0 = bench::cpu_seconds();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto e = sgcl::async::readable(fds[0]);
            sgcl::async::cancel_waits(fds[0]);
            e.wait();
        }
        double wall = bench::seconds_since(t0);
        double cpu = bench::cpu_seconds() - cpu0;
        ::close(fds[0]);
        ::close(fds[1]);
        std::printf("async pollcancel ns/op=%.1f wall=%.2fs cpu=%.2fs\n", wall * 1e9 / n, wall, cpu);
    }

    // bcastmany: k threads sending at once into a ring of 16, a task
    // reading what it can
    SGCL_NOINLINE double bcast_many(long n, unsigned k, long& got) {
        sgcl::async::broadcast<long> b(16);
        std::atomic<int> subscribed = {0};
        auto reader = sgcl::async::spawn(bcast_reader(b, subscribed, nullptr));
        while (subscribed.load() == 0) {
            std::this_thread::yield();
        }
        std::vector<std::thread> ts;
        auto t0 = bench::Clock::now();
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&b, n, k] {
                for (long i = 0; i < n / long(k); ++i) {
                    b.send(i);
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        double wall = bench::seconds_since(t0);
        b.close();
        got = reader.wait();
        return wall;
    }

    // blockingth: k threads at once, each n / k jobs of spawn_blocking(f).wait()
    SGCL_NOINLINE long blocking_threads(long n, unsigned k) {
        std::atomic<long> total = {0};
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&] {
                total.fetch_add(blocking_waits(n / k), std::memory_order_relaxed);
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        return total.load();
    }

    void report(const char* what, double wall, long ops) {
        std::printf("async %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }
}

int main(int argc, char** argv) {
    std::string what = argc > 1 ? argv[1] : "";
    std::string v = argc > 2 ? argv[2] : "";
    if (!bench::has_variant(v.c_str(), {"sgcl"})) {
        std::fprintf(stderr, "usage: async <yield|exyield|strand|exhop|expost|exmany|exmanyhop|strandmany|excreate|strandpost|blocking|blockingco|blockingpaced|blockingburst|goblocking|blockingmany|await|spawn|fanout|fanoutmany|extwake|extwakemany|pollmany|descmany|descsend|descturn|descaway|pollcancel|blockingth|startstop|whenall|timeout|timeoutpar|stopafter|sleep|after|at|every|timersmany|timersgrow|sleeplat|select|cv|pingpong|pingpongth|selpingpong|selpingpongth|selmanyth|buffered|generator|mutex|bcast|bcastth|bcastmany|notifyall|wgclose|wgcloseth|sweeps> sgcl [n] [k]\n");
        return 2;
    }
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    long sum = 0;
    if (what == "yield") {
        n = n ? n : 2'000'000;
        auto t0 = bench::Clock::now();
        sgcl::async::spawn(yields(n)).wait();
        report("yield", bench::seconds_since(t0), n);
    } else if (what == "exyield") {
        n = n ? n : 2'000'000;
        sgcl::async::executor ex;
        auto t0 = bench::Clock::now();
        ex.run(yields(n));
        report("exyield", bench::seconds_since(t0), n);
    } else if (what == "strand") {
        n = n ? n : 500'000;
        sgcl::async::strand s;
        auto t0 = bench::Clock::now();
        sgcl::async::spawn(strand_hops(s, n)).wait();
        report("strand", bench::seconds_since(t0), n);
    } else if (what == "exhop") {
        n = n ? n : 500'000;
        sgcl::async::executor ex;
        auto t0 = bench::Clock::now();
        ex.run(ex_hops(ex, n));
        report("exhop", bench::seconds_since(t0), n);
    } else if (what == "expost") {
        n = n ? n : 2'000'000;
        report("expost", ex_post(n, 1), n);
    } else if (what == "exmany") {
        n = n ? n : 2'000'000;
        report("exmany", ex_post(n, 4), n);
    } else if (what == "exmanyhop") {
        n = n ? n : 800'000;
        sgcl::async::executor ex;
        auto t0 = bench::Clock::now();
        ex.run(many_hops(ex, n, 8));
        report("exmanyhop", bench::seconds_since(t0), n);
    } else if (what == "strandmany") {
        n = n ? n : 800'000;
        sgcl::async::strand s;
        auto t0 = bench::Clock::now();
        sgcl::async::spawn(many_hops(s, n, 8)).wait();
        report("strandmany", bench::seconds_since(t0), n);
    } else if (what == "excreate") {
        n = n ? n : 10'000'000;
        auto t0 = bench::Clock::now();
        sum = make_executors(n);
        report("excreate", bench::seconds_since(t0), n);
    } else if (what == "strandpost") {
        strand_post(n ? n : 1'000'000);
    } else if (what == "blocking") {
        n = n ? n : 25'000;
        auto t0 = bench::Clock::now();
        sum = blocking_waits(n);
        report("blocking", bench::seconds_since(t0), n);
    } else if (what == "bcastmany") {
        n = n ? n : 2'000'000;
        const unsigned k = many_threads(argc, argv, 4);
        n -= n % k;
        long got = 0;
        double wall = bcast_many(n, k, got);
        std::printf("async bcastmany threads=%u ns/op=%.1f received=%.0f%% wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, 100.0 * got / n, wall, bench::cpu_seconds());
    } else if (what == "blockingth") {
        n = n ? n : 200'000;
        const unsigned k = many_threads(argc, argv, 4);
        n -= n % k;
        auto t0 = bench::Clock::now();
        sum = blocking_threads(n, k);
        double wall = bench::seconds_since(t0);
        std::printf("async blockingth threads=%u ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, n / wall, wall, bench::cpu_seconds());
    } else if (what == "extwakemany") {
        n = n ? n : 400'000;
        const unsigned k = many_threads(argc, argv, 4);
        n -= n % k;
        double wall = extwake_many(n, k);
        std::printf("async extwakemany threads=%u ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall * 1e9 / n, n / wall, wall, bench::cpu_seconds());
    } else if (what == "pollmany") {
        poll_many(n ? n : 5'000, many_threads(argc, argv, 4));
    } else if (what == "descmany") {
        desc_many(n ? n : 100'000, many_threads(argc, argv, 4));
    } else if (what == "descsend") {
        desc_send(n > 4 ? n : 512);
    } else if (what == "descturn") {
        desc_turn(n ? n : 100'000, argc > 4 && std::atol(argv[4]) > 0 ? unsigned(std::atol(argv[4])) : 16);
    } else if (what == "descaway") {
        desc_away(n ? n : 100'000, many_threads(argc, argv, 4), argc > 5 && std::atol(argv[5]) > 0 ? std::atol(argv[5]) : 12);
    } else if (what == "pollcancel") {
        poll_cancel(n ? n : 200'000);
    } else if (what == "blockingpaced") {
        n = n ? n : 300;
        auto t0 = bench::Clock::now();
        sum = blocking_paced(n);
        report("blockingpaced", bench::seconds_since(t0), n);
    } else if (what == "blockingburst") {
        n = n ? n : 4'000;
        auto t0 = bench::Clock::now();
        sum = blocking_bursts(n);
        report("blockingburst", bench::seconds_since(t0), 64 * n);
    } else if (what == "goblocking") {
        n = n ? n : 4'000;
        auto t0 = bench::Clock::now();
        sum = go_blocking_bursts(n);
        report("goblocking", bench::seconds_since(t0), 64 * n);
    } else if (what == "blockingmany") {
        n = n ? n : 4'000;
        const unsigned k = argc > 4 && std::atol(argv[4]) > 0 ? unsigned(std::atol(argv[4])) : 8;
        n -= n % k;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(blocking_many(n, k)).wait();
        report("blockingmany", bench::seconds_since(t0), 64 * n);
    } else if (what == "blockingco") {
        n = n ? n : 25'000;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(blocking_awaits(n)).wait();
        report("blockingco", bench::seconds_since(t0), n);
    } else if (what == "await") {
        n = n ? n : 2'000'000;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(await_chain(n)).wait();
        report("await", bench::seconds_since(t0), n);
    } else if (what == "spawn") {
        n = n ? n : 500'000;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(spawn_chain(n)).wait();
        report("spawn", bench::seconds_since(t0), n);
    } else if (what == "fanout") {
        n = n ? n : 10'000;
        int k = argc > 4 ? std::atoi(argv[4]) : 64;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(fanout_rounds(n, k)).wait();
        report("fanout", bench::seconds_since(t0), n * k);
    } else if (what == "fanoutmany") {
        n = n ? n : 100'000;
        const unsigned k = argc > 4 && std::atol(argv[4]) > 0 ? unsigned(std::atol(argv[4])) : std::max(1u, std::thread::hardware_concurrency());
        n -= n % k;
        auto t0 = bench::Clock::now();
        sum = fanout_many(n, k);
        report("fanoutmany", bench::seconds_since(t0), 64 * n);
    } else if (what == "extwake") {
        n = n ? n : 300'000;
        report("extwake", extwake(n), n);
    } else if (what == "startstop") {
        n = n ? n : 2'000;
        auto t0 = bench::Clock::now();
        sum = start_stop(n);
        report("startstop", bench::seconds_since(t0), n);
    } else if (what == "whenall") {
        n = n ? n : 500'000;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(whenall_loop(n)).wait();
        report("whenall", bench::seconds_since(t0), 2 * n);
    } else if (what == "timeout") {
        n = n ? n : 200'000;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(timeout_loop(n)).wait();
        report("timeout", bench::seconds_since(t0), n);
    } else if (what == "timeoutpar") {
        n = n ? n : 200'000;                           // per task: eight tasks racing at once on the workers, per race
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        std::vector<sgcl::async::task<long>> ts;
        for (int k = 0; k < 8; ++k) {
            ts.push_back(sgcl::async::spawn(timeout_loop(n)));
        }
        for (auto& t : ts) {
            sum += t.wait();
        }
        report("timeoutpar", bench::seconds_since(t0), 8 * n);
        gc.print("timeoutpar", 8.0 * n);
    } else if (what == "stopafter") {
        n = n ? n : 200'000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::async::stop_source s;
            s.stop_after(1h);
            s.request_stop();
            sum += s.stop_requested();
        }
        report("stopafter", bench::seconds_since(t0), n);
    } else if (what == "after" || what == "at") {
        // DESIGN 1523: the shard's heap growing by the room made with its
        // lock let go of; the points spread over 18 minutes, so each add sifts
        n = n ? n : 1'000'000;
        const bool by_point = what == "at";
        const sgcl::time_point now = sgcl::clock::now();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            const sgcl::duration d = 1h + std::chrono::nanoseconds((uint64_t(i) * 2654435761u) & 0xffffffffffu);
            sgcl::async::event e = by_point ? sgcl::async::at(now + d) : sgcl::async::after(d);
            sum += !e.is_set();
        }
        report(by_point ? "at" : "after", bench::seconds_since(t0), n);
    } else if (what == "every") {
        n = n ? n : 200'000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::async::stop_source s = sgcl::async::every(1h, [] {});
            s.request_stop();
            sum += s.stop_requested();
        }
        report("every", bench::seconds_since(t0), n);
    } else if (what == "timersmany") {
        n = n ? n : 2'000'000;
        const long k = argc > 4 ? std::atol(argv[4]) : 2 * long(std::max(1u, std::thread::hardware_concurrency()));
        std::atomic<long> stopped = {0};
        auto t0 = bench::Clock::now();
        std::vector<std::thread> ts;
        for (long j = 0; j < k; ++j) {
            ts.emplace_back([&stopped, per = n / k] {
                long c = 0;
                for (long i = 0; i < per; ++i) {
                    sgcl::async::stop_source s;
                    s.stop_after(1h);
                    s.request_stop();
                    c += s.stop_requested();
                }
                stopped += c;
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        sum = stopped.load();
        report("timersmany", bench::seconds_since(t0), (n / k) * k);
    } else if (what == "timersgrow") {
        n = n ? n : 1'000'000;
        const long k = argc > 4 ? std::atol(argv[4]) : 2 * long(std::max(1u, std::thread::hardware_concurrency()));
        std::atomic<long> stopped = {0};
        auto t0 = bench::Clock::now();
        std::vector<std::thread> ts;
        for (long j = 0; j < k; ++j) {
            ts.emplace_back([&stopped, per = n / k] {
                sgcl::vector<sgcl::async::stop_source> held;
                held.reserve(size_t(per));
                for (long i = 0; i < per; ++i) {
                    sgcl::async::stop_source s;
                    s.stop_after(1h);   // kept: the shard's heap grows under all the threads at once
                    held.push_back(s);
                }
                long c = 0;
                for (auto& s : held) {
                    s.request_stop();
                    c += s.stop_requested();
                }
                stopped += c;
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        sum = stopped.load();
        report("timersgrow", bench::seconds_since(t0), (n / k) * k);
    } else if (what == "sleep") {
        n = n ? n : 50'000;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(sleep_loop(n)).wait();
        report("sleep", bench::seconds_since(t0), n);
    } else if (what == "sleeplat") {
        run_sleeplat(n, argc > 4 ? std::atol(argv[4]) : 1000, argc > 5 ? std::atoi(argv[5]) : 1);
    } else if (what == "select") {
        n = n ? n : 500'000;
        sgcl::async::channel<int> ch(1);
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(select_loop(ch, n)).wait();
        report("select", bench::seconds_since(t0), n);
    } else if (what == "cv") {
        n = n ? n : 200'000;
        sgcl::async::mutex m;
        sgcl::async::condition_variable cv;
        int turn = 0;
        auto t0 = bench::Clock::now();
        auto a = sgcl::async::spawn(cv_side(m, cv, turn, 0, n));
        auto b = sgcl::async::spawn(cv_side(m, cv, turn, 1, n));
        a.wait();
        b.wait();
        report("cv", bench::seconds_since(t0), 2 * n);
    } else if (what == "pingpong") {
        n = n ? n : 500'000;
        sgcl::async::channel<int> a, b;
        auto t0 = bench::Clock::now();
        auto p = sgcl::async::spawn(ping(a, b, n));
        auto q = sgcl::async::spawn(pong(a, b, n));
        p.wait();
        q.wait();
        report("pingpong", bench::seconds_since(t0), 2 * n);
    } else if (what == "selpingpong") {
        n = n ? n : 300'000;
        sgcl::async::channel<int> a, b, never;
        auto t0 = bench::Clock::now();
        auto p = sgcl::async::spawn(sel_ping(a, b, never, n));
        auto q = sgcl::async::spawn(sel_pong(a, b, never, n));
        p.wait();
        q.wait();
        report("selpingpong", bench::seconds_since(t0), 2 * n);
    } else if (what == "pingpongth" || what == "selpingpongth") {
        run_pingpong_threads(what == "selpingpongth", n ? n : 200'000);
    } else if (what == "selmanyth") {
        const unsigned k = argc > 4 && std::atol(argv[4]) > 0 ? unsigned(std::atol(argv[4])) : std::max(1u, std::thread::hardware_concurrency());
        run_selmany_threads(n ? n : 400'000, k);
    } else if (what == "buffered") {
        n = n ? n : 200'000;
        sgcl::async::channel<long> ch(64);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            for (long k = 0; k < 64; ++k) {
                (void)ch.try_send(k);
            }
            for (long k = 0; k < 64; ++k) {
                sum += *ch.try_receive();
            }
        }
        report("buffered", bench::seconds_since(t0), 64 * n);
    } else if (what == "generator") {
        n = n ? n : 2'000'000;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(consume(n)).wait();
        report("generator", bench::seconds_since(t0), n);
    } else if (what == "mutex") {
        n = n ? n : 2'000'000;
        sgcl::async::mutex m;
        auto t0 = bench::Clock::now();
        sum = sgcl::async::spawn(mutex_loop(m, n)).wait();
        report("mutex", bench::seconds_since(t0), n);
    } else if (what == "mutexth") {
        n = n ? n : 20'000'000;
        sgcl::async::mutex m;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto g = m.scoped_lock().wait();
            sum += i;
        }
        report("mutexth", bench::seconds_since(t0), n);
    } else if (what == "bcast" || what == "bcastth") {
        int k = argc > 4 ? std::atoi(argv[4]) : 16;
        long gap = argc > 5 ? std::atol(argv[5]) : 0;
        run_bcast(what == "bcastth", n ? n : (what == "bcast" ? (gap ? 5'000 : 100'000) : 200'000), k, gap);
    } else if (what == "notifyall") {
        int k = argc > 4 ? std::atoi(argv[4]) : 16;
        run_notifyall(n ? n : 100'000, k);
    } else if (what == "wgclose" || what == "wgcloseth") {
        int k = argc > 4 ? std::atoi(argv[4]) : 16;
        run_wgclose(what == "wgcloseth", n ? n : 150'000, k);
    } else if (what == "sweeps") {
        sum = run_sweeps(n ? n : 5'000'000, argc > 4 ? std::atoi(argv[4]) : 2);
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    if (sum == -1) {
        std::printf("?");
    }
    sgcl::async::scheduler::stop();
    return 0;
}
