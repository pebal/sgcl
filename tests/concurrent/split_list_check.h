//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The start, the slots and the structure of a split list (detail/split_list.h),
// read and set up by name: the friend split_list.h declares for the tests
// (tests/concurrent/split_list_start.cpp) and the fuzz harness
// (tests/concurrent/fuzz/concurrent_fuzz.cpp). consistent() is the model
// check of DESIGN 800 and 864: the invariants a quiet list keeps after any
// sequence of operations, once the dead dummies not yet passed are taken
// out (retire_now).
#pragma once

#include <sgcl/concurrent/detail/split_list.h>

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::concurrent::detail {
    struct SplitListCheck {
        // The bucket the start word names
        template<class Traits>
        static size_t start(const SplitList<Traits>& l) {
            return size_t(l._counters->start.load() & SplitList<Traits>::StartBucket);
        }

        // Whether the start word carries a flag (Claimed or Moved)
        template<class Traits>
        static bool start_flagged(const SplitList<Traits>& l) {
            return (l._counters->start.load() & ~SplitList<Traits>::StartBucket) != 0;
        }

        // Whether the newest array has a dummy in the bucket's slot
        template<class Traits>
        static bool slot_set(const SplitList<Traits>& l, size_t bucket) {
            return bool(l._buckets.load()->slots[bucket]);
        }

        // Whether the newest array's slot of the bucket holds a dummy that
        // is marked (retired, the slot not yet released or re-made)
        template<class Traits>
        static bool slot_marked(const SplitList<Traits>& l, size_t bucket) {
            auto d = l._buckets.load()->slots[bucket];
            return d && SplitList<Traits>::_marked(d.get());
        }

        // The split list of a weak container (detail/concurrent_weak_table.h:
        // a public base of weak_map and weak_set)
        template<class K, class T>
        static T& table(ConcurrentWeakTable<K, T>& w) {
            return w._table;
        }

        // The newest array, held
        template<class Traits>
        static auto array(const SplitList<Traits>& l) {
            return l._buckets.load();
        }

        // The dead mask a step through `array` reads now (_step_mask): kept
        // by a test to replay a step that read it before a doubling
        template<class Traits>
        static uint64_t step_mask(const SplitList<Traits>&, const tracked_ptr<typename SplitList<Traits>::Buckets>& array) {
            return SplitList<Traits>::_step_mask(array.get());
        }

        // The retiring pass of a step through `array` with `mask`, from the
        // head to the end (_retire_through): a step that read its mask
        // before a doubling's publish and walks after it
        template<class Traits>
        static void retire_through(SplitList<Traits>& l, const tracked_ptr<typename SplitList<Traits>::Buckets>& array, uint64_t mask) {
            using L = SplitList<Traits>;
            L::_retire_through(*array, l._head, tracked_ptr<typename L::NodeBase>(), mask);
        }

        // The slots of the newest array
        template<class Traits>
        static size_t slots(const SplitList<Traits>& l) {
            return l._buckets.load()->slots.size();
        }

        // Whether a doubling holds the flag
        template<class Traits>
        static bool growing(const SplitList<Traits>& l) {
            return l._counters->growing.load();
        }

        // The fewest buckets in use the erasures leave
        template<class Traits>
        static size_t floor(const SplitList<Traits>& l) {
            return l._counters->floor.load();
        }

        // The floor set by hand: raised, it holds the buckets in use where
        // they are through erasures
        template<class Traits>
        static void set_floor(SplitList<Traits>& l, size_t f) {
            l._counters->floor.store(f);
        }

        // The buckets in use of the newest array (bucket_count())
        template<class Traits>
        static size_t used(const SplitList<Traits>& l) {
            return l._buckets.load()->used.load();
        }

        // The buckets in use set by hand (a power of two between the floor
        // and the slots)
        template<class Traits>
        static void set_used(SplitList<Traits>& l, size_t u) {
            l._buckets.load()->used.store(u);
        }

        // The race the comment of Buckets names, by hand: the array
        // doubled (the slots copied), and `f` run as by a thread that had
        // loaded the array before the doubling, so that the dummy of a
        // bucket it uses first is made in the old array only
        template<class Traits, class F>
        static void with_the_array_before_a_doubling(SplitList<Traits>& l, F f) {
            auto old = l._buckets.load();
            l._grow(old);
            auto grown = l._buckets.load();
            l._buckets.store(old);
            f();
            l._buckets.store(grown);
        }

        // An insertion as by a straggler: a thread that loaded the array
        // `b` before a doubling published a newer one, and makes its
        // bucket's dummy in `b` (the step of _insert with the array given,
        // the bucket of `b`'s own count). Returns whether the search from
        // `b`'s dummy answered Retired (the dummy had been retired), so
        // that the key went in through the bucket's dummy made fresh
        template<class Traits>
        static bool insert_via(SplitList<Traits>& l, tracked_ptr<typename SplitList<Traits>::Buckets> b, typename SplitList<Traits>::value_type value) {
            using L = SplitList<Traits>;
            using NodeBase = typename L::NodeBase;
            const size_t hash = l._hash(Traits::key(value));
            const uint64_t skey = L::_element_key(hash);
            const size_t used = b->used.load();
            const size_t bucket = hash & (used - 1);
            tracked_ptr<NodeBase> node = L::_make_node(std::move(value));
            tracked_ptr<NodeBase> start = l._bucket(*b, bucket);
            bool retired = false;
            for (;;) {
                tracked_ptr<NodeBase> pred, curr;
                const typename L::Hit hit = L::_find(*b, &l._equal, start, skey, &L::_key(node.get()), pred, curr, L::_dead_mask(used));
                if (hit == L::Hit::Found) {
                    return retired;   // the key is there: as insert, nothing
                }
                if (hit == L::Hit::Retired) {
                    retired = true;
                    start = l._make_bucket(*b, bucket, start);
                    continue;
                }
                node->skey = skey;
                node->next.store(curr, std::memory_order_relaxed);
                if (pred->next.compare_exchange_strong(curr, node, std::memory_order_seq_cst, std::memory_order_relaxed)) {
                    l._count(1, *b, used);
                    l._lower_start(bucket);
                    return retired;
                }
            }
        }

        // The bucket's dummy made, or re-made when its slot holds one
        // retired, as the first use of a bucket makes it (_make_bucket, on
        // the newest array): for two threads reviving one bucket at once
        template<class Traits>
        static void make_bucket(SplitList<Traits>& l, size_t bucket) {
            auto b = l._buckets.load();
            (void)l._make_bucket(*b, bucket, atomic_ref(b->slots[bucket]).load());
        }

        // The dummy in the bucket's slot of the newest array marked by
        // hand, as a retirement marks it, without the unlink and the
        // release: a search from it answers Retired, a walk from it
        // follows its frozen link (for _advance's give-up and the re-make
        // of a lookup's start); the bucket is in use again after the next
        // operation on it re-makes the dummy
        template<class Traits>
        static void mark_dummy(SplitList<Traits>& l, size_t bucket) {
            using L = SplitList<Traits>;
            auto b = l._buckets.load();
            auto dummy = b->slots[bucket];
            auto succ = dummy->next.load();
            dummy->next.store(L::_make_marker(succ));
        }

        // The dummy of the start's bucket, folded into the buckets in use,
        // marked by hand
        template<class Traits>
        static void mark_start_dummy(SplitList<Traits>& l) {
            auto b = l._buckets.load();
            mark_dummy(l, start(l) & (b->used.load() - 1));
        }

        // _advance called on the start's dummy, as a walk past AdvanceAfter
        // dummies calls it
        template<class Traits>
        static void advance(const SplitList<Traits>& l) {
            auto b = l._buckets.load();
            const uint64_t start = l._counters->start.load();
            auto from = b->slots[size_t(start & SplitList<Traits>::StartBucket) & (b->used.load() - 1)];
            l._advance(start, from.get());
        }

        // Every dead dummy taken out of the list now, and every marked node
        // unlinked: one retiring search from the head to the end with the
        // mask of `used` (the count of the newest array by default; a
        // smaller count given is the pass of a thread with a stale count,
        // which retires the dummies of buckets back in use, whose next use
        // re-makes them). Returns how many dummies left
        template<class Traits>
        static size_t retire_now(SplitList<Traits>& l, size_t as_if_used = 0) {
            using L = SplitList<Traits>;
            using NodeBase = typename L::NodeBase;
            auto b = l._buckets.load();
            const size_t before = dummies(l);
            tracked_ptr<NodeBase> pred, curr;
            (void)L::_find(*b, nullptr, l._head, ~uint64_t(0), (const typename L::Key*)nullptr, pred, curr, L::_dead_mask(as_if_used ? as_if_used : b->used.load()));
            return before - dummies(l);
        }

        // The nodes reachable from the head, markers and marked nodes
        // excluded: what a full walk passes
        template<class Traits>
        static size_t nodes(const SplitList<Traits>& l) {
            using L = SplitList<Traits>;
            size_t n = 0;
            for (auto curr = l._head->next.load(); curr; curr = curr->next.load()) {
                if (curr->kind != L::Marker && !L::_marked(curr.get())) {
                    ++n;
                }
            }
            return n;
        }

        // The marked nodes reachable from the head, unlinked by nothing:
        // what an erasure left in the list when its search for the node
        // started past it (a bucket the node's hash does not choose)
        template<class Traits>
        static size_t marked(const SplitList<Traits>& l) {
            using L = SplitList<Traits>;
            size_t n = 0;
            for (auto curr = l._head->next.load(); curr; curr = curr->next.load()) {
                n += curr->kind != L::Marker && L::_marked(curr.get());
            }
            return n;
        }

        // Whether the hash each element reachable from the head was placed
        // with, as an erasure by its place reads it (_placed_hash: the split
        // key reversed), is its key's hash now but for the top bit, which
        // the split key does not keep, and gives back the node's split key
        template<class Traits>
        static bool placed_hashes_agree(const SplitList<Traits>& l) {
            using L = SplitList<Traits>;
            constexpr size_t top = ~(~size_t(0) >> 1);
            for (auto curr = l._head->next.load(); curr; curr = curr->next.load()) {
                if (curr->kind != L::Element) {
                    continue;
                }
                const size_t placed = L::_placed_hash(curr.get());
                if ((placed | top) != (l._hash(L::_key(curr.get())) | top) || L::_element_key(placed) != curr->skey) {
                    return false;
                }
            }
            return true;
        }

        // The elements reachable from the head whose split key is the one
        // before them: keys of one hash, which the list tells apart by its
        // equality (a weak table's distinct objects of addresses under 16
        // bytes apart, or a dead entry and the object that took its slot)
        template<class Traits>
        static size_t ties(const SplitList<Traits>& l) {
            using L = SplitList<Traits>;
            size_t n = 0;
            uint64_t prev = 0;
            for (auto curr = l._head->next.load(); curr; curr = curr->next.load()) {
                if (curr->kind == L::Element) {
                    n += curr->skey == prev;
                    prev = curr->skey;
                }
            }
            return n;
        }

        // The other elements of the key's split key (keys of its hash the
        // list tells apart by equality), all or only a weak table's dead
        // ones (dead_key): a walk from the key's bucket to the end of its
        // split key, the work of a lookup
        template<class Traits, class K>
        static size_t beside(const SplitList<Traits>& l, const K& key, bool dead_only) {
            using L = SplitList<Traits>;
            auto b = l._buckets.load();
            const size_t hash = l._hash(key);
            const uint64_t skey = L::_element_key(hash);
            size_t i = hash & (b->used.load() - 1);
            auto d = l._bucket_or_parent(*b, i);
            size_t n = 0;
            for (auto curr = d->next.load(); curr; curr = curr->next.load()) {
                if (curr->kind == L::Marker) {
                    continue;
                }
                if (curr->skey > skey) {
                    break;
                }
                if (curr->kind == L::Element && curr->skey == skey && !L::_marked(curr.get()) && !l._equal(L::_key(curr.get()), key)) {
                    n += !dead_only || dead_key(L::_key(curr.get()));
                }
            }
            return n;
        }

        // A second node of a key the list holds, linked by hand right after
        // the first, as no operation links one: what consistent() must
        // refuse; false when the list holds no element of that key
        template<class Traits>
        static bool link_duplicate(SplitList<Traits>& l, typename SplitList<Traits>::value_type value) {
            using L = SplitList<Traits>;
            using NodeBase = typename L::NodeBase;
            tracked_ptr<NodeBase> node = L::_make_node(std::move(value));
            for (auto curr = l._head->next.load(); curr; curr = curr->next.load()) {
                if (curr->kind == L::Element && l._equal(L::_key(curr.get()), L::_key(node.get()))) {
                    node->skey = curr->skey;
                    node->next.store(curr->next.load(), std::memory_order_relaxed);
                    curr->next.store(node);
                    return true;
                }
            }
            return false;
        }

        // A key a weak table holds for an object that died: a weak pointer,
        // or an entry with one (intern's), expired; two such keys of one
        // address compare equal (DESIGN 1380), each entered while alive
        template<class K>
        static bool dead_key(const K& key) noexcept {
            if constexpr (requires { { key.expired() } -> std::convertible_to<bool>; }) {
                return key.expired();
            } else if constexpr (requires { { key.weak.expired() } -> std::convertible_to<bool>; }) {
                return key.weak.expired();
            } else {
                return false;
            }
        }

        // The unmarked dummies reachable from the head, the head excluded
        template<class Traits>
        static size_t dummies(const SplitList<Traits>& l) {
            using L = SplitList<Traits>;
            size_t n = 0;
            for (auto curr = l._head->next.load(); curr; curr = curr->next.load()) {
                if (curr->kind == L::Dummy && !L::_marked(curr.get())) {
                    ++n;
                }
            }
            return n;
        }

        // The nodes a search for the key passes, from its bucket's dummy
        // under the buckets in use (or the nearest ancestor's whose slot is
        // set: the walk is only longer) to the key's place, every node on
        // the way counted, markers too: the work of an erasure or an
        // insertion of that key, without doing it
        template<class Traits, class K>
        static size_t passed_by_find(const SplitList<Traits>& l, const K& key) {
            using L = SplitList<Traits>;
            auto b = l._buckets.load();
            const size_t hash = l._hash(key);
            const uint64_t skey = L::_element_key(hash);
            size_t i = hash & (b->used.load() - 1);
            auto d = l._bucket_or_parent(*b, i);
            size_t n = 0;
            for (auto curr = d->next.load(); curr; curr = curr->next.load()) {
                ++n;
                if (curr->kind != L::Marker && curr->skey > skey) {
                    break;
                }
            }
            return n;
        }

        // The unmarked dummies in the list that the newest array does not
        // hold in a slot (a bucket it lacks, or another dummy in the
        // bucket's slot): a straggler's leaves one until a pass retires it
        template<class Traits>
        static size_t strays(const SplitList<Traits>& l) {
            using L = SplitList<Traits>;
            auto b = l._buckets.load();
            size_t n = 0;
            for (auto curr = l._head->next.load(); curr; curr = curr->next.load()) {
                if (curr->kind == L::Dummy && !L::_marked(curr.get())) {
                    const size_t bucket = size_t(L::_reverse(curr->skey));
                    if (bucket >= b->slots.size() || b->slots[bucket] != curr) {
                        ++n;
                    }
                }
            }
            return n;
        }

        // The invariants of a quiet list (the threads joined), DESIGN 800
        // and 864, once retire_now has taken out the dead dummies the
        // operations had not yet passed (a quiet list may hold them; their
        // leaving is the passers' work, checked by the tests of it):
        //  1. the list from the head is increasing in split key, dummies'
        //     keys even, elements' odd; strictly but for elements of one
        //     split key (keys of one hash), no two of which are equal by
        //     the list's equality unless both are a weak table's dead keys
        //     (two expired weak pointers of one address compare equal,
        //     each entered while its object lived); a run of one split key
        //     is compared pair by pair, its length the keys of one hash;
        //  2. every dummy's bucket is below the buckets in use and that
        //     bucket's slot holds it; slot 0 holds the head; every
        //     non-null slot holds the dummy of its bucket, which the walk
        //     from the head reaches, and every slot at or above the
        //     buckets in use is null; every element lies after the dummy
        //     of its bucket;
        //  3. no marked node and no marker is reachable from the head;
        //  4. no element's split key is below the start bucket's dummy
        //     key; the start word carries no flag;
        //  5. the buckets in use are the floor at least, the slots at
        //     most, and at most the floor or four times the elements plus
        //     the lowering's lag: an erasure looks at the load once a
        //     stripe's count lands on a multiple of the interval (16, or
        //     the buckets in use / 128 when more), so `lag_stripes`
        //     stripes may each be an interval short of their look (one for
        //     a single thread, 16 after threads);
        //  7. the dummies in the list are exactly the non-null slots;
        //     size() is the elements in the list.
        // The text of the first invariant broken, empty when all hold
        template<class Traits>
        static std::string consistent(const SplitList<Traits>& l, size_t lag_stripes = 1) {
            using L = SplitList<Traits>;
            using NodeBase = typename L::NodeBase;
            retire_now(const_cast<SplitList<Traits>&>(l));
            auto b = l._buckets.load();
            const size_t slots = b->slots.size();
            const size_t used = b->used.load();
            const size_t floor = l._counters->floor.load();
            const uint64_t start = l._counters->start.load();
            if (start & ~L::StartBucket) {
                return "the start word carries a flag";
            }
            if (used < 2 || !std::has_single_bit(used) || used > slots) {
                return "the buckets in use, " + std::to_string(used) + ", are not a power of two within the " + std::to_string(slots) + " slots";
            }
            const uint64_t start_key = L::_reverse(start & L::StartBucket);
            if (b->slots[0] != l._head) {
                return "slot 0 is not the head";
            }
            std::vector<char> seen(slots, 0);
            seen[0] = 1;
            uint64_t prev = 0;
            bool first = true;
            size_t dummies = 0;
            size_t elements = 0;
            tracked_ptr<NodeBase> run;   // the first element of the current split key
            for (tracked_ptr<NodeBase> curr = l._head; curr;) {
                if (curr->kind == L::Marker) {
                    return "a marker is reachable from the head";
                }
                tracked_ptr<NodeBase> next = curr->next.load();
                if (next && next->kind == L::Marker) {
                    return std::string("a marked ") + (curr->kind == L::Dummy ? "dummy" : "element") + " is reachable from the head, split key " + std::to_string(curr->skey);
                }
                if (!first && curr->skey < prev) {
                    return "split keys decreasing at " + std::to_string(curr->skey);
                }
                if (!first && curr->skey == prev) {
                    if (curr->kind != L::Element) {   // an odd key is an element's, so the one before is an element too
                        return "two dummies of split key " + std::to_string(curr->skey);
                    }
                    for (tracked_ptr<NodeBase> r = run; r != curr; r = r->next.load()) {
                        const auto& a = L::_key(r.get());
                        const auto& c = L::_key(curr.get());
                        if (l._equal(a, c) && !(dead_key(a) && dead_key(c))) {
                            return "two elements of one key at split key " + std::to_string(curr->skey);
                        }
                    }
                } else {
                    run = curr;
                }
                if (curr->kind == L::Dummy) {
                    if (curr->skey & 1) {
                        return "a dummy with an odd split key";
                    }
                    const size_t bucket = size_t(L::_reverse(curr->skey));
                    if (bucket >= used) {
                        return "a dummy of bucket " + std::to_string(bucket) + " with " + std::to_string(used) + " buckets in use";
                    }
                    if (b->slots[bucket] != curr) {
                        return "the dummy of bucket " + std::to_string(bucket) + " is not in its slot";
                    }
                    seen[bucket] = 1;
                    dummies += bucket != 0;   // the head is slot 0's, counted with neither
                } else {
                    if (!(curr->skey & 1)) {
                        return "an element with an even split key";
                    }
                    if (curr->skey < start_key) {
                        return "an element before the start's bucket";
                    }
                    size_t bucket = l._hash(L::_key(curr.get())) & (used - 1);
                    while (bucket != 0 && !b->slots[bucket]) {   // a bucket without a dummy yet: its elements follow the nearest ancestor's
                        bucket = L::_parent(bucket);
                    }
                    if (!seen[bucket]) {
                        return "an element of bucket " + std::to_string(bucket) + " before its dummy";
                    }
                    ++elements;
                }
                prev = curr->skey;
                first = false;
                curr = next;
            }
            size_t set = 0;
            for (size_t j = 1; j < slots; ++j) {
                if (b->slots[j]) {
                    ++set;
                    if (j >= used) {
                        return "slot " + std::to_string(j) + " holds a dummy with " + std::to_string(used) + " buckets in use";
                    }
                    if (!seen[j]) {
                        return "the dummy in slot " + std::to_string(j) + " is not reached from the head";
                    }
                    if (L::_reverse(b->slots[j]->skey) != j) {
                        return "slot " + std::to_string(j) + " holds another bucket's dummy";
                    }
                }
            }
            if (set != dummies) {
                return "dummies in the list (" + std::to_string(dummies) + ") and non-null slots (" + std::to_string(set) + ") differ";
            }
            const size_t size = l.size();
            if (size != elements) {
                return "size() " + std::to_string(size) + " against " + std::to_string(elements) + " elements in the list";
            }
            if (used < floor && floor <= slots) {
                return "fewer buckets in use than the floor";
            }
            if constexpr (Traits::buckets_follow_the_elements) {
                const size_t interval = std::max<size_t>(16, used / 128);
                if (used > std::max(floor, 4 * (size + lag_stripes * interval))) {
                    return std::to_string(used) + " buckets in use for " + std::to_string(size) + " elements: the lowering is late";
                }
            }
            return {};
        }
    };
}
