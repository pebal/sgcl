// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a store of a tracked word weaker than release that
// nothing ordered follows (DESIGN 1377, 1390), code T4 — the store may reach the collector after the stored object's
// other holders have gone, and a collection between finds the object in neither. Listed: a store with no fence after
// it, a path without one beside a path with one, a fence only in the next turn of a loop, a return or a throw before
// the fence, a compare-exchange whose success is relaxed or acquire, an atomic_ref's store, a lambda's store, and the
// two range builds of the tree (split_list's and skip_list's _build) cut with their fence taken out; since package
// 1401 (DESIGN 1409 point 3, the review of package 1391) also a store followed only by a seq_cst store, an atomic's
// `=`, an atomic_flag's clear() or std's atomic_store_explicit (none of them a read-modify-write), and a temporary
// stored, whatever follows (a kind of its own). Undecided where every such path calls a function the lint does not
// follow, or leaves through a call that may throw (to the end, or to a handler that returns). Nothing for: a fence of
// release or stronger after the store, an acq_rel or a seq_cst read-modify-write after it (a member, an operator, std's
// free atomic_fetch_add_explicit and atomic_exchange), a fence in the same turn of a loop or after the loop, a store
// of null, a store with release or stronger, an order that is no constant, a tracked_ptr<Derived> a variable holds
// converted at the call, the two range builds with their fence. Each line with an "expect:" comment says what the
// lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/atomic_ref.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

using namespace sgcl;

void relaxed_elsewhere() noexcept;   // a function of another unit, whose body the lint does not read
void relaxed_throwing();             // one that may throw

namespace {
    struct Node {
        explicit Node(int k = 0) noexcept
        : key(k) {
        }
        int key;
        atomic<tracked_ptr<Node>> next;
    };
    using NodePtr = tracked_ptr<Node>;

    struct List {
        atomic<tracked_ptr<Node>> head;
        std::atomic<unsigned> count = {0};
        tracked_ptr<Node> slot;
        std::atomic_flag flag;
    };
    struct Derived : Node {
        explicit Derived(int k) noexcept
        : Node(k) {
        }
    };

    // the form of the defect: the node's local goes at the end, the link may be seen after it
    void link_alone(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: no fence after it
    }

    // a release fence after the store: none
    void link_fenced(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
    }

    // an acq_rel operation after the store: none
    void link_then_acq_rel(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);
        l.count.fetch_add(1, std::memory_order_acq_rel);
    }

    // a seq_cst store after the store is no read-modify-write (DESIGN 1409 point 3): listed; an operator: none
    void link_then_seq_cst(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: a seq_cst store, no read-modify-write
        l.count.store(2);
    }
    void link_then_increment(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_acquire);
        ++l.count;
    }

    // an atomic's `=` and an atomic_flag's clear() are plain stores: listed
    void link_then_assign(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: an atomic's =
        l.count = 3;
    }
    void link_then_clear(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: a clear()
        l.flag.clear(std::memory_order_seq_cst);
    }

    // std's free functions: a read-modify-write of acq_rel or seq_cst ends the search, a store does not
    void link_then_free_fetch(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);
        std::atomic_fetch_add_explicit(&l.count, 1u, std::memory_order_acq_rel);
    }
    void link_then_free_exchange(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);
        (void)std::atomic_exchange(&l.count, 5u);
    }
    void link_then_free_store(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: a free seq_cst store
        std::atomic_store_explicit(&l.count, 4u, std::memory_order_seq_cst);
    }

    // a call that may throw between the store and the fence: the exception's path reaches the end, undecided
    void link_then_throwing(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: undecided, the throw's path
        relaxed_throwing();
        std::atomic_thread_fence(std::memory_order_release);
    }
    // the same inside a try whose handler returns
    void link_try_handler(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        try {
            l.head.store(n, std::memory_order_relaxed);   // expect: T4: undecided, the handler's return
            relaxed_throwing();
            std::atomic_thread_fence(std::memory_order_release);
        } catch (...) {
            return;
        }
    }
    // a construction that may throw between the store and the fence (a constructor not declared noexcept, of another
    // unit; a new-expression): clang's graph gives it no exception edge, the walk reads it as an element; one
    // declared noexcept is no exit
    struct ThrowingMake {
        explicit ThrowingMake(int k);
        int k;
    };
    struct QuietMake {
        explicit QuietMake(int k) noexcept;
        int k;
    };
    void link_then_constructor(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: undecided, a constructor may throw
        ThrowingMake t(k);
        (void)t;
        std::atomic_thread_fence(std::memory_order_release);
    }
    void link_then_new(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: undecided, a new-expression may throw
        int* p = new int(k);
        std::atomic_thread_fence(std::memory_order_release);
        delete p;
    }
    void link_then_quiet(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);
        QuietMake q(k);
        (void)q;
        std::atomic_thread_fence(std::memory_order_release);
    }

    // a temporary stored is gone before the fence: listed, a kind of its own
    void link_temporary(List& l, int k) {
        l.head.store(make_tracked<Node>(k), std::memory_order_relaxed);   // expect: T4: a temporary
        std::atomic_thread_fence(std::memory_order_release);
    }
    // a tracked_ptr<Derived> a variable holds, converted at the call, is that variable's store: none
    void link_converted(List& l, int k) {
        tracked_ptr<Derived> d = make_tracked<Derived>(k);
        l.head.store(d, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
    }

    // a fence after the loop orders every turn's store (no path from a store reaches the end without it): none
    void links_fenced_after(List& l, int n) {
        Node* tail = l.slot.get();
        tracked_ptr<Node> keep = l.slot;
        for (int i = 0; i < n; ++i) {
            NodePtr node = make_tracked<Node>(i);
            tail->next.store(node, std::memory_order_relaxed);
            tail = node.get();
            keep = node;
        }
        std::atomic_thread_fence(std::memory_order_release);
    }

    // a path without the fence beside a path with one: listed
    void link_one_path(List& l, int k, bool fence) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: the path where fence is false
        if (fence) {
            std::atomic_thread_fence(std::memory_order_seq_cst);
        }
    }

    // a fence of acquire orders no store: listed
    void link_acquire_fence(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: an acquire fence
        std::atomic_thread_fence(std::memory_order_acquire);
    }

    // a release store after it is no acq_rel operation: listed (entry 1377, a release store orders the stores before
    // it, not the holder's drop after it)
    void link_then_release(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: a release store after it
        l.count.store(1, std::memory_order_release);
    }

    // the loops: a fence after the store in the same turn orders it; one only at the start of the next turn does not
    void links_fenced_each(List& l, int n) {
        Node* tail = l.slot.get();
        for (int i = 0; i < n; ++i) {
            NodePtr node = make_tracked<Node>(i);
            tail->next.store(node, std::memory_order_relaxed);
            tail = node.get();
            std::atomic_thread_fence(std::memory_order_release);
        }
    }
    void links_fenced_next(List& l, int n) {
        Node* tail = l.slot.get();
        for (int i = 0; i < n; ++i) {
            std::atomic_thread_fence(std::memory_order_release);
            NodePtr node = make_tracked<Node>(i);
            tail->next.store(node, std::memory_order_relaxed);   // expect: T4: the last turn's store
            tail = node.get();
        }
    }

    // a return or a throw between the store and the fence: a path to the end
    void link_return_before(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: the early return
        if (k < 0) {
            return;
        }
        std::atomic_thread_fence(std::memory_order_release);
    }
    void link_throw_before(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: the throw
        if (k < 0) {
            throw std::invalid_argument("k");
        }
        std::atomic_thread_fence(std::memory_order_release);
    }

    // a call on the only path: the callee's body is not followed, the row undecided
    void link_then_call(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_relaxed);   // expect: T4: undecided
        relaxed_elsewhere();
    }

    // a compare-exchange: its success order decides
    void push_acquire(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        NodePtr e = l.head.load(std::memory_order_acquire);
        while (!l.head.compare_exchange_weak(e, n, std::memory_order_acquire, std::memory_order_acquire)) {   // expect: T4: an acquire success
        }
    }
    void push_seq_cst(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        NodePtr e = l.head.load(std::memory_order_acquire);
        while (!l.head.compare_exchange_weak(e, n, std::memory_order_seq_cst, std::memory_order_relaxed)) {
        }
    }
    void push_release(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        l.head.store(n, std::memory_order_release);
    }

    // a store of null publishes nothing: none
    void clear_relaxed(List& l) {
        l.head.store(nullptr, std::memory_order_relaxed);
        l.head.store(NodePtr(), std::memory_order_relaxed);
        NodePtr e = l.head.load(std::memory_order_acquire);
        while (e && !l.head.compare_exchange_weak(e, nullptr, std::memory_order_acquire, std::memory_order_acquire)) {
        }
    }

    // an order that is no constant: not read
    void store_with(List& l, const NodePtr& n, std::memory_order m) {
        l.head.store(n, m);
    }

    // an atomic_ref of a plain tracked word, and an exchange
    void slot_ref(List& l, int k) {
        NodePtr n = make_tracked<Node>(k);
        atomic_ref(l.slot).store(n, std::memory_order_relaxed);   // expect: T4: through an atomic_ref
    }
    NodePtr swap_relaxed(List& l, const NodePtr& n) {
        return l.head.exchange(n, std::memory_order_relaxed);   // expect: T4: an exchange
    }

    // a lambda's store is its body's: the fence after the lambda's call in the enclosing function is not on its path
    void link_in_lambda(List& l, int k) {
        auto link = [&l](int key) {
            NodePtr n = make_tracked<Node>(key);
            l.head.store(n, std::memory_order_relaxed);   // expect: T4: the lambda's own end
        };
        link(k);
        std::atomic_thread_fence(std::memory_order_release);
    }

    // a marked row: the stored object is held by the list for good
    void link_marked(List& l) {
        // rules-lint: ok a fixture of a mark: the list's own node, held by l.slot past the call
        l.head.store(l.slot, std::memory_order_relaxed);   // expect: T4/marked
    }

    // ---- the range builds of the tree, cut: split_list's _build (the hash containers' range constructors) and
    // skip_list's _build (the sorted ones'), each with its fence and without it

    struct SplitBuckets {
        tracked_ptr<Node> slots[64];
    };
    struct Split {
        tracked_ptr<Node> head = make_tracked<Node>(0);
        tracked_ptr<SplitBuckets> buckets = make_tracked<SplitBuckets>();
    };

    // as the tree has it since package 1391: a bucket's dummy held by a local to the fence
    void split_build(Split& s, const int* keys, size_t kept) {
        Node* tail = s.head.get();
        int bucket = 0;
        for (size_t i = 0; i < kept; ++i) {
            int at = keys[i] & 63;
            tracked_ptr<Node> dummy;
            if (at != bucket) {
                dummy = make_tracked<Node>(-at);
                tail->next.store(dummy, std::memory_order_relaxed);
                s.buckets->slots[at] = dummy;
                tail = dummy.get();
                bucket = at;
            }
            tracked_ptr<Node> node = make_tracked<Node>(keys[i]);
            tail->next.store(node, std::memory_order_relaxed);
            tail = node.get();
            std::atomic_thread_fence(std::memory_order_release);
        }
    }

    // the same with its fence taken out: both links listed
    void split_build_unfenced(Split& s, const int* keys, size_t kept) {
        Node* tail = s.head.get();
        int bucket = 0;
        for (size_t i = 0; i < kept; ++i) {
            int at = keys[i] & 63;
            tracked_ptr<Node> dummy;
            if (at != bucket) {
                dummy = make_tracked<Node>(-at);
                tail->next.store(dummy, std::memory_order_relaxed);   // expect: T4: the dummy's link, no fence
                s.buckets->slots[at] = dummy;
                tail = dummy.get();
                bucket = at;
            }
            tracked_ptr<Node> node = make_tracked<Node>(keys[i]);
            tail->next.store(node, std::memory_order_relaxed);   // expect: T4: the node's link, no fence
            tail = node.get();
        }
    }

    constexpr unsigned MaxHeight = 8;
    struct Tower {
        explicit Tower(int k = 0) noexcept
        : key(k) {
        }
        int key;
        atomic<tracked_ptr<Tower>> links[MaxHeight];
    };
    struct Skip {
        tracked_ptr<Tower> head = make_tracked<Tower>();
    };
    atomic<tracked_ptr<Tower>>& link_of(Tower* t, unsigned level) noexcept {
        return t->links[level];
    }

    // as the tree has it: the node's links, then the fence before tails[0] is overwritten
    void skip_build(Skip& s, const int* keys, const unsigned* heights, size_t n) {
        Tower* tails[MaxHeight];
        for (auto& t : tails) {
            t = s.head.get();
        }
        for (size_t i = 0; i < n; ++i) {
            unsigned h = heights[i];
            tracked_ptr<Tower> node = make_tracked<Tower>(keys[i]);
            for (unsigned level = 0; level < h; ++level) {
                link_of(tails[level], level).store(node, std::memory_order_relaxed);
                tails[level] = node.get();
            }
            std::atomic_thread_fence(std::memory_order_release);
        }
    }

    // the same with its fence taken out: listed
    void skip_build_unfenced(Skip& s, const int* keys, const unsigned* heights, size_t n) {
        Tower* tails[MaxHeight];
        for (auto& t : tails) {
            t = s.head.get();
        }
        for (size_t i = 0; i < n; ++i) {
            unsigned h = heights[i];
            tracked_ptr<Tower> node = make_tracked<Tower>(keys[i]);
            for (unsigned level = 0; level < h; ++level) {
                link_of(tails[level], level).store(node, std::memory_order_relaxed);   // expect: T4: no fence after the links
                tails[level] = node.get();
            }
        }
    }
}

// the functions used, so that every body is emitted
void relaxed_stores_fixture(List& l, Split& s, Skip& k, const int* keys, const unsigned* heights, size_t n) {
    link_alone(l, 1);
    link_fenced(l, 1);
    link_then_acq_rel(l, 1);
    link_then_seq_cst(l, 1);
    link_then_assign(l, 1);
    link_then_clear(l, 1);
    link_then_free_fetch(l, 1);
    link_then_free_exchange(l, 1);
    link_then_free_store(l, 1);
    link_then_throwing(l, 1);
    link_try_handler(l, 1);
    link_then_constructor(l, 1);
    link_then_new(l, 1);
    link_then_quiet(l, 1);
    link_temporary(l, 1);
    link_converted(l, 1);
    links_fenced_after(l, 2);
    link_then_increment(l, 1);
    link_one_path(l, 1, true);
    link_acquire_fence(l, 1);
    link_then_release(l, 1);
    links_fenced_each(l, 2);
    links_fenced_next(l, 2);
    link_return_before(l, 1);
    link_throw_before(l, 1);
    link_then_call(l, 1);
    push_acquire(l, 1);
    push_seq_cst(l, 1);
    push_release(l, 1);
    clear_relaxed(l);
    store_with(l, l.slot, std::memory_order_relaxed);
    slot_ref(l, 1);
    (void)swap_relaxed(l, l.slot);
    link_in_lambda(l, 1);
    link_marked(l);
    split_build(s, keys, n);
    split_build_unfenced(s, keys, n);
    skip_build(k, keys, heights, n);
    skip_build_unfenced(k, keys, heights, n);
}
