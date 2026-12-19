//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async: the families of the module (DESIGN 651, 734, 791; MIXINS.md §9):
// every member lists its family by its line and meets the contract
// (async/family.h), a type outside the family does not, a look-alike of the
// program's with the methods and no line is refused and so is a liar with
// the line and not the contract (membership is nominal: std::mutex, which
// has lockable's three operations, is no member); every operation of every
// family is called through the form a function takes, `req::declares<F>
// auto&` (`const` where it only reads: a pacer), on every member and on a
// minimal class of the test's own with the line and the contract alone —
// the guard that nothing asks more of a member than its contract; the two
// providers in the form of MIXINS §6; the members keep their size and their
// manners; the forms the providers carry (pacer's pending and cancel,
// task_queue's go and spawn of a function); the inputs that take any member:
// spawn(t, q), go(t, q) and their forms of a function over any queue, a
// program's included, on(q) over the library's two queues,
// condition_variable::wait over any lock, select over the cases alone; the
// handles among the members in the atomic protocol.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/async/async.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>

#include <atomic>
#include <chrono>
#include <coroutine>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <type_traits>
#include <utility>

namespace async = sgcl::async;

namespace {
    using namespace std::chrono_literals;

    // ------------------------------------------------------------ the program's classes, one of each kind per family
    // A minimal class per family: the line and the contract, nothing else
    // (a program's member); a look-alike: the contract without the line; a
    // liar: the line without the whole contract

    // A completion done from the start
    struct MinCompletion {
        using families = sgcl::families<async::family::completion>;

        int waits = 0;

        void wait() {
            ++waits;
        }
    };

    struct LookAlikeCompletion {
        void wait();
    };

    struct LiarCompletion {   // no wait
        using families = sgcl::families<async::family::completion>;

        bool done() const noexcept;
    };

    // The case a select takes from a receiver of the program's: a channel
    // of signals of its own, the case its on_receive makes
    struct MinReceiver {
        using families = sgcl::families<async::family::receiver>;

        async::channel<void> ch = async::channel<void>(4);

        auto receive() {
            return ch.receive();
        }

        bool try_receive() {
            return ch.try_receive();
        }

        template<class F>
        auto on_receive(F f) {
            return ch.on_receive(std::move(f));
        }

        bool closed() const noexcept {
            return ch.closed();
        }
    };

    struct LookAlikeReceiver {
        bool receive();
        bool try_receive();
        template<class F>
        int on_receive(F f);
        bool closed() const noexcept;
    };

    struct LiarReceiver {   // no on_receive
        using families = sgcl::families<async::family::receiver>;

        bool receive();
        bool try_receive();
        bool closed() const noexcept;
    };

    // A lock of the program's own: lock, try_lock and unlock, over an async
    // mutex, counting its calls
    struct CountingLock {
        using families = sgcl::families<async::family::lockable>;

        async::mutex& m;
        std::atomic<int> locks = 0;
        std::atomic<int> unlocks = 0;

        void lock() {
            m.lock();
            ++locks;
        }

        bool try_lock() {
            return m.try_lock();
        }

        void unlock() {
            ++unlocks;
            m.unlock();
        }
    };

    struct LookAlikeLock {
        void lock();
        bool try_lock();
        void unlock();
    };

    struct LiarLock {   // no try_lock: BasicLockable alone
        using families = sgcl::families<async::family::lockable>;

        void lock();
        void unlock();
    };

    // The standard's BasicLockable alone, without try_lock: what a
    // condition variable's wait asks, no member of lockable
    struct BasicLockOnly {
        async::mutex* m = nullptr;

        void lock() {
            m->lock();
        }

        void unlock() {
            m->unlock();
        }
    };

    // A lock and a try_lock, no unlock: what no wait takes
    struct LockWithoutUnlock {
        void lock() {}
        bool try_lock() { return true; }
    };

    // A guard of the program's over a std::mutex
    struct MinGuard {
        using families = sgcl::families<async::family::lock_guard>;

        std::mutex* m = nullptr;

        std::mutex* owner() const noexcept {
            return m;
        }

        std::mutex* release() noexcept {
            return std::exchange(m, nullptr);
        }
    };

    struct LookAlikeGuard {
        async::mutex* owner() const noexcept;
        async::mutex* release() noexcept;
    };

    struct LiarGuard {   // no release
        using families = sgcl::families<async::family::lock_guard>;

        async::mutex* owner() const noexcept;
    };

    // A pacer of the program's: a call is pending until it is cancelled
    // (no provider: mixin::pacer reads the library's state)
    struct MinPacer {
        using families = sgcl::families<async::family::pacer>;

        std::atomic<bool>* waiting = nullptr;

        void operator()() const noexcept {
            *waiting = true;
        }

        bool pending() const noexcept {
            return *waiting;
        }

        void cancel() const noexcept {
            *waiting = false;
        }
    };

    struct LookAlikePacer {
        void operator()() const;
        bool pending() const noexcept;
        void cancel() const noexcept;
    };

    struct LiarPacer {   // no cancel
        using families = sgcl::families<async::family::pacer>;

        void operator()() const;
        bool pending() const noexcept;
    };

    // A stoppable source of the program's over a stop_source of its own
    struct MinSource {
        using families = sgcl::families<async::family::stoppable_source>;

        async::stop_source s;

        async::stop_token token() const noexcept {
            return s.token();
        }

        void request_stop() {
            s.request_stop();
        }

        bool stop_requested() const noexcept {
            return s.stop_requested();
        }
    };

    struct LookAlikeSource {
        async::stop_token token() const noexcept;
        void request_stop();
        bool stop_requested() const noexcept;
    };

    struct LiarSource {   // no request_stop
        using families = sgcl::families<async::family::stoppable_source>;

        async::stop_token token() const noexcept;
        bool stop_requested() const noexcept;
    };

    // A queue of tasks of the program's: its own spawn(t) over a strand it
    // holds, go(t), spawn(f) and go(f) the provider's
    struct MinQueue
    : public async::mixin::task_queue<MinQueue> {
        using families = sgcl::families<async::family::task_queue>;

        async::strand s;
        std::atomic<int> spawned = 0;

        template<class T>
        async::task<T> spawn(async::task<T> t) {
            ++spawned;
            return s.spawn(std::move(t));
        }

        using task_queue::spawn;
    };

    // The same with the contract alone, no provider: the free go(t),
    // spawn(f) and go(f) work over its spawn(t)
    struct BareQueue {
        using families = sgcl::families<async::family::task_queue>;

        async::strand s;
        std::atomic<int> spawned = 0;

        template<class T>
        async::task<T> spawn(async::task<T> t) {
            ++spawned;
            return s.spawn(std::move(t));
        }
    };

    struct LookAlikeQueue {
        template<class T>
        async::task<T> spawn(async::task<T> t);
        template<class T>
        void go(async::task<T> t);
    };

    struct LiarQueue {   // spawn gives no task back
        using families = sgcl::families<async::family::task_queue>;

        template<class T>
        void spawn(async::task<T> t);
    };

    // ------------------------------------------------------------ every operation of every family, through the form a function takes
    // completion: waited for until done
    int finished(sgcl::req::declares<async::family::completion> auto& c) {
        c.wait();
        return 1;
    }

    // receiver: a value taken three ways, then whether it is closed
    struct Received {
        bool tried = false;
        bool waited = false;
        size_t picked = 9;
        bool closed = false;
    };

    struct AnyValue {
        template<class... A>
        void operator()(A&&...) const noexcept {}
    };

    Received received(sgcl::req::declares<async::family::receiver> auto& r) {
        Received out;
        out.tried = bool(r.try_receive());
        out.waited = bool(r.receive().wait());
        out.picked = async::select(r.on_receive(AnyValue()), async::otherwise([] {})).wait();
        out.closed = r.closed();
        return out;
    }

    // lockable: taken, given back, tried while free
    bool taken(sgcl::req::declares<async::family::lockable> auto& m) {
        m.lock();
        m.unlock();
        bool free = m.try_lock();
        if (free) {
            m.unlock();
        }
        return free;
    }

    // lock_guard: the lock it holds, given up still locked
    template<class G>
    auto given_up(G& g) requires sgcl::req::declares<G, async::family::lock_guard> {
        auto held = g.owner();
        auto released = g.release();
        return std::pair(std::move(held), std::move(released));
    }

    // pacer: a call pending, dropped
    bool paced(const sgcl::req::declares<async::family::pacer> auto& p) {
        p();
        bool waited = p.pending();
        p.cancel();
        return waited && !p.pending();
    }

    // stoppable_source: a token that sees the stop requested
    bool stopped_by(sgcl::req::declares<async::family::stoppable_source> auto& s) {
        async::stop_token t = s.token();
        bool before = s.stop_requested() || t.stop_requested();
        s.request_stop();
        return !before && s.stop_requested() && t.stop_requested();
    }

    // task_queue: a task started there
    async::task<int> started(sgcl::req::declares<async::family::task_queue> auto& q, async::task<int> t) {
        return q.spawn(std::move(t));
    }

    // What the inputs accept, asked without calling them
    template<class Q>
    concept OnTakes = requires(Q&& q) { async::on(std::forward<Q>(q)); };

    template<class Q>
    concept SpawnTakes = requires(async::task<int> t, Q&& q) { async::spawn(std::move(t), std::forward<Q>(q)); };

    template<class Q>
    concept GoTakes = requires(async::task<> t, Q&& q) { async::go(std::move(t), std::forward<Q>(q)); };

    template<class Q>
    concept SpawnFunctionTakes = requires(Q&& q) { async::spawn([]() -> async::task<int> { co_return 1; }, std::forward<Q>(q)); };

    template<class Q>
    concept GoFunctionTakes = requires(Q&& q) { async::go([]() -> async::task<> { co_return; }, std::forward<Q>(q)); };

    // A type of the program's with the two names a select's case shows,
    // nothing else of one: refused at the call, not inside the select
    struct LookAlikeCase {
        using channel_type = async::channel<int>;
        static constexpr bool is_send = false;
    };

    template<class L>
    concept WaitTakes = requires(async::condition_variable& cv, L&& l) { cv.wait(std::forward<L>(l)); };

    template<class L>
    concept WaitWithPredicateTakes = requires(async::condition_variable& cv, L&& l) { cv.wait(std::forward<L>(l), [] { return true; }); };

    template<class... C>
    concept SelectTakes = requires(C... c) { async::select(std::move(c)...); };

    async::task<int> answer() {
        co_return 42;
    }

    async::task<> touch(std::atomic<int>& n) {
        ++n;
        co_return;
    }

    void settle() {
        std::this_thread::sleep_for(5ms);
    }
}

// ---------------------------------------------------------------- membership, both ways
// completion: waited for by itself
static_assert(sgcl::req::declares<async::task<int>, async::family::completion>);
static_assert(sgcl::req::declares<async::task<>, async::family::completion>);
static_assert(sgcl::req::declares<async::promise<int>, async::family::completion>);
static_assert(sgcl::req::declares<async::promise<>, async::family::completion>);
static_assert(sgcl::req::declares<async::blocking_task<int>, async::family::completion>);
static_assert(sgcl::req::declares<async::blocking_task<void>, async::family::completion>);
static_assert(sgcl::req::declares<async::event, async::family::completion>);
static_assert(sgcl::req::declares<async::wait_group, async::family::completion>);
static_assert(sgcl::req::declares<async::task_group, async::family::completion>);
static_assert(sgcl::req::declares<const async::event&, async::family::completion>);   // what a parameter deduces
static_assert(sgcl::req::declares<MinCompletion, async::family::completion>);
static_assert(!sgcl::req::declares<async::channel<void>, async::family::completion>);   // a receiver: its end is a close, not a completion
static_assert(!sgcl::req::declares<async::semaphore, async::family::completion>);
static_assert(!sgcl::req::declares<async::once, async::family::completion>);
static_assert(!sgcl::req::declares<LookAlikeCompletion, async::family::completion>);   // nominal: the methods are not the family
static_assert(!sgcl::req::declares<LiarCompletion, async::family::completion>);        // the line without the contract
static_assert(!sgcl::req::declares<int, async::family::completion>);

// receiver: a stream of values taken from its receiving end
static_assert(sgcl::req::declares<async::channel<int>, async::family::receiver>);
static_assert(sgcl::req::declares<async::channel<void>, async::family::receiver>);
static_assert(sgcl::req::declares<async::receive_channel<int>, async::family::receiver>);
static_assert(sgcl::req::declares<async::receive_channel<void>, async::family::receiver>);
static_assert(sgcl::req::declares<async::broadcast<int>::subscription, async::family::receiver>);
static_assert(sgcl::req::declares<async::delay_queue<int>, async::family::receiver>);
static_assert(sgcl::req::declares<async::stop_channel, async::family::receiver>);
static_assert(sgcl::req::declares<MinReceiver, async::family::receiver>);
static_assert(!sgcl::req::declares<async::watch<int>::receiver, async::family::receiver>);   // the latest value and its changes, not a stream
static_assert(!sgcl::req::declares<async::stop_token, async::family::receiver>);              // its channel() is the receiver
static_assert(!sgcl::req::declares<async::event, async::family::receiver>);
static_assert(!sgcl::req::declares<LookAlikeReceiver, async::family::receiver>);
static_assert(!sgcl::req::declares<LiarReceiver, async::family::receiver>);
static_assert(!sgcl::req::declares<int, async::family::receiver>);

// lockable: the standard's Lockable, the library's two and the program's
// own that lists it; std's locks list nothing
static_assert(sgcl::req::declares<async::mutex, async::family::lockable>);
static_assert(sgcl::req::declares<async::shared_mutex, async::family::lockable>);
static_assert(sgcl::req::declares<CountingLock, async::family::lockable>);
static_assert(!sgcl::req::declares<std::mutex, async::family::lockable>);                        // the operations, no line (DESIGN 786 Q6)
static_assert(!sgcl::req::declares<std::unique_lock<async::mutex>, async::family::lockable>);
static_assert(!sgcl::req::declares<std::shared_lock<async::shared_mutex>, async::family::lockable>);
static_assert(!sgcl::req::declares<async::mutex::guard, async::family::lockable>);               // a guard holds a lock, it is not one
static_assert(!sgcl::req::declares<async::semaphore, async::family::lockable>);
static_assert(!sgcl::req::declares<LookAlikeLock, async::family::lockable>);
static_assert(!sgcl::req::declares<LiarLock, async::family::lockable>);
static_assert(!sgcl::req::declares<BasicLockOnly, async::family::lockable>);
static_assert(!sgcl::req::declares<int, async::family::lockable>);

// lock_guard: a lock held for a scope
static_assert(sgcl::req::declares<async::mutex::guard, async::family::lock_guard>);
static_assert(sgcl::req::declares<async::shared_mutex::guard, async::family::lock_guard>);
static_assert(sgcl::req::declares<async::shared_mutex::shared_guard, async::family::lock_guard>);
static_assert(sgcl::req::declares<MinGuard, async::family::lock_guard>);
static_assert(!sgcl::req::declares<std::lock_guard<async::mutex>, async::family::lock_guard>);
static_assert(!sgcl::req::declares<std::unique_lock<async::mutex>, async::family::lock_guard>);
static_assert(!sgcl::req::declares<async::mutex, async::family::lock_guard>);
static_assert(!sgcl::req::declares<LookAlikeGuard, async::family::lock_guard>);
static_assert(!sgcl::req::declares<LiarGuard, async::family::lock_guard>);
static_assert(!sgcl::req::declares<int, async::family::lock_guard>);

// pacer: a call paced on the module's clock
static_assert(sgcl::req::declares<async::debounce, async::family::pacer>);
static_assert(sgcl::req::declares<async::throttle, async::family::pacer>);
static_assert(sgcl::req::declares<MinPacer, async::family::pacer>);
static_assert(!sgcl::req::declares<async::rate_limiter, async::family::pacer>);   // callers wait their turn: no call is put off
static_assert(!sgcl::req::declares<LookAlikePacer, async::family::pacer>);
static_assert(!sgcl::req::declares<LiarPacer, async::family::pacer>);
static_assert(!sgcl::req::declares<int, async::family::pacer>);

// stoppable_source: the side that requests the stop
static_assert(sgcl::req::declares<async::stop_source, async::family::stoppable_source>);
static_assert(sgcl::req::declares<async::task_group, async::family::stoppable_source>);
static_assert(sgcl::req::declares<MinSource, async::family::stoppable_source>);
static_assert(!sgcl::req::declares<async::stop_token, async::family::stoppable_source>);   // the side that sees it
static_assert(!sgcl::req::declares<async::supervisor, async::family::stoppable_source>);
static_assert(!sgcl::req::declares<LookAlikeSource, async::family::stoppable_source>);
static_assert(!sgcl::req::declares<LiarSource, async::family::stoppable_source>);
static_assert(!sgcl::req::declares<int, async::family::stoppable_source>);

// task_queue: where spawn puts a task
static_assert(sgcl::req::declares<async::executor, async::family::task_queue>);
static_assert(sgcl::req::declares<async::strand, async::family::task_queue>);
static_assert(sgcl::req::declares<MinQueue, async::family::task_queue>);
static_assert(sgcl::req::declares<BareQueue, async::family::task_queue>);
static_assert(!sgcl::req::declares<async::task_group, async::family::task_queue>);   // its go starts a child of a scope; nothing runs on it
static_assert(!sgcl::req::declares<async::scheduler, async::family::task_queue>);
static_assert(!sgcl::req::declares<LookAlikeQueue, async::family::task_queue>);
static_assert(!sgcl::req::declares<LiarQueue, async::family::task_queue>);
static_assert(!sgcl::req::declares<int, async::family::task_queue>);

// a member of one family is no member of another by its methods
static_assert(!sgcl::req::declares<async::task_group, async::family::receiver>);
static_assert(!sgcl::req::declares<async::stop_source, async::family::completion>);

// ---------------------------------------------------------------- the providers in the form of MIXINS §6
// Empty; a public default constructor, a protected copy: never taken or
// copied from outside
static_assert(std::is_empty_v<async::mixin::pacer<async::debounce>>);
static_assert(std::is_empty_v<async::mixin::task_queue<async::strand>>);
static_assert(std::is_nothrow_default_constructible_v<async::mixin::pacer<async::debounce>>);
static_assert(std::is_nothrow_default_constructible_v<async::mixin::task_queue<async::strand>>);
static_assert(!std::is_copy_constructible_v<async::mixin::pacer<async::debounce>>);
static_assert(!std::is_copy_assignable_v<async::mixin::pacer<async::throttle>>);
static_assert(!std::is_copy_constructible_v<async::mixin::task_queue<async::executor>>);
static_assert(!std::is_copy_assignable_v<async::mixin::task_queue<MinQueue>>);
static_assert(std::derived_from<async::debounce, async::mixin::pacer<async::debounce>>);
static_assert(std::derived_from<async::strand, async::mixin::task_queue<async::strand>>);
// the provider's spawn(f) gives what the class's spawn(t) gives for the
// function's task (the trailing decltype)
static_assert(std::is_same_v<decltype(std::declval<async::strand&>().spawn([]() -> async::task<int> { co_return 1; })), async::task<int>>);
static_assert(std::is_same_v<decltype(std::declval<MinQueue&>().spawn([]() -> async::task<> { co_return; })), async::task<>>);

// ---------------------------------------------------------------- the members as they were
// The members are as large as before: a handle one word, a task two
static_assert(sizeof(async::channel<int>) == sizeof(void*));
static_assert(sizeof(async::channel<void>) == sizeof(void*));
static_assert(sizeof(async::receive_channel<int>) == sizeof(void*));
static_assert(sizeof(async::stop_channel) == sizeof(void*));
static_assert(sizeof(async::delay_queue<int>) == sizeof(void*));
static_assert(sizeof(async::promise<int>) == sizeof(void*));
static_assert(sizeof(async::event) == sizeof(void*));
static_assert(sizeof(async::wait_group) == sizeof(void*));
static_assert(sizeof(async::task_group) == sizeof(void*));
static_assert(sizeof(async::blocking_task<int>) == sizeof(void*));
static_assert(sizeof(async::task<int>) == 2 * sizeof(void*));
static_assert(sizeof(async::mutex) == sizeof(void*));
static_assert(sizeof(async::mutex::guard) == sizeof(void*));
static_assert(sizeof(async::shared_mutex::guard) == sizeof(void*));
static_assert(sizeof(async::shared_mutex::shared_guard) == sizeof(void*));
static_assert(sizeof(async::shared_mutex) == 1480);   // the writers' mutex state and the drained channel, each a channel state 8 B larger with the link of stop_on_close (DESIGN 997)
static_assert(sizeof(async::debounce) == sizeof(void*));
static_assert(sizeof(async::throttle) == sizeof(void*));
static_assert(sizeof(async::stop_source) == sizeof(void*));
static_assert(sizeof(async::strand) == sizeof(void*));
static_assert(sizeof(async::executor) == 4 * sizeof(void*));
static_assert(sizeof(async::broadcast<int>::subscription) == 5 * sizeof(void*));

// The members keep their manners: handles copy, objects do not
static_assert(std::is_nothrow_copy_constructible_v<async::channel<int>>);
static_assert(std::is_nothrow_move_constructible_v<async::promise<int>>);
static_assert(std::is_nothrow_default_constructible_v<async::broadcast<int>::subscription>);
static_assert(!std::is_copy_constructible_v<async::broadcast<int>::subscription>);
static_assert(!std::is_copy_constructible_v<async::executor> && !std::is_move_constructible_v<async::executor>);
static_assert(!std::is_copy_constructible_v<async::strand> && !std::is_move_constructible_v<async::strand>);
static_assert(!std::is_copy_constructible_v<async::task_group> && !std::is_move_constructible_v<async::task_group>);
static_assert(!std::is_copy_constructible_v<async::task<int>> && std::is_nothrow_move_constructible_v<async::task<int>>);
static_assert(!std::is_copy_constructible_v<async::blocking_task<int>> && std::is_nothrow_move_constructible_v<async::blocking_task<int>>);
static_assert(std::is_nothrow_move_constructible_v<async::mutex::guard> && !std::is_copy_constructible_v<async::mutex::guard>);
static_assert(std::is_nothrow_copy_constructible_v<async::debounce> && std::is_nothrow_copy_assignable_v<async::debounce>);
static_assert(std::is_nothrow_move_constructible_v<async::debounce> && std::is_nothrow_move_assignable_v<async::debounce>);
static_assert(std::is_nothrow_copy_constructible_v<async::throttle> && std::is_nothrow_move_assignable_v<async::throttle>);
static_assert(std::is_nothrow_copy_constructible_v<async::stop_source> && std::is_nothrow_copy_constructible_v<async::delay_queue<int>>);
static_assert(std::is_standard_layout_v<async::debounce> && std::is_standard_layout_v<async::strand>);
static_assert(std::is_standard_layout_v<async::task<int>> && std::is_standard_layout_v<async::channel<int>>);
static_assert(std::is_nothrow_default_constructible_v<async::task<int>> && std::is_nothrow_default_constructible_v<async::channel<int>>);
static_assert(std::is_nothrow_default_constructible_v<async::strand> && !std::is_nothrow_default_constructible_v<async::task_group>);
static_assert(!std::is_default_constructible_v<async::debounce> && !std::is_default_constructible_v<async::mutex::guard>);
static_assert(!std::is_copy_constructible_v<async::shared_mutex> && !std::is_move_constructible_v<async::shared_mutex>);
static_assert(noexcept(std::declval<const async::debounce&>().pending()) && noexcept(std::declval<const async::throttle&>().cancel()));

// ---------------------------------------------------------------- the inputs, asked without a call
// on(q): the library's two queues, by reference; a temporary would be a
// queue nobody runs; a queue of the program's is refused at the call (on
// moves the frame onto the library's own queue, which no contract names)
static_assert(OnTakes<async::executor&>);
static_assert(OnTakes<async::strand&>);
static_assert(OnTakes<const async::strand&>);                       // read only: the queue's word is copied
static_assert(OnTakes<const async::executor&>);
static_assert(!OnTakes<async::strand>);
static_assert(!OnTakes<async::executor&&>);
static_assert(!OnTakes<const async::executor>);                     // a const temporary: a queue nobody runs as well
static_assert(!OnTakes<const async::strand>);
static_assert(!OnTakes<const async::executor&&>);
static_assert(!OnTakes<MinQueue&>);
static_assert(!OnTakes<BareQueue&>);
static_assert(!OnTakes<async::task_group&>);
static_assert(!OnTakes<LookAlikeQueue&>);
static_assert(!OnTakes<int&>);

// spawn(t, q), go(t, q) and their forms of a function: any queue of tasks,
// the program's included, by reference and not const
static_assert(SpawnTakes<async::executor&> && SpawnTakes<async::strand&> && SpawnTakes<MinQueue&> && SpawnTakes<BareQueue&>);
static_assert(GoTakes<async::executor&> && GoTakes<async::strand&> && GoTakes<MinQueue&> && GoTakes<BareQueue&>);
static_assert(SpawnFunctionTakes<async::executor&> && SpawnFunctionTakes<async::strand&> && SpawnFunctionTakes<MinQueue&> && SpawnFunctionTakes<BareQueue&>);
static_assert(GoFunctionTakes<async::executor&> && GoFunctionTakes<async::strand&> && GoFunctionTakes<MinQueue&> && GoFunctionTakes<BareQueue&>);
static_assert(!SpawnTakes<async::strand>);
static_assert(!SpawnTakes<LookAlikeQueue&>);
static_assert(!SpawnTakes<LiarQueue&>);
static_assert(!SpawnTakes<int&>);
static_assert(!GoTakes<LookAlikeQueue&>);
static_assert(!GoTakes<async::task_group&>);
// a const queue: refused at the call (the queue's spawn and go are not const), not inside the body
static_assert(!SpawnTakes<const async::strand&> && !SpawnTakes<const async::executor&> && !SpawnTakes<const MinQueue&>);
static_assert(!GoTakes<const async::strand&> && !GoTakes<const async::executor&>);
static_assert(!SpawnFunctionTakes<const async::strand&> && !SpawnFunctionTakes<const async::executor&>);
static_assert(!GoFunctionTakes<const async::strand&> && !GoFunctionTakes<const async::executor&>);

// condition_variable::wait: the mutex's guard, or any lock (BasicLockable,
// the protocol std::condition_variable_any has: no family)
static_assert(WaitTakes<async::mutex::guard&>);
static_assert(WaitTakes<std::unique_lock<async::mutex>&>);
static_assert(WaitTakes<std::unique_lock<async::mutex>>);           // a temporary lock: let go of, taken back, dropped
static_assert(WaitTakes<async::mutex&>);
static_assert(WaitTakes<CountingLock&>);
static_assert(WaitWithPredicateTakes<std::unique_lock<async::mutex>&>);
static_assert(WaitWithPredicateTakes<async::mutex::guard&>);
static_assert(WaitTakes<const async::mutex&>);                     // a handle: its lock and unlock are const
static_assert(WaitTakes<async::shared_mutex&>);
static_assert(WaitTakes<std::unique_lock<async::shared_mutex>&>);
static_assert(WaitTakes<std::shared_lock<async::shared_mutex>&>);
static_assert(!WaitTakes<const async::shared_mutex&>);
static_assert(!WaitTakes<const std::unique_lock<async::mutex>&>);
static_assert(!WaitTakes<async::semaphore&>);
static_assert(WaitTakes<BasicLockOnly&>);                          // lock and unlock: the two calls a wait makes
static_assert(WaitWithPredicateTakes<BasicLockOnly&>);
static_assert(WaitTakes<std::mutex&>);                             // a lock of std's, no member of lockable
static_assert(!WaitTakes<LockWithoutUnlock&>);
static_assert(!WaitWithPredicateTakes<LockWithoutUnlock&>);
static_assert(!WaitTakes<int&>);
static_assert(!WaitWithPredicateTakes<int&>);

// select: the cases alone
static_assert(SelectTakes<decltype(std::declval<async::channel<int>&>().on_receive([](int) {}))>);
static_assert(SelectTakes<decltype(std::declval<async::channel<int>&>().on_send(1)), decltype(async::otherwise([] {}))>);
static_assert(SelectTakes<decltype(std::declval<async::stop_channel&>().on_receive([] {}))>);
static_assert(SelectTakes<decltype(std::declval<async::delay_queue<int>&>().on_receive([](int) {}))>);
static_assert(SelectTakes<decltype(std::declval<MinReceiver&>().on_receive([] {}))>);
static_assert(SelectTakes<decltype(std::declval<async::promise<int>&>().on_done([] {}))>);
static_assert(SelectTakes<decltype(std::declval<async::mutex&>().on_lock([] {}))>);
static_assert(SelectTakes<decltype(std::declval<async::stop_token&>().on_stop([] {}))>);
static_assert(SelectTakes<decltype(async::timeout(1ms, [] {}))>);
static_assert(!SelectTakes<int>);
static_assert(!SelectTakes<LookAlikeCase>);                         // the names of a case without its members
static_assert(!SelectTakes<async::channel<int>>);                   // a receiver is not a case: its on_receive is
static_assert(!SelectTakes<decltype(std::declval<async::channel<int>&>().on_receive([](int) {})), int>);

// ---------------------------------------------------------------- the handles among the members, in the atomic protocol
static_assert(sgcl::req::handle<async::channel<int>> && sgcl::req::handle<async::receive_channel<int>>);
static_assert(sgcl::req::handle<async::stop_channel> && sgcl::req::handle<async::mutex>);
static_assert(sgcl::req::handle<async::event> && sgcl::req::handle<async::wait_group>);
static_assert(sgcl::req::handle<async::promise<int>> && sgcl::req::handle<async::promise<>>);
static_assert(sgcl::req::handle<async::delay_queue<int>>);
static_assert(sgcl::req::handle<async::stop_source>);
static_assert(sgcl::req::handle<async::debounce> && sgcl::req::handle<async::throttle>);
// one word and no copy, outside the protocol: an atomic copies the handle
// (DESIGN 645, 786 Q11); an executor and a blocking job are no handles
static_assert(!sgcl::req::handle<async::strand> && !sgcl::req::handle<async::task_group>);
static_assert(!sgcl::req::handle<async::executor> && !sgcl::req::handle<async::blocking_task<int>>);

// ---------------------------------------------------------------- every form the constraints let through compiles
// Never called: the calls instantiate each form's body with each kind of
// argument the constraint takes, so that what passes the constraint at the
// call also compiles inside
[[maybe_unused]] static void every_form_let_through_compiles() {
    async::executor ex;
    async::strand s;
    MinQueue mq;
    BareQueue bq;
    const async::executor& cex = ex;
    const async::strand& cs = s;
    (void)async::on(ex);
    (void)async::on(s);
    (void)async::on(cex);
    (void)async::on(cs);
    auto factory = []() -> async::task<int> { co_return 1; };
    auto unit = []() -> async::task<> { co_return; };
    (void)async::spawn(answer(), ex);
    (void)async::spawn(answer(), s);
    (void)async::spawn(answer(), mq);
    async::go(answer(), ex);
    async::go(answer(), s);
    async::go(answer(), mq);
    (void)async::spawn(factory, ex);
    (void)async::spawn(factory, s);
    (void)async::spawn(factory, mq);
    async::go(unit, ex);
    async::go(unit, s);
    async::go(unit, mq);
    (void)async::spawn(answer(), bq);
    async::go(answer(), bq);
    (void)async::spawn(factory, bq);
    async::go(unit, bq);

    async::condition_variable cv;
    async::mutex m;
    const async::mutex& cm = m;
    async::shared_mutex sm;
    auto pred = [] { return true; };
    std::unique_lock<async::mutex> ul(m);
    cv.wait(ul);
    cv.wait(ul, pred);
    cv.wait(std::unique_lock<async::mutex>(m));
    cv.wait(std::unique_lock<async::mutex>(m), pred);
    cv.wait(m);
    cv.wait(m, pred);
    cv.wait(cm);
    cv.wait(cm, pred);
    cv.wait(sm);
    cv.wait(sm, pred);
    std::unique_lock<async::shared_mutex> usl(sm);
    cv.wait(usl, pred);
    std::shared_lock<async::shared_mutex> ssl(sm);
    cv.wait(ssl, pred);
    CountingLock own{m};
    cv.wait(own);
    cv.wait(own, pred);
    BasicLockOnly basic{&m};
    cv.wait(basic);
    cv.wait(basic, pred);

    async::channel<int> ch;
    async::channel<void> sig;
    async::receive_channel<int> rch = ch;
    async::receive_channel<void> rsig = sig;
    async::broadcast<int> b(4);
    auto sub = b.subscribe();
    async::delay_queue<int> q;
    async::stop_source stop;
    async::stop_channel sc = stop.token().channel();
    async::promise<int> p;
    async::event e;
    async::wait_group wg;
    async::task_group g;
    async::semaphore sem(1);
    async::watch<int> w;
    auto wr = w.subscribe();
    auto job = async::spawn_blocking([] { return 1; });
    (void)async::select(ch.on_receive([](int) {}), ch.on_send(1), async::otherwise([] {})).wait();
    (void)async::select(sig.on_receive([] {}), sig.on_send(), rch.on_receive([](int) {}), rsig.on_receive([] {})).wait();
    (void)async::select(sub.on_receive([](int) {}), q.on_receive([](int) {}), sc.on_receive([] {})).wait();
    (void)async::select(p.on_done([] {}), e.on_set([] {}), wg.on_done([] {}), g.on_done([] {}), job.on_done([] {})).wait();
    (void)async::select(m.on_lock([] {}), sem.on_acquire([] {}), stop.token().on_stop([] {}), async::timeout(1ms, [] {})).wait();
    (void)async::select(wr.on_changed([] {})).wait();
}

// ---------------------------------------------------------------- every operation, run
TEST(AsyncFamilies_Tests, EveryOperationOnTheMinimalClasses) {
    MinCompletion c;
    EXPECT_EQ(finished(c), 1);
    EXPECT_EQ(c.waits, 1);

    MinReceiver r;
    r.ch.send().wait();
    r.ch.send().wait();
    r.ch.send().wait();
    Received got = received(r);
    EXPECT_TRUE(got.tried && got.waited && !got.closed);
    EXPECT_EQ(got.picked, 0u);

    async::mutex m;
    CountingLock own{m};
    EXPECT_TRUE(taken(own));
    EXPECT_EQ(own.locks.load(), 1);
    EXPECT_EQ(own.unlocks.load(), 2);

    std::mutex sm;
    MinGuard g{&sm};
    auto [held, released] = given_up(g);
    EXPECT_EQ(held, &sm);
    EXPECT_EQ(released, &sm);
    EXPECT_EQ(g.owner(), nullptr);

    std::atomic<bool> waiting = false;
    const MinPacer p{&waiting};
    EXPECT_TRUE(paced(p));

    MinSource s;
    EXPECT_TRUE(stopped_by(s));

    MinQueue q;
    EXPECT_EQ(started(q, answer()).wait(), 42);
    EXPECT_EQ(q.spawned.load(), 1);
    ASSERT_TRUE(test_wait::eventually([&] { return !q.s.busy(); }));
    async::scheduler::stop();
}

TEST(AsyncFamilies_Tests, EveryOperationOnTheMembers) {
    // completion: each done, then waited for
    {
        async::strand st;
        auto t = st.spawn(answer());
        EXPECT_EQ(finished(t), 1);
        EXPECT_EQ(t.result(), 42);
        std::atomic<int> n = 0;
        auto u = st.spawn(touch(n));
        EXPECT_EQ(finished(u), 1);
        EXPECT_EQ(n.load(), 1);
        async::promise<int> p;
        p.set_value(7);
        EXPECT_EQ(finished(p), 1);
        async::promise<> pv;
        pv.set_value();
        EXPECT_EQ(finished(pv), 1);
        auto job = async::spawn_blocking([] { return 5; });
        EXPECT_EQ(finished(job), 1);
        auto none = async::spawn_blocking([] {});
        EXPECT_EQ(finished(none), 1);
        async::event e;
        e.set();
        EXPECT_EQ(finished(e), 1);
        async::wait_group wg;
        EXPECT_EQ(finished(wg), 1);                // nothing counted: done at once
        async::task_group g;
        EXPECT_EQ(finished(g), 1);                 // no child: done at once
        ASSERT_TRUE(test_wait::eventually([&] { return !st.busy(); }));
    }
    // receiver: three values ready, taken three ways; a stop's channel
    // carries none and is closed once the stop came
    {
        async::channel<int> ch(6);                // three values for each of the two ends
        async::receive_channel<int> rch = ch;
        for (int i = 0; i < 6; ++i) {
            ch.send(i).wait();
        }
        Received a = received(ch);
        Received b = received(rch);
        EXPECT_TRUE(a.tried && a.waited && a.picked == 0 && !a.closed);
        EXPECT_TRUE(b.tried && b.waited && b.picked == 0 && !b.closed);

        async::channel<void> sig(6);
        async::receive_channel<void> rsig = sig;
        for (int i = 0; i < 6; ++i) {
            sig.send().wait();
        }
        Received c = received(sig);
        Received d = received(rsig);
        EXPECT_TRUE(c.tried && c.waited && c.picked == 0 && !c.closed);
        EXPECT_TRUE(d.tried && d.waited && d.picked == 0 && !d.closed);

        async::broadcast<int> bc(4);
        auto sub = bc.subscribe();
        for (int i = 0; i < 3; ++i) {
            EXPECT_TRUE(bc.send(i));
        }
        Received e = received(sub);
        EXPECT_TRUE(e.tried && e.waited && e.picked == 0 && !e.closed);

        async::delay_queue<int> q;
        for (int i = 0; i < 3; ++i) {
            (void)q.insert(i, 0ms);
        }
        Received f = received(q);
        EXPECT_TRUE(f.tried && f.waited && f.picked == 0 && !f.closed);

        async::stop_source stop;
        async::stop_channel sc = stop.token().channel();
        stop.request_stop();
        Received s = received(sc);
        EXPECT_TRUE(!s.tried && !s.waited && s.picked == 0 && s.closed);
    }
    // lockable: the two mutexes
    {
        async::mutex m;
        async::shared_mutex sm;
        EXPECT_TRUE(taken(m));
        EXPECT_TRUE(taken(sm));
        const async::mutex& cm = m;               // a handle: its lock is const
        EXPECT_TRUE(taken(cm));
    }
    // lock_guard: the guard gives up its mutex still locked
    {
        async::mutex m;
        m.lock();
        async::mutex::guard g(m);                 // a guard adopts the lock held
        auto [held, released] = given_up(g);
        ASSERT_TRUE(held.has_value());
        ASSERT_TRUE(released.has_value());
        EXPECT_TRUE(*held == m);
        EXPECT_TRUE(*released == m);
        EXPECT_FALSE(m.try_lock());               // still locked: released, not unlocked
        m.unlock();

        async::shared_mutex sm;
        {
            sm.lock();
            async::shared_mutex::guard w(sm);
            auto [wheld, wreleased] = given_up(w);
            EXPECT_EQ(wheld, &sm);
            EXPECT_EQ(wreleased, &sm);
            EXPECT_FALSE(sm.try_lock_shared());
            sm.unlock();
        }
        {
            sm.lock_shared();
            async::shared_mutex::shared_guard r(sm);
            auto [rheld, rreleased] = given_up(r);
            EXPECT_EQ(rheld, &sm);
            EXPECT_EQ(rreleased, &sm);
            EXPECT_FALSE(sm.try_lock());
            sm.unlock_shared();
        }
        EXPECT_TRUE(sm.try_lock());
        sm.unlock();
    }
    // pacer: a debounce's call pending; a throttle's call inside its period
    {
        async::debounce d(1h, [] {});
        EXPECT_TRUE(paced(d));
        std::atomic<int> runs = 0;
        async::throttle t(1h, [&runs] { ++runs; });
        t();                                      // the leading call runs and starts the period
        ASSERT_TRUE(test_wait::eventually([&] { return runs.load() == 1; }));
        EXPECT_TRUE(paced(t));
    }
    // stoppable_source: a source, a group's scope
    {
        async::stop_source s;
        EXPECT_TRUE(stopped_by(s));
        async::task_group g;
        EXPECT_TRUE(stopped_by(g));
        g.wait();
    }
    // task_queue: an executor runs it on this thread, a strand on the workers
    {
        async::executor ex;
        auto t = started(ex, answer());
        EXPECT_EQ(ex.run(std::move(t)), 42);
        async::strand st;
        EXPECT_EQ(started(st, answer()).wait(), 42);
        ASSERT_TRUE(test_wait::eventually([&] { return !st.busy(); }));
    }
    async::scheduler::stop();
}

// ---------------------------------------------------------------- what the providers carry, and the inputs, run
TEST(AsyncFamilies_Tests, APacersPendingAndCancel) {
    // a debounce: nothing pending at first, a call pending until cancelled
    async::debounce d(1h, [] {});
    EXPECT_FALSE(d.pending());
    d.cancel();                                    // nothing to drop: nothing changes
    EXPECT_FALSE(d.pending());
    d();
    EXPECT_TRUE(d.pending());
    const async::debounce& cd = d;                 // a handle: the looks and the drop are const
    cd.cancel();
    EXPECT_FALSE(cd.pending());
    async::debounce copy = d;                      // a copy is the same debounce
    copy();
    EXPECT_TRUE(d.pending());
    d.cancel();
    EXPECT_FALSE(copy.pending());
    async::debounce moved = std::move(copy);       // a move copies the word: the moved-from is the same debounce
    moved();
    EXPECT_TRUE(copy.pending());
    copy.cancel();
    EXPECT_FALSE(moved.pending());

    // a throttle: the leading call runs, the next waits for the period's end
    std::atomic<int> runs = 0;
    async::throttle t(1h, [&runs] { ++runs; });
    EXPECT_FALSE(t.pending());
    t();
    ASSERT_TRUE(test_wait::eventually([&] { return runs.load() == 1; }));
    EXPECT_FALSE(t.pending());
    t();
    EXPECT_TRUE(t.pending());
    t.cancel();
    EXPECT_FALSE(t.pending());

    // a stopped token: nothing pending, whatever was called
    async::stop_source stop;
    async::debounce ds(1h, [] {}, stop.token());
    ds();
    EXPECT_TRUE(ds.pending());
    stop.request_stop();
    EXPECT_FALSE(ds.pending());
    ds.cancel();
    EXPECT_FALSE(ds.pending());
    async::scheduler::stop();
}

TEST(AsyncFamilies_Tests, ATaskQueuesSpawnAndGoOfAFunction) {
    // spawn(f) and go(f) of the provider, over the member's spawn(t)
    async::executor ex;
    std::atomic<int> n = 0;
    int captured = 5;
    auto t = ex.spawn([captured]() -> async::task<int> { co_return captured * 2; });
    ex.go([&n]() -> async::task<> {
        ++n;
        co_return;
    });
    ex.go(touch(n));
    EXPECT_EQ(ex.run(std::move(t)), 10);
    ASSERT_TRUE(test_wait::eventually([&] {
        (void)ex.poll();                           // what run left queued behind the task
        return n.load() == 2;
    }));

    async::strand s;
    std::atomic<int> m = 0;
    auto u = s.spawn([captured]() -> async::task<int> { co_return captured + 1; });
    s.go([&m]() -> async::task<> {
        ++m;
        co_return;
    });
    s.go(touch(m));
    EXPECT_EQ(u.wait(), 6);
    ASSERT_TRUE(test_wait::eventually([&] { return m.load() == 2; }));
    ASSERT_TRUE(test_wait::eventually([&] { return !s.busy(); }));

    // a queue of the program's: the provider's forms over its spawn(t)
    MinQueue q;
    std::atomic<int> k = 0;
    auto v = q.spawn([captured]() -> async::task<int> { co_return captured + 2; });
    q.go([&k]() -> async::task<> {
        ++k;
        co_return;
    });
    q.go(touch(k));
    EXPECT_EQ(v.wait(), 7);
    ASSERT_TRUE(test_wait::eventually([&] { return k.load() == 2; }));
    EXPECT_EQ(q.spawned.load(), 3);
    ASSERT_TRUE(test_wait::eventually([&] { return !q.s.busy(); }));
    async::scheduler::stop();
}

TEST(AsyncFamilies_Tests, TheFreeSpawnAndGoTakeAnyQueue) {
    async::executor ex;
    async::strand s;
    MinQueue mq;
    std::atomic<int> n = 0;
    auto a = async::spawn(answer(), ex);
    auto b = async::spawn(answer(), s);
    auto c = async::spawn([]() -> async::task<int> { co_return 7; }, ex);
    auto d = async::spawn([]() -> async::task<int> { co_return 8; }, s);
    auto e = async::spawn(answer(), mq);
    auto f = async::spawn([]() -> async::task<int> { co_return 9; }, mq);
    async::go(touch(n), ex);
    async::go(touch(n), s);
    async::go(touch(n), mq);
    async::go([&n]() -> async::task<> {
        ++n;
        co_return;
    }, ex);
    async::go([&n]() -> async::task<> {
        ++n;
        co_return;
    }, s);
    async::go([&n]() -> async::task<> {
        ++n;
        co_return;
    }, mq);
    EXPECT_EQ(b.wait(), 42);
    EXPECT_EQ(d.wait(), 8);
    EXPECT_EQ(e.wait(), 42);
    EXPECT_EQ(f.wait(), 9);
    EXPECT_EQ(ex.run(std::move(c)), 7);
    ex.run_until(a);
    EXPECT_EQ(a.wait(), 42);
    ASSERT_TRUE(test_wait::eventually([&] {
        (void)ex.poll();
        return n.load() == 6;
    }));
    EXPECT_EQ(mq.spawned.load(), 4);               // every form went through the queue's own spawn(t)
    ASSERT_TRUE(test_wait::eventually([&] { return !s.busy() && !mq.s.busy(); }));

    // a queue with the contract alone: the four forms over its spawn(t)
    BareQueue bq;
    std::atomic<int> k = 0;
    auto g = async::spawn(answer(), bq);
    auto h = async::spawn([]() -> async::task<int> { co_return 10; }, bq);
    async::go(touch(k), bq);
    async::go([&k]() -> async::task<> {
        ++k;
        co_return;
    }, bq);
    EXPECT_EQ(g.wait(), 42);
    EXPECT_EQ(h.wait(), 10);
    ASSERT_TRUE(test_wait::eventually([&] { return k.load() == 2; }));
    EXPECT_EQ(bq.spawned.load(), 4);
    ASSERT_TRUE(test_wait::eventually([&] { return !bq.s.busy(); }));
    async::scheduler::stop();
}

TEST(AsyncFamilies_Tests, OnTakesAnyQueueAndAConstStrand) {
    async::executor ex;
    async::strand s;
    const async::strand& cs = s;
    auto t = [](async::executor& ex, const async::strand& cs, std::thread::id& on_ex, bool& on_strand) -> async::task<> {
        co_await async::on(cs);                    // a const strand: on reads its queue's word
        on_strand = async::scheduler::on_worker() && cs.busy();
        co_await async::on(ex);
        on_ex = std::this_thread::get_id();
    };
    std::thread::id on_ex;
    bool on_strand = false;
    ex.run(t(ex, cs, on_ex, on_strand));
    EXPECT_TRUE(on_strand);
    EXPECT_EQ(on_ex, std::this_thread::get_id());
    async::scheduler::stop();
}

TEST(AsyncFamilies_Tests, AConditionVariableWaitsOverAnyLock) {
    async::mutex m;
    async::condition_variable cv;
    bool ready = false;                            // guarded by m

    // a lock of the program's own: let go of for the wait, taken back after
    CountingLock own{m};
    std::thread waiter([&] {
        own.lock();
        cv.wait(own, [&] { return ready; });
        own.unlock();
    });
    ASSERT_TRUE(test_wait::eventually([&] { return own.unlocks >= 1; }));   // waiting: the lock let go of once
    {
        std::lock_guard g(m);
        ready = true;
    }
    cv.notify_all();
    waiter.join();
    EXPECT_EQ(own.locks.load(), 2);                // taken, and taken back after the wait
    EXPECT_EQ(own.unlocks.load(), 2);

    // the mutex itself, a lock of the standard's, one of lock and unlock alone, a temporary one
    ready = false;
    std::atomic<int> woken = 0;
    std::thread by_mutex([&] {
        m.lock();
        cv.wait(m, [&] { return ready; });
        m.unlock();
        ++woken;
    });
    std::thread by_unique([&] {
        std::unique_lock lock(m);
        cv.wait(lock, [&] { return ready; });
        ++woken;
    });
    std::thread by_basic([&] {                    // a lock with lock() and unlock() alone
        BasicLockOnly basic{&m};
        basic.lock();
        cv.wait(basic, [&] { return ready; });
        basic.unlock();
        ++woken;
    });
    std::thread by_temporary([&] {
        m.lock();
        cv.wait(std::unique_lock(m, std::adopt_lock));   // one wait, the temporary's unlock at its end gives the mutex back
        ++woken;
    });
    settle();
    {
        std::lock_guard g(m);
        ready = true;
    }
    while (woken.load() < 4) {
        cv.notify_all();
        std::this_thread::sleep_for(1ms);
    }
    by_mutex.join();
    by_unique.join();
    by_basic.join();
    by_temporary.join();
    EXPECT_TRUE(m.try_lock());                     // every wait gave the mutex back
    m.unlock();
    async::scheduler::stop();
}

TEST(AsyncFamilies_Tests, AReceiversCasesInOneSelect) {
    // the cases of every receiver, one select over them: the ready one served
    async::channel<int> ch(1);
    async::delay_queue<int> q;
    async::stop_source stop;
    async::stop_channel sc = stop.token().channel();
    ch.send(3).wait();
    int got = 0;
    size_t i = async::select(q.on_receive([](int) {}), sc.on_receive([] {}), ch.on_receive([&](int v) { got = v; })).wait();
    EXPECT_EQ(i, 2u);
    EXPECT_EQ(got, 3);
    stop.request_stop();
    i = async::select(q.on_receive([](int) {}), sc.on_receive([] {})).wait();
    EXPECT_EQ(i, 1u);
    async::scheduler::stop();
}

// The handles that joined the protocol (DESIGN 791): an atomic of one
// loads, stores and exchanges by identity, the word's own atomics
TEST(AsyncFamilies_Tests, AHandleOfTheAtomicProtocol) {
    async::debounce a(1h, [] {});
    async::debounce b(1h, [] {});
    sgcl::atomic<async::debounce> slot(a);
    EXPECT_TRUE(slot.load() == a);
    slot.store(b);
    EXPECT_TRUE(slot.load() == b);
    async::debounce expected = a;                  // another debounce: no exchange, expected loaded
    EXPECT_FALSE(slot.compare_exchange_strong(expected, a));
    EXPECT_TRUE(expected == b);
    EXPECT_TRUE(slot.compare_exchange_strong(expected, a));
    EXPECT_TRUE(slot.load() == a);
    slot.load()();                                 // the loaded handle is the debounce itself
    EXPECT_TRUE(a.pending());
    a.cancel();

    async::stop_source s;
    sgcl::atomic<async::stop_source> held(s);
    held.load().request_stop();
    EXPECT_TRUE(s.stop_requested());

    async::delay_queue<int> q;
    async::delay_queue<int> other;
    sgcl::atomic<async::delay_queue<int>> qs(q);
    EXPECT_TRUE(qs.exchange(other) == q);
    (void)qs.load().insert(1, 0ms);
    EXPECT_EQ(other.try_receive(), optional<int>(1));
    async::delay_queue<int> spot;
    sgcl::atomic_ref<async::delay_queue<int>> ref(spot);
    ref.store(q);
    EXPECT_TRUE(spot == q);
    async::scheduler::stop();
}
