//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>   // config::cache_line_size
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/family.h>
#include <sgcl/async/operation.h>
#include <sgcl/async/scheduler.h>   // runtime_exiting
#include <sgcl/async/timer.h>

#include <atomic>
#include <bit>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <mutex>
#include <new>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// A delay queue (DESIGN 625): elements that come out at their time.
namespace sgcl::inline v1::async {
    namespace detail {
        // A counter of the tests on a cache line of its own (RULES 6): its
        // writers are any threads (an insert that arms the timer, a table's
        // growth), the counters' lines kept apart from each other and from
        // whatever the linker places next to them
        template<class T>
        struct alignas(config::cache_line_size) DelayCounter : std::atomic<T> {
            using std::atomic<T>::atomic;
        };

        static_assert(sizeof(DelayCounter<uint64_t>) == config::cache_line_size);

        // The test hook of the queue's one timer: every timer a queue arms
        // (delay_queue's tests count them), written at each arm (the first
        // insert into an empty queue, each one earlier than every other)
        SGCL_API extern constinit DelayCounter<uint64_t> delay_timer_arms;

        // A table's block of plain memory moved to a room of `bytes` (the
        // `used` bytes of it kept): from 256 KiB on its own pages (mmap: a
        // page counts once touched, and a block let go of is given back to
        // the system at once), below that the allocator's (realloc). A
        // refusal ends the process as a refused allocation of the library
        // does. `had` the room the block has (0: none); null for 0 bytes
        SGCL_API void* delay_resize(void* p, size_t used, size_t had, size_t bytes) noexcept;

        // The test hook of the tables' memory: the room every delay queue's
        // tables hold now, in bytes (delay_queue's tests count it), written
        // at each growth or shrink of a table
        SGCL_API extern constinit DelayCounter<int64_t> delay_table_bytes;

        // A test's hook, called where a queue makes managed memory with its
        // lock let go: a new block of the values, the room for the elements a
        // close drops, a new timer (tests/async/sweep_locks.cpp: a
        // collection whose sweep runs a destructor that closes the queue,
        // as an allocation at the memory ceiling forces one;
        // tests/async/delay_queue.cpp, OneLargerTableAtATime: one growth at
        // a time). The library's (delay_queue.cpp)
        SGCL_API extern constinit std::atomic<void (*)()> delay_room_test_hook;

        SGCL_INLINE_HOT void delay_room_hook() {
            if (auto hook = delay_room_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
        }

        // A test's hook, called by a new timer's maker between its
        // publication under the lock and its push into the timers' heaps
        // (DelayCore::arm_new): a hold made then meets a timer on its way in
        // (tests/async/delay_queue.cpp). The library's (delay_queue.cpp)
        SGCL_API extern constinit std::atomic<void (*)()> delay_timer_push_test_hook;

        struct DelayAccess;

        // A table of trivially copyable entries in one block of plain
        // memory grown by doubling (delay_resize: a std::vector's growth
        // copies into a new block from the allocator, which keeps the freed
        // large ones for reuse: 1 M elements peaked at 68 MB for 42 MB of
        // tables; on pages of its own a table costs what it holds). Plain
        // memory: no tracked word
        template<class E>
        class PodArray {
            static_assert(std::is_trivially_copyable_v<E>);

        public:
            PodArray() noexcept = default;
            PodArray(const PodArray&) = delete;
            PodArray& operator=(const PodArray&) = delete;

            ~PodArray() {
                delay_resize(_p, 0, _cap * sizeof(E), 0);
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                return _n;
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return _n == 0;
            }

            SGCL_INLINE_HOT size_t capacity() const noexcept {
                return _cap;
            }

            SGCL_INLINE_HOT E& operator[](size_t i) noexcept {
                return _p[i];
            }

            SGCL_INLINE_HOT const E& operator[](size_t i) const noexcept {
                return _p[i];
            }

            SGCL_INLINE_HOT E& front() noexcept {
                return _p[0];
            }

            SGCL_INLINE_HOT const E& front() const noexcept {
                return _p[0];
            }

            SGCL_INLINE_HOT const E* begin() const noexcept {
                return _p;
            }

            SGCL_INLINE_HOT const E* end() const noexcept {
                return _p + _n;
            }

            SGCL_INLINE_HOT void push_back(const E& e) noexcept {
                if (_n == _cap) [[unlikely]] {
                    _resize(_cap ? _cap * 2 : 16);
                }
                _p[_n++] = e;
            }

            SGCL_INLINE_HOT void pop_back() noexcept {
                --_n;
            }

            // The first n entries kept (n <= size()), the room as it was
            void truncate(size_t n) noexcept {
                _n = n;
            }

            // The room cut to `cap` entries (never below the size)
            void shrink_to(size_t cap) noexcept {
                _resize(cap < _n ? _n : cap);
            }

            // Everything let go of
            void release() noexcept {
                _p = static_cast<E*>(delay_resize(_p, 0, _cap * sizeof(E), 0));
                _n = _cap = 0;
            }

        private:
            void _resize(size_t cap) noexcept {
                _p = static_cast<E*>(delay_resize(_p, _n * sizeof(E), _cap * sizeof(E), cap * sizeof(E)));
                _cap = cap;
            }

            E* _p = nullptr;
            size_t _n = 0;
            size_t _cap = 0;
        };

        // What a delay queue does whatever its element: the 4-ary heap of
        // the elements' times (a sequence number breaking ties, so that
        // equal times come out in their order), the slots' generations
        // (a key used after its element left is refused: never another
        // element's), the slots' places in the heap (reset and remove
        // O(log n)), the free slots, the one timer armed for the earliest
        // time. Plain memory under one lock (std containers in a managed
        // object: no tracked word in them); the elements are the
        // template's (DelayState::_values). Bodies in src/async/delay_queue.cpp.
        //
        // The lock is taken by a destructor the collector's sweep runs (an
        // object that closes the queue it holds: http::uploads' state), so
        // no managed memory is made under it (RULES 3.8, DESIGN 684, 1509):
        // a hold that finds a new block of the values, room for the dropped
        // elements or a new timer needed lets go, the memory is made, and the
        // next hold publishes it (or finds it needed no more)
        struct DelayCore {
            DelayCore() noexcept = default;
            DelayCore(const DelayCore&) = delete;
            DelayCore& operator=(const DelayCore&) = delete;

            // Run by the sweep (the queue dropped): the timer armed for it,
            // which holds the queue weakly, cancelled through if_alive, so
            // that the timers' heaps let go of it before its time
            SGCL_API ~DelayCore();

            struct Entry {
                int64_t when;      // the clock's ticks
                uint32_t seq;      // the order of equal times (serial arithmetic: a wrap after 2^31 apart)
                uint32_t slot;
            };

            // A free slot's position: this bit and the next free slot (a
            // list through the table itself: no array of free slots beside
            // it; NoSlot ends it). A queue holds at most 2^31 - 1 elements
            static constexpr uint32_t FreeBit = 0x80000000u;
            static constexpr uint32_t NoSlot = 0x7FFFFFFFu;

            // A slot: its place in the heap (FreeBit | the next free when
            // free) and its generation (raised when its element leaves)
            struct Slot {
                uint32_t position;
                uint32_t generation;
            };

            std::mutex lock;
            PodArray<Entry> heap;
            PodArray<Slot> slots;
            uint32_t first_free = NoSlot;
            uint32_t generation_base = 1;       // the first generation of a slot made after the table was let go (0: no element)
            uint32_t next_seq = 0;
            int64_t armed_at = INT64_MAX;       // the time of the timer armed, INT64_MAX: none
            tracked_ptr<Timer> timer;
            void (*fire)(void*) = nullptr;      // the template's call of the timer
            std::atomic<int64_t> earliest{INT64_MAX};   // the heap's first time, read without the lock
            std::atomic<size_t> count{0};
            std::atomic<bool> closed{false};
            bool timer_in_heap = false;         // `timer` pushed into the timers' heaps: until then no move or count reads its shard or place (arm_new)
            bool growing = false;               // a hold makes a new block of the values with the lock let go: one at a time (insert)
            uint32_t growth_waiters = 0;        // under the lock: the inserts waiting for that growth's end
            std::atomic<uint32_t> grown{0};     // raised under the lock when that growth ends: the inserts that found the table full wait for it

            // A free slot (the tables grown by one when none is), its generation set
            SGCL_API uint32_t take_slot();

            // A slot taken and not used (the element's move threw): free again, its generation as it was
            SGCL_INLINE_HOT void give_back(uint32_t slot) noexcept {
                slots[slot].position = FreeBit | first_free;
                first_free = slot;
            }

            // A slot's element into the heap at `when`
            SGCL_API void push(uint32_t slot, int64_t when);

            // Whether a key names an element held now
            SGCL_INLINE_HOT bool holds(uint32_t slot, uint32_t gen) const noexcept {
                return slot < slots.size() && !(slots[slot].position & FreeBit) && slots[slot].generation == gen;
            }

            // A held element's time moved
            SGCL_API void move(uint32_t slot, int64_t when);

            // A held element out of the heap, its slot freed (its generation raised)
            SGCL_API void erase(uint32_t slot);

            // Every element later than `now` out of the heap, its slot freed
            // (the close: their values moved out before), the due ones kept
            // and the heap made again over them: O(n) for the whole close,
            // where an erase each is O(n log n)
            SGCL_API void erase_later(int64_t now) noexcept;

            // The first element out of the heap: its slot, freed
            SGCL_API uint32_t pop_first();

            // The tables let go of once empty (the generations go on from
            // the highest), the heap's room halved at a quarter used: no
            // permanent peak after a burst. True when the slot table went:
            // the template lets its values go too
            SGCL_API bool shrink();

            // No timer to make (arm, arm_new)
            static constexpr int64_t NoArm = INT64_MAX;

            // The lock held: the timer armed for the heap's first time when
            // it is not due yet and nothing armed is earlier. When the first
            // time moves earlier the armed Timer is moved in place to the new
            // time (no allocation) and NoArm comes back; the time a new
            // managed Timer is needed for when there is none in a heap (the
            // first arm, after the last one fired, a move refused), which
            // the caller makes after the lock (arm_new). A first time already
            // due arms nothing: the receivers take it themselves
            // (_something_to_receive), and the take of the last due one arms
            // the next
            SGCL_API int64_t arm(int64_t now);

            // The lock NOT held: a new Timer for `when` made (managed memory:
            // never under the lock, RULES 3.8), published under the lock in
            // place of the armed one, and put into the timers' heaps after
            // it. It holds the state by `target`, weakly (RULES 3.4: a
            // dropped queue is collected with its elements, its timer firing
            // into nothing). Not published, and never in a heap, when the
            // queue closed meanwhile or a timer no later was armed meanwhile
            // (another hold's); one published while its time passes fires at
            // once and serves what is due. Throws nothing for a refused start
            // of the timers' thread: the timer waits in its heap for the next
            // start (DESIGN 1090)
            SGCL_API void arm_new(int64_t when, const weak_ptr<void>& target) noexcept;

            // The armed timer cancelled (close)
            SGCL_API void disarm() noexcept;

            // The lock held: the armed timer, if any, cancelled and let go of
            SGCL_API void cancel_timer() noexcept;

            // The lock held by `g`, another hold making a block of the values:
            // the lock let go of, the thread parked until that growth ends
            // (`grown` raised), the lock taken again. As the old growth
            // under the lock kept the others waiting for the lock, so that
            // one block is made at a time, not one a thread
            SGCL_API void wait_growth(std::unique_lock<std::mutex>& g) noexcept;

            // The lock held: the growth ended (made and taken, or not needed
            // any more, or the queue closed), its waiters woken
            SGCL_API void end_growth() noexcept;

            SGCL_INLINE_HOT int64_t first() const noexcept {
                return heap.empty() ? INT64_MAX : heap.front().when;
            }

            SGCL_INLINE_HOT void published() noexcept {
                earliest.store(first(), std::memory_order_seq_cst);
                count.store(heap.size(), std::memory_order_release);
            }
        };

        SGCL_INLINE_HOT int64_t delay_now() noexcept {
            return clock::now().time_since_epoch().count();
        }

        // A delay queue's state: the core and the elements, and the
        // receivers waiting, as a channel's waiters (channel.h: a receive
        // that finds nothing due pushes a waiter, looks again, parks; the
        // side that makes an element due claims a waiter and hands it the
        // element). The members a select reads are a channel's
        // (_try_receive, _is_closed, _receive_closed, _something_to_receive,
        // _receivers): a delay queue is a case of select as a channel is
        template<class T>
        class DelayState {
            using ChannelT = ChannelState<T>;

        public:
            using value_type = T;
            using Waiter = typename ChannelT::Waiter;
            using WaiterPtr = typename ChannelT::WaiterPtr;

            static constexpr bool NothrowMove = std::is_nothrow_move_constructible_v<T>;

            // At the end of the program no timer fires: a thread's wait on
            // the queue (receive_blocking, a select's case: select.h) answers
            // as a closed queue's once nothing is due (DESIGN 1092)
            static constexpr bool closed_at_exit = true;

            DelayState() noexcept
            : _receivers(false) {
                _core.fire = &DelayState::_fire;
            }

            // The state's own word, for the timer it arms (set by the
            // handle's constructor: weak, so that neither the state nor its
            // timer keeps the state alive)
            weak_ptr<void> self;

            DelayState(const DelayState&) = delete;
            DelayState& operator=(const DelayState&) = delete;

            // A key: a slot and its generation
            struct Key {
                uint32_t slot = UINT32_MAX;
                uint32_t generation = 0;
            };

            Key insert(T&& value, int64_t when) {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return Key{};   // a queue the sweep destroys behaves as closed (README of core, rule 5)
                }
                Key k;
                bool due = false;
                int64_t arm = DelayCore::NoArm;
                typename Values::Spare room;   // a new block of the values made with the lock let go (ChunkedValues)
                {
                    std::unique_lock g(_core.lock);
                    if (_core.closed.load(std::memory_order_relaxed)) {
                        return Key{};   // the value dropped (its destructor on this thread, as the parameter's)
                    }
                    // rules-lint: ok W8 reads _grow whole: its make_room (ChunkedValues' block, the only managed room; room_needed is 0 for the plain tables) runs with the lock let go of (g.unlock() before it, g.lock() after), and under the lock take_room and keep_room swap words and emplace empty tables into `more`'s room made with the second block; a thread that sweeps never waits for another hold's growth (wait_growth) and makes its own block the same way
                    if (_values.room_needed(_core) != 0 && !_grow(g, room)) {
                        return Key{};   // closed while the room was made
                    }
                    const uint32_t slot = _core.take_slot();
                    try {
                        // rules-lint: ok ChunkedValues' put stays inside the block's room, which room_needed checked and _grow made before this hold; OptionalValues' std::vector and RawValues' PodArray are plain memory, outside RULES 3.8
                        _values.put(slot, std::move(value));   // the element's move: the only throw (the queue as it was)
                    } catch (...) {
                        _core.give_back(slot);
                        throw;
                    }
                    _core.push(slot, when);
                    _core.published();
                    k = Key{slot, _core.slots[slot].generation};
                    const int64_t now = delay_now();
                    due = when <= now;
                    arm = _arm(now);
                }
                _arm_new(arm);
                if (due) {
                    _serve();
                }
                return k;
            }

            // Inlined into the handle's call, as the compiler chose before
            // the arm's split into arm and arm_new grew it past its limit (a
            // call more per reset: 3 to 6 % on delay_reset_heavy, DESIGN 1509)
            SGCL_INLINE_HOT bool reset(const Key& k, int64_t when) {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return false;
                }
                bool due = false;
                int64_t arm = DelayCore::NoArm;
                {
                    std::lock_guard g(_core.lock);
                    if (!_core.holds(k.slot, k.generation)) {
                        return false;
                    }
                    _core.move(k.slot, when);
                    _core.published();
                    const int64_t now = delay_now();
                    due = when <= now;
                    arm = _arm(now);   // armed again only for an earlier time
                }
                _arm_new(arm);
                if (due) {
                    _serve();
                }
                return true;
            }

            optional<T> remove(const Key& k) {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return nullopt;
                }
                optional<T> out;
                typename Values::Spare gone;   // the table let go of when the queue empties: dropped after the lock
                std::lock_guard g(_core.lock);
                if (!_core.holds(k.slot, k.generation)) {
                    return nullopt;
                }
                out.emplace(std::move(_values.at(k.slot)));
                _values.drop(k.slot);
                _core.erase(k.slot);
                _after_take(gone);
                return out;
            }

            optional<int64_t> deadline(const Key& k) noexcept {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return nullopt;
                }
                std::lock_guard g(_core.lock);
                if (!_core.holds(k.slot, k.generation)) {
                    return nullopt;
                }
                return _core.heap[_core.slots[k.slot].position].when;
            }

            // A due element now, or nothing
            optional<T> try_receive() noexcept(NothrowMove) {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return nullopt;
                }
                return _take_due();
            }

            // The close finishes whatever the elements' moves do: an element
            // whose move throws is destroyed in its slot (under the lock),
            // the first such exception kept; the timer disarmed, the state
            // published and every receiver woken all the same, then that
            // exception rethrown
            void close() {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return;
                }
                typename Values::Dropped dropped{};   // the elements not due, destroyed on this thread after the lock (value-initialized: a plain T's is a bool the room's test reads)
                typename Values::Spare gone;        // the table let go of: dropped after the lock
                std::exception_ptr failed;          // the first move that threw
                if (const size_t held = _core.count.load(std::memory_order_acquire); _values.needs_dropped_room(dropped, held)) {
                    // the room before the lock, for every element held (those
                    // not due are at most that many): one pass under the lock
                    // finds them, unless more came meanwhile
                    delay_room_hook();
                    _values.make_dropped_room(dropped, held);
                }
                {
                    std::unique_lock g(_core.lock);
                    // the not-due ones out: their slots found in one pass,
                    // their values moved out, then the heap cut to the due
                    // ones in one more (erase_later): O(n) for the close.
                    // What may fail for want of memory comes before the
                    // close is published: after it, only an element's move
                    // throws. The room for them is managed memory for a T
                    // that may hold a tracked word: made with the lock let
                    // go, the slots found again under the next hold
                    int64_t now;
                    std::vector<uint32_t> later;   // plain: the slots of the elements not due, at most the queue's size
                    for (;;) {
                        if (_core.closed.load(std::memory_order_relaxed)) {
                            return;   // closed before (set under this lock alone)
                        }
                        now = delay_now();
                        later.clear();
                        for (const auto& e : _core.heap) {
                            if (e.when > now) {
                                later.push_back(e.slot);
                            }
                        }
                        if (!_values.needs_dropped_room(dropped, later.size())) {
                            break;
                        }
                        g.unlock();
                        delay_room_hook();
                        _values.make_dropped_room(dropped, later.size());
                        g.lock();
                    }
                    // rules-lint: ok ChunkedValues' room for later.size() was made before this hold (the loop above ends only when needs_dropped_room is false): the reserve finds it and allocates nothing; the plain tables' reserve is plain memory, outside RULES 3.8
                    _values.reserve_dropped(dropped, later.size());   // plain memory, or the room made: no growth in the moves below, a throw is the element's alone
                    (void)_core.closed.exchange(true, std::memory_order_seq_cst);   // the same read-modify-write as before: the receivers' protocol (channel.h) orders on it
                    for (uint32_t slot : later) {
                        if constexpr (NothrowMove) {
                            // rules-lint: ok ChunkedValues' drop_into pushes inside the room reserve_dropped found; the plain tables' is plain memory, outside RULES 3.8
                            _values.drop_into(dropped, slot);
                        } else {
                            try {
                                // rules-lint: ok ChunkedValues' drop_into pushes inside the room reserve_dropped found; the plain tables' is plain memory, outside RULES 3.8
                                _values.drop_into(dropped, slot);
                            } catch (...) {
                                if (!failed) {
                                    failed = std::current_exception();
                                }
                                _values.drop(slot);   // destroyed in place: the element lost, never moved twice
                            }
                        }
                    }
                    _core.erase_later(now);
                    _core.disarm();
                    _core.published();
                    if (_core.shrink()) {
                        _values.release(gone);
                    }
                }
                if (failed) [[unlikely]] {
                    try {
                        _close_receivers();
                    } catch (...) {
                        // every receiver woken (its own failures kept to the end): the move's exception goes out
                    }
                    std::rethrow_exception(failed);
                }
                _close_receivers();
            }

            bool closed() const noexcept {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return true;
                }
                return _core.closed.load(std::memory_order_acquire);
            }

            // The entries on the receivers' list, live and dead (a receive's
            // or a select's waiter pushed and not yet taken; channel.h's
            // waiter_entries): the tests wait on it for a receiver that
            // waits. Read from any thread: the list is a concurrent::queue,
            // whose size() walks its nodes by tracked_ptr, each one's
            // `taken` read with acquire
            size_t receiver_entries() const noexcept {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return 0;
                }
                return _receivers.list.size();
            }

            // The capacity of the values' first block, the one an emptied
            // queue keeps (ChunkedValues; 0 for the plain tables): the tests
            // read the queue's own block (DelayAccess)
            size_t kept_block_capacity() noexcept {
                std::lock_guard g(_core.lock);
                if constexpr (requires { _values.first; }) {
                    return _values.first.capacity();
                } else {
                    return 0;
                }
            }

            size_t size() const noexcept {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return 0;
                }
                return _core.count.load(std::memory_order_acquire);
            }

            // The earliest time held, nothing for an empty queue (an
            // element at the end of time is held too)
            optional<int64_t> next() noexcept {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return nullopt;
                }
                std::lock_guard g(_core.lock);
                if (_core.heap.empty()) {
                    return nullopt;
                }
                return _core.heap.front().when;
            }

            // The blocking receive: a due element, or nothing once closed and
            // drained. At the end of the program (scheduler.h: runtime_exit)
            // no timer fires any more and nothing closes the queue: a receive
            // that would park then answers as a closed queue's, the queue left
            // open (DESIGN 1092), as a thread's timer wait ends at once
            optional<T> receive_blocking() noexcept(NothrowMove) {
                if (detail::dies_in_sweep(this)) [[unlikely]] {
                    return nullopt;
                }
                for (;;) {
                    if (auto v = _take_due()) {
                        return v;
                    }
                    if (_is_closed()) {
                        return _receive_closed();
                    }
                    WaiterPtr me = make_tracked<Waiter>();
                    _receivers.push(me);
                    std::atomic_thread_fence(std::memory_order_seq_cst);   // the push before the look (channel.h: _fence)
                    const bool ending = detail::runtime_exiting();         // in the look: a receiver that pushed before the end and looks after it parks not
                    if ((ending || _something_to_receive()) && me->cancel()) {
                        _receivers.died();
                        if (ending) [[unlikely]] {
                            return _receive_closed();   // the elements due now, then nullopt
                        }
                        continue;
                    }
                    me->park();
                    if constexpr (!NothrowMove) {
                        if (me->error) {
                            me->take_error();   // the move of its element into this waiter threw (_serve)
                        }
                    }
                    if (me->value) {
                        return optional<T>(std::in_place, std::move(*me->value));
                    }
                }
            }

            // The awaiter of receive(), as a channel's receive_op
            class receive_op {
            public:
                receive_op(DelayState& s, tracked_ptr<DelayState> self) noexcept
                : _s(s)
                , _self(std::move(self)) {
                }

                bool await_ready() {
                    if (detail::dies_in_sweep(&_s)) [[unlikely]] {
                        return true;
                    }
                    _value = _s._take_due();
                    if (!_value && _s._is_closed()) {
                        _value = _s._receive_closed();
                        return true;
                    }
                    return bool(_value);
                }

                // Registering until the look that follows the push (channel.h: Waiter)
                template<class P>
                bool await_suspend(std::coroutine_handle<P> h) {
                    for (;;) {
                        WaiterPtr me = make_tracked<Waiter>();
                        me->state.store(Waiter::Registering, std::memory_order_relaxed);
                        me->frame = detail::frame_of(h);
                        _me = me;
                        _s._receivers.push(me);
                        std::atomic_thread_fence(std::memory_order_seq_cst);
                        if (!_s._something_to_receive()) {
                            me->publish();
                            return true;
                        }
                        me->abandon();
                        me->frame = nullptr;
                        _s._receivers.died();
                        _value = _s._take_due();
                        if (!_value && _s._is_closed()) {
                            _value = _s._receive_closed();
                            _me.reset();
                            return false;
                        }
                        if (_value) {
                            _me.reset();
                            return false;
                        }
                    }
                }

                optional<T> await_resume() {
                    if (_value) {
                        return optional<T>(std::in_place, std::move(*_value));
                    }
                    if constexpr (!NothrowMove) {
                        if (_me && (*_me)->error) {
                            (*_me)->take_error();
                        }
                    }
                    if (_me && (*_me)->value) {
                        return optional<T>(std::in_place, std::move(*(*_me)->value));
                    }
                    if (detail::dies_in_sweep(&_s)) [[unlikely]] {
                        return nullopt;
                    }
                    return _s._receive_closed();   // woken by the close: a due element left, if any
                }

            private:
                // rules-lint: ok P1: _s is *_self (receive() makes the awaiter as receive_op(*s, s)), held by the tracked_ptr beside it for the awaiter's whole life in the task's frame
                DelayState& _s;
                tracked_ptr<DelayState> _self;   // the frame keeps the queue while it waits
                optional<T> _value;
                optional<WaiterPtr> _me;
            };

            // A case of select (select.h), as a channel's receive_case
            template<class F>
            class receive_case {
            public:
                using channel_type = DelayState;
                static constexpr bool is_send = false;

                // `s` kept by a copy: a tracked_ptr's move is a copy, so const&
                // and the copy into _s are one construction where by value and
                // a move are two (RULES §4 "Parameters", DESIGN 219)
                receive_case(const tracked_ptr<DelayState>& s, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
                : _s(s)
                , _f(std::move(f)) {
                }

                DelayState& ch() const noexcept {
                    return *::sgcl::detail::nonnull(_s);
                }

                void run(optional<T>&& v) {
                    if constexpr (std::is_invocable_v<F&, optional<T>>) {
                        _f(std::move(v));
                    } else if (v) {
                        _f(std::move(*v));
                    }
                }

                WaiterPtr waiter;

            private:
                tracked_ptr<DelayState> _s;
                F _f;
            };

        private:
            template<class...> friend class Select;

            // What the select and the receives read: a channel's names
            SGCL_INLINE_HOT bool _is_closed() const noexcept {
                return _core.closed.load(std::memory_order_seq_cst);
            }

            // Something to take now: an element due, or the close (no lock:
            // the look after a push, channel.h's protocol; a time passed
            // is due whichever thread looks)
            SGCL_INLINE_HOT bool _something_to_receive() const noexcept {
                return _core.closed.load(std::memory_order_seq_cst) || _core.earliest.load(std::memory_order_seq_cst) <= delay_now();
            }

            optional<T> _try_receive() noexcept(NothrowMove) {
                return _take_due();
            }

            // After the close: the elements that were due when it came
            optional<T> _receive_closed() noexcept(NothrowMove) {
                return _take_due();
            }

            // The lock held: the timer armed for the first time, unless
            // closed or already armed no later: the armed one moved earlier
            // (DelayCore::arm), or the time a new one is needed for, made
            // after the lock (_arm_new); NoArm when nothing is to be made
            SGCL_INLINE_HOT int64_t _arm(int64_t now) {
                if (!_core.closed.load(std::memory_order_relaxed) && !_core.heap.empty() && _core.heap.front().when > now &&
                    _core.heap.front().when < _core.armed_at) {
                    return _core.arm(now);
                }
                return DelayCore::NoArm;
            }

            // The lock held by `g`, the slot an insert takes without its
            // block of the managed values: the block made with the lock let
            // go of and its word swapped in under the next hold
            // (ChunkedValues::take_room; nothing moves). One hold grows at
            // a time (DelayCore::growing); another that finds the block
            // missing waits for its end (wait_growth) and looks again, as it
            // waited for the lock when the growth was made under it: a
            // block made by every thread that found it missing would put as
            // many as threads into the peak (DESIGN 1509: 209 MB against
            // 40 MB on delay_threads, 24 senders, when each made a table).
            // A thread that is sweeping never waits (a destructor's insert:
            // the hold growing may wait for that very collection) and makes
            // its own. False: the queue closed meanwhile. Out of line: a
            // growth's path
            template<class Room>
            SGCL_NOINLINE bool _grow(std::unique_lock<std::mutex>& g, Room& room) {
                struct Turn {
                    DelayCore& core;
                    std::unique_lock<std::mutex>& g;
                    bool mine = false;

                    ~Turn() {
                        if (mine) {
                            if (!g.owns_lock()) {
                                g.lock();   // the room's making threw (no lock held then)
                            }
                            core.end_growth();
                        }
                    }
                } turn{_core, g};
                for (;;) {
                    if (_core.closed.load(std::memory_order_relaxed)) {
                        return false;
                    }
                    const size_t need = _values.room_needed(_core);
                    if (need == 0) {
                        _values.keep_room(room, _core);   // a slot freed meanwhile: the block made published for the next new slot all the same, never dropped
                        return true;
                    }
                    if (_values.take_room(room, need)) {   // the block's word swapped in: nothing moves
                        return true;
                    }
                    if (!_core.growing) {
                        turn.mine = true;
                        _core.growing = true;
                    } else if (!turn.mine && !sgcl::detail::sweeping) {
                        _core.wait_growth(g);
                        continue;
                    }
                    g.unlock();
                    delay_room_hook();
                    _values.make_room(room, need);
                    g.lock();   // looked at again: closed, or slots freed meanwhile
                }
            }

            // The lock let go of: the new timer a hold found needed (on the
            // state's weak word: the timer keeps nothing alive)
            SGCL_INLINE_HOT void _arm_new(int64_t when) noexcept {
                if (when != DelayCore::NoArm) [[unlikely]] {
                    _core.arm_new(when, self);
                }
            }

            // The first element if it is due, its slot freed; the timer
            // armed for the next one when nothing earlier is
            struct NoFailure {};

            optional<T> _take_due() noexcept(NothrowMove) {
                typename Values::Spare gone;   // the table let go of when the queue empties: dropped after the lock
                int64_t arm = DelayCore::NoArm;
                optional<T> out;
                // the element's move threw: the element lost, never given
                // twice (basic guarantee); a T whose move cannot throw keeps
                // no exception_ptr, whose destructor is a call
                std::conditional_t<NothrowMove, NoFailure, std::exception_ptr> failed;
                {
                    std::lock_guard g(_core.lock);
                    const int64_t now = delay_now();
                    if (_core.heap.empty() || _core.heap.front().when > now) {
                        return nullopt;
                    }
                    const uint32_t slot = _core.pop_first();
                    if constexpr (NothrowMove) {
                        out.emplace(std::move(_values.at(slot)));
                    } else {
                        try {
                            out.emplace(std::move(_values.at(slot)));
                        } catch (...) {
                            failed = std::current_exception();
                        }
                    }
                    _values.drop(slot);
                    arm = _arm(now);
                    _after_take(gone);
                }
                _arm_new(arm);
                if constexpr (!NothrowMove) {
                    if (failed) [[unlikely]] {
                        std::rethrow_exception(failed);   // after the lock, the timer armed for the next one
                    }
                }
                return out;
            }

            // The lock held: what a take changes published, the tables
            // shrunk; a table let go of goes into `gone`, which the caller
            // drops after the lock (the destruction of its buffer allocates
            // past the depth of nested destructions: destroy_nested); a
            // template, since Values is declared below
            template<class Gone>
            SGCL_INLINE_HOT void _after_take(Gone& gone) {
                _core.published();
                if (_core.shrink()) {
                    _values.release(gone);
                }
            }

            // A waiter claimed with the lock let go of: a case of a select
            // still registering, or one that another channel's taker holds,
            // is waited out (a few of its steps: served, or put back), as a
            // channel's close waits one out (channel.h: _close_claimed_case);
            // false for a waiter dead. Never under the queue's lock: the
            // select's registration makes managed memory (a node of each
            // next case's list), which at the memory ceiling waits for a
            // collection whose sweep may close this queue (RULES 3.8,
            // DESIGN 1509). On a thread that sweeps a select registering is
            // never waited for (claim() marks it Missed: dead, the select
            // looks again; package 1518); a case in another taker's hand is,
            // for the move of its element alone (channel.h: Waiter)
            static bool _claim(const WaiterPtr& w) noexcept {
                for (unsigned round = 0;; ++round) {
                    if (w->claim()) {
                        return true;
                    }
                    if (w->dead() || !w->select) {
                        return false;
                    }
                    if (round < 16) {
                        sgcl::detail::os::spin_pause();
                    } else {
                        std::this_thread::yield();
                    }
                }
            }

            // A claim under the lock: one compare-exchange, no wait
            // (channel.h: Waiter::claim's, without its wait for a select
            // registering). Took; Dead (cancelled, served or missed:
            // dropped, as a take drops it); or Wait: a select registering,
            // or a case in another taker's hand, which the hold leaves to its
            // end and waits for with the lock let go of (_claim). On a thread
            // that sweeps (a destructor's insert or reset) a select
            // registering is marked Missed and dropped: its publication
            // fails on the mark and its look finds the element due, which
            // stays in the heap (channel.h: Waiter; package 1518)
            enum class Claim { Took, Dead, Wait };

            static Claim _claim_now(const WaiterPtr& w) noexcept {
                if (w->select) {
                    int e = SelectState::Pending;
                    if (w->select->state.compare_exchange_strong(e, SelectState::Claimed, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        w->select->winner = w->index;
                        return Claim::Took;
                    }
                    if (e == SelectState::Registering) [[unlikely]] {
                        return _claim_registering_now(w);
                    }
                    return e == SelectState::Cancelled || e == SelectState::Served || e == SelectState::Missed ? Claim::Dead : Claim::Wait;
                }
                int e = Waiter::Pending;
                if (w->state.compare_exchange_strong(e, Waiter::Claimed, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return Claim::Took;
                }
                return e == Waiter::Cancelled || e == Waiter::Served ? Claim::Dead : Claim::Wait;
            }

            // A select met registering under the lock: on a thread that
            // sweeps marked Missed and dropped (or, published meanwhile,
            // claimed), else left to the wait. Out of line for the read of
            // the thread-local sweeping flag, which _serve would otherwise
            // hoist to its entry (package 1518, its review's D1)
            SGCL_NOINLINE static Claim _claim_registering_now(const WaiterPtr& w) noexcept {
                if (!sgcl::detail::sweeping) {
                    return Claim::Wait;
                }
                int e = SelectState::Registering;
                if (w->select->state.compare_exchange_strong(e, SelectState::Missed, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return Claim::Dead;
                }
                if (e == SelectState::Pending && w->select->state.compare_exchange_strong(e, SelectState::Claimed, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    w->select->winner = w->index;   // published meanwhile
                    return Claim::Took;
                }
                return e == SelectState::Cancelled || e == SelectState::Served || e == SelectState::Missed ? Claim::Dead : Claim::Wait;
            }

            // The receivers one hold of _serve hands elements to: on the
            // stack, so that the hold makes no managed memory (RULES 3.8);
            // more due elements and receivers than this, another hold
            static constexpr size_t ServeBatch = 16;

            // The due elements handed to the waiting receivers, in their
            // order, the lock held for the claims and the moves, at most
            // ServeBatch a hold, each receiver given its element, or what
            // its element's move threw (the caught exception's own pointer,
            // no managed memory: channel.h, Waiter::error), and then marked
            // served (Waiter::served), so that nothing that waits for a
            // case in this hold's hand waits for what follows (the put
            // back's node, a wake's push, the timer) and the receiver finds
            // all it reads in place; after the lock, each receiver woken,
            // then the timer armed for the next one. A waiter the hold cannot
            // claim at once (_claim_now: Wait) ends the batch; it is waited
            // for with the lock let go of and served first at the next hold,
            // or put back when nothing due is left for it (_put_back). Every
            // served receiver is woken whatever a wake throws (a start of
            // the workers that failed, its task queued), the first error the
            // caller's (DESIGN 1119)
            void _serve() {
                std::exception_ptr failed;
                optional<WaiterPtr> held;   // popped, its claim to wait for with the lock let go of
                for (bool more = true; more;) {
                    more = false;
                    bool held_claimed = false;
                    if (held) {
                        if (_claim(*held)) {
                            held_claimed = true;
                        } else {
                            held.reset();   // cancelled or served meanwhile: dropped
                        }
                    }
                    optional<WaiterPtr> served[ServeBatch];   // constructed as they are served: an empty word made on a stack costs a look at the thread's state
                    size_t n = 0;
                    int64_t arm = DelayCore::NoArm;
                    typename Values::Spare gone;   // the table let go of when the queue empties: dropped after the lock
                    {
                        std::lock_guard g(_core.lock);
                        const int64_t now = delay_now();
                        while (!_core.heap.empty() && _core.heap.front().when <= now) {
                            if (n == ServeBatch) {
                                more = true;   // the rest at the next hold, after these are woken
                                break;
                            }
                            if (held_claimed) {
                                served[n].emplace(*held);   // first in line before it was waited for
                                held.reset();
                                held_claimed = false;
                            } else {
                                auto w = _receivers.try_pop();
                                if (!w) {
                                    break;
                                }
                                const Claim c = _claim_now(*w);
                                if (c == Claim::Dead) {
                                    continue;
                                }
                                if (c == Claim::Wait) {
                                    held = std::move(w);
                                    more = true;   // waited for after the lock, then the next hold
                                    break;
                                }
                                served[n].emplace(*w);
                            }
                            const uint32_t slot = _core.pop_first();
                            try {
                                (*served[n])->value.emplace(std::move(_values.at(slot)));
                            } catch (...) {
                                if constexpr (!NothrowMove) {
                                    (*served[n])->error = std::current_exception();   // a count on the exception object: nothing managed; the element lost, never given twice (basic guarantee); read by the receiver after its wake
                                }
                            }
                            (*served[n])->served();   // out of this hold's hand: what waits for the case waits for nothing below (Waiter)
                            _values.drop(slot);
                            ++n;
                        }
                        arm = _arm(now);
                        _after_take(gone);
                    }
                    if (held_claimed) {
                        // claimed, and no element due left for it (another
                        // take got it meanwhile): back on the list
                        more = _put_back(*held, failed) || more;
                        held.reset();
                    }
                    for (size_t i = 0; i < n; ++i) {
                        try {
                            (*served[i])->notify();   // marked served under the lock
                        } catch (...) {
                            if (!failed) {
                                failed = std::current_exception();
                            }
                        }
                    }
                    _arm_new(arm);
                }
                if (failed) [[unlikely]] {
                    std::rethrow_exception(failed);
                }
            }

            // A waiter claimed for an element that another take got first,
            // the lock let go of: put back at the end of the list, pending
            // again (channel.h: _requeue; the push makes a node), then the
            // looks of a receiver's push (the fence protocol, channel.h:
            // _fence): a close that walked the list before the push is seen
            // here and the waiter woken as closed; an element due meanwhile
            // whose serve found the list without it asks for another round
            // (true)
            bool _put_back(const WaiterPtr& w, std::exception_ptr& failed) {
                w->unclaim();
                _receivers.push(w);
                std::atomic_thread_fence(std::memory_order_seq_cst);   // the push before the looks (close: its exchange before its walk; an insert: its publication before its serve's pop)
                if (_is_closed() && w->claim()) {   // pending again: claim() waits for nothing
                    w->closed = true;
                    try {
                        w->wake();
                    } catch (...) {
                        if (!failed) {
                            failed = std::current_exception();
                        }
                    }
                    return false;
                }
                return _something_to_receive();
            }

            // The timer's call, on the timer's thread: the queue held by
            // the timer's lock of its weak word for the call (a queue gone
            // is never called: timer.cpp, Timers::_fire)
            static void _fire(void* p) {
                auto* s = static_cast<DelayState*>(p);
                {
                    std::lock_guard g(s->_core.lock);
                    if (s->_core.armed_at <= delay_now()) {
                        s->_core.armed_at = INT64_MAX;   // this one fired: the next is armed anew
                        s->_core.timer = nullptr;
                        s->_core.timer_in_heap = false;
                    }
                }
                s->_serve();
            }

            // Every waiter woken by the close (channel.h: _close_list): a
            // select's case as a channel's close takes it
            // (_close_claimed_case: claimed and woken, marked Missed while
            // its select registers and left to its look, waited out in
            // another taker's hand, or dead); a plain waiter claimed, its
            // registration waited for (a few steps that allocate nothing), or
            // dropped in a taker's hand, whose put back sees the close
            void _close_receivers() {
                std::exception_ptr failed;
                while (auto w = _receivers.try_pop()) {
                    if ((*w)->select) {
                        ChannelT::_close_claimed_case(*w, failed);
                        continue;
                    }
                    if (!_claim(*w)) {
                        continue;
                    }
                    (*w)->closed = true;
                    try {
                        (*w)->wake();
                    } catch (...) {
                        if (!failed) {
                            failed = std::current_exception();
                        }
                    }
                }
                if (failed) {
                    std::rethrow_exception(failed);
                }
            }

            // The elements by slot. A trivially copyable T: its bytes in a
            // PodArray, nothing more a slot (whether one holds an element is
            // the slot's position: FreeBit), no destructor to run. Else an
            // optional<T> a slot: in a managed vector when a T may hold a
            // tracked word (the collector traces it), a std one otherwise
            // (its old buffer freed at a growth, not left to the collector:
            // 1 M elements of uint64_t peaked at 83 MB with the managed one)
            struct RawValues {
                struct Cell {
                    alignas(T) unsigned char bytes[sizeof(T)];
                };

                using Dropped = bool;   // nothing to destroy

                struct Spare {};   // plain memory: no room made apart, nothing let go of after the lock

                PodArray<Cell> cells;

                size_t room_needed(const DelayCore&) const noexcept {
                    return 0;   // plain memory grows under the lock (RULES 3.8 is of managed memory)
                }

                bool take_room(Spare&, size_t) noexcept {
                    return true;
                }

                void keep_room(Spare&, const DelayCore&) noexcept {
                }

                void make_room(Spare&, size_t) noexcept {
                }

                void put(uint32_t slot, T&& v) noexcept {
                    if (slot >= cells.size()) {
                        cells.push_back(Cell{});
                    }
                    ::new (static_cast<void*>(cells[slot].bytes)) T(std::move(v));
                }

                T& at(uint32_t slot) noexcept {
                    return *std::launder(reinterpret_cast<T*>(cells[slot].bytes));
                }

                void drop(uint32_t) noexcept {
                }

                bool needs_dropped_room(const Dropped&, size_t) const noexcept {
                    return false;
                }

                void make_dropped_room(Dropped&, size_t) noexcept {
                }

                void reserve_dropped(Dropped&, size_t) noexcept {
                }

                void drop_into(Dropped&, uint32_t) noexcept {
                }

                void release(Spare&) noexcept {
                    cells.release();
                }
            };

            // A T that is not trivially copyable and holds no tracked word:
            // an optional a slot in a std::vector, plain memory, grown under
            // the lock (RULES 3.8 is of managed memory)
            struct OptionalValues {
                using Table = std::vector<optional<T>>;
                using Dropped = Table;
                using Spare = optional<Table>;   // the table let go of, dropped after the lock

                Table v;

                size_t room_needed(const DelayCore&) const noexcept {
                    return 0;
                }

                bool take_room(Spare&, size_t) noexcept {
                    return true;
                }

                void keep_room(Spare&, const DelayCore&) noexcept {
                }

                void make_room(Spare&, size_t) noexcept {
                }

                bool needs_dropped_room(const Dropped&, size_t) const noexcept {
                    return false;
                }

                void make_dropped_room(Dropped&, size_t) noexcept {
                }

                void put(uint32_t slot, T&& value) {
                    if (slot >= v.size()) {
                        v.emplace_back();
                    }
                    v[slot].emplace(std::move(value));
                }

                T& at(uint32_t slot) noexcept {
                    return *v[slot];
                }

                void drop(uint32_t slot) noexcept {
                    v[slot].reset();
                }

                void reserve_dropped(Dropped& d, size_t n) {
                    d.reserve(n);
                }

                // Into d's reserved room: a move that throws leaves d as it
                // was and the element in its slot
                void drop_into(Dropped& d, uint32_t slot) {
                    d.push_back(std::move(v[slot]));
                    v[slot].reset();
                }

                // The queue empty: the table let go of into `gone`, the
                // caller's to drop after the lock
                void release(Spare& gone) noexcept {
                    gone.emplace();
                    v.swap(*gone);
                }
            };

            // A T that may hold a tracked word: an optional a slot in managed
            // blocks of doubling size, the first of First entries, block b
            // past it of First << (b - 1), so that slot s lies in block
            // bit_width(s >> FirstShift) (DESIGN 1509). A new block is made
            // with the lock let go of (RULES 3.8) and published by the next
            // hold; no element ever moves to another block, so a growth costs
            // the block's making alone, under the lock only its word's swap,
            // and leaves no old table to the collector. First: 16 entries of
            // at most 256 bytes asked for (fewer of a large T, a power of
            // two, at least one), as the plain tables' first blocks. The
            // first block is a member; the blocks past it lie in `more`,
            // whose room for every block (MoreBlocks words of 24 bytes: 648
            // for strings, a 768-byte block as allocated) is made with the
            // second block. A block made while a slot was freed is kept for
            // the next new slot (keep_room). When the queue empties
            // (release) the first block is kept, so a queue a receiver
            // keeps emptying makes no block at each insert, and `more` is
            // let go of with its blocks. What an emptied queue keeps is that
            // block, as its size class gives it: under twice the bytes asked
            // for with its 16-byte header, so under 544 bytes for an entry
            // (optional<T>) of up to 256 bytes and under twice one entry and
            // its header for a larger one (352 bytes for strings and for
            // entries of 257 to 336 bytes: tests/async/delay_queue.cpp,
            // TheBlockAnEmptiedQueueKeeps)
            struct ChunkedValues {
                using Table = vector<optional<T>>;
                using Dropped = Table;

                static constexpr size_t KeepBytes = 256;
                static constexpr size_t Fit = KeepBytes / sizeof(optional<T>);
                static constexpr unsigned FirstShift = Fit >= 16 ? 4 : Fit >= 8 ? 3 : Fit >= 4 ? 2 : Fit >= 2 ? 1 : 0;
                static constexpr size_t First = size_t(1) << FirstShift;
                static constexpr size_t MoreBlocks = 31 - FirstShift;   // a slot is below 2^31 (DelayCore::FreeBit)
                static constexpr size_t MoreBit = size_t(1) << 62;     // in a need: `more` to be made too

                // A block made before the lock (and `more`'s room with the
                // second block), or `more` let go of after it: an optional,
                // so that the common call constructs no table (a managed
                // one's word costs a look at the thread's state when made on
                // a stack)
                struct Set {
                    Table block;
                    vector<Table> more;
                    size_t made_for = 0;   // the block's number
                };
                using Spare = optional<Set>;

                Table first;
                vector<Table> more;   // block b at more[b - 1], its room made once for every block

                SGCL_INLINE_HOT static size_t block_of(uint32_t slot) noexcept {
                    return size_t(std::bit_width(slot >> FirstShift));
                }

                SGCL_INLINE_HOT static size_t block_size(size_t b) noexcept {
                    return b == 0 ? First : First << (b - 1);
                }

                SGCL_INLINE_HOT optional<T>& entry(uint32_t slot) noexcept {
                    const size_t b = block_of(slot);
                    return b == 0 ? first[slot] : more[b - 1][slot - block_size(b)];
                }

                // Before a put: 0 when the slot it takes has its block (a
                // free slot, or a new one in a block made), else the block it
                // needs plus one, with MoreBit when `more` has no room yet
                size_t room_needed(const DelayCore& c) const noexcept {
                    if (c.first_free != DelayCore::NoSlot) {
                        return 0;
                    }
                    const size_t b = block_of(uint32_t(c.slots.size()));
                    if (b == 0) {
                        return first.capacity() != 0 ? 0 : 1;
                    }
                    if (more.size() >= b && more[b - 1].capacity() != 0) {
                        return 0;
                    }
                    return (b + 1) | (more.capacity() == 0 ? MoreBit : 0);
                }

                // The lock held: the block made before the lock published
                // (its word swapped in, `more`'s room with it when needed),
                // when it is large enough; nothing moves. False: no room yet
                bool take_room(Spare& room, size_t need) noexcept {
                    const size_t b = (need & ~MoreBit) - 1;
                    if (!room || room->block.capacity() < block_size(b)) {
                        return false;
                    }
                    if (b == 0) {
                        first.swap(room->block);
                        return true;
                    }
                    if (more.capacity() == 0) {
                        if (room->more.capacity() < MoreBlocks) {
                            return false;
                        }
                        more.swap(room->more);
                    }
                    while (more.size() < b) {
                        more.emplace_back();   // empty tables in the room made, up to block b
                    }
                    more[b - 1].swap(room->block);
                    return true;
                }

                // The lock held, no block needed now (a slot freed while the
                // block was made): the block made published all the same
                // when it is the one the next new slot needs and still
                // missing, so that the next growth finds it; never dropped
                // to be made again (DESIGN 1509: on delay_threads, where the
                // receivers free slots all the time, 46 to 65 blocks a run
                // where about 15 are needed). Left to the collector only
                // when it is no longer that block: the queue emptied
                // meanwhile (its blocks let go of), or another hold's block
                // came first (a sweeping thread's, which never waits)
                void keep_room(Spare& room, const DelayCore& c) noexcept {
                    if (!room) {
                        return;
                    }
                    const size_t b = room->made_for;
                    if (b != block_of(uint32_t(c.slots.size())) || room->block.capacity() < block_size(b)) {
                        return;
                    }
                    if (b == 0) {
                        if (first.capacity() == 0) {
                            first.swap(room->block);
                        }
                        return;
                    }
                    if (more.size() >= b && more[b - 1].capacity() != 0) {
                        return;   // there already
                    }
                    (void)take_room(room, b + 1);   // false only when `more` has no room and none was made with the block: the queue emptied meanwhile
                }

                // The lock let go of: the block made (managed memory), and
                // `more`'s room when the need says so
                void make_room(Spare& room, size_t need) {
                    room.emplace();
                    room->made_for = (need & ~MoreBit) - 1;
                    room->block.reserve(block_size((need & ~MoreBit) - 1));
                    if (need & MoreBit) {
                        room->more.reserve(MoreBlocks);
                    }
                }

                bool needs_dropped_room(const Dropped& d, size_t n) const noexcept {
                    return d.capacity() < n;
                }

                void make_dropped_room(Dropped& d, size_t n) {
                    Table made;
                    made.reserve(n);
                    d.swap(made);
                }

                // A new slot comes next in its block (the slots are taken in
                // order), a slot again its own entry; the block has the room
                // (room_needed): no allocation under the lock
                void put(uint32_t slot, T&& value) {
                    const size_t b = block_of(slot);
                    Table& block = b == 0 ? first : more[b - 1];
                    const size_t at = b == 0 ? slot : slot - block_size(b);
                    if (at >= block.size()) {
                        block.emplace_back();
                    }
                    block[at].emplace(std::move(value));
                }

                T& at(uint32_t slot) noexcept {
                    return *entry(slot);
                }

                void drop(uint32_t slot) noexcept {
                    entry(slot).reset();
                }

                // The room for n dropped elements: made already
                // (make_dropped_room)
                void reserve_dropped(Dropped& d, size_t n) {
                    d.reserve(n);
                }

                // Into d's reserved room: a move that throws leaves d as it
                // was and the element in its slot
                void drop_into(Dropped& d, uint32_t slot) {
                    optional<T>& e = entry(slot);
                    d.push_back(std::move(e));
                    e.reset();
                }

                // The queue empty (every entry disengaged, the slots let go
                // of): the first block kept, its entries taken again by the
                // slots from 0; `more` and its blocks let go of into `gone`
                // (a word swapped, nothing destroyed under the lock), the
                // caller's to drop after it
                void release(Spare& gone) noexcept {
                    if (more.capacity() == 0) {
                        return;
                    }
                    gone.emplace();
                    more.swap(gone->more);
                }
            };

            using Values = std::conditional_t<sgcl::detail::TypeInfo<T>::MayContainTracked, ChunkedValues,
                                              std::conditional_t<std::is_trivially_copyable_v<T>, RawValues, OptionalValues>>;

            DelayCore _core;
            Values _values;
            typename ChannelT::Waiters _receivers;
        };
    }

    // Elements that come out at their time: insert(v, at) gives a key,
    // reset(key, at) moves the time, remove(key) takes the element back,
    // receive() gives the next element whose time has come — waiting in a
    // task (co_await), on a thread (.wait()), or as a case of a select.
    // tokio's DelayQueue, Java's DelayQueue. One timer per queue (its
    // earliest time), never one per element; a 4-ary heap of times in a
    // slot table: insert, reset and remove O(log n), receive of a due
    // element O(log n), the earliest time O(1). Elements due at the same
    // time come out in the order they were inserted (a sequence number
    // breaks ties). Times are sgcl::clock's (the monotonic clock,
    // async::manual_clock in tests). A handle of one word: copies are the
    // same queue; many tasks and threads insert and receive at once (one
    // lock, held for O(log n) steps; an element's move runs under it, so
    // a T whose move uses the same queue would wait on itself).
    template<class T>
    class delay_queue {
        using State = detail::DelayState<T>;

    public:
        using families = sgcl::families<family::receiver>;

        // The key of an inserted element: valid until it comes out or is
        // removed. A key used after that is refused (a generation in the
        // key: never another element's, until one slot was reused 2^32
        // times)
        class key {
        public:
            key() noexcept = default;   // no element

            friend bool operator==(const key&, const key&) noexcept = default;

        private:
            friend class delay_queue;

            uint32_t _slot = UINT32_MAX;
            uint32_t _generation = 0;
        };

        using value_type = T;

        // Empty and open; the state allocated here (no lazy state). No T
        // is made: nothing throws (managed memory refused ends the process)
        delay_queue() noexcept
        : _s(make_tracked<State>()) {
            ::sgcl::detail::nonnull(_s)->self = _s;
        }

        delay_queue(const delay_queue&) noexcept = default;
        delay_queue& operator=(const delay_queue&) noexcept = default;

        // at in the past: due now. On a closed queue the value is dropped
        // and the empty key() comes back (as channel::send returns false
        // on a closed channel)
        key insert(T value, time_point at) const {
            auto k = ::sgcl::detail::nonnull(_s)->insert(std::move(value), at.time_since_epoch().count());
            return _key(k);
        }

        key insert(T value, duration after) const {
            return insert(std::move(value), _after(after));
        }

        // false: k came out or was removed
        bool reset(const key& k, time_point at) const {
            return ::sgcl::detail::nonnull(_s)->reset(typename State::Key{k._slot, k._generation}, at.time_since_epoch().count());
        }

        bool reset(const key& k, duration after) const {
            return reset(k, _after(after));
        }

        // The element, nullopt when it is gone
        optional<T> remove(const key& k) const {
            return ::sgcl::detail::nonnull(_s)->remove(typename State::Key{k._slot, k._generation});
        }

        optional<time_point> deadline(const key& k) const noexcept {
            auto d = ::sgcl::detail::nonnull(_s)->deadline(typename State::Key{k._slot, k._generation});
            if (!d) {
                return nullopt;
            }
            return time_point(time_point::duration(*d));
        }

        // The next due element: an operation (co_await q.receive() in a
        // task, q.receive().wait() on a thread); nullopt once the queue is
        // closed and empty of due elements
        auto receive() const noexcept {
            return detail::make_operation([s = _s](auto how) -> decltype(auto) {
                if constexpr (std::is_same_v<decltype(how), detail::Awaited>) {
                    return typename State::receive_op(*s, s);
                } else {
                    return s->receive_blocking();
                }
            });
        }

        // A due element now, or nullopt
        optional<T> try_receive() const noexcept(State::NothrowMove) {
            return ::sgcl::detail::nonnull(_s)->try_receive();
        }

        // A case of select (select.h): f(T), or f(optional<T>) also called
        // with nothing once the queue is closed and drained
        template<class F>
        auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return typename State::template receive_case<F>(_s, std::move(f));
        }

        // No more inserts; the waiting receivers get the due elements, then
        // nullopt. The elements not yet due are dropped at close (their
        // destructors run on the closing thread). A queue reached from a
        // destructor the sweep runs behaves as closed
        void close() const {
            ::sgcl::detail::nonnull(_s)->close();
        }

        bool closed() const noexcept {
            return ::sgcl::detail::nonnull(_s)->closed();
        }

        // All elements, due or not
        size_t size() const noexcept {
            return ::sgcl::detail::nonnull(_s)->size();
        }

        bool empty() const noexcept {
            return size() == 0;
        }

        // The earliest time held
        optional<time_point> next() const noexcept {
            const auto n = ::sgcl::detail::nonnull(_s)->next();
            if (!n) {
                return nullopt;
            }
            return time_point(time_point::duration(*n));
        }

        // A range-for on a thread: receive() until the queue is closed and empty
        class iterator {
        public:
            using iterator_concept = std::input_iterator_tag;
            using value_type = T;
            using difference_type = ptrdiff_t;

            iterator() noexcept = default;

            T& operator*() const {
                _fill();
                return *_value;
            }

            iterator& operator++() noexcept {
                _value.reset();
                return *this;
            }

            void operator++(int) noexcept {
                ++*this;
            }

            friend bool operator==(const iterator& it, std::default_sentinel_t) {
                it._fill();
                return !it._s;
            }

        private:
            friend class delay_queue;

            explicit iterator(tracked_ptr<State> s) noexcept
            : _s(std::move(s)) {
            }

            void _fill() const {
                assert(!detail::on_worker() && "a range-for over a delay queue blocks the worker: co_await q.receive() in a loop from a task");
                if (!_value && _s) {
                    _value = ::sgcl::detail::nonnull(_s)->receive_blocking();
                    if (!_value) {
                        _s = nullptr;
                    }
                }
            }

            mutable tracked_ptr<State> _s;
            mutable optional<T> _value;
        };

        iterator begin() const noexcept {
            return iterator(_s);
        }

        std::default_sentinel_t end() const noexcept {
            return std::default_sentinel;
        }

        // The same queue
        friend bool operator==(const delay_queue& a, const delay_queue& b) noexcept {
            return a._s == b._s;
        }

    private:
        static key _key(const typename State::Key& k) noexcept {
            key out;
            out._slot = k.slot;
            out._generation = k.generation;
            return out;
        }

        static time_point _after(duration d) noexcept {
            const time_point now = clock::now();
            if (d > duration::zero() && now > time_point::max() - d) {
                return time_point::max();
            }
            return now + d;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;
        friend struct detail::DelayAccess;

        SGCL_INLINE_HOT delay_queue(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<State> _s;
    };

    namespace detail {
        // The state under a queue, for the tests (tests/async/delay_queue.cpp)
        struct DelayAccess {
            // The receivers' list's entries (DelayState::receiver_entries)
            template<class T>
            static size_t receiver_entries(const delay_queue<T>& q) noexcept {
                return ::sgcl::detail::nonnull(q._s)->receiver_entries();
            }

            // The capacity of the first block an emptied queue keeps
            // (DelayState::kept_block_capacity)
            template<class T>
            static size_t kept_block_capacity(const delay_queue<T>& q) noexcept {
                return ::sgcl::detail::nonnull(q._s)->kept_block_capacity();
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::delay_queue<int>) == 8);
    static_assert(alignof(sgcl::async::delay_queue<int>) == 8);
}
#endif
// ABI layout end
