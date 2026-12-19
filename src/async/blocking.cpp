//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/blocking.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <src/async/waiting_call.h>
#include <src/async/thread_memory.h>   // throw_refused_thread (a test's refused start)
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/ticks.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        constinit std::atomic<bool (*)() noexcept> blocking_start_test_hook = {nullptr};

        constinit std::atomic<uint32_t> pool_waiting_calls = {0};

        void hold_until_exit() noexcept {
            // No park of its own: the caller's park (waiting_call is made
            // inside it, file_state.h) stays published for good, its record
            // above these frames, which hold nothing, its epoch StackParked
            // because its end never runs; a park here would be a block
            // inside a block, which park_call refuses (heap.cpp). The loop
            // touches nothing of the program
            for (;;) {
                std::this_thread::sleep_for(std::chrono::hours(24));   // rules-lint: ok inside the caller's park, never left (waiting_call.h)
            }
        }

        // The pauses between two looks of a spin of the pool (a thread's
        // look at the queue, a waiter's at the job's end): one word, which
        // nobody but the other side writes, so a look costs a load from
        // the core's own cache until the write comes. Four pauses (an isb
        // is 9 ns on the M2 Ultra) see the write about 36 ns after it at
        // most, where the executor's 32 took up to 290 (the queue's push to
        // the look that saw it 160 to 190 ns, 40 to 70 with 4; 2026-10-30)
        constexpr unsigned SpinPausesMax = 4;

        SGCL_NOINLINE void BlockingPool::_run_jobs(Queue& queue, bool& looking) noexcept {
            bool more = false;
            while (auto job = queue.pop(looking, more)) {
                if (more) [[unlikely]] {
                    more = false;
                    _wake_for_more();   // the last looker took this one and others wait: a thread for them
                }
                job->compute();
                queue.look();   // a looker again before the end is published: the waiter's next submit sees it
                looking = true;
                // the task woken goes to a worker that looks for work, the
                // one that ran it last when it looks, through its inbox, as
                // every wake from a thread outside the pool does
                // (Scheduler::_hand_to_looker): no node of the global queue,
                // the inbox read between the steals of the look, and no wake
                // of another worker by its taker (blockingco: the wake to the
                // resume 568, 361, 406 ns through the global queue, 226, 315,
                // 273 through the inbox, 2026-10-30, load 14 to 27; DESIGN
                // 815, 855)
                job->publish();
                if (queue.end() && _idle_waiters.load(std::memory_order_seq_cst) != 0) [[unlikely]] {
                    std::lock_guard lock(_m);   // wait_idle looks at the counts under it: told after its look, or its look sees zero
                    _idle_cv.notify_all();
                }
            }
        }

        bool BlockingPool::Queue::push(const tracked_ptr<BlockingJobBase>& job) noexcept {
            lock.lock();
            if (tail) {
                tail->next = job;
            } else {
                head = job;
            }
            tail = job;
            counts.fetch_add(1, std::memory_order_relaxed);
            const bool seen = looking.load(std::memory_order_relaxed) != 0;
            lock.unlock();
            return seen;
        }

        tracked_ptr<BlockingJobBase> BlockingPool::Queue::pop(bool& is_looking, bool& more) noexcept {
            if (empty()) {
                return nullptr;   // a hint: a looker's look before it parks is keep_looking's, under the lock
            }
            lock.lock();
            tracked_ptr<BlockingJobBase> job = head;
            if (job) {
                assert(job->queue_state == BlockingJobBase::Queued && "a dropped job is unlinked by its drop");
                head = job->next;
                if (!head) {
                    tail = nullptr;
                }
                job->next = nullptr;   // the link cleared after the unlink: a job out of the queue holds nothing of it (RULES 3.5)
                job->queue_state = BlockingJobBase::Taken;
                const uint64_t c = counts.fetch_add(Running - 1, std::memory_order_relaxed) + Running - 1;
                if (is_looking) {
                    is_looking = false;
                    more = looking.fetch_sub(1, std::memory_order_relaxed) == 1 && uint32_t(c) != 0;
                }
            }
            lock.unlock();
            return job;
        }

        bool BlockingPool::Queue::keep_looking() noexcept {
            lock.lock();
            const bool queued = uint32_t(counts.load(std::memory_order_relaxed)) != 0;
            if (!queued) {
                looking.fetch_sub(1, std::memory_order_relaxed);
            }
            lock.unlock();
            return queued;
        }

        // Unlinked at once (DESIGN 1500): marked and left linked for a later
        // pop to pass by, a dropped job stayed in a queue that no thread
        // pops (an empty pool whose starts are refused), with all its
        // closure held, one more each refused submit. The walk from the head
        // to the job reads the words that hold the jobs before it, under
        // the lock: what is queued without a thread to take it, the
        // submitters' jobs between their push and their start, a few; the
        // job itself is held by its submitter's tracked_ptr throughout
        // (RULES 3.5)
        bool BlockingPool::Queue::drop(BlockingJobBase& job) noexcept {
            lock.lock();
            const bool queued = job.queue_state == BlockingJobBase::Queued;
            if (queued) {
                job.queue_state = BlockingJobBase::Dropped;
                counts.fetch_sub(1, std::memory_order_seq_cst);
                tracked_ptr<BlockingJobBase>* link = &head;              // the word that holds the job
                const tracked_ptr<BlockingJobBase>* before = nullptr;    // the word that holds the job before it
                while (link->get() != &job) {
                    assert(*link && "a queued job is linked");
                    before = link;
                    link = &(*link)->next;
                }
                if (tail.get() == &job) {
                    tail = before ? *before : tracked_ptr<BlockingJobBase>();
                }
                *link = job.next;
                job.next = nullptr;   // the link cleared after the unlink (RULES 3.5)
            }
            lock.unlock();
            return queued;
        }

        BlockingPool& blocking_pool_instance() {
            struct Instance : BlockingPool {
                ~Instance() {
                    runtime_exit();
                }
            };
            static Instance pool;
            return pool;
        }

        SGCL_NOINLINE void spin_until_done(const PromiseBase& p) noexcept {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                return;   // the run's one thread: nothing ends while it spins
            }
#endif
            const uint64_t until = spin_until();
            sgcl::detail::Backoff<SpinPausesMax> backoff;
            do {
                if (p.done()) {
                    return;
                }
                backoff();
            } while (cpu_ticks() < until);
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        BlockingPool::BlockingPool()
        : _queue(make_tracked<Queue>()) {   // before any lock and any thread: the pool's for its life (RULES 3.8: nothing made under _m)
            scheduler_instance();   // made after the scheduler, so destroyed before it (timer.h: Timers)
            resolve_worker_spin();   // the window the threads and the waits spin (scheduler.h)
            scheduler_stop_hook3.store([] { blocking_pool_instance().stop(); }, std::memory_order_release);   // scheduler::stop() stops the pool too
            blocking_pending_hook.store([]() -> size_t { return blocking_pool_instance().pending(); }, std::memory_order_release);   // manual_clock::run (timer.h)
        }

        void BlockingPool::submit(const tracked_ptr<BlockingJobBase>& job) {
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::take_job(job)) [[unlikely]] {
                return;   // run by the world on its thread, as a step of its own
            }
#endif
            if (runtime_exiting()) [[unlikely]] {
                if (!Scheduler::on_worker()) {
                    job->run();
                }
                return;
            }
            if (_queue->push(job)) {
                return;   // a looker looks under the queue's lock after this push: it takes the job, or wakes a thread for it
            }
            std::unique_lock lock(_m);
            if (_idle > 0) {
                --_idle;   // the credit: this thread counts as woken from here, and the one that wakes takes it
                ++_notify;
                lock.unlock();
                _cv.notify_one();
            } else if (_threads.size() < _cap()) {
                _start(lock, job);
            }
            // every thread busy and the pool at its cap: the job waits
            // in the queue for the next thread to finish its job
        }

        void BlockingPool::stop() {
            std::unique_lock lock(_m);
            if (_threads.empty() && _finished.empty()) {
                return;
            }
            _stop = true;
            _cv.notify_all();
            // At the end of the program (runtime_exit, which set Exiting
            // before this) a thread in a waiting call (waiting_call.h: a
            // FIFO's or a terminal's read or write) may never come
            // back: once every thread left is in one, they are marked
            // abandoned by one compare and swap of the count read under
            // _m (no thread leaves _threads without it) and let go of. A
            // thread entering such a call tells nobody, so the wait looks
            // again every millisecond, at the end of the program only
            const bool exiting = runtime_exiting();
            Threads held;
            while (!_threads.empty()) {
                if (exiting) {
                    uint32_t in_calls = uint32_t(_threads.size());
                    if (pool_waiting_calls.compare_exchange_strong(in_calls, in_calls | PoolCallsAbandoned, std::memory_order_seq_cst)) {
                        held = std::move(_threads);
                        _threads.clear();
                        break;
                    }
                    sgcl::detail::parked([&] { _exit_cv.wait_for(lock, std::chrono::milliseconds(1)); });
                } else {
                    sgcl::detail::parked([&] { _exit_cv.wait(lock); });
                }
            }
            auto finished = std::move(_finished);
            _finished.clear();
            _stop = false;   // the queue stays, empty (but for the jobs left queued behind threads let go of at the end of the program, which never run): a submit pushes into it without the lock
            lock.unlock();
            for (auto& t : finished) {
                t.join();
            }
            for (auto& t : held) {
                t.detach();   // in its call, or held for good after it (hold_until_exit): the process's end ends it
            }
        }

        void BlockingPool::wait_idle() {
            std::unique_lock lock(_m);
            _idle_waiters.fetch_add(1, std::memory_order_seq_cst);
            while (_queue->pending() != 0) {
                sgcl::detail::parked([&] { _idle_cv.wait(lock); });
            }
            _idle_waiters.fetch_sub(1, std::memory_order_relaxed);
        }

        auto BlockingPool::statistics() -> Statistics {
            Statistics st;
            std::lock_guard lock(_m);
            st.threads = (unsigned)_threads.size();
            st.idle = _idle;
            st.queued = _queue->queued();
            return st;
        }

        bool BlockingPool::_drop(BlockingJobBase& job) noexcept {
            if (!_queue->drop(job)) {
                return false;
            }
            if (_queue->pending() == 0) {
                _idle_cv.notify_all();   // under the lock: wait_idle's look is under it
            }
            return true;
        }

        void BlockingPool::_wake_for_more() noexcept {
            std::unique_lock lock(_m);
            if (_idle > 0) {
                --_idle;
                ++_notify;
                lock.unlock();
                _cv.notify_one();
            } else if (_threads.size() < _cap()) {
                // rules-lint: ok E4, E7: a start without a job cannot reach _start's `throw;`, which needs a job that stood alone at an empty pool (the walks of E4 and E7 are not path-sensitive; E4 since the starts throw a typed refusal, DESIGN 1500)
                _start(lock, nullptr);
            }
        }

        void BlockingPool::_start(std::unique_lock<std::mutex>& lock, const tracked_ptr<BlockingJobBase>& job) {
            RuntimeStart starting;
            if (!starting) [[unlikely]] {
                if (!job) {
                    return;   // a start for the jobs a looker left: it comes back to the queue itself
                }
                const bool dropped = _drop(*job);
                lock.unlock();
                if (dropped && !Scheduler::on_worker()) {
                    job->run();   // not dropped: a thread of the pool took it meanwhile, and runs it
                }
                return;
            }
            os::raise_open_files();   // once per process (resource_limit.h)
            auto finished = std::move(_finished);
            _finished.clear();
            // The entry inside the try (DESIGN 1500): its allocation's
            // std::bad_alloc is a refused start as the thread's is. Outside
            // it, that throw left the job queued with no thread to take it
            // (at an empty pool, owed to nobody: wait_idle waited for it for
            // good) and the threads moved out of _finished unjoined, whose
            // destruction ends the program (a joinable std::thread)
            auto it = _threads.end();
            try {
                it = _threads.emplace(_threads.end());
                if (auto hook = blocking_start_test_hook.load(std::memory_order_relaxed); hook && hook()) [[unlikely]] {
                    throw_refused_thread();   // a test's refusal: what std::thread throws (thread_memory.h)
                }
                *it = std::thread([this, it] { _run(it); });
            } catch (...) {
                if (it != _threads.end()) {
                    _threads.erase(it);
                }
                bool alone = job && _threads.empty();   // a start for the jobs a looker left: the looker stays
                if (alone) {
                    alone = _drop(*job);   // not dropped: taken by a thread meanwhile, which runs it
                }
                lock.unlock();
                for (auto& t : finished) {
                    t.join();
                }
                if (alone) {
                    throw;
                }
                return;
            }
            lock.unlock();
            for (auto& t : finished) {
                t.join();
            }
        }

        bool BlockingPool::_spin(const Queue& queue) noexcept {
            const uint64_t until = spin_until();
            sgcl::detail::Backoff<SpinPausesMax> backoff;
            do {
                if (!queue.empty()) {
                    return true;
                }
                backoff();
            } while (cpu_ticks() < until);
            return false;
        }

        void BlockingPool::_run(Threads::iterator it) {
            thread_place = PlaceBlockingPool;   // on_unhandled's default names the pool (coroutine.h)
            const uintptr_t floor = dead_stack_floor();
            Queue& queue = *_queue;   // the pool's for its life: kept by _queue for the whole of this thread
            bool looking = false;   // counted among the queue's lookers
            for (;;) {
                _run_jobs(queue, looking);
                if (!looking) {   // nothing taken (woken for a job another thread took): a looker from here
                    queue.look();
                    looking = true;
                }
                if (!_spinner.load(std::memory_order_relaxed) && !_spinner.exchange(true, std::memory_order_acquire)) {   // the one seat, looked at before it is taken: the others park at once
                    const bool came = _spin(queue);
                    _spinner.store(false, std::memory_order_release);
                    if (came) {
                        continue;
                    }
                }
                std::unique_lock lock(_m);
                if (queue.keep_looking()) {   // under _m: a submit that finds no looker after this sees the thread idle
                    continue;
                }
                looking = false;
                if (_stop) {
                    _leave(it);
                    return;
                }
                clear_dead_stack(floor);   // the words the jobs' frames left: the job, and through its closure what it holds (scheduler.h)
                ++_idle;
                auto deadline = std::chrono::steady_clock::now() + _idle_time;
                bool credited = false;
                for (;;) {
                    bool timed_out = false;
                    sgcl::detail::parked([&] { timed_out = _cv.wait_until(lock, deadline) == std::cv_status::timeout; });
                    if (_notify > 0) {   // a job came: the submitter counted this thread out of idle
                        --_notify;
                        credited = true;
                        break;
                    }
                    if (_stop || timed_out) {
                        break;
                    }
                }
                if (!credited) {
                    --_idle;
                    if (!_stop) {
                        _leave(it);   // idle for the whole time: gone
                        return;
                    }
                }
            }
        }
    }
}
