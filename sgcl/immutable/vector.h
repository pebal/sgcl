//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/immutable/detail/nothrow_iteration.h>

#include <algorithm>
#include <cassert>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <new>
#include <ranges>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::immutable {
    namespace detail {
        struct VectorCheck;   // the shape of a vector's tree, for the tests and the benchmark (below)

        // A branch of the trie of vector: 32 children, each a
        // branch or, at the lowest level, a leaf (VectorLeaf); which of the
        // two is known from the level, so the children are pointers to
        // void. Never modified once a vector holds it: a change is a copy
        // with one child replaced, and every other child is shared with
        // the branch it was copied from. A type of its own rather than an
        // array<tracked_ptr<void>, 32>, on purpose: the pool is per type,
        // so a page holds branches and nothing else, and the branches a
        // walk touches lie together.
        //
        // Made by make() only (the constructors are private), so that a
        // branch is always a managed object and the copy may shade its
        // source: the copy takes the words without the barrier
        // (tracked_ptr::store with barrier::off), then makes the
        // source reachable in this cycle through a tracked_ptr to it,
        // whose construction is the barrier. The source never changes,
        // so the marking, visiting it, marks every child the copy holds:
        // one barrier for the node in place of 32. Sound while the source
        // is held through the copy, which the version being copied does.
        struct VectorBranch {
            tracked_ptr<void> children[32];

            SGCL_INLINE_HOT static unique_ptr<VectorBranch> make() noexcept {
                return make_tracked<VectorBranch>();
            }

            // The copy: its words taken without the barrier, then, the
            // copy complete, the source shaded
            SGCL_INLINE_HOT static unique_ptr<VectorBranch> make(const VectorBranch& from) noexcept {
                unique_ptr<VectorBranch> copy = make_tracked<VectorBranch>(from);
                ((tracked_ptr<const VectorBranch>)&from).shade();
                return copy;
            }

        private:
            friend class sgcl::detail::MakerBase;

            VectorBranch() noexcept = default;

            SGCL_INLINE_HOT VectorBranch(const VectorBranch& o) noexcept {
                for (size_t i = 0; i < 32; ++i) {
                    children[i].store(o.children[i], barrier::off);
                }
            }
        };

        // A leaf: up to 32 elements, `count` of them constructed, always
        // the first ones. A leaf inside the trie is full; the tail (the
        // last leaf, held by the vector itself) is the one that may not
        // be. A leaf of a trivial type is a trivial object: the collector
        // has no map to build for it and no destructor to run. Otherwise
        // the elements live in a union, constructed one by one as a leaf
        // is filled and destroyed by the destructor, which the collector
        // runs when no version reaches the leaf any more: an element
        // holding tracked pointers is traced through the leaf's map, and
        // the unconstructed slots hold null pointers only (a fresh page is
        // zero, a destroyed tracked_ptr leaves null).
        template<class T, bool Trivial = std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T>>
        struct VectorLeaf {
            uint32_t count;
            T values[32];
        };

        template<class T>
        struct VectorLeaf<T, false> {
            uint32_t count = 0;
            union {
                T values[32];
            };

            VectorLeaf() noexcept {
            }

            VectorLeaf(const VectorLeaf&) = delete;
            VectorLeaf& operator=(const VectorLeaf&) = delete;

            ~VectorLeaf() {
                for (auto i = count; i > 0; --i) {
                    // rules-lint: ok E1: the elements stored by value in the leaf, which is what is being destroyed; nobody else ends them (RULES 3.7)
                    values[i - 1].~T();
                }
            }
        };

        // A tail that is not full: a leaf of a type of its own, so of a
        // pool of its own. push_back copies the tail at every push, and
        // pop_back and set do when they change it, and nearly every such
        // copy is dropped at the next push; the leaves of the trie live.
        // In one pool the two shared pages: a vector of a million elements
        // built by push_back held 73 MB of pages after a collection for
        // 8 MB of elements, every page keeping a few leaves of the trie
        // among the slots of dead tails, and a random read walked 32 times
        // the pages it needs. The tail that a push fills is made a
        // VectorLeaf (vector::_push_back), since it is the trie's next leaf
        // and is hung there as it is; one made full otherwise (a set of a
        // full tail) stays a VectorTail in the trie, which costs its page
        // nothing but a place among the tails.
        template<class T>
        struct VectorTail : VectorLeaf<T> {};

        // A relaxed branch of the RRB tree (Bagwell and Rompf, 2011): up
        // to 32 children whose subtrees need not be full, so that two
        // trees can be joined and a tree cut anywhere without copying
        // more than the edges. The ends count the elements cumulatively:
        // child j holds the positions from slots[j - 1].end() (0 for the
        // first) to slots[j].end(); a slot says whether its child is relaxed
        // branches too (the others are regular branches, indexed by
        // five bits of the position per level, or, at the lowest level,
        // leaves). A type of its own, of a pool of its own, as the
        // regular branch is; made and copied as that one is. The counts
        // stand each in a word of its own: a word of data reading as an
        // address in the heap is what the debug collector reports
        // (hamt.h, HamtHead).
        //
        // The children are raw storage, constructed in order as the branch
        // is filled, `count` of them, and destroyed by the destructor: a
        // branch made by a join or a cut is filled once, child by child,
        // and 32 default constructions it would overwrite cost more than
        // the filling (the words not constructed stay null: the page is
        // zeroed when the type takes it from the heap, and a destroyed
        // tracked_ptr leaves null, as HamtNode's entries rely on).
        struct VectorRelaxed {
            // A child and the count of the elements up to its end, side by
            // side: the walk reads the counts from the child's own on and
            // takes the child it stops at, one line of the node for both
            // The word beside the child: the end (the low 47 bits), and,
            // when the child is a relaxed branch, its density (16 bits from
            // bit 47: its children per element, scaled by 65536, rounded
            // down) and a mark (bit 63), so that a walk finds its next
            // child with a multiplication from what the slot it took in the
            // level above says, never reading the child's own head or
            // dividing. A word that stays below an address when the child
            // is not relaxed and far above every address when it is (a
            // word of data reading as an address in the heap is what the
            // debug collector reports).
            struct Slot {
                tracked_ptr<void> child;
                uint64_t word;

                static constexpr unsigned EndMaskBits = 47;
                static constexpr uint64_t EndMask = (uint64_t(1) << EndMaskBits) - 1;

                SGCL_INLINE_HOT size_t end() const noexcept {
                    return size_t(word & EndMask);
                }

                SGCL_INLINE_HOT bool relaxed() const noexcept {
                    return word >> 63;
                }

                SGCL_INLINE_HOT size_t density() const noexcept {
                    return size_t(word >> 47) & 0xFFFF;
                }
            };

            uint64_t count = 0;     // the children constructed, in use
            union {
                Slot slots[32];
            };

            SGCL_INLINE_HOT static unique_ptr<VectorRelaxed> make() noexcept {
                return make_tracked<VectorRelaxed>();
            }

            SGCL_INLINE_HOT static unique_ptr<VectorRelaxed> make(const VectorRelaxed& from) noexcept {
                unique_ptr<VectorRelaxed> copy = make_tracked<VectorRelaxed>(from);
                ((tracked_ptr<const VectorRelaxed>)&from).shade();
                return copy;
            }

        private:
            friend class sgcl::detail::MakerBase;

            VectorRelaxed() noexcept {
            }

            SGCL_INLINE_HOT VectorRelaxed(const VectorRelaxed& o) noexcept
            : count(o.count) {
                for (size_t i = 0; i < o.count; ++i) {
                    ::new (static_cast<void*>(&slots[i].child)) tracked_ptr<void>(o.slots[i].child, barrier::off);
                    slots[i].word = o.slots[i].word;
                }
            }

        public:
            VectorRelaxed& operator=(const VectorRelaxed&) = delete;

            SGCL_INLINE_HOT ~VectorRelaxed() {
                for (auto i = count; i > 0; --i) {
                    slots[i - 1].child.~tracked_ptr();
                }
            }

            // The child holding position i of the `size` elements under the
            // branch: the first whose end passes i, looked for from where i
            // falls when the children are of one size (exact for full ones,
            // one or two off for the children of a join or of a B-tree's
            // splits) and stepped from there
            SGCL_INLINE_HOT size_t find(size_t i, size_t density) const noexcept {
                size_t j = (i * density) >> 16;   // never past the last child: the density is rounded down
                while (j && slots[j - 1].end() > i) {
                    --j;
                }
                while (slots[j].end() <= i) {
                    ++j;
                }
                return j;
            }

            // The next child constructed, a word copied or moved in, with
            // the barrier: a branch is filled while cycles may come and go,
            // and a cycle that ends between the making and the filling
            // leaves it old, whose new words only the barrier's card shows
            SGCL_INLINE_HOT void add(const tracked_ptr<void>& link) noexcept {
                ::new (static_cast<void*>(&slots[count].child)) tracked_ptr<void>(link);
                ++count;
            }

            SGCL_INLINE_HOT void add(tracked_ptr<void>&& link) noexcept {
                ::new (static_cast<void*>(&slots[count].child)) tracked_ptr<void>(std::move(link));
                ++count;
            }
        };

        // A subtree as the operations on the RRB tree pass it around: the
        // link that holds its root (a child word of the node above, the
        // vector's root, a VectorTree's), the elements under it, its height
        // (0 for a leaf, 1 for a branch over leaves) and whether its root is
        // a relaxed branch. A regular branch does not know its size;
        // whoever holds it does (the parent's sizes, the vector's count), and
        // a Sub carries it. Plain words, no tracked_ptr of its own: the link
        // it names keeps the node, so a Sub is valid while that link's
        // owner is (a version the caller holds, a VectorTree of the
        // operation's frame).
        struct VectorSub {   // trivial: arrays of them are made without a word written
            const tracked_ptr<void>* link;
            size_t size;
            unsigned height;
            bool relaxed;
            uint32_t density;   // a relaxed subtree's density plus one, as the slot it was read from holds it; 0 when not known

            SGCL_INLINE_HOT const void* node() const noexcept {
                return link->get();
            }
        };

        // A subtree an operation made (a cut path, a joined edge), held
        // by its own tracked_ptr until it is linked into a node or a vector
        struct VectorTree {
            tracked_ptr<void> node;
            size_t size = 0;
            unsigned height = 0;
            bool relaxed = false;

            SGCL_INLINE_HOT VectorSub sub() const noexcept {
                return VectorSub{&node, size, height, relaxed};
            }
        };
    }

    // The immutable vector (the persistent vector of Clojure and Scala,
    // relaxed as RRB trees are: Bagwell and Rompf 2011, L'orange 2014):
    // a sequence every operation of which returns a new vector and leaves
    // the old one as it was, the two sharing everything but the path that changed. A trie of
    // 32-way nodes indexed by five bits of the position per level, and a
    // tail of up to 32 elements held apart from the trie: an element is
    // read by walking log32(n) branches (three for a million elements,
    // none for the last 32), `set` copies the branches on that path and
    // the leaf, five objects at most, `push_back` copies the tail and,
    // once in 32 pushes, the path a full tail is hung on, `pop_back` the
    // reverse. Nothing is ever modified: a vector held by any number of
    // threads is read by all of them without a lock, and a version is
    // published, and replaced by the next, through a copy_on_write or an
    // atomic; a state of a program is such a vector, and the next state a
    // new one, the two compared by their roots (the description in
    // docs/sgcl/immutable/README.md).
    //
    // The vector is four words: the size, the height of the trie, a
    // tracked_ptr to the root and one to the tail. It lives where a
    // tracked_ptr may, on a stack or inside a managed object, and a copy
    // of it is a copy of those words. The branches and the leaves are
    // managed objects that no version owns: a leaf reached by ten
    // versions is one leaf, and it is collected once the last of them is
    // dropped, which is the question a persistent structure without a
    // collector answers with a reference count per node and this one
    // does not have to answer at all. Elements are const through the
    // vector; a T holding tracked pointers is traced where it lives, in
    // a leaf. An element's copy constructor is what a change costs: the
    // 32 elements of a leaf at most, plus the branches.
    //
    // concat, take, drop, insert and erase in the middle cut and join
    // tries: a cut copies the path to the cut, a join the two edges that
    // meet, and the branches they leave not full become relaxed ones
    // (detail::VectorRelaxed), which carry the sizes of their children.
    // A vector whose root is relaxed is walked by those sizes down to
    // the first regular subtree and by five bits a level from there; a
    // vector built by push_back, set and take alone has a regular root
    // and reads as the persistent vector does.
    template<class T>
    class vector   // read as any range; == its own (a version and its copy by the trie); no family::sequence: nothing written in place
    : public mixin::comparable<vector<T>, T>
    , public mixin::container_ops<vector<T>, T> {
        using Branch = detail::VectorBranch;
        using Relaxed = detail::VectorRelaxed;
        using Sub = detail::VectorSub;
        using Tree = detail::VectorTree;
        using Leaf = detail::VectorLeaf<T>;
        using Tail = detail::VectorTail<T>;

        static constexpr unsigned Bits = 5;         // the bits of the position one level consumes
        static constexpr size_t Width = 1 << Bits;  // the children of a branch, the elements of a leaf
        static constexpr size_t Mask = Width - 1;
        static constexpr size_t MaxSize = Relaxed::Slot::EndMask;   // max_size(): the count beside a relaxed branch's child holds no more

        // A result past max_size(): out of line, the paths that check stay short
        [[noreturn]] SGCL_NOINLINE static void _too_long() {
            throw length_error("sgcl::immutable::vector: more than max_size() elements");
        }

        // What a change may throw: an element's copy (a leaf or the tail
        // copied) and its construction from the arguments. Out of memory
        // ends the program (make_tracked) and throws nothing.
        static constexpr bool NothrowCopy = std::is_nothrow_copy_constructible_v<T>;

        template<class... A>
        static constexpr bool NothrowMake = NothrowCopy && std::is_nothrow_constructible_v<T, A...>;

    public:
        using families = sgcl::families<sgcl::family::random_access<T>, sgcl::family::immutable<T>, sgcl::family::ordered<T>>;
        using value_type = T;
        using reference = const T&;
        using const_reference = const T&;
        using pointer = const T*;
        using const_pointer = const T*;
        using size_type = size_t;
        using difference_type = ptrdiff_t;

        // A random-access iterator: the position and the vector it is in,
        // with the leaf of the position remembered so that a walk costs
        // the trie once in 32 elements. It keeps nothing alive: valid
        // while the vector object it was taken from exists (a version held
        // elsewhere is another object), as an iterator of std is.
        class const_iterator {
        public:
            using iterator_concept = std::random_access_iterator_tag;
            using iterator_category = std::random_access_iterator_tag;
            using value_type = T;
            using reference = const T&;
            using pointer = const T*;
            using difference_type = ptrdiff_t;

            const_iterator() noexcept = default;
            const_iterator(const const_iterator&) noexcept = default;
            const_iterator& operator=(const const_iterator&) noexcept = default;

            // A dead iterator keeps no word that the conservative scan of
            // the stack could take for a root
            SGCL_INLINE_HOT ~const_iterator() noexcept {   // volatile, as tracked_ptr's: a store the compiler may not drop as dead
                *(void* volatile*)&_vector = nullptr;
                *(void* volatile*)&_leaf = nullptr;
            }

            SGCL_INLINE_HOT reference operator*() const noexcept {
                if (_index - _first >= _count) {
                    _vector->_leaf_of(_index, _leaf, _first, _count);
                }
                return _leaf[_index - _first];
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept {
                return std::addressof(**this);
            }

            SGCL_INLINE_HOT reference operator[](difference_type n) const noexcept {
                return *(*this + n);
            }

            SGCL_INLINE_HOT const_iterator& operator++() noexcept {
                ++_index;
                return *this;
            }

            SGCL_INLINE_HOT const_iterator operator++(int) noexcept {
                auto tmp = *this;
                ++_index;
                return tmp;
            }

            SGCL_INLINE_HOT const_iterator& operator--() noexcept {
                --_index;
                return *this;
            }

            SGCL_INLINE_HOT const_iterator operator--(int) noexcept {
                auto tmp = *this;
                --_index;
                return tmp;
            }

            SGCL_INLINE_HOT const_iterator& operator+=(difference_type n) noexcept {
                _index += n;
                return *this;
            }

            SGCL_INLINE_HOT const_iterator& operator-=(difference_type n) noexcept {
                _index -= n;
                return *this;
            }

            SGCL_INLINE_HOT friend const_iterator operator+(const_iterator it, difference_type n) noexcept {
                it._index += n;
                return it;
            }

            SGCL_INLINE_HOT friend const_iterator operator+(difference_type n, const_iterator it) noexcept {
                it._index += n;
                return it;
            }

            SGCL_INLINE_HOT friend const_iterator operator-(const_iterator it, difference_type n) noexcept {
                it._index -= n;
                return it;
            }

            SGCL_INLINE_HOT friend difference_type operator-(const const_iterator& a, const const_iterator& b) noexcept {
                return difference_type(a._index) - difference_type(b._index);
            }

            SGCL_INLINE_HOT friend bool operator==(const const_iterator& a, const const_iterator& b) noexcept {
                return a._index == b._index;
            }

            SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const const_iterator& a, const const_iterator& b) noexcept {
                return a._index <=> b._index;
            }

        private:
            friend class vector;

            SGCL_INLINE_HOT const_iterator(const vector* vector, size_t index) noexcept
            : _vector(vector)
            , _index(index) {
            }

            // rules-lint: ok P1: an iterator of the vector's, valid while that vector object lives, as std's; it holds nothing (RULES 3.5)
            const vector* _vector = nullptr;
            size_t _index = 0;
            // rules-lint: ok P1: a leaf of _vector, whose root holds it for as long as the iterator is valid (RULES 3.5)
            mutable const T* _leaf = nullptr;   // the elements of the leaf holding _first, when looked up
            mutable size_t _first = 0;          // the position the leaf begins at
            mutable size_t _count = 0;          // its elements: 0 until looked up
        };

        using iterator = const_iterator;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;
        using reverse_iterator = const_reverse_iterator;

        vector() noexcept = default;

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT vector(InputIt first, InputIt last) noexcept(detail::nothrow_iteration<InputIt> && std::is_nothrow_constructible_v<T, std::iter_reference_t<InputIt>>) {
            _construct_range(std::move(first), std::move(last));
        }

        // From a range of what the elements are made of (as the mutable
        // containers take one), as C++23's from_range, its one form (DESIGN
        // 1021); the end may be a sentinel
        template<sgcl::detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT vector(from_range_t, R&& r) noexcept(noexcept(std::ranges::begin(r)) && noexcept(std::ranges::end(r)) && detail::nothrow_iteration<std::ranges::iterator_t<R>, std::ranges::sentinel_t<R>> && std::is_nothrow_constructible_v<T, std::ranges::range_reference_t<R>>) {
            _construct_range(std::ranges::begin(r), std::ranges::end(r));
        }

        SGCL_INLINE_HOT vector(std::initializer_list<T> ilist) noexcept(NothrowCopy)
        : vector(ilist.begin(), ilist.end()) {
        }

        vector(const vector&) noexcept = default;
        vector(vector&&) noexcept = default;
        vector& operator=(const vector&) noexcept = default;
        vector& operator=(vector&&) noexcept = default;

        // The elements
        SGCL_INLINE_HOT const_reference operator[](size_type i) const noexcept {
            assert(i < _size);
            return _at(i);
        }

        SGCL_INLINE_HOT const_reference at(size_type i) const {
            if (i >= _size) {
                throw out_of_range("sgcl::immutable::vector::at");
            }
            return _at(i);
        }

        SGCL_INLINE_HOT const_reference front() const noexcept {
            assert(_size > 0);
            return _at(0);
        }

        SGCL_INLINE_HOT const_reference back() const noexcept {
            assert(_size > 0);
            return _tail->values[_tail_count() - 1];
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(this, 0);
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(this, _size);
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        SGCL_INLINE_HOT const_reverse_iterator rbegin() const noexcept {
            return const_reverse_iterator(end());
        }

        SGCL_INLINE_HOT const_reverse_iterator rend() const noexcept {
            return const_reverse_iterator(begin());
        }

        SGCL_INLINE_HOT const_reverse_iterator crbegin() const noexcept {
            return rbegin();
        }

        SGCL_INLINE_HOT const_reverse_iterator crend() const noexcept {
            return rend();
        }

        // The size
        SGCL_INLINE_HOT size_type size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        // The most elements a vector holds: 2^47 - 1, what the count beside
        // a child of a relaxed branch holds (detail::VectorRelaxed::Slot,
        // 47 bits). Sharing reaches it with a few KB of nodes (a vector
        // concatenated with itself doubles at the cost of its two edges), so
        // every operation that adds elements checks its result against it
        // once, at entry, and throws length_error past it, as std does
        SGCL_INLINE_HOT constexpr size_type max_size() const noexcept {
            return MaxSize;
        }

        // The height of the trie: how many branches a random access
        // walks, for the curious and the tests
        SGCL_INLINE_HOT unsigned depth() const noexcept {
            return _root ? unsigned(_shift / Bits) : 0;
        }

        // The vector with `value` after its last element: the tail copied
        // with one more element (a full tail is first hung on the trie as
        // it is, along a copied path, and the new tail holds `value` alone);
        // length_error on a vector of max_size() elements
        SGCL_INLINE_HOT vector push_back(const T& value) const {
            return _push_back(value);
        }

        SGCL_INLINE_HOT vector push_back(T&& value) const {
            return _push_back(std::move(value));
        }

        template<class... A>
        SGCL_INLINE_HOT vector emplace_back(A&&... a) const {
            return _push_back(std::forward<A>(a)...);
        }

        // The vector without its last element: the tail copied one element
        // shorter, or, when the tail held one element, the trie's last
        // leaf taken out along a copied path to be the tail
        vector pop_back() const noexcept(NothrowCopy) {
            assert(_size > 0);
            if (_size == 1) {
                return vector();
            }
            auto count = _tail_count();
            if (count > 1) {
                return vector(_size - 1, _shift, _relaxed, _root, _copy_leaf<Tail>(*_tail, count - 1));
            }
            if (_relaxed) {   // the tree's last leaf, whatever its count, is the tail: the tree cut before it
                return _cut_last_leaf();
            }
            auto last = _size - 2;   // the new last element, in the trie's last leaf
            tracked_ptr<Leaf> tail = static_pointer_cast<Leaf>(_leaf_link(last));
            if (last < Width) {      // that leaf was the trie's only one: the trie is empty now
                return vector(_size - 1, 0, false, nullptr, tail);
            }
            unique_ptr<Branch> root = _pop_leaf(_shift, *_branch(), last);
            if (_shift > Bits && !root->children[1]) {   // one child left: the trie loses a level
                return vector(_size - 1, _shift - Bits, false, root->children[0], tail);
            }
            return vector(_size - 1, _shift, false, std::move(root), tail);
        }

        // The vector with the element at `i` replaced: the path to its leaf
        // copied, log32(n) branches and the leaf, everything else shared
        SGCL_INLINE_HOT vector set(size_type i, const T& value) const {
            return _set(i, value);
        }

        SGCL_INLINE_HOT vector set(size_type i, T&& value) const {
            return _set(i, std::move(value));
        }

        // The vector with f(element) in place of the element at `i`: set
        // of what f gives of the old one, f called once, out_of_range
        // when i >= size() (f not called). The value is made before the
        // path is copied, so f may read this vector
        template<class F>
        requires std::invocable<F&, const T&> && std::convertible_to<std::invoke_result_t<F&, const T&>, T>
        SGCL_INLINE_HOT vector update(size_type i, F f) const {
            if (i >= _size) {
                throw out_of_range("sgcl::immutable::vector::update");
            }
            T value(f(_at(i)));
            return _set(i, std::move(value));
        }

        // This vector's elements, then other's: the right edge of this
        // trie (its tail hung on it as a leaf) and the left edge of
        // other's joined level by level, the children of the nodes that
        // meet redistributed so that a node has at most two more than the
        // fewest that hold them (L'orange's concatenation), the nodes that
        // keep their contents shared, not copied; other's tail the tail.
        // O(log n): the two edges, a node of at most 64 children a level.
        // length_error when the two hold more than max_size() elements
        // together, checked before anything is made
        vector concat(const vector& other) const {
            if (other._size > MaxSize - _size) [[unlikely]] {
                _too_long();
            }
            if (empty()) {
                return other;
            }
            if (other.empty()) {
                return *this;
            }
            auto total = _size + other._size;
            if (!other._root) {   // other is a tail alone: into this tail, a full one hung on the trie
                auto count = _tail_count();
                auto more = uint32_t(other._size);
                if (count + more <= Width) {
                    return vector(total, _shift, _relaxed, _root, _joined_leaf<Tail>(*_tail, count, *other._tail, 0, more));
                }
                auto fill = uint32_t(Width - count);
                vector v = *this;
                v._tail = _joined_leaf<Leaf>(*_tail, count, *other._tail, 0, fill);
                v._size = _tail_offset() + Width;
                v._absorb_tail();
                v._tail = _copy_leaf<Tail>(*other._tail, more, fill);
                v._size = total;
                return v;
            }
            tracked_ptr<void> tail_link = _tail;
            Sub leaf{&tail_link, _tail_count(), 0, false};
            if (!_root) {
                return _finish(_concat(leaf, other._root_sub()), other._tail, total);
            }
            Tree left = _concat(_root_sub(), leaf);
            return _finish(_concat(left.sub(), other._root_sub()), other._tail, total);
        }

        // The first n elements (all of them when n >= size()): the path to
        // the cut copied, the leaf it falls in the tail. A vector built by
        // push_back stays regular.
        vector take(size_type n) const noexcept(NothrowCopy) {
            if (n >= _size) {
                return *this;
            }
            if (n == 0) {
                return vector();
            }
            auto offset = _tail_offset();
            if (n > offset) {
                return vector(n, _shift, _relaxed, _root, _copy_leaf<Tail>(*_tail, uint32_t(n - offset)));
            }
            size_t first;
            const Leaf* leaf = _tree_leaf(n - 1, first);
            auto kept = uint32_t(n - first);
            tracked_ptr<Leaf> tail = kept == leaf->count ? tracked_ptr<Leaf>(const_cast<Leaf*>(leaf)) : tracked_ptr<Leaf>(_copy_leaf<Tail>(*leaf, kept));
            if (first == 0) {
                return vector(n, 0, false, nullptr, tail);
            }
            return _finish(_take(_root_sub(), first), tail, n);
        }

        // The elements after the first n (none when n >= size()): the path
        // to the cut copied, its branches relaxed
        vector drop(size_type n) const noexcept(NothrowCopy) {
            if (n == 0) {
                return *this;
            }
            if (n >= _size) {
                return vector();
            }
            auto offset = _tail_offset();
            if (n >= offset) {
                return vector(_size - n, 0, false, nullptr, _copy_leaf<Tail>(*_tail, uint32_t(_size - offset), uint32_t(n - offset)));
            }
            return _finish(_drop(_root_sub(), n), _tail, _size - n);
        }

        // n elements from pos (as many as there are, by default and when
        // fewer are left): drop(pos).take(n); out_of_range when pos > size()
        vector subrange(size_type pos, size_type n = npos) const {
            if (pos > _size) {
                throw out_of_range("sgcl::immutable::vector::subrange");
            }
            return drop(pos).take(n);
        }

        // The vector with `value` before the element at pos (at the end
        // when pos == size()): the vector cut at pos and joined around the
        // value, O(log n); out_of_range when pos > size()
        vector insert(size_type pos, const T& value) const {
            return _insert(pos, value);
        }

        vector insert(size_type pos, T&& value) const {
            return _insert(pos, std::move(value));
        }

        // The elements of `values` before the element at pos; length_error
        // when the two hold more than max_size() elements together
        vector insert(size_type pos, const vector& values) const {
            if (pos > _size) {
                throw out_of_range("sgcl::immutable::vector::insert");
            }
            if (values._size > MaxSize - _size) [[unlikely]] {
                _too_long();
            }
            return take(pos).concat(values).concat(drop(pos));
        }

        // The vector with `value` before its first element; length_error on
        // a vector of max_size() elements (concat's check)
        SGCL_INLINE_HOT vector push_front(const T& value) const {
            return vector().push_back(value).concat(*this);
        }

        SGCL_INLINE_HOT vector push_front(T&& value) const {
            return vector().push_back(std::move(value)).concat(*this);
        }

        // The vector without the element at pos (out_of_range when pos >=
        // size()), and without the elements [first, last) (out_of_range
        // when first > last or last > size()): cut and joined
        vector erase(size_type pos) const {
            if (pos >= _size) {
                throw out_of_range("sgcl::immutable::vector::erase");
            }
            auto offset = _tail_offset();
            if (pos >= offset) {   // in the tail: a tail one shorter, or the last element popped
                auto count = _tail_count();
                if (count == 1) {
                    return pop_back();
                }
                return vector(_size - 1, _shift, _relaxed, _root, _copy_leaf_without<Tail>(*_tail, count, uint32_t(pos - offset)));
            }
            // the leaf one shorter along a copied path, merged with a
            // neighbour when less than half full (a B-tree's erase)
            Tree tree = _erase_in(_root_sub(), pos);
            if (!tree.node) {   // the tree's one element: the tail alone left
                return vector(_size - 1, 0, false, nullptr, _tail);
            }
            return _finish(std::move(tree), _tail, _size - 1);
        }

        vector erase(size_type first, size_type last) const {
            if (first > last || last > _size) {
                throw out_of_range("sgcl::immutable::vector::erase");
            }
            if (first == last) {
                return *this;
            }
            return take(first).concat(drop(last));
        }

        // The elements pred accepts, in their order: a leaf whose
        // elements pred accepts all is kept, and so is every subtree
        // without a leaf changed; the others made anew, the branches above
        // them relaxed. This vector itself when pred accepts every element.
        template<class Pred>
        requires std::predicate<Pred&, const T&>
        vector filter(Pred pred) const noexcept(NothrowCopy && std::is_nothrow_invocable_v<Pred&, const T&>) {
            if (empty()) {
                return *this;
            }
            size_t removed = 0;
            Tree tree;
            if (_root) {
                tree = _filtered(_root_sub(), pred, removed);
            }
            auto count = _tail_count();
            unique_ptr<Tail> kept;   // made at the first element left out
            for (uint32_t i = 0; i < count; ++i) {
                if (pred(_tail->values[i])) {
                    if (kept) {
                        _append(*kept, _tail->values[i]);
                    }
                } else if (!kept) {
                    kept = _copy_leaf<Tail>(*_tail, i);
                }
            }
            if (kept) {
                removed += count - kept->count;
            }
            if (removed == 0) {
                return *this;
            }
            size_t total = _size - removed;
            if (total == 0) {
                return vector();
            }
            tracked_ptr<Leaf> tail;
            if (!kept) {
                tail = _tail;
            } else if (kept->count) {
                tail = std::move(kept);
            } else {   // the tail emptied: the tree's last leaf is the tail
                Sub s = tree.sub();
                while (s.height > 0) {
                    s = _child(s, _slots(s) - 1);
                }
                tail = tracked_ptr<Leaf>(const_cast<Leaf*>(static_cast<const Leaf*>(s.node())));
                tree = tree.size == s.size ? Tree{} : _take(tree.sub(), tree.size - s.size);
            }
            return _finish(std::move(tree), std::move(tail), total);
        }

        // f(element) in place of every element pred accepts: the shape of
        // the trie kept, the leaves with an element changed and the
        // branches above them copied, every other subtree shared; this
        // vector itself when pred accepts none
        template<class Pred, class F>
        requires std::predicate<Pred&, const T&> && std::invocable<F&, const T&> && std::convertible_to<std::invoke_result_t<F&, const T&>, T>
        vector update_if(Pred pred, F f) const {
            if (empty()) {
                return *this;
            }
            tracked_ptr<void> root = _root;
            if (_root) {
                if (auto r = _updated(_root, _shift, _relaxed, pred, f)) {
                    root = std::move(r);
                }
            }
            tracked_ptr<Leaf> tail = _tail;
            if (auto t = _updated_leaf<Tail>(*_tail, pred, f)) {
                tail = std::move(t);
            }
            if (root == _root && tail == _tail) {
                return *this;
            }
            return vector(_size, _shift, _relaxed, std::move(root), std::move(tail));
        }

        SGCL_INLINE_HOT friend bool operator==(const vector& a, const vector& b) requires req::equatable<T> {
            if (a._root == b._root && a._tail == b._tail && a._size == b._size) {   // the same trie and tail: a version and its copy
                return true;
            }
            return a._size == b._size && std::equal(a.begin(), a.end(), b.begin());
        }

        SGCL_INLINE_HOT friend bool operator!=(const vector& a, const vector& b) requires req::equatable<T> {
            return !(a == b);
        }

    private:
        // The elements of a range appended to a vector being constructed,
        // one leaf at a time; the end may be a sentinel
        template<class It, class S>
        void _construct_range(It first, S last) noexcept(detail::nothrow_iteration<It, S> && std::is_nothrow_constructible_v<T, std::iter_reference_t<It>>) {
            for (; first != last; ++first) {
                auto count = _tail_count();
                if (count == Width) {   // the tail full: into the trie, a new one begun
                    _absorb_tail();
                    count = 0;
                }
                if (count == 0) {
                    _tail = _make_leaf();
                }
                _append(*_tail, *first);   // in place: nobody holds this vector yet
                ++_size;
            }
        }

        friend struct detail::DiffAccess;   // the tree, for diff and merge3 (diff.h)
        friend struct detail::VectorCheck;  // the tree's invariants and fill, for the tests and the benchmark

        SGCL_INLINE_HOT vector(size_t size, size_t shift, bool relaxed, tracked_ptr<void> root, tracked_ptr<Leaf> tail) noexcept
        : _size(size)
        , _shift(uint32_t(shift))
        , _relaxed(relaxed)
        , _root(std::move(root))
        , _tail(std::move(tail)) {
            if (relaxed) {
                _recip = uint16_t(_density(static_cast<const Relaxed*>(_root.get())->count, size - _tail->count));
            }
        }

        SGCL_INLINE_HOT const Branch* _branch() const noexcept {
            return static_cast<const Branch*>(_root.get());
        }

        // Where the tail begins: every element from there on is in it. A
        // regular trie holds whole leaves, so the size says it; a relaxed
        // one does not, and the tail its count
        SGCL_INLINE_HOT size_t _tail_offset() const noexcept {
            if (!_relaxed) [[likely]] {
                return _size < Width ? 0 : ((_size - 1) >> Bits) << Bits;
            }
            return _size - _tail->count;
        }

        SGCL_INLINE_HOT uint32_t _tail_count() const noexcept {
            return uint32_t(_size - _tail_offset());
        }

        // The regular trie's road first, as it was before the relaxed one:
        // the tail by the size alone, the trie by the word of the shift,
        // which holds the relaxed mark beside it (one load for both); a
        // relaxed vector, whose tail the size does not place, goes out of
        // line from either branch
        SGCL_INLINE_HOT const T& _at(size_t i) const noexcept {
            auto offset = _size < Width ? 0 : ((_size - 1) >> Bits) << Bits;
            if (i >= offset) {
                if (!_relaxed) [[likely]] {
                    return _tail->values[i - offset];
                }
                return _relaxed_at(static_cast<const Relaxed*>(_root.get()), _tail.get(), _size, _shift, _recip, i);
            }
            if (!_relaxed) [[likely]] {
                return static_cast<const Leaf*>(_leaf_link(i).get())->values[i & Mask];
            }
            return _relaxed_at(static_cast<const Relaxed*>(_root.get()), _tail.get(), _size, _shift, _recip, i);
        }

        // An element of a relaxed vector, out of line, the tail included:
        // given the words it reads by value, so that the vector's address
        // does not escape and a loop over its regular road keeps its words
        // in registers
        // (pure: it writes nothing, so a call leaves the words of the
        // vector where the caller holds them)
        SGCL_NOINLINE __attribute__((pure)) static const T& _relaxed_at(const Relaxed* root, const Leaf* tail, size_t size, size_t shift, size_t density, size_t i) noexcept {
            auto offset = size - tail->count;
            if (i >= offset) {
                return tail->values[i - offset];
            }
            auto [leaf, first] = _relaxed_leaf_of(root, shift, density, i);
            return leaf->values[i - first];
        }

        // The link to the leaf holding position i, in the trie (i below
        // the tail): the branches walked from the root, five bits a level
        const tracked_ptr<void>& _leaf_link(size_t i) const noexcept {
            const Branch* node = _branch();
            for (auto level = _shift; level > Bits; level -= Bits) {
                node = static_cast<const Branch*>(node->children[(i >> level) & Mask].get());
            }
            return node->children[(i >> Bits) & Mask];
        }

        // For the iterator: the leaf holding position i, where it begins
        // and how many elements it has
        void _leaf_of(size_t i, const T*& leaf, size_t& first, size_t& count) const noexcept {
            auto offset = _tail_offset();
            if (i >= offset) {
                leaf = _tail->values;
                first = offset;
                count = _size - offset;
            } else if (!_relaxed) {
                leaf = static_cast<const Leaf*>(_leaf_link(i).get())->values;
                first = i & ~Mask;
                count = Width;
            } else {
                auto l = _relaxed_leaf(i, first);
                leaf = l->values;
                count = l->count;
            }
        }

        // The leaf of a relaxed tree holding position i, and the position
        // it begins at: each relaxed branch's child found by its sizes
        // (from i >> shift on, the first whose count passes i: a child
        // holds no more than a full one), each regular one's by five bits
        SGCL_INLINE_HOT const Leaf* _relaxed_leaf(size_t i, size_t& first) const noexcept {
            auto [leaf, at] = _relaxed_leaf_of(static_cast<const Relaxed*>(_root.get()), _shift, _recip, i);
            first = at;
            return leaf;
        }

        struct LeafAt {
            // rules-lint: ok P1: a result read at once by the caller, a method of the vector whose root holds the leaf (RULES 3.5)
            const Leaf* leaf;
            size_t first;
        };

        SGCL_NOINLINE __attribute__((pure)) static LeafAt _relaxed_leaf_of(const Relaxed* r, size_t shift, size_t density, size_t i) noexcept {
            size_t base = 0;
            for (;;) {   // relaxed branches: by the ends
                size_t j = r->find(i, density);
                auto& slot = r->slots[j];
                size_t before = j ? r->slots[j - 1].end() : 0;
                i -= before;
                base += before;
                const void* child = slot.child.get();
                if (shift == Bits) {
                    return {static_cast<const Leaf*>(child), base};
                }
                shift -= Bits;
                density = slot.density();
                if (!slot.relaxed()) {   // a regular subtree: by five bits a level
                    auto b = static_cast<const Branch*>(child);
                    for (; shift > Bits; shift -= Bits) {
                        b = static_cast<const Branch*>(b->children[(i >> shift) & Mask].get());
                    }
                    size_t k = (i >> Bits) & Mask;
                    return {static_cast<const Leaf*>(b->children[k].get()), base + (i & ~Mask)};
                }
                r = static_cast<const Relaxed*>(child);
            }
        }

        // The leaf of the tree (not the tail) holding position i, regular
        // or relaxed, and where it begins
        const Leaf* _tree_leaf(size_t i, size_t& first) const noexcept {
            if (_relaxed) {
                return _relaxed_leaf(i, first);
            }
            first = i & ~Mask;
            return static_cast<const Leaf*>(_leaf_link(i).get());
        }

        // A leaf holding nothing yet; a unique_ptr while it is filled, so
        // that an exception on the way destroys what was constructed. A
        // leaf of the trie, or a Tail for a tail that is not full
        template<class L = Leaf>
        SGCL_INLINE_HOT static unique_ptr<L> _make_leaf() noexcept {
            unique_ptr<L> leaf = make_tracked<L>();
            leaf->count = 0;
            return leaf;
        }

        // One more element constructed in a leaf, the count raised after
        template<class... A>
        SGCL_INLINE_HOT static void _append(Leaf& leaf, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            ::new (static_cast<void*>(&leaf.values[leaf.count])) T(std::forward<A>(a)...);
            ++leaf.count;
        }

        // A leaf holding copies of the elements [start, n) of `from`
        template<class L = Leaf>
        static unique_ptr<L> _copy_leaf(const Leaf& from, uint32_t n, uint32_t start = 0) noexcept(NothrowCopy) {
            unique_ptr<L> leaf = _make_leaf<L>();
            for (uint32_t i = start; i < n; ++i) {
                _append(*leaf, from.values[i]);
            }
            return leaf;
        }

        // A leaf of the first n elements of `a` and the elements [start,
        // start + m) of `b`
        template<class L = Leaf>
        static unique_ptr<L> _joined_leaf(const Leaf& a, uint32_t n, const Leaf& b, uint32_t start, uint32_t m) noexcept(NothrowCopy) {
            unique_ptr<L> leaf = _copy_leaf<L>(a, n);
            for (uint32_t i = start; i < start + m; ++i) {
                _append(*leaf, b.values[i]);
            }
            return leaf;
        }

        // The same with the element at `at` replaced by `value`
        template<class L = Leaf, class U>
        static unique_ptr<L> _copy_leaf(const Leaf& from, uint32_t n, uint32_t at, U&& value) noexcept(NothrowMake<U&&>) {
            unique_ptr<L> leaf = _make_leaf<L>();
            for (uint32_t i = 0; i < n; ++i) {
                if (i == at) {
                    _append(*leaf, std::forward<U>(value));
                } else {
                    _append(*leaf, from.values[i]);
                }
            }
            return leaf;
        }

        // A path of branches from `level` down to the leaf, each holding
        // the next as its first child
        static tracked_ptr<void> _new_path(size_t level, const tracked_ptr<void>& leaf) noexcept {
            if (level == 0) {
                return leaf;
            }
            unique_ptr<Branch> branch = Branch::make();
            branch->children[0] = _new_path(level - Bits, leaf);
            return branch;
        }

        // The subtrie under `node` (at `level`) with `leaf` hung at
        // position `index`: the branches on the path copied, the rest shared
        static unique_ptr<Branch> _push_leaf(size_t level, const Branch& node, size_t index, const tracked_ptr<void>& leaf) noexcept {
            unique_ptr<Branch> copy = Branch::make(node);
            auto i = (index >> level) & Mask;
            if (level == Bits) {
                copy->children[i] = leaf;
            } else if (auto child = node.children[i].get()) {
                copy->children[i] = _push_leaf(level - Bits, *static_cast<const Branch*>(child), index, leaf);
            } else {
                copy->children[i] = _new_path(level - Bits, leaf);
            }
            return copy;
        }

        // The subtrie under `node` without the leaf holding position
        // `index`, its last: the path copied; null when nothing is left
        static unique_ptr<Branch> _pop_leaf(size_t level, const Branch& node, size_t index) noexcept {
            auto i = (index >> level) & Mask;
            if (level == Bits) {
                if (i == 0) {
                    return nullptr;
                }
                unique_ptr<Branch> copy = Branch::make(node);
                copy->children[i] = nullptr;
                return copy;
            }
            unique_ptr<Branch> child = _pop_leaf(level - Bits, *static_cast<const Branch*>(node.children[i].get()), index);
            if (!child && i == 0) {
                return nullptr;
            }
            unique_ptr<Branch> copy = Branch::make(node);
            copy->children[i] = std::move(child);
            return copy;
        }

        // The subtrie under `node` with the element at `index` replaced
        template<class U>
        static unique_ptr<Branch> _set_in(size_t level, const Branch& node, size_t index, U&& value) noexcept(NothrowMake<U&&>) {
            unique_ptr<Branch> copy = Branch::make(node);
            auto i = (index >> level) & Mask;
            if (level == Bits) {
                auto& leaf = *static_cast<const Leaf*>(node.children[i].get());
                copy->children[i] = _copy_leaf(leaf, leaf.count, uint32_t(index & Mask), std::forward<U>(value));
            } else {
                copy->children[i] = _set_in(level - Bits, *static_cast<const Branch*>(node.children[i].get()), index, std::forward<U>(value));
            }
            return copy;
        }

        // The full tail hung on the trie as its next leaf, on a vector
        // nobody else holds (one being built): the root replaced, the
        // trie given a level when it is full at its height
        void _absorb_tail() noexcept {
            auto index = _size - Width;   // where the tail begins
            if (_relaxed) {   // the tail joined to the relaxed edge
                tracked_ptr<void> tail_link = _tail;
                Tree tree = _collapse(_concat(Sub{&_root, index, unsigned(_shift / Bits), true}, Sub{&tail_link, Width, 0, false}));
                _root = std::move(tree.node);
                _shift = uint32_t(tree.height * Bits);
                _relaxed = tree.relaxed;
                if (tree.relaxed) {
                    _recip = uint16_t(_density(static_cast<const Relaxed*>(_root.get())->count, tree.size));
                }
                return;
            }
            if (!_root) {
                unique_ptr<Branch> root = Branch::make();
                root->children[0] = _tail;
                _root = std::move(root);
                _shift = Bits;
            } else if (index == Width << _shift) {
                unique_ptr<Branch> root = Branch::make();
                root->children[0] = _root;
                root->children[1] = _new_path(_shift, _tail);
                _root = std::move(root);
                _shift += Bits;
            } else {
                _root = _push_leaf(_shift, *_branch(), index, _tail);
            }
        }

        template<class... A>
        vector _push_back(A&&... a) const {
            if (_size == MaxSize) [[unlikely]] {
                _too_long();
            }
            vector v = *this;
            auto count = _tail_count();
            if (count == Width) {
                v._absorb_tail();
                count = 0;
            }
            if (count == Width - 1) {   // the tail this push fills is the trie's next leaf: made in the trie's pool, hung there as it is
                unique_ptr<Leaf> tail = _copy_leaf(*_tail, count);
                _append(*tail, std::forward<A>(a)...);
                v._tail = std::move(tail);
            } else {
                unique_ptr<Tail> tail = count ? _copy_leaf<Tail>(*_tail, count) : _make_leaf<Tail>();
                _append(*tail, std::forward<A>(a)...);
                v._tail = std::move(tail);
            }
            ++v._size;
            return v;
        }

        template<class U>
        SGCL_INLINE_HOT vector _set(size_type i, U&& value) const {
            if (i >= _size) {
                throw out_of_range("sgcl::immutable::vector::set");
            }
            auto offset = _tail_offset();
            if (i >= offset) {
                return vector(_size, _shift, _relaxed, _root, _copy_leaf<Tail>(*_tail, _tail_count(), uint32_t(i - offset), std::forward<U>(value)));
            }
            if (_relaxed) {
                return vector(_size, _shift, true, _set_relaxed(*static_cast<const Relaxed*>(_root.get()), _shift, offset, i, std::forward<U>(value)), _tail);
            }
            return vector(_size, _shift, false, _set_in(_shift, *_branch(), i, std::forward<U>(value)), _tail);
        }

        // The relaxed subtree with the element at `index` (from its first)
        // replaced: the path copied, a regular subtree on it by _set_in
        template<class U>
        static unique_ptr<Relaxed> _set_relaxed(const Relaxed& node, size_t shift, size_t size, size_t index, U&& value) noexcept(NothrowMake<U&&>) {
            size_t j = node.find(index, _density(node.count, size));
            size_t before = j ? node.slots[j - 1].end() : 0;
            index -= before;
            size = node.slots[j].end() - before;
            unique_ptr<Relaxed> copy = Relaxed::make(node);
            const void* child = node.slots[j].child.get();
            if (shift == Bits) {
                auto& leaf = *static_cast<const Leaf*>(child);
                copy->slots[j].child = _copy_leaf(leaf, leaf.count, uint32_t(index), std::forward<U>(value));
            } else if (node.slots[j].relaxed()) {
                copy->slots[j].child = _set_relaxed(*static_cast<const Relaxed*>(child), shift - Bits, size, index, std::forward<U>(value));
            } else {
                copy->slots[j].child = _set_in(shift - Bits, *static_cast<const Branch*>(child), index, std::forward<U>(value));
            }
            return copy;
        }

        template<class U>
        vector _insert(size_type pos, U&& value) const {
            if (pos > _size) {
                throw out_of_range("sgcl::immutable::vector::insert");
            }
            if (_size == MaxSize) [[unlikely]] {
                _too_long();
            }
            if (pos == _size) {
                return _push_back(std::forward<U>(value));
            }
            auto offset = _tail_offset();
            if (pos >= offset) {   // in the tail: a tail one longer while it has room
                auto count = _tail_count();
                if (count < Width) {
                    return vector(_size + 1, _shift, _relaxed, _root, _copy_leaf_inserting<Tail>(*_tail, count, uint32_t(pos - offset), std::forward<U>(value)));
                }
            } else {   // into its leaf along a copied path, a full node split in two as a B-tree's
                Tree made[2];
                size_t m = _insert_in(_root_sub(), pos, made, std::forward<U>(value));
                if (m == 1) {
                    return vector(_size + 1, _shift, true, std::move(made[0].node), _tail);
                }
                unique_ptr<Relaxed> root = Relaxed::make();   // the root split: a level more
                size_t total = 0;
                _put(*root, 0, std::move(made[0]), total);
                _put(*root, 1, std::move(made[1]), total);
                return vector(_size + 1, _shift + Bits, true, std::move(root), _tail);
            }
            return take(pos)._push_back(std::forward<U>(value)).concat(drop(pos));
        }

        // A leaf of the n elements of `from` with one built from a... at k
        template<class L = Leaf, class... A>
        static unique_ptr<L> _copy_leaf_inserting(const Leaf& from, uint32_t n, uint32_t k, A&&... a) noexcept(NothrowMake<A...>) {
            unique_ptr<L> leaf = _make_leaf<L>();
            for (uint32_t i = 0; i < k; ++i) {
                _append(*leaf, from.values[i]);
            }
            _append(*leaf, std::forward<A>(a)...);
            for (uint32_t i = k; i < n; ++i) {
                _append(*leaf, from.values[i]);
            }
            return leaf;
        }

        // A leaf of the n elements of `from` but the one at k
        template<class L = Leaf>
        static unique_ptr<L> _copy_leaf_without(const Leaf& from, uint32_t n, uint32_t k) noexcept(NothrowCopy) {
            unique_ptr<L> leaf = _make_leaf<L>();
            for (uint32_t i = 0; i < n; ++i) {
                if (i != k) {
                    _append(*leaf, from.values[i]);
                }
            }
            return leaf;
        }

        // The child of branch t that position i belongs to (i, from the
        // first of t, may be t's size: after its last element), and the
        // elements before that child; an insertion at a child's end goes
        // into that child, so that a leaf about to be full is filled
        static size_t _child_at(const Sub& t, size_t i, size_t& before) noexcept {
            if (t.relaxed) {
                auto r = static_cast<const Relaxed*>(t.node());
                size_t j = i ? (i - 1) >> (Bits * t.height) : 0;
                while (j + 1 < r->count && r->slots[j].end() < i) {
                    ++j;
                }
                before = j ? r->slots[j - 1].end() : 0;
                return j;
            }
            auto cap = _capacity(t.height);
            size_t j = i ? (i - 1) / cap : 0;
            before = j * cap;
            return j;
        }

        // The subtree with an element built from a... at position i, as a
        // B-tree inserts: the path to its leaf copied, the leaf one longer
        // or, full, split into two (17 and 16), a branch that then has 33
        // children split into two as well; every branch on the path made
        // relaxed (a regular one is not, once a leaf under it is not full).
        // The one or two subtrees it becomes are put in `made`; returns
        // how many.
        template<class... A>
        static size_t _insert_in(const Sub& t, size_t i, Tree* made, A&&... a) noexcept(NothrowMake<A...>) {
            size_t before;
            size_t j = _child_at(t, i, before);
            Sub c = _child(t, j);
            Tree below[2];
            size_t m = 1;
            if (t.height == 1) {
                auto& leaf = *static_cast<const Leaf*>(c.node());
                auto k = uint32_t(i - before);
                size_t count = _slots(t);
                Sub right = j + 1 < count ? _child(t, j + 1) : Sub{};
                Sub left = j > 0 ? _child(t, j - 1) : Sub{};
                if (c.size < Width) {
                    below[0] = Tree{_copy_leaf_inserting(leaf, uint32_t(c.size), k, std::forward<A>(a)...), c.size + 1, 0, false};
                } else if ((right.link && right.size < Width) || (left.link && left.size < Width)) {
                    // a neighbour with room takes the element at the boundary
                    // (a B*-tree's insertion): the leaves stay full, the reads
                    // find their children where the counts say
                    bool to_right = right.link && right.size < Width;
                    auto& next = *static_cast<const Leaf*>((to_right ? right : left).node());
                    unique_ptr<Leaf> mine = _make_leaf();
                    unique_ptr<Leaf> other = _make_leaf();
                    if (!to_right) {
                        for (uint32_t e = 0; e < next.count; ++e) {
                            _append(*other, next.values[e]);
                        }
                    }
                    for (uint32_t e = 0, from = 0; e <= Width; ++e) {   // the 33 elements, the new one at k
                        Leaf& to = to_right ? (e < Width ? *mine : *other) : (e == 0 ? *other : *mine);
                        if (e == k) {
                            _append(to, std::forward<A>(a)...);
                        } else {
                            _append(to, leaf.values[from++]);
                        }
                    }
                    if (to_right) {
                        for (uint32_t e = 0; e < next.count; ++e) {
                            _append(*other, next.values[e]);
                        }
                    }
                    size_t mine_n = mine->count, other_n = other->count;
                    Tree pair[2];
                    pair[to_right ? 0 : 1] = Tree{std::move(mine), mine_n, 0, false};
                    pair[to_right ? 1 : 0] = Tree{std::move(other), other_n, 0, false};
                    made[0] = _replacing_range(t, to_right ? j : j - 1, to_right ? j + 2 : j + 1, pair, 2);
                    return 1;
                } else {   // 33 elements in two leaves, the new one where it falls
                    constexpr uint32_t Half = Width / 2 + 1;
                    unique_ptr<Leaf> first = _make_leaf();
                    unique_ptr<Leaf> second = _make_leaf();
                    for (uint32_t e = 0, from = 0; e <= Width; ++e) {
                        Leaf& to = e < Half ? *first : *second;
                        if (e == k) {
                            _append(to, std::forward<A>(a)...);
                        } else {
                            _append(to, leaf.values[from++]);
                        }
                    }
                    below[0] = Tree{std::move(first), Half, 0, false};
                    below[1] = Tree{std::move(second), Width + 1 - Half, 0, false};
                    m = 2;
                }
            } else {
                m = _insert_in(c, i - before, below, std::forward<A>(a)...);
            }
            size_t n = _slots(t);
            if (n - 1 + m <= Width) {
                made[0] = _replacing(t, j, below, m, 0, n - 1 + m);
                return 1;
            }
            constexpr size_t Half = Width / 2 + 1;   // 33 children: 17 and 16
            made[0] = _replacing(t, j, below, m, 0, Half);
            made[1] = _replacing(t, j, below, m, Half, Width + 1);
            return 2;
        }

        // The subtree without the element at position i: the path to its
        // leaf copied, the leaf one shorter; a leaf left less than half
        // full merged with a neighbour of its branch (or the two shared out
        // again when they do not fit in one), an empty one dropped. Null
        // when the subtree is left empty.
        static Tree _erase_in(const Sub& t, size_t i) noexcept(NothrowCopy) {
            size_t j, before;
            if (t.relaxed) {
                auto r = static_cast<const Relaxed*>(t.node());
                j = r->find(i, _density(r->count, t.size));
                before = j ? r->slots[j - 1].end() : 0;
            } else {
                j = i / _capacity(t.height);
                before = j * _capacity(t.height);
            }
            size_t n = _slots(t);
            Sub c = _child(t, j);
            Tree below[2];
            size_t first = j, last = j + 1, m = 0;   // the children [first, last) replaced by the m below
            if (t.height == 1) {
                auto& leaf = *static_cast<const Leaf*>(c.node());
                auto k = uint32_t(i - before);
                if (c.size > Width / 2 || n == 1) {
                    if (c.size > 1) {
                        below[m++] = Tree{_copy_leaf_without(leaf, uint32_t(c.size), k), c.size - 1, 0, false};
                    }
                } else {   // with a neighbour: one leaf, or two shared out evenly
                    size_t other = j + 1 < n ? j + 1 : j - 1;
                    first = std::min(j, other);
                    last = first + 2;
                    Sub d = _child(t, other);
                    auto& next = *static_cast<const Leaf*>(d.node());
                    size_t total = c.size - 1 + d.size;
                    size_t parts = total <= Width ? 1 : 2;
                    size_t sizes[2] = {parts == 1 ? total : (total + 1) / 2, total / 2};
                    unique_ptr<Leaf> out[2] = {_make_leaf(), parts == 2 ? _make_leaf() : unique_ptr<Leaf>()};
                    const Leaf* from[2] = {first == j ? &leaf : &next, first == j ? &next : &leaf};
                    size_t at = 0;
                    for (size_t s = 0; s < 2; ++s) {
                        for (uint32_t e = 0; e < from[s]->count; ++e) {
                            if (from[s] == &leaf && e == k) {
                                continue;
                            }
                            auto& to = *out[at];
                            _append(to, from[s]->values[e]);
                            if (to.count == sizes[at] && at + 1 < parts) {
                                ++at;
                            }
                        }
                    }
                    for (size_t p = 0; p < parts; ++p) {
                        below[m++] = Tree{std::move(out[p]), sizes[p], 0, false};
                    }
                }
            } else {
                below[0] = _erase_in(c, i - before);
                m = below[0].node ? 1 : 0;
            }
            size_t count = n - (last - first) + m;
            if (count == 0) {
                return Tree{};
            }
            return _replacing_range(t, first, last, below, m);
        }

        // The children of branch t with child j replaced by the m subtrees
        // made, taken from the [from, to) of that sequence, as a relaxed
        // branch of t's height (the subtrees made are moved out once)
        static Tree _replacing(const Sub& t, size_t j, Tree* made, size_t m, size_t from, size_t to) noexcept {
            unique_ptr<Relaxed> r = Relaxed::make();
            size_t total = 0, at = 0;
            for (size_t k = from; k < to; ++k) {
                if (k < j) {
                    _put(*r, at++, _child(t, k), total);
                } else if (k < j + m) {
                    _put(*r, at++, std::move(made[k - j]), total);
                } else {
                    _put(*r, at++, _child(t, k - m + 1), total);
                }
            }
            return Tree{std::move(r), total, t.height, true};
        }

        // The children of branch t with [first, last) replaced by the m
        // subtrees made, as a relaxed branch (at least one child left)
        static Tree _replacing_range(const Sub& t, size_t first, size_t last, Tree* made, size_t m) noexcept {
            size_t n = _slots(t);
            unique_ptr<Relaxed> r = Relaxed::make();
            size_t total = 0, at = 0;
            for (size_t k = 0; k < first; ++k) {
                _put(*r, at++, _child(t, k), total);
            }
            for (size_t k = 0; k < m; ++k) {
                _put(*r, at++, std::move(made[k]), total);
            }
            for (size_t k = last; k < n; ++k) {
                _put(*r, at++, _child(t, k), total);
            }
            return Tree{std::move(r), total, t.height, true};
        }

        //--------------------------------------------------------------
        // The RRB tree: subtrees cut and joined (VectorSub)

        // The tree under the root, as a subtree
        SGCL_INLINE_HOT Sub _root_sub() const noexcept {
            return Sub{&_root, _tail_offset(), unsigned(_shift / Bits), bool(_relaxed)};
        }

        // The elements a regular branch's child holds at most: five bits
        // of the position a level below its own
        SGCL_INLINE_HOT static size_t _capacity(unsigned height) noexcept {
            return size_t(1) << (Bits * height);
        }

        // The children of a branch, or the elements of a leaf
        SGCL_INLINE_HOT static size_t _slots(const Sub& t) noexcept {
            if (t.height == 0) {
                return t.size;
            }
            if (t.relaxed) {
                return size_t(static_cast<const Relaxed*>(t.node())->count);
            }
            auto cap = _capacity(t.height);
            return (t.size + cap - 1) / cap;
        }

        // A branch's child j as a subtree, held by the branch's word
        SGCL_INLINE_HOT static Sub _child(const Sub& t, size_t j) noexcept {
            if (t.relaxed) {
                auto r = static_cast<const Relaxed*>(t.node());
                auto& slot = r->slots[j];
                return Sub{&slot.child, slot.end() - (j ? r->slots[j - 1].end() : 0), t.height - 1, slot.relaxed(), uint32_t(slot.density()) + 1};
            }
            auto cap = _capacity(t.height);
            auto b = static_cast<const Branch*>(t.node());
            return Sub{&b->children[j], std::min(cap, t.size - j * cap), t.height - 1, false};
        }

        // A subtree held as it is, as a tree of its own (its root shared)
        SGCL_INLINE_HOT static Tree _held(const Sub& t) noexcept {
            return Tree{*t.link, t.size, t.height, t.relaxed};
        }

        // The children per element of a relaxed branch of `size`
        // elements, scaled by 65536 and rounded down (at most 65535)
        SGCL_INLINE_HOT static size_t _density(size_t children, size_t size) noexcept {
            size_t d = (children << 16) / size;
            return d > 0xFFFF ? 0xFFFF : d;
        }

        // The word of a slot: the end, and the child's density and mark
        // when it is a relaxed branch of `size` elements
        SGCL_INLINE_HOT static uint64_t _slot_word(size_t end, size_t size, const Relaxed* below) noexcept {
            return below ? uint64_t(end) | (uint64_t(_density(below->count, size)) << 47) | (uint64_t(1) << 63) : uint64_t(end);
        }

        // Child j of a relaxed branch being built: the subtree's word
        // copied, its size and kind recorded
        // (a relaxed subtree read from a slot keeps the density that slot
        // gave it: no division)
        SGCL_INLINE_HOT static void _put(Relaxed& r, size_t j, const Sub& t, size_t& total) noexcept {
            assert(j == r.count);
            r.add(*t.link);
            total += t.size;
            if (t.relaxed && t.density) {
                r.slots[j].word = uint64_t(total) | (uint64_t(t.density - 1) << 47) | (uint64_t(1) << 63);
                return;
            }
            r.slots[j].word = _slot_word(total, t.size, t.relaxed ? static_cast<const Relaxed*>(t.node()) : nullptr);
        }

        // The same with a subtree made here, its word moved in
        SGCL_INLINE_HOT static void _put(Relaxed& r, size_t j, Tree&& t, size_t& total) noexcept {
            assert(j == r.count);
            auto below = t.relaxed ? static_cast<const Relaxed*>(t.node.get()) : nullptr;
            r.add(std::move(t.node));
            total += t.size;
            r.slots[j].word = _slot_word(total, t.size, below);
        }

        // A relaxed branch over n subtrees of one height
        static Tree _relaxed_of(const Sub* items, size_t n, unsigned height) noexcept {
            unique_ptr<Relaxed> r = Relaxed::make();
            size_t total = 0;
            for (size_t j = 0; j < n; ++j) {
                _put(*r, j, items[j], total);
            }
            return Tree{std::move(r), total, height, true};
        }

        // The subtree without the levels above its single child
        static Tree _collapse(Tree t) noexcept {
            while (t.height > 1 && _slots(t.sub()) == 1) {
                t = _held(_child(t.sub(), 0));
            }
            return t;
        }

        // The first n elements of t (0 < n <= t.size): the path to
        // position n - 1 copied, the leaf there cut. A regular subtree's
        // prefix is regular (every leaf before the last whole)
        static Tree _take(const Sub& t, size_t n) noexcept(NothrowCopy) {
            if (n == t.size) {
                return _held(t);
            }
            if (t.height == 0) {
                return Tree{_copy_leaf(*static_cast<const Leaf*>(t.node()), uint32_t(n)), n, 0, false};
            }
            if (!t.relaxed) {
                auto cap = _capacity(t.height);
                auto j = (n - 1) / cap;
                auto b = static_cast<const Branch*>(t.node());
                Tree child = _take(_child(t, j), n - j * cap);
                unique_ptr<Branch> copy = Branch::make();
                for (size_t k = 0; k < j; ++k) {
                    copy->children[k] = b->children[k];
                }
                copy->children[j] = std::move(child.node);
                return Tree{std::move(copy), n, t.height, false};
            }
            auto r = static_cast<const Relaxed*>(t.node());
            size_t j = 0;
            while (r->slots[j].end() < n) {
                ++j;
            }
            size_t before = j ? r->slots[j - 1].end() : 0;
            Tree child = _take(_child(t, j), n - before);
            unique_ptr<Relaxed> copy = Relaxed::make();
            for (size_t k = 0; k < j; ++k) {
                copy->add(r->slots[k].child);
                copy->slots[k].word = r->slots[k].word;
            }
            auto below = child.relaxed ? static_cast<const Relaxed*>(child.node.get()) : nullptr;
            copy->add(std::move(child.node));
            copy->slots[j].word = _slot_word(n, n - before, below);
            return Tree{std::move(copy), n, t.height, true};
        }

        // t without its first n elements (0 < n < t.size): the path to
        // position n copied, the leaf there cut, the branches on the path
        // relaxed (their first child no longer full)
        static Tree _drop(const Sub& t, size_t n) noexcept(NothrowCopy) {
            if (t.height == 0) {
                auto& leaf = *static_cast<const Leaf*>(t.node());
                return Tree{_copy_leaf(leaf, leaf.count, uint32_t(n)), t.size - n, 0, false};
            }
            size_t j, before;
            if (t.relaxed) {
                auto r = static_cast<const Relaxed*>(t.node());
                j = 0;
                while (r->slots[j].end() <= n) {
                    ++j;
                }
                before = j ? r->slots[j - 1].end() : 0;
            } else {
                j = n / _capacity(t.height);
                before = j * _capacity(t.height);
            }
            size_t count = _slots(t);
            Sub first = _child(t, j);
            unique_ptr<Relaxed> r = Relaxed::make();
            size_t total = 0;
            if (n == before) {
                _put(*r, 0, first, total);
            } else {
                _put(*r, 0, _drop(first, n - before), total);
            }
            for (size_t k = j + 1; k < count; ++k) {
                _put(*r, k - j, _child(t, k), total);
            }
            return Tree{std::move(r), total, t.height, true};
        }

        // The two subtrees joined, left's elements first (L'orange's
        // concatenation): the higher one walked down its edge to the
        // other's height, the two edges merged level by level on the way
        // back up. A subtree one level above the higher of the two, or at
        // its height when `top` and one branch holds the merged children.
        static Tree _concat(const Sub& left, const Sub& right, bool top = true) noexcept(NothrowCopy) {
            if (left.height > right.height) {
                Tree mid = _concat(_child(left, _slots(left) - 1), right, false);
                return _rebalance(&left, mid.sub(), nullptr, left.height, top);
            }
            if (left.height < right.height) {
                Tree mid = _concat(left, _child(right, 0), false);
                return _rebalance(nullptr, mid.sub(), &right, right.height, top);
            }
            if (left.height == 0) {   // two leaves: a branch over them, merged by the level above
                Sub items[2] = {left, right};
                return _relaxed_of(items, 2, 1);
            }
            Tree mid = _concat(_child(left, _slots(left) - 1), _child(right, 0), false);
            return _rebalance(&left, mid.sub(), &right, left.height, top);
        }

        // The concatenation plan over the slots of n subtrees of one
        // height (a slot is a child of a branch, an element of a leaf):
        // while the subtrees are more than two above the fewest that would
        // hold their slots, the first one not full is spread over the ones
        // after it. Returns the subtrees planned, their slots in `plan`.
        static size_t _plan(const size_t* slots, size_t n, size_t* plan) noexcept {
            constexpr size_t Extras = 2;
            size_t total = 0;
            for (size_t k = 0; k < n; ++k) {
                plan[k] = slots[k];
                total += slots[k];
            }
            size_t optimal = (total + Width - 1) / Width;
            size_t len = n;
            size_t i = 0;
            while (len > optimal + Extras) {
                while (plan[i] >= Width) {   // full: left as it is
                    ++i;
                }
                size_t remaining = plan[i];
                do {
                    size_t taken = std::min(remaining + plan[i + 1], Width);
                    plan[i] = taken;
                    remaining = remaining + plan[i + 1] - taken;
                    ++i;
                } while (remaining > 0);
                for (size_t k = i; k + 1 < len; ++k) {
                    plan[k] = plan[k + 1];
                }
                --len;
                --i;
            }
            return len;
        }

        // The children of left (but its last), of center and of right
        // (but its first), all of height h - 1, redistributed by the plan
        // into one branch of height h (top) or one or two under a branch
        // of height h + 1. A child whose slots stay where they are is
        // linked as it is (shared); the others are made, the leaves by
        // copying elements, the branches by taking their children.
        static Tree _rebalance(const Sub* left, const Sub& center, const Sub* right, unsigned h, bool top) noexcept(NothrowCopy) {
            Sub items[2 * Width + 2];
            size_t slots[2 * Width + 2];
            size_t n = 0;
            if (left) {
                for (size_t k = 0, c = _slots(*left) - 1; k < c; ++k) {
                    items[n++] = _child(*left, k);
                }
            }
            for (size_t k = 0, c = _slots(center); k < c; ++k) {
                items[n++] = _child(center, k);
            }
            if (right) {
                for (size_t k = 1, c = _slots(*right); k < c; ++k) {
                    items[n++] = _child(*right, k);
                }
            }
            for (size_t k = 0; k < n; ++k) {
                slots[k] = _slots(items[k]);
            }
            size_t plan[2 * Width + 2];
            size_t len = _plan(slots, n, plan);
            unique_ptr<Relaxed> parts[2] = {Relaxed::make(), len > Width ? Relaxed::make() : unique_ptr<Relaxed>()};
            size_t totals[2] = {0, 0};
            size_t at = 0, offset = 0;
            for (size_t k = 0; k < len; ++k) {
                Relaxed& part = *parts[k / Width];
                size_t& total = totals[k / Width];
                size_t slot = k % Width;
                size_t want = plan[k];
                if (offset == 0 && slots[at] == want) {
                    _put(part, slot, items[at++], total);
                    continue;
                }
                if (h == 1) {   // leaves: elements copied
                    unique_ptr<Leaf> leaf = _make_leaf();
                    while (leaf->count < want) {
                        auto& from = *static_cast<const Leaf*>(items[at].node());
                        while (offset < slots[at] && leaf->count < want) {
                            _append(*leaf, from.values[offset++]);
                        }
                        if (offset == slots[at]) {
                            ++at;
                            offset = 0;
                        }
                    }
                    _put(part, slot, Tree{std::move(leaf), want, 0, false}, total);
                } else {        // branches: children taken from the subtrees in their order
                    unique_ptr<Relaxed> branch = Relaxed::make();
                    size_t sum = 0;
                    for (size_t got = 0; got < want;) {
                        while (offset < slots[at] && got < want) {
                            _put(*branch, got++, _child(items[at], offset++), sum);
                        }
                        if (offset == slots[at]) {
                            ++at;
                            offset = 0;
                        }
                    }
                    _put(part, slot, Tree{std::move(branch), sum, h - 1, true}, total);
                }
            }
            if (len <= Width) {
                Tree node{std::move(parts[0]), totals[0], h, true};
                if (top) {
                    return node;
                }
                unique_ptr<Relaxed> up = Relaxed::make();
                size_t sum = 0;
                _put(*up, 0, std::move(node), sum);
                return Tree{std::move(up), sum, h + 1, true};
            }
            unique_ptr<Relaxed> up = Relaxed::make();
            size_t sum = 0;
            _put(*up, 0, Tree{std::move(parts[0]), totals[0], h, true}, sum);
            _put(*up, 1, Tree{std::move(parts[1]), totals[1], h, true}, sum);
            return Tree{std::move(up), sum, h + 1, true};
        }

        // The subtree of the elements pred accepts (`removed` counts the
        // others): the subtree itself, held, when it loses none; null when
        // it loses all
        template<class Pred>
        static Tree _filtered(const Sub& t, Pred& pred, size_t& removed) {
            if (t.height == 0) {
                auto& leaf = *static_cast<const Leaf*>(t.node());
                unique_ptr<Leaf> kept;
                for (uint32_t i = 0; i < leaf.count; ++i) {
                    if (pred(leaf.values[i])) {
                        if (kept) {
                            _append(*kept, leaf.values[i]);
                        }
                    } else if (!kept) {   // the first left out: the ones before it copied
                        kept = _copy_leaf(leaf, i);
                    }
                }
                if (!kept) {
                    return _held(t);
                }
                removed += leaf.count - kept->count;
                if (!kept->count) {
                    return Tree{};
                }
                size_t n = kept->count;
                return Tree{std::move(kept), n, 0, false};
            }
            size_t n = _slots(t);
            Tree made[Width];
            bool same = true;
            for (size_t k = 0; k < n; ++k) {
                Sub c = _child(t, k);
                made[k] = _filtered(c, pred, removed);
                same = same && made[k].node == *c.link;
            }
            if (same) {
                return _held(t);
            }
            unique_ptr<Relaxed> r = Relaxed::make();
            size_t total = 0, at = 0;
            for (size_t k = 0; k < n; ++k) {
                if (made[k].node) {
                    _put(*r, at++, std::move(made[k]), total);
                }
            }
            if (!at) {
                return Tree{};
            }
            return Tree{std::move(r), total, t.height, true};
        }

        // A leaf with f(element) in place of every element pred accepts,
        // null when it accepts none (pred asked once an element)
        template<class L, class Pred, class F>
        static unique_ptr<L> _updated_leaf(const Leaf& leaf, Pred& pred, F& f) {
            unique_ptr<L> made;
            for (uint32_t i = 0; i < leaf.count; ++i) {
                if (pred(leaf.values[i])) {
                    if (!made) {
                        made = _copy_leaf<L>(leaf, i);
                    }
                    _append(*made, f(leaf.values[i]));
                } else if (made) {
                    _append(*made, leaf.values[i]);
                }
            }
            return made;
        }

        // The node at `shift` with its leaves updated, a node of its own
        // kind (a regular branch stays one); null when nothing changed
        template<class Pred, class F>
        static tracked_ptr<void> _updated(const tracked_ptr<void>& link, size_t shift, bool relaxed, Pred& pred, F& f) {
            if (relaxed) {
                auto& r = *static_cast<const Relaxed*>(link.get());
                unique_ptr<Relaxed> copy;
                for (size_t j = 0; j < r.count; ++j) {
                    tracked_ptr<void> made;
                    if (shift == Bits) {
                        made = _updated_leaf<Leaf>(*static_cast<const Leaf*>(r.slots[j].child.get()), pred, f);
                    } else {
                        made = _updated(r.slots[j].child, shift - Bits, r.slots[j].relaxed(), pred, f);
                    }
                    if (made) {
                        if (!copy) {
                            copy = Relaxed::make(r);
                        }
                        copy->slots[j].child = std::move(made);
                    }
                }
                if (!copy) {
                    return tracked_ptr<void>();
                }
                return std::move(copy);
            }
            auto& b = *static_cast<const Branch*>(link.get());
            unique_ptr<Branch> copy;
            for (size_t j = 0; j < Width && b.children[j]; ++j) {
                tracked_ptr<void> made;
                if (shift == Bits) {
                    made = _updated_leaf<Leaf>(*static_cast<const Leaf*>(b.children[j].get()), pred, f);
                } else {
                    made = _updated(b.children[j], shift - Bits, false, pred, f);
                }
                if (made) {
                    if (!copy) {
                        copy = Branch::make(b);
                    }
                    copy->children[j] = std::move(made);
                }
            }
            if (!copy) {
                return tracked_ptr<void>();
            }
            return std::move(copy);
        }

        // A vector of `total` elements over the tree t and the tail: the
        // tree's single-child levels taken off, a leaf alone put under a
        // branch, a regular tree whose last leaf is not whole made relaxed
        // (a regular root's size is read off the vector's count)
        static vector _finish(Tree t, tracked_ptr<Leaf> tail, size_t total) noexcept {
            if (!t.node) {
                return vector(total, 0, false, nullptr, std::move(tail));
            }
            t = _collapse(std::move(t));
            if (t.height == 0) {
                if (t.size == Width) {
                    unique_ptr<Branch> root = Branch::make();
                    root->children[0] = std::move(t.node);
                    return vector(total, Bits, false, std::move(root), std::move(tail));
                }
                unique_ptr<Relaxed> root = Relaxed::make();
                size_t sum = 0;
                _put(*root, 0, std::move(t), sum);
                return vector(total, Bits, true, std::move(root), std::move(tail));
            }
            if (!t.relaxed && t.size % Width != 0) {
                Sub whole = t.sub();
                size_t n = _slots(whole);
                unique_ptr<Relaxed> root = Relaxed::make();
                size_t sum = 0;
                for (size_t k = 0; k < n; ++k) {
                    _put(*root, k, _child(whole, k), sum);
                }
                return vector(total, t.height * Bits, true, std::move(root), std::move(tail));
            }
            return vector(total, t.height * Bits, t.relaxed, std::move(t.node), std::move(tail));
        }

        // pop_back of a relaxed vector whose tail holds one element: the
        // tree's last leaf is the new tail, the tree cut before it
        vector _cut_last_leaf() const noexcept {
            auto tree_size = _size - 1;
            size_t first;
            const Leaf* leaf = _relaxed_leaf(tree_size - 1, first);
            tracked_ptr<Leaf> tail(const_cast<Leaf*>(leaf));   // the leaf itself: a tail is never changed
            if (first == 0) {
                return vector(tree_size, 0, false, nullptr, std::move(tail));
            }
            return _finish(_take(_root_sub(), first), std::move(tail), tree_size);
        }

        size_t _size = 0;
        // One word, read at once by the regular trie's walk:
        uint64_t _shift : 32 = 0;    // the level of the root: 5 when its children are leaves, 10 above that
        uint64_t _relaxed : 16 = 0;  // 1 when the root is a relaxed branch (VectorRelaxed), else a regular one
        uint64_t _recip : 16 = 0;    // a relaxed root's density (VectorRelaxed::Slot), where a read begins
        tracked_ptr<void> _root;     // null while every element is in the tail
        tracked_ptr<Leaf> _tail;     // null when empty

        // The words that keep this version whole, for a walk that keeps an
        // element across the program's code (sgcl::detail::HeldAccess,
        // DESIGN 1511): a version is never changed, an assignment only
        // replaces these words, so a place read under them stays valid
        SGCL_INLINE_HOT size_t _sgcl_hold_version(tracked_ptr<const void>* out) const noexcept {
            out[0] = _root;
            out[1] = _tail;
            return 2;
        }

        friend struct sgcl::detail::HeldAccess;
    };

    template<std::input_iterator InputIt>
    vector(InputIt, InputIt) -> vector<typename std::iterator_traits<InputIt>::value_type>;

    template<std::ranges::input_range R>
    vector(from_range_t, R&&) -> vector<std::ranges::range_value_t<R>>;

    namespace detail {
        // The shape of a vector's tree, for the tests and the benchmark:
        // check() walks every node and says what breaks an invariant (an
        // empty string when nothing does): the sizes, the ends of a
        // relaxed branch and the words beside them (the mark of a relaxed
        // child, its density), the full children of a regular branch, the
        // type of every branch, the tail and the root's words. With
        // `levels`, the nodes and the slots they use by height (0: the
        // leaves, their elements), for the fill of each level.
        struct VectorCheck {
            struct Level {
                size_t nodes = 0;
                size_t slots = 0;
            };

            template<class T>
            static std::string check(const vector<T>& v, std::vector<Level>* levels = nullptr) {
                using V = vector<T>;
                if (v._size == 0) {
                    return v._root || v._tail ? "an empty vector holds nodes" : "";
                }
                if (!v._tail || v._tail->count == 0 || v._tail->count > V::Width) {
                    return "the tail";
                }
                size_t tree = v._relaxed ? v._size - v._tail->count : v._tail_offset();
                if (v._tail->count != v._size - tree) {
                    return "the tail's count";
                }
                if (!v._root) {
                    return tree ? "elements before the tail and no root" : "";
                }
                if (!tree) {
                    return "a root over no elements";
                }
                if (v._shift % V::Bits || v._shift == 0) {
                    return "the shift";
                }
                if (v._relaxed && v._recip != V::_density(static_cast<const typename V::Relaxed*>(v._root.get())->count, tree)) {
                    return "the root's density";
                }
                if (levels) {
                    levels->assign(v._shift / V::Bits + 1, Level{});
                }
                return walk<T>(typename V::Sub{&v._root, tree, unsigned(v._shift / V::Bits), bool(v._relaxed), 0}, levels);
            }

        private:
            template<class T>
            static std::string walk(const typename vector<T>::Sub& t, std::vector<Level>* levels) {
                using V = vector<T>;
                if (t.height == 0) {
                    auto& leaf = *static_cast<const typename V::Leaf*>(t.node());
                    if (leaf.count != t.size || t.size == 0 || t.size > V::Width) {
                        return "a leaf of " + std::to_string(leaf.count) + " elements where " + std::to_string(t.size) + " are counted";
                    }
                    if (levels) {
                        ++(*levels)[0].nodes;
                        (*levels)[0].slots += t.size;
                    }
                    return "";
                }
                size_t n = V::_slots(t);
                if (n == 0 || n > V::Width) {
                    return "a branch of " + std::to_string(n) + " children";
                }
                if (levels) {
                    ++(*levels)[t.height].nodes;
                    (*levels)[t.height].slots += n;
                }
                if (t.relaxed) {
                    if (!sgcl::detail::same_type(t.link->type(), typeid(typename V::Relaxed))) {
                        return "a relaxed child that is not a relaxed branch";
                    }
                    auto r = static_cast<const typename V::Relaxed*>(t.node());
                    size_t before = 0;
                    for (size_t k = 0; k < n; ++k) {
                        auto& slot = r->slots[k];
                        if (slot.end() <= before) {
                            return "an empty child or ends going down";
                        }
                        size_t size = slot.end() - before;
                        if (slot.relaxed()) {
                            if (!sgcl::detail::same_type(slot.child.type(), typeid(typename V::Relaxed))) {
                                return "a child marked relaxed that is not";
                            }
                            if (slot.density() != V::_density(static_cast<const typename V::Relaxed*>(slot.child.get())->count, size)) {
                                return "a child's density";
                            }
                        } else if (slot.word >> V::Relaxed::Slot::EndMaskBits) {
                            return "bits above the end of a regular child";
                        }
                        before = slot.end();
                    }
                    if (before != t.size) {
                        return "the last end is not the size";
                    }
                } else {
                    if (!sgcl::detail::same_type(t.link->type(), typeid(typename V::Branch))) {
                        return "a regular child that is not a regular branch";
                    }
                    if (t.size > V::_capacity(t.height + 1)) {
                        return "a regular branch over more than it holds";
                    }
                }
                for (size_t k = 0; k < n; ++k) {
                    auto c = V::_child(t, k);
                    if (!t.relaxed && k + 1 < n && c.size != V::_capacity(t.height)) {
                        return "a regular branch's child not full before its last";
                    }
                    if (c.height != t.height - 1) {
                        return "a child's height";
                    }
                    auto why = walk<T>(c, levels);
                    if (!why.empty()) {
                        return why;
                    }
                }
                return "";
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::immutable::vector<int>) == 32);
    static_assert(alignof(sgcl::immutable::vector<int>) == 8);
}
#endif
// ABI layout end
