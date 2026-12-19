//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/heap.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/concurrent/family.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <ranges>
#include <thread>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        // The tag of a queue made without its first node: the node is a
        // field of the queue's owner (queue::first_node), linked by
        // link() once the owner has left make_tracked's unique_ptr and
        // before anyone else sees the queue
        struct QueueUnlinked {};

        // The tag of the members the library's own lists use and a program
        // does not (remove_if, linked_nodes): the async module's lists of
        // waiters sweep their dead entries with them
        struct QueueInternal {};

        // The library's own uses of a queue, which a program does not make
        // (RULES 4: members taking a detail tag are private): below the class
        struct QueueAccess;
    }
    // An unbounded lock-free FIFO queue shared by any number of producers
    // and consumers: the Michael–Scott queue (1996) in the form Java's
    // ConcurrentLinkedQueue gives it, written the way it is written for a
    // runtime with a collector. The nodes form a singly linked list; the
    // head addresses a node at or before the first element, the tail a
    // node at or before the last one, and both lag on purpose: a push
    // links the new node after the last one with a compare-exchange on
    // that node's link and swings the tail only when it found the tail a
    // node or more behind, a pop claims the first element with a
    // compare-exchange on its node's flag and swings the head only when
    // the element was a node or more past it. That halves the exchanges
    // on the two words every thread contends for (Java's "hop two nodes
    // at a time"); a thread finding a word behind walks the links to
    // where it should be, so no thread ever waits for another. A node
    // the head has passed is linked to itself, the sign for a walk that
    // it left the list, and so that an old head a thread still holds
    // retains nothing behind it.
    // No ABA, no counted pointers, no hazard pointers in the algorithm
    // and no free list: a node is never reused while a thread holds it,
    // and a node nobody holds is reclaimed by the collector. The container
    // holds two words, the atomic head and tail; it lives where a
    // tracked_ptr may (on a stack or inside a managed object); the nodes
    // are managed objects linked by
    // atomic tracked_ptrs. An element is destroyed by the thread that
    // popped it, as std::queue's pop destroys it. Every operation is
    // lock-free; push and try_pop are linearizable at their
    // compare-exchange on a link and on a node's flag. pop() blocks on an
    // empty queue, on the atomic link of the last node, and every push
    // notifies. The library's own lists also take elements out of the
    // middle (remove_if, Java's removeIf): an element is held by its flag
    // for the look of a predicate, and a pop that reaches it waits out that
    // look (a few loads, unless the sweeping thread is descheduled in it);
    // a node taken there is unlinked past its live predecessor, as Java's
    // ConcurrentLinkedQueue unlinks one. A program's queue never has such a
    // look: there every operation stays lock-free. The head and the tail
    // are kept a cache line apart (config::cache_line_size).
    template<class T>
    class queue {
        // A node's flag: its element there (Free), taken by a pop or by
        // remove_if (Gone), or held for remove_if's look at it (Held), which
        // a pop that reaches it waits out: the element may stay, and it is
        // the first
        static constexpr unsigned char Free = 0, Gone = 1, Held = 2;

        struct Node {
            Node() noexcept = default;

            template<class... A>
            SGCL_INLINE_HOT explicit Node(std::in_place_t, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
            : value(std::in_place, std::forward<A>(a)...) {
            }

            struct Taken {};

            SGCL_INLINE_HOT explicit Node(Taken) noexcept
            : taken(Gone) {
            }

            atomic<tracked_ptr<Node>> next;
            optional<T> value;                 // disengaged once taken
            atomic<unsigned char> taken = {Free};   // the claim on the element: one pop wins it (Free to Gone); remove_if holds it for its look (Free to Held, then back, or on to Gone)
        };

    public:
        using families = sgcl::families<family::queue<T>>;

        using value_type = T;
        using size_type = size_t;

        // An empty queue: the head and the tail address one node whose
        // element is taken
        SGCL_INLINE_HOT queue() noexcept
        : queue(make_tracked<Node>(typename Node::Taken{})) {
        }

        // The elements of a range enqueued in its order, on the thread that
        // makes the queue, before anyone shares it (C++23's from_range)
        template<std::ranges::input_range R>
        requires std::is_constructible_v<T, std::ranges::range_reference_t<R>>
        explicit queue(R&& r)
        : queue() {
            for (auto&& e : r) {
                emplace(std::forward<decltype(e)>(e));
            }
        }

        // The first node kept in the owner's object instead of one of its
        // own (the async module's channels: one managed object less per
        // queue). The owner is a managed object: a tracked_ptr to a field
        // is an alias that keeps the whole of it (tracked_ptr.h), and is
        // made only once the owner has left make_tracked's unique_ptr
        // (a tracked_ptr to an object still unique asserts): the queue is
        // made unlinked in the owner's constructor and linked to the node
        // by the code that made the owner, right after the release and
        // before the owner is given to anyone. Nothing is linked late: a
        // queue is used only after link(), and a use before it asserts.
        // The node is the list's first as any first node is: passed by
        // the head, it links to itself and holds nothing, and it never
        // comes back to the list
        class first_node {
            friend class queue;
            Node _node{typename Node::Taken{}};
        };

        SGCL_INLINE_HOT void link(first_node& first) noexcept {
            assert(!_head.load(std::memory_order_relaxed) && "a queue linked twice");
            assert(sgcl::detail::Heap::contains_acquire(&first) && "the first node of a queue in an object off the managed heap");
            tracked_ptr<Node> node(&first._node);
            // rules-lint: ok the node is a field of first_node, in the object that holds the queue: held as long as the queue, whatever order the head's store is seen in
            _head.store(node, std::memory_order_relaxed);
            _tail.store(node, std::memory_order_release);
        }

        queue(const queue&) = delete;
        queue& operator=(const queue&) = delete;

        SGCL_INLINE_HOT void push(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            emplace(value);
        }

        SGCL_INLINE_HOT void push(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            emplace(std::move(value));
        }

        template<class... A>
        void emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            tracked_ptr<Node> node = make_tracked<Node>(std::in_place, std::forward<A>(a)...);
            tracked_ptr<Node> tail = _tail.load(std::memory_order_acquire);
            assert(tail && "a queue made unlinked, used before link()");
            tracked_ptr<Node> p = tail;
            for (;;) {
                tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
                if (!q) {   // p is the last node
                    if (p->next.compare_exchange_weak(q, node, std::memory_order_seq_cst, std::memory_order_relaxed)) {   // seq_cst: the store of the gate below (audit conc-imm 5)
                        if (p != tail) {   // two or more nodes past the tail: swing it; a failure is another push's success
                            _tail.compare_exchange_weak(tail, node, std::memory_order_release, std::memory_order_relaxed);
                        }
                        // A consumer in pop() waits on the link of the last
                        // node: woken when there is one. A notify with nobody
                        // waiting is not free (a fetch-add and a fence on a
                        // table the library shares, and a wake through the
                        // kernel when the table's entry has a waiter of
                        // another word), and the lists of waiters the async
                        // module keeps in these queues never block in pop():
                        // ungated, the notify was 180 ns of a 330 ns hop
                        // between two tasks over a rendezvous with nine
                        // workers asleep (measured). The gate loses no wake:
                        // the link's store then the seq_cst load here, the
                        // count's increment then wait()'s seq_cst load of the
                        // link in pop() (a store followed by a load on each
                        // side: one sees the other). Both stores are seq_cst,
                        // as the stack's are: with a release link the C++
                        // model let this load read 0 while the waiter's load
                        // read no link, a waiter asleep on a queue that is not
                        // empty (arm64's casl and ldar, x86's locked exchange,
                        // never did; a compiler or a model checker may). On
                        // arm64 casal for casl (ldaxr for ldxr without LSE);
                        // x86 the same code.
                        if (_waiters.load(std::memory_order_seq_cst)) {
                            p->next.notify_all();
                        }
                        return;
                    }
                    continue;   // q holds what was linked meanwhile: walk on from it
                }
                if (q == p) {   // p left the list (an old head): start again from the tail, or the head if the tail is p too
                    tracked_ptr<Node> t = _tail.load(std::memory_order_acquire);
                    if (t != tail) {
                        tail = t;
                        p = t;
                    } else {
                        p = _head.load(std::memory_order_acquire);
                    }
                    continue;
                }
                if (p != tail) {   // two hops in: look at the tail again before the next
                    tracked_ptr<Node> t = _tail.load(std::memory_order_acquire);
                    if (t != tail) {
                        tail = t;
                        p = t;
                        continue;
                    }
                }
                p = q;
            }
        }

        // The elements of [first, last) pushed together, in their order,
        // with one exchange on the list (Java's addAll): the nodes are
        // made and linked to one another first, where nobody sees them,
        // and the chain is linked after the last node as one node is. A
        // producer pushing n elements at once pays for the contended
        // link once, not n times (the scheduler's wake of many tasks
        // from a thread that is not a worker, scheduler.h: WakeBatch);
        // the pushes of other threads land before the chain or after it,
        // never inside it. Nothing is linked when a node's making
        // throws.
        template<class It>
        void push_range(It first, It last) {
            if (first == last) {
                return;
            }
            tracked_ptr<Node> chain = make_tracked<Node>(std::in_place, *first);
            tracked_ptr<Node> end = chain;
            for (++first; first != last; ++first) {
                tracked_ptr<Node> node = make_tracked<Node>(std::in_place, *first);
                // rules-lint: ok the node is held by `end` until end's next assignment, a release store that orders this link before that drop (DESIGN 1377, 1390); on a throw the chain was never linked into the queue, its nodes going together
                end->next.store(node, std::memory_order_relaxed);   // published by the release of the exchange below
                end = std::move(node);
            }
            tracked_ptr<Node> tail = _tail.load(std::memory_order_acquire);
            tracked_ptr<Node> p = tail;
            for (;;) {
                tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
                if (!q) {
                    if (p->next.compare_exchange_weak(q, chain, std::memory_order_seq_cst, std::memory_order_relaxed)) {   // seq_cst: the gate's store, as in emplace
                        _tail.compare_exchange_strong(tail, end, std::memory_order_release, std::memory_order_relaxed);   // to the chain's end, or it lags by the chain: a failure is another push's success, past it
                        if (_waiters.load(std::memory_order_seq_cst)) {   // the gate of emplace
                            p->next.notify_all();
                        }
                        return;
                    }
                    continue;
                }
                if (q == p) {
                    tracked_ptr<Node> t = _tail.load(std::memory_order_acquire);
                    if (t != tail) {
                        tail = t;
                        p = t;
                    } else {
                        p = _head.load(std::memory_order_acquire);
                    }
                    continue;
                }
                if (p != tail) {
                    tracked_ptr<Node> t = _tail.load(std::memory_order_acquire);
                    if (t != tail) {
                        tail = t;
                        p = t;
                        continue;
                    }
                }
                p = q;
            }
        }

        // The first element, or nothing when the queue is empty at the
        // moment of the walk
        SGCL_INLINE_HOT optional<T> try_pop() noexcept(std::is_nothrow_move_constructible_v<T>) {
            tracked_ptr<Node> last;
            return _pop(last);
        }

        // The first element, waiting for one when the queue is empty:
        // counted as waiting before the last look, so that the push
        // that links after it notifies (emplace)
        T pop() noexcept(std::is_nothrow_move_constructible_v<T>) {
            for (;;) {
                tracked_ptr<Node> last;
                if (auto value = _pop(last)) {
                    return std::move(*value);
                }
                _waiters.fetch_add(1, std::memory_order_seq_cst);
                if (auto value = _pop(last)) {   // linked between the look above and the count: taken, the wait spared
                    _waiters.fetch_sub(1, std::memory_order_relaxed);
                    return std::move(*value);
                }
                sgcl::detail::parked([&] { last->next.wait(nullptr, std::memory_order_seq_cst); });   // the link a push notifies
                _waiters.fetch_sub(1, std::memory_order_relaxed);
            }
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_first();
        }

        // The number of elements at some moment of the walk: a count of
        // the nodes not taken, linear, as Java's is
        size_type size() const noexcept {
            size_type n = 0;
            for (tracked_ptr<Node> p = _first(); p; p = _after(p)) {
                if (p->taken.load(std::memory_order_acquire) != Gone) {
                    ++n;
                }
            }
            return n;
        }

        // Pops every element there is
        void clear() noexcept {
            while (try_pop()) {
            }
        }

    private:
        friend struct detail::QueueAccess;

        // A queue made without its first node (detail::QueueAccess::
        // unlinked): the library's alone, RULES 4 (a constructor from a
        // detail tag is private)
        SGCL_INLINE_HOT explicit queue(detail::QueueUnlinked) noexcept {
        }

        // The library's own (QueueInternal): every element for which
        // pred(element) holds taken out, wherever it stands, and given
        // nothing back; the others left in their order. The walk of Java's
        // removeIf: an element is held for the look (its flag Free to
        // Held, so that no pop takes it while pred reads it; a pop that
        // reaches it waits out these few loads), then taken (Gone) or let
        // go (Free). A node taken, by this walk or by a pop, is unlinked
        // past the last live node behind it with a compare-exchange on that
        // node's link; taken nodes at the front are passed by the head, as
        // a pop passes them. The last node stays linked, taken or not: a
        // push links after it. Only a taken node is ever unlinked, and only
        // ever to the node that followed it: every link points forward and
        // every node it skips is taken, so a walk with a stale view links
        // back at worst a node already taken, never past a live one (Java's
        // reasoning). pred is short and throws nothing. Concurrent with
        // every operation, and with another remove_if. What it took and
        // what it left, counted on the walk.
        template<class P>
        pair<size_type, size_type> remove_if(detail::QueueInternal, P pred) noexcept {
            static_assert(std::is_nothrow_invocable_r_v<bool, P&, const T&>, "the look at a held element throws nothing");
            size_type removed = 0, kept = 0;
        restart:
            kept = 0;
            tracked_ptr<Node> head = _head.load(std::memory_order_acquire);
            assert(head && "a queue made unlinked, used before link()");
            tracked_ptr<Node> p = head;
            tracked_ptr<Node> live;   // the last node behind p holding an element: what a taken node is unlinked past
            for (;;) {
                unsigned char flag = p->taken.load(std::memory_order_acquire);
                if (flag == Free && p->taken.compare_exchange_strong(flag, Held, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    if (pred(*p->value)) {
                        p->value.reset();
                        p->taken.store(Gone, std::memory_order_release);
                        flag = Gone;
                        ++removed;
                    } else {
                        p->taken.store(Free, std::memory_order_release);
                        flag = Free;
                    }
                }
                if (flag != Gone) {   // left, popped meanwhile not seen, or held by another walk: live for this one
                    ++kept;
                }
                tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
                if (!q) {   // the last node: it stays
                    if (!live && p != head) {
                        _update_head(head, p);   // every node before it taken: the head passes them
                    }
                    return {removed, kept};
                }
                if (q == p) {   // p left the list under the walk (the head passed it): the walk from the head again
                    goto restart;
                }
                if (flag == Gone) {
                    if (live) {
                        tracked_ptr<Node> e = p;
                        live->next.compare_exchange_strong(e, q, std::memory_order_release, std::memory_order_relaxed);   // a failure: live left the list, or its link moved on already
                    }
                } else {
                    if (!live && p != head) {
                        _update_head(head, p);   // the taken nodes before the first live one passed by the head
                    }
                    live = p;
                }
                p = q;
            }
        }

        // The library's own (QueueInternal): the nodes linked from the head
        // at some moment of the walk, taken ones included (the tests of the
        // lists' sweeps: what the list holds in memory, not its elements)
        size_type linked_nodes(detail::QueueInternal) const noexcept {
        restart:
            size_type n = 0;
            tracked_ptr<Node> p = _head.load(std::memory_order_acquire);
            assert(p && "a queue made unlinked, used before link()");
            for (;;) {
                ++n;
                tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
                if (!q) {
                    return n;
                }
                if (q == p) {
                    goto restart;
                }
                p = q;
            }
        }

        // A node held for remove_if's look: waited out, a few loads; the
        // core given up to the system after a few rounds of pauses, for a
        // sweeping thread descheduled in the middle of its look
        SGCL_NOINLINE static void _wait_held(const Node& p) noexcept {
            detail::Backoff<> backoff;
            for (unsigned round = 0; p.taken.load(std::memory_order_acquire) == Held; ++round) {
                if (round < HeldSpins) {
                    backoff();
                } else {
                    std::this_thread::yield();
                }
            }
        }

        static constexpr unsigned HeldSpins = 16;

        SGCL_INLINE_HOT explicit queue(const tracked_ptr<Node>& first) noexcept
        : _head(first)
        , _tail(first) {
        }

        // The walk of Java's poll: from the head along the links to the
        // first element not taken, claimed with an exchange on its flag;
        // the head swung to it, or past it, once the walk went two nodes
        // or more. `last` is the last node of the list when nothing was
        // found: what pop() waits on.
        optional<T> _pop(tracked_ptr<Node>& last) noexcept(std::is_nothrow_move_constructible_v<T>) {
        restart:
            tracked_ptr<Node> head = _head.load(std::memory_order_acquire);
            assert(head && "a queue made unlinked, used before link()");
            tracked_ptr<Node> p = head;
            for (;;) {
                unsigned char flag = p->taken.load(std::memory_order_acquire);
                if (flag == Free) {
                    if (p->taken.compare_exchange_strong(flag, Gone, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        optional<T> value(std::in_place, std::move(*p->value));
                        p->value.reset();
                        if (p != head) {
                            tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
                            _update_head(head, q ? q : p);
                        }
                        return value;
                    }
                }
                if (flag == Held) [[unlikely]] {   // under remove_if's look: the first element, unless the look takes it
                    _wait_held(*p);
                    continue;
                }
                tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
                if (!q) {   // the last node, every element before it taken
                    if (p != head) {
                        _update_head(head, p);
                    }
                    last = p;
                    return nullopt;
                }
                if (q == p) {   // p left the list under this walk
                    goto restart;
                }
                p = q;
            }
        }

        // The head swung from h to p, and h linked to itself: off the
        // list, retaining nothing
        SGCL_INLINE_HOT void _update_head(tracked_ptr<Node>& h, tracked_ptr<Node> p) noexcept {
            if (h != p && _head.compare_exchange_strong(h, p, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                h->next.store(h, std::memory_order_release);
            }
        }

        // The first node holding an element, or null; the node after p on
        // the list, or null (a self-linked node sends the walk back to
        // the head)
        tracked_ptr<Node> _first() const noexcept {
        restart:
            tracked_ptr<Node> p = _head.load(std::memory_order_acquire);
            assert(p && "a queue made unlinked, used before link()");
            for (;;) {
                if (p->taken.load(std::memory_order_acquire) != Gone) {   // a node held for a look holds its element still
                    return p;
                }
                tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
                if (!q) {
                    return q;
                }
                if (q == p) {
                    goto restart;
                }
                p = q;
            }
        }

        SGCL_INLINE_HOT tracked_ptr<Node> _after(const tracked_ptr<Node>& p) const noexcept {
            tracked_ptr<Node> q = p->next.load(std::memory_order_acquire);
            return q == p ? _first() : q;
        }

        // The head and the tail a cache line apart: consumers exchange on
        // the one, producers on the other, and neither line bounces for
        // the other side's traffic. Padding rather than alignas, so that
        // the queue asks no alignment of the object it is a member of.
        atomic<tracked_ptr<Node>> _head;
        unsigned char _pad[config::cache_line_size - sizeof(atomic<tracked_ptr<Node>>)] = {};
        atomic<tracked_ptr<Node>> _tail;
        atomic<unsigned> _waiters = {0};   // threads in pop() past their last look: the push's notify gated on it (on the tail's line: a push writes both)
    };

    namespace detail {
        // A queue made unlinked (the owner's field, linked by link()), and
        // the async module's sweeps of its lists of waiters: remove_if and
        // linked_nodes as the queue's private members describe them
        struct QueueAccess {
            template<class T>
            SGCL_INLINE_HOT static queue<T> unlinked() noexcept {
                return queue<T>(QueueUnlinked{});
            }

            template<class T, class P>
            static pair<typename queue<T>::size_type, typename queue<T>::size_type> remove_if(queue<T>& q, P pred) noexcept {
                return q.remove_if(QueueInternal{}, std::move(pred));
            }

            template<class T>
            static typename queue<T>::size_type linked_nodes(const queue<T>& q) noexcept {
                return q.linked_nodes(QueueInternal{});
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::queue<int>) == 144);
    static_assert(alignof(sgcl::concurrent::queue<int>) == 8);
}
#endif
// ABI layout end
