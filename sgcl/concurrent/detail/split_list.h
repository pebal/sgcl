//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/concurrent/detail/pair_of_key.h>
#include <sgcl/concurrent/detail/thread_state.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/detail/transparent.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::concurrent::detail {
    using namespace sgcl::detail;

    struct SplitListCheck;   // the start, the slots and the structure of a list, for the tests (tests/concurrent/split_list_check.h)

    template<class Key, class T, class Hash, class KeyEqual>
    struct ConcurrentMapTraits {
        using key_type = Key;
        using value_type = pair<const Key, T>;
        using hasher = Hash;
        using key_equal = KeyEqual;
        static constexpr bool const_iterators = false;
        static constexpr bool buckets_follow_the_elements = true;

        template<class P>
        static constexpr bool carries_key = PairOfKey<P, Key>;

        template<class P>
        SGCL_INLINE_HOT static const auto& key(const P& p) noexcept {
            return p.first;
        }
    };

    // BucketsFollow: whether the buckets in use fall with the elements
    // (SplitList: _lower_used), which retires the dummies of the buckets
    // given up and so lets a slot of the array be released and filled
    // again; false for a table whose slots must stay write-once, so that
    // its lookup may read a slot without the hazard pointer of an atomic
    // load (intern's _search_with, DESIGN 864): its dummies stay after a
    // peak as before DESIGN 800
    template<class Key, class Hash, class KeyEqual, bool BucketsFollow = true>
    struct ConcurrentSetTraits {
        using key_type = Key;
        using value_type = Key;
        using hasher = Hash;
        using key_equal = KeyEqual;
        static constexpr bool const_iterators = true;
        static constexpr bool buckets_follow_the_elements = BucketsFollow;

        template<class P>
        static constexpr bool carries_key = std::is_same_v<P, Key>;

        template<class K>
        SGCL_INLINE_HOT static const K& key(const K& k) noexcept {
            return k;
        }
    };

    // The hash table under map and set (map.h has the account of the
    // algorithm): the split-ordered list of Shalev and Shavit, one
    // lock-free sorted list holding every element, ordered by the bit
    // reversal of the hash, with an array of buckets that point into it at
    // dummy nodes. The array doubles when the elements outnumber the
    // buckets and never shrinks; the buckets in use are a count beside it
    // (Buckets::used, DESIGN 864), raised with the array and lowered by the
    // erasure that finds the elements below a quarter of them, one word.
    // A dummy of a bucket no longer in use is dead: it leaves the list the
    // way an erased element does, marked and unlinked, its slot released,
    // by the next insertion, erasure or traversal that passes it (_retire),
    // and a bucket back in use gets a fresh dummy on its first use
    // (_make_bucket); no node ever moves and no erasure walks the list.
    template<class Traits>
    class SplitList {
    public:
        using key_type = typename Traits::key_type;
        using value_type = typename Traits::value_type;
        using hasher = typename Traits::hasher;
        using key_equal = typename Traits::key_equal;
        using size_type = size_t;
        using difference_type = ptrdiff_t;

    protected:
        using Key = key_type;
        using Value = value_type;

    private:
        // The first words of every node: the link, the split-order key
        // (the bit reversal of the hash with the low bit set for an
        // element, of the bucket's number with it clear for a bucket's
        // dummy node), and what the node is. A marker is a node of its
        // own linked after the node it marks, holding what followed.
        enum Kind : uint8_t { Element, Dummy, Marker };

        struct NodeBase {
            SGCL_INLINE_HOT NodeBase(uint64_t k, Kind what) noexcept
            : skey(k)
            , kind(what) {
            }

            SGCL_INLINE_HOT NodeBase(tracked_ptr<NodeBase> succ) noexcept   // a marker
            : next(succ)
            , skey(0)
            , kind(Marker) {
            }

            atomic<tracked_ptr<NodeBase>> next;
            uint64_t skey;   // set before the node is published
            const Kind kind;
            unsigned char _pad[7] = {};
        };
        static_assert(sizeof(NodeBase) == 24);

        struct Node : NodeBase {
            template<class... A>
            SGCL_INLINE_HOT explicit Node(uint64_t k, A&&... a) noexcept(std::is_nothrow_constructible_v<Value, A...>)
            : NodeBase(k, Element)
            , value(std::forward<A>(a)...) {
            }

            Value value;
        };

        // A bucket's dummy node, the head among them: a type of its own,
        // so that the dummies lie on pages of their own, apart from the
        // markers, which die young. The dummies of the buckets given up
        // after a peak are retired one by one as the operations pass them
        // (_retire), and a page of dummies goes back to the heap once all
        // of them are dead, which a marker of an erasure lying among them,
        // kept by a late iterator, would prevent (DESIGN 198, 800)
        struct DummyNode : NodeBase {
            SGCL_INLINE_HOT explicit DummyNode(uint64_t k) noexcept
            : NodeBase(k, Dummy) {
            }
        };
        static_assert(sizeof(DummyNode) == sizeof(NodeBase));

        // The bucket array: a managed buffer of links to the dummies, the
        // slot of bucket 0 the head of the list, and the count of the
        // buckets in use, `used`: a power of two between the floor and the
        // slots, which every operation reads once at its entry and hashes
        // into (`hash & (used - 1)`). The array is replaced by one twice as
        // long when the elements outnumber the buckets in use and the
        // count has reached the slots (_grow); the old one is garbage once
        // nothing walks it, and marked `replaced` by the doubling just
        // before the next one is published, so that a step through it (an
        // iterator from before the doubling) retires nothing (_step_mask). The count is raised
        // to the slots by the doubling, doubled by an insertion's look
        // while it is below the slots, and lowered by an erasure's look
        // when the elements fall below a quarter of it (_count); a bucket
        // at or above it is out of use, its dummy dead. The count of an
        // old array is left as it was (an operation that read the array
        // before the doubling hashes into it and indexes its slots), and
        // only the steps read the flag. A slot goes from null to a dummy already
        // linked (_make_bucket, the copy of _grow, the constructors before
        // the array is published), back to null when the dummy is retired
        // (_release_slot), and to a fresh dummy when the bucket is in use
        // again: so a slot is read with the hazard pointer of an atomic
        // load, which keeps the dummy for the reader once the slot has let
        // go of it (_bucket); a table whose buckets never fall keeps its
        // slots write-once and reads them plainly (_search_with). The count
        // lives beside the slots rather than in Counters so that an
        // iterator, which may outlive the list, reads it from the array it
        // holds (Iterator: the dead dummies its steps pass) and so that a
        // lookup reads no line but the array's. A dummy a thread makes in
        // an older array after a doubling (a straggler's) is adopted into
        // the newest array's slot of its bucket when that slot is still
        // empty (_adopt), else it is a stray of the list until a pass
        // retires it as dead or a lookup takes it for the slot.
        struct Buckets {
            SGCL_INLINE_HOT explicit Buckets(size_type n) noexcept
            : slots(n)
            , used(n) {
            }

            dynamic_array<tracked_ptr<NodeBase>> slots;
            atomic<size_type> used;
            atomic<bool> replaced = {false};   // set by the doubling that publishes the next array, before the publish (_grow): a step through this one retires nothing (_step_mask)
        };

        // The count of the elements, striped over cache lines so that the
        // threads do not fight over one word (Java's LongAdder): a thread
        // adds to its own stripe, size() sums them. A managed object of its
        // own, 17 lines of config::cache_line_size (2176 bytes with lines of
        // 128): a multiple of the line, so that in its page every object,
        // and every cell in it, starts on a line of its own. Managed, not
        // plain (RULES 3.2, DESIGN 681, 1008): a list in a managed object
        // the collector destroys kept 2176 bytes of malloc memory until the
        // sweep, which the collector's trigger does not count (400 000 maps
        // of one key made and let go of peaked at 205-295 MB of RSS, 37-43
        // MB with the counters managed); the hot paths read it through the
        // word as they read the plain pointer
        static constexpr unsigned Stripes = 16;

        struct Counters {
            struct Cell {
                atomic<long> n = {0};
                unsigned char _pad[config::cache_line_size - sizeof(atomic<long>)] = {};
            };

            Cell cell[Stripes];
            atomic<bool> growing = {false};    // one thread doubles the array at a time; the others go on
            atomic<uint64_t> start = {0};      // where begin() walks from (_first): written rarely, read by every insertion
            atomic<size_type> floor = {0};     // the fewest buckets in use the erasures leave: the constructor's count, raised by reserve
            unsigned char _pad[config::cache_line_size - 3 * sizeof(atomic<uint64_t>)] = {};
        };
        static_assert(sizeof(Counters) == (Stripes + 1) * config::cache_line_size, "the counters are whole lines");

        // The word of Counters::start: the bucket whose dummy begin() and
        // empty() walk from, no element with a split key below that
        // bucket's dummy key (_first; stated on keys, the same whatever
        // the count of the buckets in use), and two flags of an advance
        // under way: Claimed, a walk checking that nothing came in before
        // the dummy it wants to move to (_advance); Moved, an insertion
        // before the start or during the check, which voids the check
        // (_lower_start)
        static constexpr uint64_t StartClaimed = uint64_t(1) << 63;
        static constexpr uint64_t StartMoved = uint64_t(1) << 62;
        static constexpr uint64_t StartBucket = StartMoved - 1;

        // The dummies a walk passes before it moves the start up: below
        // it the walk is the cost of a few elements, the start is left
        // where it is and written by nobody. Fewer than the floor's 16
        // buckets have (15), so that a walk from the head of a map at the
        // floor moves the start to the last dummy, and empty() of a map
        // emptied after a peak costs a load after the first call (9.6 ns,
        // Go's sync.Map 8.3); at 16 the walk over the floor's 15 dummies
        // stayed in every call (83 ns), and the floor at 8 gained a fifth
        // of a churn round while a map of 9 to 16 elements lost its
        // buckets to a lowering (DESIGN 800)
        static constexpr size_t AdvanceAfter = 8;

        // The dead dummies a lookup passes before it takes them out: a
        // lookup writes nothing of the table but the dummy of a bucket
        // without one (or whose dummy was retired), and after its walk has
        // answered, when it passed this many
        // dead dummies of the buckets merged into its own, one retiring
        // pass over the same nodes (_retire_passed), each dead dummy paid
        // once by whoever passes it, so a program that only looks up after
        // its elements fell does not walk them for ever (DESIGN 864)
        static constexpr size_t RetireAfter = 8;

        static constexpr size_type InitialBuckets = 16;

        // The most buckets an array is made of: the largest power of two
        // of slots within the bytes of an address space. A count past it
        // is taken as it, an array the heap refuses, so that the program
        // ends as at any refused managed allocation (DESIGN 356): rounded
        // up as it is, its power of two would be undefined
        static constexpr size_type MaxBuckets = std::bit_floor(size_type(PTRDIFF_MAX) / sizeof(tracked_ptr<NodeBase>));
        static_assert(MaxBuckets - 1 <= StartBucket, "a bucket's number fits the start word beside its flags");

        // The answer of a search (_find): the node of the split key found;
        // none; or the dummy the search started from retired meanwhile
        // (its link a marker), on which the caller takes the bucket's
        // dummy again, made fresh (_make_bucket)
        enum class Hit : uint8_t { Absent, Found, Retired };

        // The masks of a walk: a walk that retires the dead dummies it
        // meets carries the dead mask of the count it read (_dead_mask);
        // NoRetire is the re-walk of _advance, which retires nothing; Lazy
        // is the walk from the head, which reads the count only when it
        // meets a dummy (a map at the head's path with its first element
        // right after the head pays no load; a real mask is never ~0,
        // since the count is 2 at least)
        static constexpr uint64_t NoRetire = 0;
        static constexpr uint64_t LazyMask = ~uint64_t(0);

        // The bits of a word in reverse order: one instruction where the
        // compiler has it (rbit on arm64), six swaps elsewhere
        static uint64_t _reverse(uint64_t x) noexcept {
#if defined(__has_builtin)
#if __has_builtin(__builtin_bitreverse64)
            return __builtin_bitreverse64(x);
#endif
#endif
            x = ((x >> 1) & 0x5555555555555555ull) | ((x & 0x5555555555555555ull) << 1);
            x = ((x >> 2) & 0x3333333333333333ull) | ((x & 0x3333333333333333ull) << 2);
            x = ((x >> 4) & 0x0F0F0F0F0F0F0F0Full) | ((x & 0x0F0F0F0F0F0F0F0Full) << 4);
            x = ((x >> 8) & 0x00FF00FF00FF00FFull) | ((x & 0x00FF00FF00FF00FFull) << 8);
            x = ((x >> 16) & 0x0000FFFF0000FFFFull) | ((x & 0x0000FFFF0000FFFFull) << 16);
            return (x >> 32) | (x << 32);
        }

        SGCL_INLINE_HOT static uint64_t _element_key(size_t hash) noexcept {
            return _reverse(uint64_t(hash)) | 1;
        }

        SGCL_INLINE_HOT static uint64_t _dummy_key(size_type bucket) noexcept {
            return _reverse(uint64_t(bucket));
        }

        // The dead mask of a count of the buckets in use, a power of two
        // 2^k: a dummy of bucket b is dead iff b >= 2^k, and its split
        // key, the reversal of b, says so without a division: b has a bit
        // at k or above iff the key has one in its low 64 - k bits
        SGCL_INLINE_HOT static uint64_t _dead_mask(size_type used) noexcept {
            assert(used >= 2 && std::has_single_bit(used));
            return ~uint64_t(0) >> std::countr_zero(uint64_t(used));
        }

        // The bucket that a bucket's dummy is inserted after: the number
        // with its highest bit cleared
        SGCL_INLINE_HOT static size_type _parent(size_type bucket) noexcept {
            assert(bucket != 0);
            return bucket & ~(size_type(1) << (std::bit_width(bucket) - 1));
        }

        SGCL_INLINE_HOT static value_type& _value(NodeBase* node) noexcept {
            assert(node->kind == Element);
            return reinterpret_cast<value_type&>(static_cast<Node*>(node)->value);
        }

        SGCL_INLINE_HOT static const Key& _key(NodeBase* node) noexcept {
            return Traits::key(_value(node));
        }

        // The hash an element was placed with, as far as the list reads it:
        // its split key reversed, every bit of the hash but the top one,
        // which the element's mark (the split key's low bit) took. Nothing
        // reads that bit: a bucket is the hash's low bits under a count of
        // MaxBuckets at most, and the split key made from it is the node's
        // own. So an erasure of a node by its place (an iterator's, clear's,
        // the sweeps of the weak containers) hashes no key: the key of a
        // weak container, its weak pointer, is hashed by the address its
        // cell keeps, another object's line (concurrent_weak_table.h)
        static_assert(MaxBuckets <= (size_type(1) << 63), "a bucket is the low bits of a hash without its top one");
        SGCL_INLINE_HOT static size_t _placed_hash(const NodeBase* node) noexcept {
            assert(node->kind == Element);
            return size_t(_reverse(node->skey));
        }

        // Whether a node's own link is a marker: an erased element, or a
        // dummy retired
        SGCL_INLINE_HOT static bool _marked(const NodeBase* node) noexcept {
            tracked_ptr<NodeBase> link = node->next.load(std::memory_order_acquire);
            return link && link->kind == Marker;
        }

        // The first element after `node` on the list, or null: what an
        // iterator steps to; markers lead on, dummies and marked nodes are
        // passed, and a dummy dead under `mask` sets `dead`, for the pass
        // that takes the dead ones out after (_step). An element's key is
        // odd, a dummy's even; a marker never reaches the parity test
        static tracked_ptr<NodeBase> _next_live(NodeBase* node, uint64_t mask, bool& dead) noexcept {
            tracked_ptr<NodeBase> curr = node->next.load(std::memory_order_acquire);
            for (;;) {
                if (!curr) {
                    return curr;
                }
                if (curr->kind == Marker) {
                    curr = curr->next.load(std::memory_order_acquire);
                    continue;
                }
                tracked_ptr<NodeBase> succ = curr->next.load(std::memory_order_acquire);
                if (succ && succ->kind == Marker) {   // an erased element, or a dummy retired
                    curr = succ->next.load(std::memory_order_acquire);
                    continue;
                }
                if (!(curr->skey & 1)) {   // a dummy
                    dead |= (curr->skey & mask) != 0;
                    curr = succ;
                    continue;
                }
                return curr;
            }
        }

        // The walk of begin() from a dummy: the first element after it, or
        // null, as _next_live finds it, with the split key of the last
        // dummy passed on the way (`last_key`, left as it is when none),
        // how many were passed and whether any of them is dead under
        // `mask` (`dead`: the caller then runs the pass that takes them
        // out, _retire_through). A marked dummy, one retired, counts like
        // any other and may be the last (its marker is stepped over as an
        // erased element's is, a load the next step makes anyway; asking
        // first whether it is marked cost a nanosecond a dummy): the start
        // then names a bucket whose fresh dummy, or whose ancestor's,
        // _first finds through the slots, and nothing lies between the two
        // but dummies. The key is read in the pass, no pointer to the dummy
        // kept: a dummy read after the pass may be one that only its
        // marker still holds (RULES 3.5). `retired` says whether `from`
        // itself is marked, read from its link first: _first then walks
        // again from the bucket's fresh dummy (an element inserted after
        // the mark lies after that one, off the frozen chain), _advance
        // gives up. A Lazy mask is read from the array at the first dummy
        SGCL_INLINE_HOT tracked_ptr<NodeBase> _walk(NodeBase* from, std::memory_order order, uint64_t& last_key, size_t& passed, bool& retired, uint64_t& mask, bool& dead) const noexcept {
            tracked_ptr<NodeBase> curr = from->next.load(order);
            retired = curr && curr->kind == Marker;
            for (;;) {
                if (!curr) {
                    return curr;
                }
                tracked_ptr<NodeBase> succ = curr->next.load(order);
                if (curr->kind == Dummy) {
                    last_key = curr->skey;
                    ++passed;
                    if (mask == LazyMask) [[unlikely]] {
                        mask = _dead_mask(_buckets.load(std::memory_order_acquire)->used.load(std::memory_order_acquire));
                    }
                    dead |= (curr->skey & mask) != 0;
                    curr = succ;
                } else if (curr->kind == Marker) {
                    curr = succ;
                } else if (succ && succ->kind == Marker) {   // an erased element
                    curr = succ->next.load(order);
                } else {
                    return curr;
                }
            }
        }

        // The first element of the list, for begin(), empty() and clear():
        // the walk from the start's dummy (Counters::start) rather than
        // from the head, so that the dummies of the buckets emptied by
        // erasures are not walked by every call after them (DESIGN 798:
        // 3.5 ms a call after 100 000 erasures with the walk from the
        // head), only again after an insertion before the start. No
        // element has a split key below the start bucket's dummy key: an
        // insertion before it moves it down to its own bucket before it
        // returns (_lower_start), and a walk moves it up only to the last
        // dummy before the first element, once it has walked past
        // AdvanceAfter of them, and only after checking that nothing came
        // in before that dummy meanwhile (_advance). The start's bucket
        // is folded into the buckets in use (`at & (used - 1)`): its own
        // bucket while it is in use, else its ancestor's once the count
        // fell, whose dummy precedes it in the list with, by the
        // invariant, nothing but dummies between; the dummy is found as a
        // lookup finds its bucket's (_bucket): a slot that lacks it is set
        // by the first call, and one that holds a dummy retired meanwhile
        // is given a fresh one, from which the walk goes again (an element
        // inserted after the mark lies after the fresh dummy, off the old
        // one's frozen chain). The walk takes the dead dummies it passes
        // out of the list (_retire_through), once each, so that a call
        // after a peak costs the dummies the erasures left between the
        // start and the first element once, and the floor's 16 at most
        // after, below AdvanceAfter: empty() of a map churning near empty
        // settles at the walk over them (the figures: the pages). A key
        // inserted before the first element and erased again leaves the
        // start at its bucket and the next call walks from there, a
        // constant now and no longer the dummies of a peak (DESIGN 798's
        // limit, lifted). `b` is left as given when the start is at the
        // head, else the array the walk used (begin() keeps it in the
        // iterator)
        SGCL_INLINE_HOT tracked_ptr<NodeBase> _first(tracked_ptr<Buckets>& b) const noexcept {
            uint64_t start = _counters->start.load(std::memory_order_acquire);
            if (size_type at = size_type(start & StartBucket)) [[unlikely]] {
                b = _buckets.load(std::memory_order_acquire);
                const size_type used = b->used.load(std::memory_order_acquire);
                at &= used - 1;
                if (at) {
                    return _first_folded(start, *b, at, _dead_mask(used));
                }
            }
            bool retired = false;
            return _first_from(start, _head, LazyMask, retired);
        }

        // The start off the head: the walk from its bucket's dummy, found
        // as a lookup finds it; one found retired (its first link a
        // marker) is re-made and the walk goes again
        SGCL_NOINLINE tracked_ptr<NodeBase> _first_folded(uint64_t start, Buckets& b, size_type at, uint64_t mask) const noexcept {
            tracked_ptr<NodeBase> from = _bucket(b, at);
            for (;;) {
                bool retired = false;
                tracked_ptr<NodeBase> first = _first_from(start, from, mask, retired);
                if (!retired) [[likely]] {
                    return first;
                }
                from = const_cast<SplitList*>(this)->_make_bucket(b, at, from);   // the list's structure, not the elements: constant to the caller
            }
        }

        SGCL_INLINE_HOT tracked_ptr<NodeBase> _first_from(uint64_t start, const tracked_ptr<NodeBase>& from, uint64_t mask, bool& retired) const noexcept {
            uint64_t last_key = 0;
            size_t passed = 0;
            bool dead = false;
            tracked_ptr<NodeBase> first = _walk(from.get(), std::memory_order_acquire, last_key, passed, retired, mask, dead);
            if (dead) [[unlikely]] {
                _retire_through(*_buckets.load(std::memory_order_acquire), from, first, mask);
            }
            if (passed >= AdvanceAfter && !(start & StartClaimed)) [[unlikely]] {
                _advance(start, from.get());
            }
            return first;
        }

        // The pass that takes the dead dummies between `from` and `first`
        // out, after a walk met one: Harris and Michael's search from
        // `from` up to the first element's key, which retires every dead
        // dummy and unlinks every marked node it meets (_find), the slots
        // released in `b`. Nothing when `from` was retired meanwhile. A
        // walk that counts no dead dummy never comes here, so a walk at
        // steady state pays the mask test alone (RULES 5: the deep path in
        // a function of its own)
        SGCL_NOINLINE static void _retire_through(Buckets& b, const tracked_ptr<NodeBase>& from, const tracked_ptr<NodeBase>& first, uint64_t mask) noexcept {
            tracked_ptr<NodeBase> pred, curr;
            (void)_find(b, nullptr, from, first ? first->skey : ~uint64_t(0), (const Key*)nullptr, pred, curr, mask);
        }

        // The start moved up to the last dummy before the first element:
        // claimed (one walk at a time; another finding the claim
        // leaves the start as it is), the list walked again from the start
        // with every load after the claim, and the claim exchanged for that
        // dummy's bucket unless an insertion marked it Moved meanwhile. The
        // two sides are the two stores and loads of Dekker's: an insertion
        // links its node (seq_cst) and then reads the start (seq_cst), the
        // walk writes its claim (seq_cst) and then reads the links
        // (seq_cst), so either the insertion sees the claim and voids it,
        // or the walk sees the node and stops before it. The second half
        // needs every word the walk crosses to reach the node to be read
        // as of the claim: a seq_cst load reads the last seq_cst
        // modification before it in the single total order, but may read a
        // value older than a modification that is not seq_cst. So every
        // link that puts a node into the list is a seq_cst
        // compare-exchange — an element's (_insert_absent, _insert) and a
        // dummy's (_make_bucket) — and so is the mark of a retired dummy
        // (_retire), a link the re-walk crosses, and every write of the
        // start word. The unlinks of marked nodes and the releases of
        // slots stay acq_rel: they only take out nodes already erased or
        // retired, and a walk that reads a word before or after one
        // reaches the same live nodes. One word the re-walk never reads is
        // the link of the start dummy's predecessor: when the start dummy
        // is retired, an element linked after the unlink between that
        // predecessor and the dummy's frozen successor is off the chain
        // the re-walk follows, so the re-walk gives up when its first
        // load, of the start dummy's link, reads a marker. With no marker
        // read, the mark (seq_cst) comes after that load in the total
        // order, after the claim, and so does every such element's link,
        // whose inserter then reads the claim and voids it. Without the
        // claim, a walk that had passed the place of a node linked after
        // it would move the start beyond the node, and no later walk would
        // find it. The re-walk retires nothing: its job is to see every
        // link that came before the claim, and it keeps that job alone
        SGCL_NOINLINE void _advance(uint64_t start, NodeBase* from) const noexcept {
            const uint64_t claimed = start | StartClaimed;
            if (!_counters->start.compare_exchange_strong(start, claimed, std::memory_order_seq_cst, std::memory_order_relaxed)) {
                return;
            }
            const uint64_t from_key = from->skey;
            uint64_t last_key = from_key;
            size_t passed = 0;
            bool retired = false;
            uint64_t mask = NoRetire;
            bool dead = false;
            (void)_walk(from, std::memory_order_seq_cst, last_key, passed, retired, mask, dead);
            uint64_t expected = claimed;
            if (!retired && last_key != from_key && _counters->start.compare_exchange_strong(expected, _reverse(last_key), std::memory_order_seq_cst, std::memory_order_relaxed)) {
                return;
            }
            // void, the start's dummy retired, or nothing to gain: the
            // claim and the mark taken off, the bucket left as the
            // insertions set it
            uint64_t now = _counters->start.load(std::memory_order_relaxed);
            while (!_counters->start.compare_exchange_weak(now, now & StartBucket, std::memory_order_seq_cst, std::memory_order_relaxed)) {
            }
        }

        // After an insertion has linked its node into bucket `bucket`: the
        // start moved down to that bucket when it lies after it, and an
        // advance under way voided. A load and a comparison while the
        // start is at or before the bucket (always while nothing was
        // erased in bulk: the start stays at the head). The bucket is the
        // one of the count the insertion read, which may be larger than
        // the count now (_first folds it to its ancestor then): the
        // comparison is of split keys, the same under every count
        SGCL_INLINE_HOT void _lower_start(size_type bucket) noexcept {
            uint64_t start = _counters->start.load(std::memory_order_seq_cst);
            if ((start & ~StartBucket) || _reverse(start) > _reverse(uint64_t(bucket))) [[unlikely]] {
                _lower_start_slow(start, bucket);
            }
        }

        SGCL_NOINLINE void _lower_start_slow(uint64_t start, size_type bucket) noexcept {
            for (;;) {
                uint64_t at = start & StartBucket;
                uint64_t to = _reverse(at) > _reverse(uint64_t(bucket)) ? uint64_t(bucket) : at;
                if (start & StartClaimed) {
                    to |= StartClaimed | StartMoved;
                }
                if (to == start || _counters->start.compare_exchange_weak(start, to, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                    return;
                }
            }
        }

        // The step of an iterator: the next element after `node`, the
        // dead dummies passed on the way taken out through the array the
        // iterator holds (the count it reads and the slots it releases,
        // from begin(); an iterator of find or insert holds none and
        // retires nothing). An iterator may outlive the list: nothing of
        // the list object is read here
        SGCL_INLINE_HOT static tracked_ptr<NodeBase> _step(const tracked_ptr<Buckets>& array, const tracked_ptr<NodeBase>& node) noexcept {
            const uint64_t mask = _step_mask(array.get());
            bool dead = false;
            tracked_ptr<NodeBase> next = _next_live(node.get(), mask, dead);
            if (dead) [[unlikely]] {
                _retire_through(*array, node, next, mask);
            }
            return next;
        }

        // The dead mask of a step through `array` (an iterator's, clear()'s
        // walk): the mask of its count, read relaxed (a stale count is a
        // stale mask, which every retirement tolerates: _make_bucket
        // repairs a bucket back in use; relaxed keeps the step's loads
        // free to overlap); none for no array (the iterators of find and
        // insert) and none once a doubling has replaced the array
        // (Buckets::replaced). The count of an old array stays what it was
        // at the doubling and takes the dummies of the newest array's new
        // half for dead, while a retirement releases slots in the array it
        // is given, the old one, which lacks theirs: an iterator from before
        // a doubling would retire every live dummy of the new half and
        // leave each marked in the newest array's slot until its bucket's
        // next lookup (DESIGN 864 point 6)
        SGCL_INLINE_HOT static uint64_t _step_mask(const Buckets* array) noexcept {
            if (!array || array->replaced.load(std::memory_order_relaxed)) [[unlikely]] {
                return NoRetire;
            }
            return _dead_mask(array->used.load(std::memory_order_relaxed));
        }

        template<class U>
        class Iterator {
        public:
            using iterator_category = std::forward_iterator_tag;
            using iterator_concept = std::forward_iterator_tag;
            using value_type = std::remove_const_t<U>;
            using difference_type = ptrdiff_t;
            using pointer = U*;
            using reference = U&;

            Iterator() noexcept = default;

            SGCL_INLINE_HOT reference operator*() const noexcept {
                return _value(_node.get());
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept {
                return &_value(_node.get());
            }

            SGCL_INLINE_HOT Iterator& operator++() noexcept {
                _node = _step(_array, _node);
                return *this;
            }

            SGCL_INLINE_HOT Iterator operator++(int) noexcept {
                Iterator it = *this;
                ++*this;
                return it;
            }

            SGCL_INLINE_HOT operator Iterator<const SplitList::value_type>() const noexcept {
                return Iterator<const SplitList::value_type>(_node, _array);
            }

        private:
            SGCL_INLINE_HOT explicit Iterator(const tracked_ptr<NodeBase>& node, const tracked_ptr<Buckets>& array = tracked_ptr<Buckets>()) noexcept
            : _node(node)
            , _array(array) {
            }

            tracked_ptr<NodeBase> _node;
            tracked_ptr<Buckets> _array;   // the array of the begin() that made it (_step); empty for the iterators of find and insert

            SGCL_INLINE_HOT friend bool operator==(const Iterator& lhs, const Iterator& rhs) noexcept {
                return lhs._node.get() == rhs._node.get();
            }

            template<class> friend class Iterator;
            template<class> friend class SplitList;
        };

    public:
        using iterator = Iterator<std::conditional_t<Traits::const_iterators, const value_type, value_type>>;
        using const_iterator = Iterator<const value_type>;

        SGCL_INLINE_HOT SplitList() noexcept(std::is_nothrow_default_constructible_v<hasher> && std::is_nothrow_default_constructible_v<key_equal> && std::is_nothrow_copy_constructible_v<hasher> && std::is_nothrow_copy_constructible_v<key_equal>)
        : SplitList(InitialBuckets) {
        }

        // The array of `buckets` slots (a power of two, 2 at least), all in
        // use, which is also the fewest the erasures ever leave in use
        // (the floor)
        SGCL_INLINE_HOT explicit SplitList(size_type buckets, const hasher& hash = hasher(), const key_equal& equal = key_equal()) noexcept(std::is_nothrow_copy_constructible_v<hasher> && std::is_nothrow_copy_constructible_v<key_equal>)
        : _head(make_tracked<DummyNode>(uint64_t(0)))
        , _counters(make_tracked<Counters>())
        , _hash(hash)
        , _equal(equal) {
            size_type n = _floor_of(buckets);
            tracked_ptr<Buckets> b = make_tracked<Buckets>(n);
            b->slots[0] = _head;
            _counters->floor.store(n, std::memory_order_relaxed);
            _buckets.store(b, std::memory_order_release);
        }

        // A list built at once from a range, nobody sharing it yet: the
        // elements taken into a buffer and sorted by their split keys
        // (the first of two with one key kept, as the inserts would
        // keep it), the array sized for them from the start, and the
        // list linked in one pass, the dummies of the buckets in use
        // merged in at their keys and set into their slots, a plain
        // store each, a fence a node and no search; against an insert per element, a
        // search each (and the dummies made by searches from their
        // parents as the buckets came into use)
        template<std::input_iterator InputIt>
        SplitList(InputIt first, InputIt last, size_type buckets = InitialBuckets, const hasher& hash = hasher(), const key_equal& equal = key_equal())
        : _head(make_tracked<DummyNode>(uint64_t(0)))
        , _counters(make_tracked<Counters>())
        , _hash(hash)
        , _equal(equal) {
            _build(std::move(first), std::move(last), buckets);
        }

        // From a range of the elements or of what they are made of (for a
        // map, pairs of other types and tuples of two: views::zip), as
        // C++23's from_range, built at once as from two iterators; the end
        // may be a sentinel
        template<sgcl::detail::ElementRange<value_type> R>
        requires (!std::derived_from<std::remove_cvref_t<R>, SplitList>)
        explicit SplitList(R&& r, size_type buckets = InitialBuckets, const hasher& hash = hasher(), const key_equal& equal = key_equal())
        : _head(make_tracked<DummyNode>(uint64_t(0)))
        , _counters(make_tracked<Counters>())
        , _hash(hash)
        , _equal(equal) {
            _build(std::ranges::begin(r), std::ranges::end(r), buckets);
        }

        SGCL_INLINE_HOT SplitList(std::initializer_list<value_type> ilist, size_type buckets = InitialBuckets, const hasher& hash = hasher(), const key_equal& equal = key_equal())
        : SplitList(ilist.begin(), ilist.end(), buckets, hash, equal) {
        }

        SplitList(const SplitList&) = delete;
        SplitList& operator=(const SplitList&) = delete;

        // Iteration: the elements in no particular order (the order of the
        // list, the bit reversal of their hashes), weakly consistent. The
        // iterator keeps the array, so that its steps take out the dead
        // dummies they pass (_step)
        SGCL_INLINE_HOT iterator begin() noexcept {
            tracked_ptr<Buckets> b;
            tracked_ptr<NodeBase> first = _first(b);
            if (!b) {
                b = _buckets.load(std::memory_order_acquire);
            }
            return iterator(first, b);
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            tracked_ptr<Buckets> b;
            tracked_ptr<NodeBase> first = _first(b);
            if (!b) {
                b = _buckets.load(std::memory_order_acquire);
            }
            return const_iterator(first, b);
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(tracked_ptr<NodeBase>());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(tracked_ptr<NodeBase>());
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        // Whether begin() would find an element: the same walk, from the
        // start (_first), not the striped count
        SGCL_INLINE_HOT bool empty() const noexcept {
            tracked_ptr<Buckets> b;
            return !_first(b);
        }

        // The number of elements: the sum of the stripes, a snapshot of
        // no particular moment when other threads modify the container
        size_type size() const noexcept {
            long n = 0;
            for (auto& c : _counters->cell) {
                n += c.n.load(std::memory_order_relaxed);
            }
            return n > 0 ? size_type(n) : 0;
        }

        // The buckets in use, what a key is hashed into now: a power of
        // two, the floor at least, the array's slots at most; raised as
        // the elements outnumber it, lowered as they fall below a quarter
        // of it (_count), never below the constructor's count or what
        // reserve set
        SGCL_INLINE_HOT size_type bucket_count() const noexcept {
            tracked_ptr<Buckets> b = _buckets.load(std::memory_order_acquire);
            return b->used.load(std::memory_order_acquire);
        }

        // Buckets for at least `count` elements: the array grown now
        // rather than by the insertions, that many buckets put in use, and
        // never fewer again, the floor (a count past MaxBuckets as
        // MaxBuckets: the doublings end at a refused allocation)
        void reserve(size_type count) noexcept {
            count = std::min(count, MaxBuckets);
            const size_type n = _floor_of(count);
            size_type floor = _counters->floor.load(std::memory_order_relaxed);
            while (floor < n && !_counters->floor.compare_exchange_weak(floor, n, std::memory_order_relaxed, std::memory_order_relaxed)) {
            }
            tracked_ptr<Buckets> b;
            for (;;) {
                b = _buckets.load(std::memory_order_acquire);
                if (b->slots.size() >= count) {
                    break;
                }
                _grow(b);
            }
            size_type used = b->used.load(std::memory_order_acquire);
            while (used < n && !b->used.compare_exchange_weak(used, n, std::memory_order_acq_rel, std::memory_order_acquire)) {
            }
        }

        SGCL_INLINE_HOT hasher hash_function() const noexcept(std::is_nothrow_copy_constructible_v<hasher>) {
            return _hash;
        }

        SGCL_INLINE_HOT key_equal key_eq() const noexcept(std::is_nothrow_copy_constructible_v<key_equal>) {
            return _equal;
        }

        // Lookup: lock-free (_search): every link, the array's word and the
        // bucket's slot are read by the atomic's load (core/detail/
        // atomic_word.h: _load), which reads the word again for as long as
        // it changes between its two reads, so a writer changing that very
        // word holds the read up; the first lookup in a bucket without a
        // dummy, or whose dummy was retired, makes it (_make_bucket: a
        // search and a compare-exchange, done again when it fails, as an
        // insertion's). Besides that dummy and the retiring pass after
        // RetireAfter dead dummies, nothing of the table is written; the
        // load stores the thread's hazard pointer, and each tracked_ptr
        // made runs the barrier (the target's state, its page's flag).
        // With a key of another type the hash and the
        // equality take (is_transparent: a string_view for a string), no
        // key is built for the search.
        SGCL_INLINE_HOT iterator find(const Key& key) noexcept {
            return iterator(_search(key));
        }

        SGCL_INLINE_HOT const_iterator find(const Key& key) const noexcept {
            return const_iterator(_search(key));
        }

        SGCL_INLINE_HOT bool contains(const Key& key) const noexcept {
            return _search(key) != nullptr;
        }

        SGCL_INLINE_HOT size_type count(const Key& key) const noexcept {
            return contains(key) ? 1 : 0;
        }

        template<class K> requires TransparentLookup<hasher, key_equal>
        SGCL_INLINE_HOT iterator find(const K& key) noexcept {
            return iterator(_search(key));
        }

        template<class K> requires TransparentLookup<hasher, key_equal>
        SGCL_INLINE_HOT const_iterator find(const K& key) const noexcept {
            return const_iterator(_search(key));
        }

        template<class K> requires TransparentLookup<hasher, key_equal>
        SGCL_INLINE_HOT bool contains(const K& key) const noexcept {
            return _search(key) != nullptr;
        }

        template<class K> requires TransparentLookup<hasher, key_equal>
        SGCL_INLINE_HOT size_type count(const K& key) const noexcept {
            return contains(key) ? 1 : 0;
        }

        // Insertion: the element and whether it was inserted, or the one
        // already there under the key and false, as std::unordered_map.
        // emplace builds the element first, in a node of its own, and
        // drops the node when the key turns out to be taken; insert
        // searches first and builds the node only for an absent key, so
        // that an argument whose key is taken is left as it was, as
        // std::unordered_map leaves it.
        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A...>) {
            tracked_ptr<NodeBase> node = make_tracked<Node>(uint64_t(0), std::forward<A>(a)...);
            return _insert(node, _hash(_key(node.get())));
        }

        SGCL_INLINE_HOT pair<iterator, bool> insert(const value_type& value) noexcept(std::is_nothrow_copy_constructible_v<value_type>) {
            return _insert_value(value);
        }

        SGCL_INLINE_HOT pair<iterator, bool> insert(value_type&& value) noexcept(std::is_nothrow_move_constructible_v<value_type>) {
            return _insert_value(std::move(value));
        }

        template<std::input_iterator InputIt>
        void insert(InputIt first, InputIt last) {
            for (; first != last; ++first) {
                _insert_value(*first);
            }
        }

        SGCL_INLINE_HOT void insert(std::initializer_list<value_type> ilist) noexcept(std::is_nothrow_copy_constructible_v<value_type>) {
            insert(ilist.begin(), ilist.end());
        }

        // Erasure: the number of elements erased, 0 or 1; erase(it) erases
        // the element the iterator addresses, if it is still there. The
        // node is marked (the linearization point: one thread wins it),
        // then unlinked by a search. The erasure that brings the elements
        // below a quarter of the buckets in use lowers the count, one
        // word (_count, _lower_used); the dummies of the buckets given up
        // leave with the operations that pass them.
        SGCL_INLINE_HOT size_type erase(const Key& key) noexcept {
            return _erase_key(key);
        }

        template<class K> requires TransparentLookup<hasher, key_equal>
            && (!std::is_convertible_v<const K&, const_iterator>)
        SGCL_INLINE_HOT size_type erase(const K& key) noexcept {
            return _erase_key(key);
        }

        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept {
            tracked_ptr<NodeBase> node(pos._node);
            _erase(node, _placed_hash(node.get()));
            return iterator(_step(pos._array, node), pos._array);
        }

        // Erases every element there is at the time of the walk: the
        // buckets in use lowered to the floor first, in the newest array
        // (lowered again in the next one when a doubling published it
        // meanwhile; a concurrent insertion's look may raise them again,
        // the map's state then), then one walk from the head, each
        // element erased and every dead dummy on the way to the next one
        // taken out in the same pass, its slot released (_clear_step),
        // linear in the elements and the dummies of the peak. From the
        // head, not from the start (_first): the dead dummies before the
        // start are passed by no traversal, and a key set that keeps the
        // start above the head (no key in the buckets whose dummies come
        // first) left them in the list and in their slots after clear()
        // for good (DESIGN 874: 1 785 of a map of 20 000 odd keys). No
        // element lies before the start, so what the walk passes there is
        // dummies alone: the dead ones, each taken out once, and the live
        // ones of the floor's buckets before the start's, fewer than the
        // floor. A table whose buckets never fall has no dead dummy and
        // walks from the start
        void clear() noexcept {
            tracked_ptr<Buckets> b;
            if constexpr (Traits::buckets_follow_the_elements) {
                const size_type floor = _counters->floor.load(std::memory_order_relaxed);
                for (;;) {
                    b = _buckets.load(std::memory_order_acquire);
                    size_type used = b->used.load(std::memory_order_acquire);
                    while (used > floor && !b->used.compare_exchange_weak(used, floor, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    }
                    if (_buckets.load(std::memory_order_acquire) == b) [[likely]] {
                        break;
                    }
                }
                for (tracked_ptr<NodeBase> node = _clear_step(*b, _head, _step_mask(b.get())); node;) {
                    tracked_ptr<NodeBase> next = _clear_step(*b, node, _step_mask(b.get()));
                    _erase(node, _placed_hash(node.get()));
                    node = next;
                }
            } else {
                b = _buckets.load(std::memory_order_acquire);
                for (tracked_ptr<NodeBase> node = _first(b); node;) {
                    tracked_ptr<NodeBase> next = _step(b, node);
                    _erase(node, _placed_hash(node.get()));
                    node = next;
                }
            }
        }

    protected:
        // The slots an array of `buckets` is made with, and the floor
        // that count sets: a power of two, 2 at least, MaxBuckets at most
        SGCL_INLINE_HOT static size_type _floor_of(size_type buckets) noexcept {
            return std::bit_ceil(std::clamp<size_type>(buckets, 2, MaxBuckets));
        }

        // The step of clear()'s walk: the next element after `node`, as
        // _next_live finds it, every dead dummy on the way taken out in the
        // same pass (_retire: marked, its slot in `b` released, unlinked),
        // erased nodes unlinked. One pass where _step walks the stretch
        // first and then again to retire what it met (_retire_through):
        // clear() meets a dead dummy between every two elements, and that
        // second walk made it slower at 100 000 keys than DESIGN 800's
        // shrink, whose release of the slots cost nothing measurable
        // (DESIGN 864). A node erased by another thread meanwhile is left
        // along its frozen chain, retiring nothing
        SGCL_NOINLINE static tracked_ptr<NodeBase> _clear_step(Buckets& b, const tracked_ptr<NodeBase>& node, uint64_t mask) noexcept {
        retry:
            tracked_ptr<NodeBase> pred = node;
            tracked_ptr<NodeBase> curr = pred->next.load(std::memory_order_acquire);
            for (;;) {
                if (!curr) {
                    return curr;
                }
                if (curr->kind == Marker) {   // pred is erased or retired
                    if (pred.get() == node.get()) {
                        bool dead = false;
                        return _next_live(node.get(), NoRetire, dead);
                    }
                    goto retry;
                }
                tracked_ptr<NodeBase> succ = curr->next.load(std::memory_order_acquire);
                if (succ && succ->kind == Marker) {   // curr is erased or retired: unlinked
                    tracked_ptr<NodeBase> after = succ->next.load(std::memory_order_acquire);
                    if (!pred->next.compare_exchange_strong(curr, after, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        goto retry;
                    }
                    curr = after;
                    continue;
                }
                if (curr->skey & 1) {   // an element
                    return curr;
                }
                if (curr->skey & mask) {
                    const Retirement r = _retire(b, pred, curr, succ);
                    if (r == Retirement::Unlinked) {
                        continue;
                    }
                    if (r == Retirement::Lost) {
                        goto retry;
                    }
                    mask = NoRetire;   // the array replaced: the dummy passed as live, and nothing more retired through it
                }
                pred = curr;
                curr = succ;
            }
        }

        // The list of a range, built at once (the constructors from a
        // range): the floor is the constructor's bucket count, the array
        // as large as the elements need, all of it in use
        template<class It, class S>
        void _build(It first, S last, size_type buckets) {
            vector<value_type> items;   // the elements may hold tracked pointers: a managed buffer
            for (; first != last; ++first) {
                if constexpr (sgcl::detail::IsStdPair<value_type> && sgcl::detail::OtherPairLike<std::iter_reference_t<It>>) {
                    items.emplace_back(sgcl::detail::make_element<value_type>(*first));   // a tuple of two (views::zip)
                } else {
                    items.emplace_back(*first);
                }
            }
            _counters->floor.store(_floor_of(buckets), std::memory_order_relaxed);
            size_type n = _floor_of(std::max(buckets, items.size()));   // as many buckets as the growth would reach: the elements never outnumber them
            tracked_ptr<Buckets> b = make_tracked<Buckets>(n);
            b->slots[0] = _head;
            _buckets.store(b, std::memory_order_release);
            struct Placed {
                uint64_t skey;
                size_t hash;
                size_t index;
            };
            std::vector<Placed> order;   // numbers only, scratch of this call: plain memory
            order.reserve(items.size());
            for (size_t i = 0; i < items.size(); ++i) {
                size_t h = _hash(Traits::key(items[i]));
                order.push_back(Placed{_element_key(h), h, i});
            }
            std::sort(order.begin(), order.end(), [](const Placed& a, const Placed& b) noexcept {
                return a.skey != b.skey ? a.skey < b.skey : a.index < b.index;
            });
            size_t kept = 0;   // of the elements of one hash, adjacent and in their order, one of a key already there is dropped
            for (size_t i = 0; i < order.size();) {
                size_t j = i;
                while (j < order.size() && order[j].skey == order[i].skey) {
                    ++j;
                }
                size_t from = kept;
                for (size_t a = i; a < j; ++a) {
                    bool seen = false;
                    for (size_t k = from; k < kept && !seen; ++k) {
                        seen = _equal(Traits::key(items[order[k].index]), Traits::key(items[order[a].index]));
                    }
                    if (!seen) {
                        order[kept++] = order[a];
                    }
                }
                i = j;
            }
            NodeBase* tail = _head.get();   // the last node linked; bucket 0's dummy is the head
            size_type bucket = 0;
            for (size_t i = 0; i < kept; ++i) {
                auto& p = order[i];
                size_type at = p.hash & (n - 1);
                // A bucket's new dummy, held by this local to the fence at
                // the iteration's end as the node is, not by the slot alone
                // (DESIGN 1390)
                tracked_ptr<NodeBase> dummy;
                if (at != bucket) {   // the bucket's first element: its dummy first (the keys of a bucket follow its dummy's, and the buckets come in the order of their dummies' keys)
                    dummy = make_tracked<DummyNode>(_dummy_key(at));
                    // rules-lint: ok a throw leaves the constructor whose list this is, unshared, abandoned whole; every other path passes this iteration's release fence below (DESIGN 1377, 1390)
                    tail->next.store(dummy, std::memory_order_relaxed);
                    b->slots[at] = dummy;
                    tail = dummy.get();
                    bucket = at;
                }
                tracked_ptr<NodeBase> node = _make_node(std::move(items[p.index]));
                node->skey = p.skey;
                tail->next.store(node, std::memory_order_relaxed);
                tail = node.get();
                // The links of the node and of a new dummy, relaxed, before
                // their other holders go (the locals at this iteration's
                // end, `tail` at the next): else the collector may find
                // them in none (DESIGN 1377, 1390)
                std::atomic_thread_fence(std::memory_order_release);
            }
            if (kept) {
                _count(long(kept), *b, n);
            }
        }

        template<class... A>
        SGCL_INLINE_HOT static tracked_ptr<NodeBase> _make_node(A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A...>) {
            return make_tracked<Node>(uint64_t(0), std::forward<A>(a)...);
        }

        SGCL_INLINE_HOT static tracked_ptr<NodeBase> _make_marker(tracked_ptr<NodeBase> succ) noexcept {
            return make_tracked<NodeBase>(succ);
        }

        // An erasure by key: the count read once, the bucket's dummy, the
        // search (which retires the dead dummies it passes), the node
        // marked and unlinked. A search answering Retired (the dummy it
        // started from retired meanwhile) goes again from the bucket's
        // dummy made fresh (_make_bucket)
        template<class K>
        size_type _erase_key(const K& key) noexcept {
            const size_t hash = _hash(key);
            const uint64_t skey = _element_key(hash);
            tracked_ptr<Buckets> b = _buckets.load(std::memory_order_acquire);
            const size_type used = b->used.load(std::memory_order_acquire);
            const size_type bucket = hash & (used - 1);
            tracked_ptr<NodeBase> start = _bucket(*b, bucket);
            for (;;) {
                tracked_ptr<NodeBase> pred, curr;
                Hit hit = _find(*b, &_equal, start, skey, &key, pred, curr, _dead_mask(used));
                if (hit == Hit::Absent) {
                    return 0;
                }
                if (hit == Hit::Retired) [[unlikely]] {
                    start = _make_bucket(*b, bucket, start);
                    continue;
                }
                // Marked, then unlinked with the predecessor of the search
                // above, Michael's way: a compare-exchange from the node to
                // what its marker leads to; when the predecessor has moved
                // on (erased itself, or something linked after it), a search
                // does the unlinking, as it does for any marked node it meets
                tracked_ptr<NodeBase> succ = curr->next.load(std::memory_order_acquire);
                for (;;) {
                    if (succ && succ->kind == Marker) {
                        return 0;   // another thread's erasure
                    }
                    if (curr->next.compare_exchange_strong(succ, _make_marker(succ), std::memory_order_acq_rel, std::memory_order_acquire)) {
                        _count(-1, *b, used);   // as in _erase: counted off as soon as the node is erased
                        tracked_ptr<NodeBase> expected = curr;
                        if (!pred->next.compare_exchange_strong(expected, succ, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                            _unlink_erased(*b, used, hash, skey, &key);
                        }
                        return 1;
                    }
                }
            }
        }

        // The unlinking of an erased node whose predecessor moved on (the
        // exchange of _erase_key lost) or was never searched for (_erase,
        // which erases an iterator's node): a search from the dummy of
        // the node's bucket or of the nearest ancestor that has one, never
        // a dummy made here (an erasure that has taken effect allocates
        // nothing more; the walk from an ancestor is only longer), which
        // unlinks every marked node it meets. A search answering Retired
        // (that dummy retired meanwhile) goes up a level, to the parent's,
        // as far as the head, which is never retired: the node is counted
        // off and invisible already, and the next search that passes it
        // unlinks it, as Harris and Michael allow
        template<class K>
        void _unlink_erased(Buckets& b, size_type used, size_t hash, uint64_t skey, const K* key) noexcept {
            size_type i = hash & (used - 1);
            const uint64_t mask = _dead_mask(used);
            for (;;) {
                tracked_ptr<NodeBase> pred, curr;
                if (_find(b, &_equal, _bucket_or_parent(b, i), skey, key, pred, curr, mask) != Hit::Retired || i == 0) [[likely]] {
                    return;
                }
                i = _parent(i);
            }
        }

        // The search of a lookup: from the bucket's dummy (made first when
        // the bucket has none, _bucket; lock-free from there, each link
        // read by the atomic's load, above find) along the
        // list while the split keys are less than the one sought, then
        // through the elements of the same split key for the key itself,
        // stepping over erased nodes without touching them. A dummy
        // retired under the walk is passed along its frozen link as an
        // erased element is: every element whose insertion returned
        // before the call is on that chain (_retire); one found retired
        // before the walk (its first link a marker) is re-made, and the
        // walk goes from the fresh one (an element inserted after the
        // mark lies after it). The dead dummies passed are counted, and
        // RetireAfter of them have the walk, once answered, take them out
        // (_retire_passed). The element, or null.
        template<class K>
        tracked_ptr<NodeBase> _search(const K& key) const noexcept {
            const size_t hash = _hash(key);
            const uint64_t skey = _element_key(hash);
            tracked_ptr<Buckets> b = _buckets.load(std::memory_order_acquire);
            const size_type used = b->used.load(std::memory_order_acquire);
            const size_type i = hash & (used - 1);
            tracked_ptr<NodeBase> start = _bucket(*b, i);
            tracked_ptr<NodeBase> curr = start->next.load(std::memory_order_acquire);
            if (curr && curr->kind == Marker) [[unlikely]] {
                start = const_cast<SplitList*>(this)->_make_bucket(*b, i, start);   // the list's structure, not the elements: constant to the caller
                curr = start->next.load(std::memory_order_acquire);
            }
            size_t dead = 0;
            for (;;) {
                if (curr && curr->kind == Marker) {
                    curr = curr->next.load(std::memory_order_acquire);
                    continue;
                }
                if (!curr || curr->skey > skey) {
                    curr = tracked_ptr<NodeBase>();   // absent
                    break;
                }
                tracked_ptr<NodeBase> succ = curr->next.load(std::memory_order_acquire);
                if (succ && succ->kind == Marker) {
                    curr = succ->next.load(std::memory_order_acquire);
                    continue;
                }
                if (!(curr->skey & 1)) [[unlikely]] {   // a dummy: an element's key is odd
                    dead += (curr->skey & _dead_mask(used)) != 0;
                } else if (curr->skey == skey && _equal(_key(curr.get()), key)) {
                    break;
                }
                curr = succ;
            }
            if (dead >= RetireAfter) [[unlikely]] {
                _retire_passed(*b, start.get(), skey, used);
            }
            return curr;
        }

        // The same walk for a lookup that decides on the element itself,
        // by the hash the caller computed: `take` is called with the key
        // of each element of that hash's split key the walk meets, in
        // list order, erased ones passed as by _search, and answers true
        // for the one sought, having kept of it what the caller wants;
        // true when one was. For a lookup whose equality reads what it
        // returns (intern: the weak entry locked once into the handle it
        // hands out, the locked object compared), so that nothing is read
        // twice and no iterator is made. The bucket's dummy is read with
        // the hazard pointer of an atomic load, as a lookup's is (_bucket),
        // since a slot is released when its dummy is retired and filled
        // again; in a table whose buckets never fall (intern's,
        // ConcurrentSetTraits) a slot is written once, from null to a
        // dummy already linked, and never changed, so the array the caller
        // holds keeps that dummy for as long as the walk lasts: it is read
        // through a plain pointer, the acquire fence after the relaxed
        // read pairing with the release of the slot's store, so the
        // dummy's link is seen as it was set ([atomics.fences]: the
        // relaxed load reads the value the release exchange wrote); the
        // thread sanitizer, which models no fence, is told that acquire on
        // the slot's word, nothing in any other build. An empty slot is filled
        // first, as by _search, and that dummy is held through the walk:
        // it may be the newest array's, the caller's being stale, which no
        // array the caller holds keeps (_make_bucket).
        template<class Take>
        SGCL_INLINE_HOT bool _search_with(size_t hash, Take&& take) const noexcept {
            tracked_ptr<Buckets> b = _buckets.load(std::memory_order_acquire);
            if constexpr (Traits::buckets_follow_the_elements) {
                const size_type used = b->used.load(std::memory_order_acquire);
                const size_type i = hash & (used - 1);
                tracked_ptr<NodeBase> start = _bucket(*b, i);
                return _search_from(*b, i, start.get(), _element_key(hash), used, take);
            } else {
                const size_type used = b->used.load(std::memory_order_relaxed);   // write-once with the array: its slots
                const size_type i = hash & (used - 1);
                if (NodeBase* dummy = b->slots[i].get()) {
                    std::atomic_thread_fence(std::memory_order_acquire);
                    SGCL_TSAN_ACQUIRE(&b->slots[i]);   // the thread sanitizer models no fence: the acquire told on the slot's word, whose exchange released the dummy (as channel.h does; DESIGN 949)
                    return _search_from(*b, i, dummy, _element_key(hash), used, take);
                }
                tracked_ptr<NodeBase> made = const_cast<SplitList*>(this)->_make_bucket(*b, i, tracked_ptr<NodeBase>());   // the list's structure, not the elements: constant to the caller
                return _search_from(*b, i, made.get(), _element_key(hash), used, take);
            }
        }

        template<class Take>
        SGCL_INLINE_HOT bool _search_from(Buckets& b, size_type i, NodeBase* start, uint64_t skey, size_type used, Take& take) const noexcept {
            tracked_ptr<NodeBase> curr = start->next.load(std::memory_order_acquire);
            tracked_ptr<NodeBase> made;
            if constexpr (Traits::buckets_follow_the_elements) {
                if (curr && curr->kind == Marker) [[unlikely]] {   // the start dummy retired before the walk: the bucket's fresh one
                    made = const_cast<SplitList*>(this)->_make_bucket(b, i, tracked_ptr<NodeBase>(start));
                    start = made.get();
                    curr = start->next.load(std::memory_order_acquire);
                }
            }
            size_t dead = 0;
            bool found = false;
            [[maybe_unused]] const uint64_t mask = _dead_mask(used);
            for (;;) {
                if (curr && curr->kind == Marker) {
                    curr = curr->next.load(std::memory_order_acquire);
                    continue;
                }
                if (!curr || curr->skey > skey) {
                    break;
                }
                tracked_ptr<NodeBase> succ = curr->next.load(std::memory_order_acquire);
                if (succ && succ->kind == Marker) {
                    curr = succ->next.load(std::memory_order_acquire);
                    continue;
                }
                if constexpr (Traits::buckets_follow_the_elements) {
                    if (!(curr->skey & 1)) [[unlikely]] {   // a dummy: dead when its bucket is out of use
                        dead += (curr->skey & mask) != 0;
                        curr = succ;
                        continue;
                    }
                }
                if (curr->skey == skey && take(_key(curr.get()))) {   // a dummy's even key never equals an element's
                    found = true;
                    break;
                }
                curr = succ;
            }
            if constexpr (Traits::buckets_follow_the_elements) {
                if (dead >= RetireAfter) [[unlikely]] {
                    _retire_passed(b, start, skey, used);
                }
            }
            return found;
        }

        // The pass of a lookup that passed RetireAfter dead dummies: the
        // same nodes once more by the retiring search, up to the key's
        // place, so that the dummies of the buckets merged into this one
        // leave with it (Q8 of DESIGN 864). The dummy is held by the
        // caller through the pass
        SGCL_NOINLINE static void _retire_passed(Buckets& b, NodeBase* start, uint64_t skey, size_type used) noexcept {
            tracked_ptr<NodeBase> from(start);
            tracked_ptr<NodeBase> pred, curr;
            (void)_find(b, nullptr, from, skey, (const Key*)nullptr, pred, curr, _dead_mask(used));
        }

        // The search of Harris and Michael: the same walk from `start`, a
        // dummy (or, for the pass of a traversal, the element it stands
        // on), an erased node met on the way unlinked with a
        // compare-exchange on its predecessor's link (and the walk started
        // over when that fails), a dummy dead under `mask` retired, marked
        // and unlinked and its slot in `b` released (_retire). Leaves pred
        // and curr around the place of the split key: curr the node found
        // (an element with the key, equal by `*equal`, or, for a dummy
        // search with no key, the dummy of that split key), answering
        // Found; or the first node past the split key, answering Absent;
        // or Retired when `start` itself is marked, a dummy retired
        // (the caller takes the bucket's dummy made fresh), where the walk
        // would otherwise start over for ever. Static, so that an
        // iterator's step runs it with nothing of the list object: the
        // array it releases slots in is the caller's
        template<class K = Key>
        static Hit _find(Buckets& b, const key_equal* equal, const tracked_ptr<NodeBase>& start, uint64_t skey, const K* key, tracked_ptr<NodeBase>& pred, tracked_ptr<NodeBase>& curr, uint64_t mask) noexcept {
        retry:
            pred = start;
            curr = pred->next.load(std::memory_order_acquire);
            for (;;) {
                if (curr && curr->kind == Marker) {   // pred is erased or retired
                    if (pred.get() == start.get()) [[unlikely]] {
                        return Hit::Retired;
                    }
                    goto retry;
                }
                if (!curr || curr->skey > skey) {
                    return Hit::Absent;
                }
                tracked_ptr<NodeBase> succ = curr->next.load(std::memory_order_acquire);
                if (succ && succ->kind == Marker) {   // curr is erased or retired: unlink it
                    tracked_ptr<NodeBase> after = succ->next.load(std::memory_order_acquire);
                    if (!pred->next.compare_exchange_strong(curr, after, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        goto retry;
                    }
                    curr = after;
                    continue;
                }
                if (!(curr->skey & 1)) [[unlikely]] {   // a dummy: an element's key is odd, a marker never comes here
                    if (curr->skey & mask) [[unlikely]] {
                        const Retirement r = _retire(b, pred, curr, succ);
                        if (r == Retirement::Unlinked) {
                            continue;   // curr is the node after the dummy taken out
                        }
                        if (r == Retirement::Lost) {
                            goto retry;
                        }
                        mask = NoRetire;   // the array replaced: the dummy passed as live, and nothing more retired through it
                    }
                    if (!key && curr->skey == skey) {
                        return Hit::Found;
                    }
                } else if (key && curr->skey == skey && (*equal)(_key(curr.get()), *key)) {
                    return Hit::Found;
                }
                pred = curr;
                curr = succ;
            }
        }

        // A dead dummy taken out of the list, by the thread that passes it
        // (DESIGN 864): three steps, each idempotent under the others and
        // under another thread's. (1) Marked: its link exchanged for a
        // marker holding the same successor, seq_cst (a link the re-walk
        // of _advance crosses; one marked by another thread meanwhile is
        // taken as it is). (2) Its slot released: the slot of its bucket
        // in `b` exchanged from it to null, so that the array keeps no
        // retired dummy, nor through it the marker and the frozen chain
        // behind (what returns the memory of a peak: DESIGN 864's
        // measurement without it); a slot already exchanged for a fresh
        // dummy by a bucket back in use is left alone. (3) Unlinked: the
        // predecessor's link exchanged from the dummy to the marker's
        // successor; a lost exchange restarts the search, which unlinks
        // the marked dummy as it unlinks an erased element. A marked
        // dummy stays marked for ever and is never reused (the ABA of
        // Harris and Michael: a search holding it must find its link
        // frozen): a bucket back in use gets a fresh one (_make_bucket).
        // `curr` is the dummy on entry and the node after it once
        // Unlinked; a marker is allocated per retired dummy, as an erased
        // element's. Nothing is retired through an array a doubling has
        // replaced (Buckets::replaced, read first): its count is frozen at
        // its slots, under which every dummy of the newest array's new
        // half is dead, and its slots lack theirs, so a dummy of the new
        // half retired through it would stay marked in the newest array's
        // slot until its bucket's next lookup (DESIGN 864 point 6). The
        // steps read the flag before their walk (_step_mask), which leaves
        // one stretch: a step that read it false before the doubling's
        // publish and met a dummy of the new half linked after it. Such a
        // dummy was linked by a thread that loaded the newest array, so
        // the flag's store happens before the load here that follows the
        // link to it: read here, the flag closes the stretch, and the
        // caller passes the dummy as live and retires nothing more through
        // that array (Replaced; DESIGN 874). The load lies on the
        // retirement's path alone, which a walk at steady state never
        // takes
        enum class Retirement : uint8_t { Unlinked, Lost, Replaced };

        SGCL_NOINLINE static Retirement _retire(Buckets& b, const tracked_ptr<NodeBase>& pred, tracked_ptr<NodeBase>& curr, tracked_ptr<NodeBase>& succ) noexcept {
            if (b.replaced.load(std::memory_order_relaxed)) [[unlikely]] {
                return Retirement::Replaced;
            }
            tracked_ptr<NodeBase> marker = _make_marker(succ);
            while (!curr->next.compare_exchange_strong(succ, marker, std::memory_order_seq_cst, std::memory_order_acquire)) {
                if (succ && succ->kind == Marker) {   // marked by another thread
                    marker = succ;
                    break;
                }
                marker->next.store(succ, std::memory_order_relaxed);   // the link changed (a node linked after the dummy): the marker takes the new successor
            }
            tracked_ptr<NodeBase> after = marker->next.load(std::memory_order_acquire);
            _release_slot(b, curr);
            if (!pred->next.compare_exchange_strong(curr, after, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return Retirement::Lost;
            }
            curr = after;
            return Retirement::Unlinked;
        }

        // Step (2) of _retire: the slot of the dummy's bucket let go of
        // it, when the array has that bucket and the slot still holds it
        static void _release_slot(Buckets& b, const tracked_ptr<NodeBase>& dummy) noexcept {
            const uint64_t bucket = _reverse(dummy->skey);
            if (bucket < b.slots.size()) {
                tracked_ptr<NodeBase> expected = dummy;
                atomic_ref(b.slots[bucket]).compare_exchange_strong(expected, tracked_ptr<NodeBase>(), std::memory_order_acq_rel, std::memory_order_relaxed);
            }
        }

        // The dummy of a bucket: the slot's, or made on first use; the
        // slot read with the hazard pointer of an atomic load (a slot is
        // released when its dummy is retired: the load keeps the dummy for
        // the reader, DESIGN 864). The dummy may be marked: a search from
        // it answers Retired and the caller re-makes it (_make_bucket)
        SGCL_INLINE_HOT tracked_ptr<NodeBase> _bucket(Buckets& b, size_type i) const noexcept {
            if (tracked_ptr<NodeBase> d = atomic_ref(b.slots[i]).load(std::memory_order_acquire)) {
                return d;
            }
            return const_cast<SplitList*>(this)->_make_bucket(b, i, tracked_ptr<NodeBase>());   // the list's structure, not the elements: constant to the caller
        }

        // The dummy of a bucket made on first use, or made fresh when the
        // slot holds one retired (its first link a marker): `expected` is
        // what the caller read in the slot, null or that retired dummy (no
        // second load of it); the bucket is folded into the count read now
        // (a stale caller's bucket at or above it becomes its ancestor's,
        // which precedes it in the list: the caller's walk from it is only
        // longer, and the ancestor's slot is read here; bucket 0 is the head);
        // the parent's dummy taken as its slot holds it (made first when
        // the slot is empty); a fresh DummyNode linked after the parent
        // where the search of its key finds no dummy, seq_cst (a link the
        // re-walk of _advance crosses), or another thread's fresh dummy of
        // this bucket found there adopted; a parent retired, before the
        // search or during it (Retired: the search's first load, of the
        // parent's link, read a marker), re-made from the value read and
        // all of it again. The parent is not asked first whether it is
        // marked: that is a load of its link with the hazard pointer of an
        // atomic load, 80 to 115 instructions on every insertion that
        // makes a dummy (a fill from empty makes one for nearly every
        // key), while the search's own first load answers the same
        // question (DESIGN 874); then the slot exchanged from the value
        // read, null or the retired dummy, to the dummy, seq_cst. Lost
        // against null (the retired dummy's slot released meanwhile): once
        // more from null, the dummy linked here found and adopted by the
        // next pass; lost against a live dummy: that one is taken and
        // ours, if we linked it, retired at once (_retire_twin), so that
        // two threads reviving one bucket leave one dummy; lost against a
        // marked dummy: once more from it. Never a reused node: a marked
        // dummy stays marked, and the exchange is always from the value
        // the thread read. The exchange and the load of _buckets after it
        // are seq_cst, the two of Dekker's pair with _grow's publish: a
        // dummy set into a stale array's slot is adopted into the newest
        // array's slot of the bucket when that is still empty (_adopt),
        // else it is the bucket's dummy there already or a stray, dead
        // under the newest count or taken by a lookup. Once per bucket per
        // life of the bucket's use
        SGCL_NOINLINE tracked_ptr<NodeBase> _make_bucket(Buckets& b, size_type i, tracked_ptr<NodeBase> expected) noexcept {
            for (;;) {
                const size_type used = b.used.load(std::memory_order_acquire);
                if (i & ~(used - 1)) [[unlikely]] {   // the caller's bucket is out of use: its ancestor's, whose slot is read now
                    i &= used - 1;
                    if (i == 0) {
                        return _head;
                    }
                    expected = atomic_ref(b.slots[i]).load(std::memory_order_acquire);
                }
                if (expected && !_marked(expected.get())) {
                    return expected;
                }
                tracked_ptr<NodeBase> parent = _bucket(b, _parent(i));
                const uint64_t skey = _dummy_key(i);
                const uint64_t mask = _dead_mask(used);
                tracked_ptr<NodeBase> fresh, dummy;
                tracked_ptr<NodeBase> pred, curr;
                bool linked = false;
                Hit hit;
                while ((hit = _find(b, nullptr, parent, skey, (const Key*)nullptr, pred, curr, mask)) == Hit::Absent) {
                    if (!fresh) {
                        fresh = make_tracked<DummyNode>(skey);
                    }
                    fresh->next.store(curr, std::memory_order_relaxed);
                    if (pred->next.compare_exchange_strong(curr, fresh, std::memory_order_seq_cst, std::memory_order_relaxed)) {   // seq_cst: a link the re-walk of _advance crosses (the same instruction as acq_rel on arm64 and x86-64)
                        dummy = fresh;
                        linked = true;
                        break;
                    }
                }
                if (hit == Hit::Retired) [[unlikely]] {
                    (void)_make_bucket(b, _parent(i), parent);   // the parent retired: re-made from the value read, then the link once more
                    continue;
                }
                if (hit == Hit::Found) {
                    dummy = curr;
                }
                if (atomic_ref(b.slots[i]).compare_exchange_strong(expected, dummy, std::memory_order_seq_cst, std::memory_order_acquire)) {
                    tracked_ptr<Buckets> now = _buckets.load(std::memory_order_seq_cst);
                    if (now.get() != &b) [[unlikely]] {
                        _adopt(*now, dummy, i);
                    }
                    return dummy;
                }
                if (expected.get() == dummy.get()) {
                    return dummy;   // set by another thread that found it
                }
                if (expected && !_marked(expected.get())) {   // another thread's dummy of this bucket is in the slot
                    if (linked) {
                        _retire_twin(b, dummy, parent, skey, mask);
                    }
                    return expected;
                }
                // null (the slot released meanwhile) or a dummy retired
                // meanwhile, the value the exchange read: once more from
                // it, the dummy linked here found and adopted
            }
        }

        // A dummy linked for a bucket that another thread's fresh dummy
        // reached the slot of first: marked and taken out by a search from
        // the parent, which unlinks it as any marked node and stops at the
        // other one; a twin the search could not reach (the parent retired
        // meanwhile) leaves with the next search that passes it
        SGCL_NOINLINE static void _retire_twin(Buckets& b, const tracked_ptr<NodeBase>& twin, const tracked_ptr<NodeBase>& parent, uint64_t skey, uint64_t mask) noexcept {
            tracked_ptr<NodeBase> succ = twin->next.load(std::memory_order_acquire);
            tracked_ptr<NodeBase> marker = _make_marker(succ);
            while (!twin->next.compare_exchange_strong(succ, marker, std::memory_order_seq_cst, std::memory_order_acquire)) {
                if (succ && succ->kind == Marker) {
                    break;
                }
                marker->next.store(succ, std::memory_order_relaxed);
            }
            tracked_ptr<NodeBase> pred, curr;
            (void)_find(b, nullptr, parent, skey, (const Key*)nullptr, pred, curr, mask);
        }

        // A dummy set into a stale array's slot adopted into the newest
        // array's slot of its bucket (_make_bucket): one exchange from
        // null; a lost one means the bucket has its dummy there, this one
        // or another, and a bucket the array lacks has none
        void _adopt(Buckets& newest, const tracked_ptr<NodeBase>& dummy, size_type i) noexcept {
            if (i < newest.slots.size()) {
                tracked_ptr<NodeBase> expected;
                atomic_ref(newest.slots[i]).compare_exchange_strong(expected, dummy, std::memory_order_seq_cst, std::memory_order_relaxed);
            }
        }

        // The bucket's dummy, or the nearest ancestor's whose slot holds
        // one, from which the walk is only longer: for an erasure, which
        // makes no dummy (_unlink_erased); `i` is left at the bucket whose
        // dummy was taken (bucket 0 the head)
        tracked_ptr<NodeBase> _bucket_or_parent(Buckets& b, size_type& i) const noexcept {
            for (;;) {
                tracked_ptr<NodeBase> d = atomic_ref(b.slots[i]).load(std::memory_order_acquire);
                if (d) {
                    return d;
                }
                i = _parent(i);
            }
        }

        // Insertion of a key that may be there (try_emplace, insert, the
        // weak containers, intern): one search, and the node
        // built by `make` only when the key is absent, linked where that
        // search found the key's place. The search is by `key`, of any
        // type the hash and the equality take, until the node exists,
        // and by the node's key after (a lost exchange searches again,
        // and `make` may have moved the key into the node).
        template<class K, class Make>
        SGCL_INLINE_HOT pair<iterator, bool> _insert_absent(const K& key, Make make) noexcept(noexcept(make())) {
            return _insert_absent(_hash(key), key, std::move(make));
        }

        // The same with the hash of `key` computed by the caller, who
        // needs it for the node too (intern: the entry keeps it). A
        // search answering Retired (the bucket's dummy retired meanwhile)
        // goes again from the bucket's dummy made fresh.
        template<class K, class Make>
        pair<iterator, bool> _insert_absent(size_t hash, const K& key, Make make) noexcept(noexcept(make())) {
            const uint64_t skey = _element_key(hash);
            tracked_ptr<NodeBase> node;
            tracked_ptr<Buckets> b = _buckets.load(std::memory_order_acquire);
            const size_type used = b->used.load(std::memory_order_acquire);
            const size_type bucket = hash & (used - 1);
            tracked_ptr<NodeBase> start = _bucket(*b, bucket);
            for (;;) {
                tracked_ptr<NodeBase> pred, curr;
                Hit hit = node ? _find(*b, &_equal, start, skey, &_key(node.get()), pred, curr, _dead_mask(used)) : _find(*b, &_equal, start, skey, &key, pred, curr, _dead_mask(used));
                if (hit == Hit::Found) {
                    return {iterator(curr), false};
                }
                if (hit == Hit::Retired) [[unlikely]] {
                    start = _make_bucket(*b, bucket, start);
                    continue;
                }
                if (!node) {
                    node = make();
                    node->skey = skey;
                }
                node->next.store(curr, std::memory_order_relaxed);
                if (pred->next.compare_exchange_strong(curr, node, std::memory_order_seq_cst, std::memory_order_relaxed)) {   // seq_cst: the store of Dekker's pair with _lower_start's load (_advance)
                    _count(1, *b, used);
                    _lower_start(bucket);
                    return {iterator(node), true};
                }
            }
        }

        // The insertion of one element given whole (insert): an argument
        // that carries the key as Traits reads it (the element, or for
        // the map a pair whose first is of the key type) goes through
        // the search first and is used only for an absent key; any other
        // is built into a node first, as by emplace, since the key is
        // known only once the element is
        template<class P>
        SGCL_INLINE_HOT pair<iterator, bool> _insert_value(P&& value) noexcept(std::is_nothrow_constructible_v<value_type, P&&>) {
            if constexpr (Traits::template carries_key<std::remove_cvref_t<P>>) {
                return _insert_absent(Traits::key(value), [&] { return _make_node(std::forward<P>(value)); });
            } else {
                return emplace(std::forward<P>(value));
            }
        }

        // Links a node holding the key of hash `hash`: into its bucket's
        // list at the split key, with the compare-exchange that makes it
        // an element of the container
        pair<iterator, bool> _insert(tracked_ptr<NodeBase> node, size_t hash) noexcept {
            const uint64_t skey = _element_key(hash);
            const Key& key = _key(node.get());
            tracked_ptr<Buckets> b = _buckets.load(std::memory_order_acquire);
            const size_type used = b->used.load(std::memory_order_acquire);
            const size_type bucket = hash & (used - 1);
            tracked_ptr<NodeBase> start = _bucket(*b, bucket);
            for (;;) {
                tracked_ptr<NodeBase> pred, curr;
                Hit hit = _find(*b, &_equal, start, skey, &key, pred, curr, _dead_mask(used));
                if (hit == Hit::Found) {
                    return {iterator(curr), false};
                }
                if (hit == Hit::Retired) [[unlikely]] {
                    start = _make_bucket(*b, bucket, start);
                    continue;
                }
                node->skey = skey;
                node->next.store(curr, std::memory_order_relaxed);
                if (pred->next.compare_exchange_strong(curr, node, std::memory_order_seq_cst, std::memory_order_relaxed)) {   // as in _insert_absent
                    _count(1, *b, used);
                    _lower_start(bucket);
                    return {iterator(node), true};
                }
            }
        }

        bool _erase(tracked_ptr<NodeBase> node, size_t hash) noexcept {
            tracked_ptr<NodeBase> succ = node->next.load(std::memory_order_acquire);
            for (;;) {
                if (succ && succ->kind == Marker) {
                    return false;
                }
                if (node->next.compare_exchange_strong(succ, _make_marker(succ), std::memory_order_acq_rel, std::memory_order_acquire)) {
                    tracked_ptr<Buckets> b = _buckets.load(std::memory_order_acquire);
                    const size_type used = b->used.load(std::memory_order_acquire);
                    _count(-1, *b, used);   // counted off as soon as the node is erased
                    _unlink_erased(*b, used, hash, _element_key(hash), &_key(node.get()));
                    return true;
                }
            }
        }

        // The count, on this thread's stripe, and the looks at the buckets
        // in use, `used` as the operation read it. They are doubled once
        // the elements outnumber them, looked at when an insertion brings
        // the stripe's count to a multiple of used / 128 (the count moves
        // by one, so a count that rises past a boundary lands on it, at
        // an insertion), that is at every insertion while the count is
        // small, where a chain of a few is already the cost and the sum of
        // the stripes is nothing next to it, and every used / 8 insertions
        // overall once it is large (a fixed 64 left a small map with a few
        // hundred elements in sixteen buckets for good): one exchange of
        // the count while it is below the array's slots, the doubling of
        // the array when it has reached them (_raise_used). They are
        // lowered once the elements fall below a quarter of them, looked
        // at when an erasure brings the stripe's count to a multiple of
        // the same interval but of 16 at least (a lowering is never
        // urgent, and the sum of the stripes at every erasure of a small
        // map cost 2-3 % of the erase): a load of the floor and, above it,
        // the sum of the stripes, then one exchange (_lower_used); never
        // in a table whose buckets do not follow the elements. A stripe's
        // count may be negative (a thread erases what another inserted):
        // its multiples of the interval are the same boundaries
        void _count(long delta, Buckets& b, size_type used) noexcept {
            const unsigned stripe = thread_stripe_index() % Stripes;   // the thread's own (thread_state.h)
            long n = _counters->cell[stripe].n.fetch_add(delta, std::memory_order_relaxed) + delta;
            if (delta > 0) {
                size_type interval = used / (Stripes * 8);   // a power of two, or 0 for a small count
                if ((n & long(interval ? interval - 1 : 0)) == 0 && size() > used) {
                    _raise_used(b, used);
                }
            } else if constexpr (Traits::buckets_follow_the_elements) {
                size_type interval = std::max<size_type>(used / (Stripes * 8), 16);
                if ((n & long(interval - 1)) == 0 && used > _counters->floor.load(std::memory_order_relaxed) && size() < used / 4) [[unlikely]] {
                    _lower_used(b, used);
                }
            }
        }

        // The buckets in use doubled by the insertion whose look found the
        // elements past them: one exchange of the count from what the
        // insertion read (a count changed meanwhile, up or down, stands:
        // the next look sees it), or the array doubled when the count has
        // reached its slots (_grow)
        SGCL_NOINLINE void _raise_used(Buckets& b, size_type used) noexcept {
            if (used < b.slots.size()) {
                b.used.compare_exchange_strong(used, used * 2, std::memory_order_acq_rel, std::memory_order_relaxed);
                return;
            }
            _grow(tracked_ptr<Buckets>(&b));
        }

        // The buckets in use lowered by the erasure whose look found the
        // elements below a quarter of them (DESIGN 864): to the largest
        // power of two at most four times the elements, never below the
        // floor, one exchange from what the erasure read (a count changed
        // meanwhile stands). Hysteresis against the doubling at a load of
        // one: after a lowering the load lies in [1/4, 1/2), after a
        // doubling at 1/2, so a change needs the elements to double or to
        // fall by four, and a map emptied in one bulk falls to the floor
        // in one step. No walk and no allocation: the dummies of the
        // buckets given up, dead from now on, leave with the operations
        // that pass them (_retire), each once
        SGCL_NOINLINE void _lower_used(Buckets& b, size_type used) noexcept {
            const size_type floor = _counters->floor.load(std::memory_order_relaxed);
            const size_type target = std::max(floor, std::bit_floor(size() * 4));
            if (target < used) {
                b.used.compare_exchange_strong(used, target, std::memory_order_acq_rel, std::memory_order_relaxed);
            }
        }

        // The array doubled by one thread at a time: the slots copied
        // (the words alone while every bucket is in use; with dead dummies
        // about, null for a dummy retired, whose bucket back in use gets a
        // fresh one from null — a dummy marked right after the copy is a
        // marked slot the next use of its bucket repairs, _make_bucket),
        // the rest null, its count of the buckets in use the new slots, or
        // the old
        // array's count when that was lowered meanwhile (the lowering
        // stands), and the new array published with a compare-exchange
        // (seq_cst: the load _make_bucket makes after its slot exchange
        // reads the newest array published before it); a thread that
        // finds a doubling under way, or the array changed since its look,
        // goes on with its insertion (the next look finds the array
        // doubled or doubles it), rather than copying an array of its own
        // to lose the exchange with
        void _grow(tracked_ptr<Buckets> old) noexcept {
            if (_buckets.load(std::memory_order_acquire) != old || _counters->growing.exchange(true, std::memory_order_acq_rel)) {
                return;
            }
            struct Done {
                atomic<bool>& flag;
                ~Done() { flag.store(false, std::memory_order_release); }
            } done{_counters->growing};
            if (_buckets.load(std::memory_order_acquire) != old) {
                return;
            }
            const size_type n = old->slots.size();
            const size_type used = old->used.load(std::memory_order_acquire);
            tracked_ptr<Buckets> b = make_tracked<Buckets>(n * 2);
            if (used < n) {
                // dead dummies about: one retired between its mark and the
                // release of its slot is copied as null, so that its bucket
                // back in use starts from null (a read of each dummy's link)
                for (size_type i = 0; i < n; ++i) {
                    tracked_ptr<NodeBase> d = atomic_ref(old->slots[i]).load(std::memory_order_acquire);
                    if (d && !_marked(d.get())) {
                        b->slots[i] = d;
                    }
                }
                b->used.store(used, std::memory_order_relaxed);
            } else {
                // every bucket in use: the slot words alone, no dummy read
                // (a read per slot of a dummy's link is a cache miss per
                // slot, +16 ns on every insertion of a fill, measured); a
                // dummy a stale look retires meanwhile stays in its slot,
                // marked, until the next use of its bucket repairs it
                for (size_type i = 0; i < n; ++i) {
                    b->slots[i] = atomic_ref(old->slots[i]).load(std::memory_order_acquire);
                }
            }
            // the old array's holders retire nothing through it from now on
            // (_step_mask), set before the publish: the new half has no
            // dummy until the publish, and a grower that stopped between
            // the two stores leaves no step retiring through the old count
            // meanwhile. The exchange cannot fail: once the list is shared
            // only _grow writes _buckets, under the growing flag, and this
            // one found _buckets == old after taking the flag (a seq_cst
            // store would do the same)
            old->replaced.store(true, std::memory_order_relaxed);
            _buckets.compare_exchange_strong(old, b, std::memory_order_seq_cst, std::memory_order_relaxed);
        }

        friend struct SplitListCheck;   // the start, the slots and the structure, for the tests

        // For a walk that keeps an element across the program's code
        // (sgcl::detail::HeldAccess, DESIGN 1511): each element with a word
        // of its node, as an iteration finds them (weakly consistent,
        // running no code of the program); and whether a node held so is
        // still in the list: an erasure marks the node's link first
        // (_marked), and the element lives on with its node, which the word
        // keeps (an element here dies with its node, by the collector)
        template<class F>
        bool _sgcl_for_each_held(F&& f) const {
            for (auto it = begin(); it != end(); ++it) {
                if (!f(static_cast<const void*>(std::addressof(*it)), tracked_ptr<const void>(it._node))) {
                    return false;
                }
            }
            return true;
        }

        static bool _sgcl_held_in(const SplitList&, const void* node) noexcept {
            return !_marked(static_cast<const NodeBase*>(node));
        }

        static constexpr bool _sgcl_concurrent = true;

        friend struct sgcl::detail::HeldAccess;

        atomic<tracked_ptr<Buckets>> _buckets;
        tracked_ptr<NodeBase> _head;        // the dummy of bucket 0: the head of the list
        tracked_ptr<Counters> _counters;    // the list's own, never shared: set by the constructors alone
        [[no_unique_address]] hasher _hash;
        [[no_unique_address]] key_equal _equal;
    };
}
