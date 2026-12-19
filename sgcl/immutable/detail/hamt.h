//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/nothrow_function.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/types.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/immutable/detail/nothrow_iteration.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::immutable::detail {
    // The hash array mapped trie of Bagwell (Ideal Hash Trees, 2001) as
    // Clojure's PersistentHashMap uses it, persistent (immutable, every version kept): every insert and
    // erase makes a new trie that shares all but the path it changed with
    // the old one, and nothing is ever modified. A node has 32 slots, one
    // per value of the five bits of the hash its level consumes, and
    // stores only the slots in use, packed in slot order: a bitmap says
    // which, and the entry of a slot is at the population count of the
    // bits below it. An entry holds an element, or the subtrie of the
    // elements whose hashes agree with it so far (a second bitmap says
    // which); two elements with the same hash to the last bit hang off
    // one entry as a chain. The nodes come in six sizes, with room for
    // 1, 2, 4, 8, 16 or 32 entries, each a managed type of its own, so
    // that a node is a managed object with a destructor for its elements
    // and a pointer map of its own: the collector destroys the elements
    // and frees the node once no version of the trie reaches it.

    // What every node begins with: the layout of its entries. Two words,
    // laid out so that neither can pass for an address: the collector
    // classifies the words of a type by elimination and, in its
    // diagnostic build, reports a word it took for data that holds an address
    // (collector.h, _check_removed_offsets); two bitmaps packed in one
    // word would trip that now and then (a small one in the high half
    // over any low half is an address on macOS), the bitmap alone in a
    // word is below 4 GB, and the counts in the high half of the second
    // word put it beyond a terabyte. `owned` marks a node a builder
    // made and may change in place (Hamt: insert_in_place): a node
    // reached from nothing but that builder's trie, since the builder's
    // freeze clears the mark before the trie is handed out; in the high
    // half of the second word, where a mark keeps the word beyond any
    // address as the counts do.
    struct HamtHead {
        uint32_t bitmap = 0;     // the slots in use, one bit each; the entries are in slot order
        uint32_t reserved = 0;
        uint32_t subtries = 0;   // of those, the slots whose entry is a subtrie (the others hold an element)
        uint8_t built = 0;       // the entries filled so far: a node is filled in order, and the destructor destroys these
        uint8_t capacity = 0;    // the entries the node has room for: 1, 2, 4, 8, 16 or 32
        uint16_t owned = 0;      // a builder's, changed in place: 1; 0 for a node any map may hold
    };

    // One entry: a subtrie, or an element with the chain of the other
    // elements that have exactly its hash (null for none); the link is
    // the one or the other. Constructed in place with its contents when
    // the node is filled, one store of the link with its barrier, and
    // destroyed by the node's destructor. The element lives in a union
    // with itself as the sole member, which keeps its pointers at fixed
    // offsets for the node's map; an entry holding a subtrie leaves null
    // words there (a page is zeroed when the node's type takes it from
    // the heap, a destroyed tracked_ptr is null).
    template<class V>
    struct HamtEntry {
        tracked_ptr<HamtHead> link;
        union {
            V value;
        };

        // A subtrie
        SGCL_INLINE_HOT explicit HamtEntry(const tracked_ptr<HamtHead>& subtrie) noexcept
        : link(subtrie) {
        }

        // A copy of `from`, an entry of an immutable node: the link
        // without the barrier (the node it came from is shaded once by
        // the copying helper), the element as any copy
        SGCL_INLINE_HOT HamtEntry(const HamtEntry& from, barrier::off_t) noexcept(std::is_nothrow_copy_constructible_v<V>)
        : link(from.link, barrier::off) {
        }

        template<class... A>
        SGCL_INLINE_HOT HamtEntry(const HamtEntry& from, barrier::off_t, std::in_place_t, A&&... a) noexcept(std::is_nothrow_constructible_v<V, A...>)
        : link(from.link, barrier::off)
        , value(std::forward<A>(a)...) {
        }

        // An element built from a..., with its chain
        template<class... A>
        SGCL_INLINE_HOT HamtEntry(const tracked_ptr<HamtHead>& chain, std::in_place_t, A&&... a) noexcept(std::is_nothrow_constructible_v<V, A...>)
        : link(chain)
        , value(std::forward<A>(a)...) {
        }

        HamtEntry(const HamtEntry&) = delete;
        HamtEntry& operator=(const HamtEntry&) = delete;

        // The link only: the value, if any, is destroyed by the node
        SGCL_INLINE_HOT ~HamtEntry() {
        }
    };

    // A node with room for N entries, in raw storage: the entries are
    // constructed in slot order as the node is filled, `built` of them,
    // and those are what the destructor destroys (the element, when the
    // entry holds one, then the link); the rest of the storage holds
    // null words. The head comes first, as the sole base, so that a link
    // to the head addresses the node.
    // Made by make() only (the constructor is private), so that a node
    // is always a managed object, which the copy of its entries relies on
    // (Hamt::_copy: the links taken unshaded, the source node shaded).
    template<class V, unsigned N>
    struct HamtNode : HamtHead {
        union {
            HamtEntry<V> entries[N];
        };

        SGCL_INLINE_HOT static unique_ptr<HamtNode> make() noexcept {
            return make_tracked<HamtNode>();
        }

        HamtNode(const HamtNode&) = delete;
        HamtNode& operator=(const HamtNode&) = delete;

    private:
        friend class sgcl::detail::MakerBase;

        HamtNode() noexcept {
            capacity = N;
        }

    public:

        ~HamtNode() {
            auto bits = bitmap;
            for (unsigned i = 0; i < built; ++i) {
                auto bit = bits & (0u - bits);
                bits &= bits - 1;
                if (!(subtries & bit)) {
                    // rules-lint: ok E1: an element stored by value in this node, which is what is being destroyed; nobody else ends it (RULES 3.7)
                    entries[i].value.~V();
                }
                // rules-lint: ok E1: the entry of this node's union, made by its builder, ended with the node alone (RULES 3.7)
                entries[i].~HamtEntry();
            }
        }
    };

    // One element of a chain: the elements whose hashes are equal to the
    // last bit, after the one in the entry. A head like a node's so that
    // an entry's link is one type; its fields unused.
    template<class V>
    struct HamtChain : HamtHead {
        V value;
        tracked_ptr<HamtChain> next;

        template<class... A>
        SGCL_INLINE_HOT explicit HamtChain(const tracked_ptr<HamtChain>& next, A&&... a) noexcept(std::is_nothrow_constructible_v<V, A...>)
        : value(std::forward<A>(a)...)
        , next(next) {
        }
    };

    // The entries of a node, whatever its size: the array begins at the
    // same offset in every size, but the type is asked, not assumed
    template<class V>
    inline HamtEntry<V>* hamt_entries(HamtHead* node) noexcept {
        switch (node->capacity) {
            case 1: return static_cast<HamtNode<V, 1>*>(node)->entries;
            case 2: return static_cast<HamtNode<V, 2>*>(node)->entries;
            case 4: return static_cast<HamtNode<V, 4>*>(node)->entries;
            case 8: return static_cast<HamtNode<V, 8>*>(node)->entries;
            case 16: return static_cast<HamtNode<V, 16>*>(node)->entries;
            default: return static_cast<HamtNode<V, 32>*>(node)->entries;
        }
    }

    template<class V>
    SGCL_INLINE_HOT const HamtEntry<V>* hamt_entries(const HamtHead* node) noexcept {
        return hamt_entries<V>(const_cast<HamtHead*>(node));
    }

    // A forward iterator over the elements: the path from the root, a
    // node and the slots of it still to visit per level, and the chain
    // node when inside a chain. Raw pointers only: the trie is held by
    // the container the iterator came from, and the iterator is valid
    // while that object exists. Copyable; two iterators are equal when
    // they address the same element.
    template<class V>
    class HamtIterator {
        using Entry = HamtEntry<V>;
        using Chain = HamtChain<V>;

    public:
        using iterator_concept = std::forward_iterator_tag;
        using iterator_category = std::forward_iterator_tag;
        using value_type = V;
        using reference = const V&;
        using pointer = const V*;
        using difference_type = ptrdiff_t;

        HamtIterator() noexcept = default;

        // At the first element under `root`; the end for null
        explicit HamtIterator(const HamtHead* root) noexcept {
            if (root) {
                _nodes[0] = root;
                _remaining[0] = root->bitmap;
                _depth = 0;
                _settle();
            }
        }

        // A dead iterator keeps no word the conservative scan of the
        // stack could take for a root
        ~HamtIterator() noexcept {   // volatile, as tracked_ptr's: a store the compiler may not drop as dead
            for (auto& n : _nodes) {
                *(void* volatile*)&n = nullptr;
            }
            *(void* volatile*)&_entry = nullptr;
            *(void* volatile*)&_chain = nullptr;
        }

        SGCL_INLINE_HOT reference operator*() const noexcept {
            return _chain ? _chain->value : _entry->value;
        }

        SGCL_INLINE_HOT pointer operator->() const noexcept {
            return std::addressof(**this);
        }

        HamtIterator& operator++() noexcept {
            if (_chain) {
                _chain = _chain->next.get();
                if (_chain) {
                    return *this;
                }
            } else if (auto chain = _entry->link.get()) {   // the element's chain comes after it
                _chain = static_cast<const Chain*>(chain);
                return *this;
            }
            _remaining[_depth] &= _remaining[_depth] - 1;   // the element's slot done
            _settle();
            return *this;
        }

        SGCL_INLINE_HOT HamtIterator operator++(int) noexcept {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT friend bool operator==(const HamtIterator& a, const HamtIterator& b) noexcept {
            return a._entry == b._entry && a._chain == b._chain;
        }

    private:
        template<class> friend class Hamt;   // find_at: an iterator placed at a key

        static constexpr unsigned MaxDepth = (sizeof(size_t) * 8 + 4) / 5;   // levels of five bits in a hash

        // To the next element entry: the lowest slot still to visit at
        // this depth, down into it when it is a subtrie (its slot done
        // for when the walk comes back up), up when the node is done
        void _settle() noexcept {
            for (;;) {
                auto node = _nodes[_depth];
                auto remaining = _remaining[_depth];
                if (remaining) {
                    auto bit = remaining & (0u - remaining);
                    auto& entry = hamt_entries<V>(node)[std::popcount(node->bitmap) - std::popcount(remaining)];
                    if (node->subtries & bit) {
                        _remaining[_depth] = remaining & (remaining - 1);
                        ++_depth;
                        _nodes[_depth] = entry.link.get();
                        _remaining[_depth] = _nodes[_depth]->bitmap;
                        continue;
                    }
                    _entry = &entry;
                    return;
                }
                if (_depth == 0) {
                    _entry = nullptr;   // the end
                    return;
                }
                --_depth;
            }
        }

        const HamtHead* _nodes[MaxDepth] = {};
        uint32_t _remaining[MaxDepth] = {};   // per level, the slots not visited yet, the current one first
        unsigned _depth = 0;
        const Entry* _entry = nullptr;   // the element's entry; null at the end
        const Chain* _chain = nullptr;   // the chain node, when the element is in a chain
    };

    // The trie with the operations of a map or set of im: Traits
    // gives the key type, the element type, the hash, the equality and
    // how the key is read from an element. The container holds the size
    // and the root; every operation that changes something returns the
    // new root and leaves the old trie as it was.
    template<class Traits>
    class Hamt {
    public:
        using key_type = typename Traits::key_type;
        using value_type = typename Traits::value_type;
        using hasher = typename Traits::hasher;
        using key_equal = typename Traits::key_equal;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using const_iterator = HamtIterator<value_type>;
        using iterator = const_iterator;

        // What an operation may throw: the elements' copies (the path an
        // insert or an erase copies, the nodes a builder makes its own),
        // their moves (the build from a range) and the construction of
        // the new element from the arguments. The hash and the equality
        // cannot throw (map and set assert it for the key type; a K of a
        // transparent lookup is asked here), and out of memory ends the
        // program (make_tracked).
        static constexpr bool NothrowCopy = std::is_nothrow_copy_constructible_v<value_type>;

        template<class K>
        static constexpr bool NothrowLookup = sgcl::detail::nothrow_function_object<hasher, const K&>
            && sgcl::detail::nothrow_function_object<key_equal, const K&, const key_type&>;

        template<class... A>
        static constexpr bool NothrowInsert = NothrowCopy && std::is_nothrow_constructible_v<value_type, A...>;

        template<class It, class S = It>
        static constexpr bool NothrowBuild = nothrow_iteration<It, S> && std::is_nothrow_constructible_v<value_type, std::iter_reference_t<It>>
            && std::is_nothrow_move_constructible_v<value_type>;

        Hamt() = default;

        SGCL_INLINE_HOT Hamt(const hasher& hash, const key_equal& equal)
        : _hash(hash)
        , _equal(equal) {
        }

        // The trie of a range, built at once (the constructors from a
        // range and a list) rather than by an insert per element, each
        // of which copies the path to its element: the elements are
        // taken into a buffer, their order of the trie computed (a sort
        // by the hash with its chunks reversed, since the trie consumes
        // the low chunk first), a key that occurs twice keeping its first
        // occurrence, as the later insert keeps what it finds (and as a
        // std::unordered_map made of the range does), and
        // the trie made from the root down, every node allocated once at
        // its size and every entry constructed once, in slot order.
        template<class It, class S>
        Hamt(It first, S last, const hasher& hash, const key_equal& equal) noexcept(NothrowBuild<It, S>)
        : _hash(hash)
        , _equal(equal) {
            vector<value_type> items;   // the elements may hold tracked pointers: a managed buffer
            for (; first != last; ++first) {
                if constexpr (sgcl::detail::IsStdPair<value_type> && sgcl::detail::OtherPairLike<std::iter_reference_t<It>>) {
                    items.emplace_back(sgcl::detail::make_element<value_type>(*first));   // a tuple of two (views::zip)
                } else {
                    items.emplace_back(*first);
                }
            }
            std::vector<Placed> order;   // numbers only, scratch of this call: plain memory
            order.reserve(items.size());
            for (size_t i = 0; i < items.size(); ++i) {
                auto h = _hash(Traits::key(items[i]));
                order.push_back(Placed{_trie_order(h), h, i});
            }
            std::sort(order.begin(), order.end(), [](const Placed& a, const Placed& b) noexcept {
                return a.order != b.order ? a.order < b.order : a.index < b.index;
            });
            size_t kept = 0;   // the elements of one hash are adjacent, in their order: of two with one key the earlier stays
            for (size_t i = 0; i < order.size();) {
                size_t j = i;
                while (j < order.size() && order[j].hash == order[i].hash) {
                    ++j;
                }
                size_t group = kept;   // this hash's elements kept so far start here (the writes below go no further than the reads)
                for (size_t a = i; a < j; ++a) {
                    bool earlier = false;
                    for (size_t b = group; b < kept && !earlier; ++b) {
                        earlier = _equal(Traits::key(items[order[a].index]), Traits::key(items[order[b].index]));
                    }
                    if (!earlier) {
                        order[kept++] = order[a];
                    }
                }
                i = j;
            }
            _size = kept;
            if (kept) {
                _root = _build(items, order.begin(), order.begin() + kept, 0);
            }
        }

        Hamt(const Hamt&) noexcept = default;
        Hamt(Hamt&&) noexcept = default;
        Hamt& operator=(const Hamt&) noexcept = default;
        Hamt& operator=(Hamt&&) noexcept = default;

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_root.get());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator();
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _size;
        }

        // An entry of a node each, as many as the address space holds
        SGCL_INLINE_HOT static constexpr size_type max_size() noexcept {
            return size_type(std::numeric_limits<difference_type>::max()) / sizeof(HamtEntry<value_type>);
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT hasher hash_function() const {
            return _hash;
        }

        SGCL_INLINE_HOT key_equal key_eq() const {
            return _equal;
        }

        // The element under the key, null when there is none: the bits of
        // the hash walked down, the key compared at the entry they lead to
        template<class K>
        const value_type* find(const K& key) const noexcept(NothrowLookup<K>) {
            const HamtHead* node = _root.get();
            if (!node) {
                return nullptr;
            }
            auto hash = _hash(key);
            for (unsigned shift = 0;; shift += Bits) {
                auto bit = _bit(hash, shift);
                if (!(node->bitmap & bit)) {
                    return nullptr;
                }
                auto& entry = hamt_entries<value_type>(node)[_position(node->bitmap, bit)];
                if (node->subtries & bit) {
                    node = entry.link.get();
                    continue;
                }
                if (_equal(key, Traits::key(entry.value))) {
                    return &entry.value;
                }
                for (auto chain = _chain(entry.link.get()); chain; chain = chain->next.get()) {
                    if (_equal(key, Traits::key(chain->value))) {
                        return &chain->value;
                    }
                }
                return nullptr;
            }
        }

        template<class K>
        SGCL_INLINE_HOT bool contains(const K& key) const noexcept(NothrowLookup<K>) {
            return find(key) != nullptr;
        }

        // The element under the key as an iterator, end() when there is
        // none: the walk of find, each level's node and its slots still to
        // visit kept as the iterator keeps them on its way (the slots after
        // a subtrie gone down into, the element's slot and those after it),
        // so that ++ goes on from there in the order begin() walks
        template<class K>
        const_iterator find_at(const K& key) const noexcept(NothrowLookup<K>) {
            const_iterator it;
            const HamtHead* node = _root.get();
            if (!node) {
                return it;
            }
            auto hash = _hash(key);
            unsigned depth = 0;
            for (unsigned shift = 0;; shift += Bits, ++depth) {
                auto bit = _bit(hash, shift);
                if (!(node->bitmap & bit)) {
                    return const_iterator();
                }
                auto& entry = hamt_entries<value_type>(node)[_position(node->bitmap, bit)];
                it._nodes[depth] = node;
                if (node->subtries & bit) {
                    it._remaining[depth] = node->bitmap & ~(uint32_t(bit << 1) - 1u);
                    node = entry.link.get();
                    continue;
                }
                it._remaining[depth] = node->bitmap & ~(bit - 1u);
                it._depth = depth;
                if (_equal(key, Traits::key(entry.value))) {
                    it._entry = &entry;
                    return it;
                }
                for (auto chain = _chain(entry.link.get()); chain; chain = chain->next.get()) {
                    if (_equal(key, Traits::key(chain->value))) {
                        it._entry = &entry;
                        it._chain = chain;
                        return it;
                    }
                }
                return const_iterator();
            }
        }

        // The trie with an element built from a... under `key` (the key
        // the element will have), in place of the one there if any:
        // the path to it copied, the rest shared
        template<class K, class... A>
        Hamt insert(const K& key, A&&... a) const noexcept(NothrowLookup<K> && NothrowInsert<A...>) {
            auto hash = _hash(key);
            Hamt next(*this);
            bool added = false;
            if (_root) {
                next._root = _insert(*_root, 0, hash, key, added, std::forward<A>(a)...);
            } else {
                added = true;
                next._root = _make(_bit(hash, 0), 0, [&](Entry* at, uint32_t) noexcept(NothrowInsert<A...>) {
                    _element(at, nullptr, std::forward<A>(a)...);
                });
            }
            next._size += added;
            return next;
        }

        // The trie without the element under the key: the path copied,
        // a node emptied dropped, a subtrie left with one element folded
        // into its parent; the same trie when the key is absent
        template<class K>
        Hamt erase(const K& key) const noexcept(NothrowLookup<K> && NothrowCopy) {
            if (!_root) {
                return *this;
            }
            bool removed = false;
            Hamt next(*this);
            next._root = _erase(_root, 0, _hash(key), key, removed);
            next._size -= removed;
            return next;
        }

        // The builder's side (map::builder, set::builder): insert and
        // erase done on this trie in place. A node marked owned
        // (HamtHead::owned) was made by this trie's builder and is reached
        // from nothing but this trie, so a change is made where the node
        // lies, an entry added in a free slot or taken out with the
        // entries after it moved along; a node not marked is shared with
        // the maps the builder was thawed from or froze, and the first
        // change through it copies it, with room for one entry more, and
        // marks the copy, its parent having been made this trie's own
        // before it. Only this trie's builder calls these, and only on a
        // trie no map holds a node of that is marked: disown() clears
        // the marks before the builder hands the trie out.
        template<class K, class... A>
        bool insert_in_place(const K& key, A&&... a) noexcept(NothrowLookup<K> && NothrowInsert<A...>) {
            bool added = true;
            if (_root) {
                _insert_in_place(_root, 0, _hash(key), key, added, std::forward<A>(a)...);
            } else {
                Node root = _make(_bit(_hash(key), 0), 0, [&](Entry* at, uint32_t) noexcept(NothrowInsert<A...>) {
                    _element(at, nullptr, std::forward<A>(a)...);
                }, 1);
                root->owned = 1;
                _root = std::move(root);
            }
            _size += added;
            return added;
        }

        // The element under the key taken out in place; false when it
        // was not there (and nothing copied)
        template<class K>
        SGCL_INLINE_HOT bool erase_in_place(const K& key) noexcept(NothrowLookup<K> && NothrowCopy) {
            if (!find(key)) {
                return false;
            }
            _erase_in_place(_root, 0, _hash(key), key);
            --_size;
            return true;
        }

        // Every node of this trie a map may hold: the marks cleared, down
        // from the root as far as they reach. The owned nodes are the
        // root's side of the trie, each one's parent owned before it,
        // so the walk visits them and the heads of their children only.
        SGCL_INLINE_HOT void disown() noexcept {
            if (_root) {
                _disown(*_root);
            }
        }

        // The same elements under the same keys, whatever the two tries look like
        template<class Eq>
        bool equals(const Hamt& other, Eq&& eq) const {
            if (_root == other._root) {   // the same trie: a version and its copy, two snapshots of one value
                return true;
            }
            if (_size != other._size) {
                return false;
            }
            for (auto& v : *this) {
                auto o = other.find(Traits::key(v));
                if (!o || !eq(v, *o)) {
                    return false;
                }
            }
            return true;
        }

        //--------------------------------------------------------------
        // Two tries walked together, slot by slot: a subtrie the two share
        // (one node address) taken whole without a look inside, a slot one
        // side has alone linked as it is, the elements read only where both
        // have a slot that is not a shared subtrie. The two tries have one
        // hash, so they walk the same slots. Every node of a result whose
        // entries are those of an input is that input's node.

        // The union, this trie's element kept where both have a key
        Hamt merged(const Hamt& other) const noexcept(NothrowCopy) {
            KeepMine keep;
            return _merged(other, keep);
        }

        // The union, resolve(mine, theirs) (a value_type) where both have a key
        template<class Resolve>
        Hamt merged_with(const Hamt& other, Resolve resolve) const {
            return _merged(other, resolve);
        }

        // This trie's elements whose keys other has
        Hamt intersected(const Hamt& other) const noexcept(NothrowCopy) {
            if (!_root || !other._root) {
                return Hamt(_hash, _equal);
            }
            size_t removed = 0;
            Hamt next(*this);
            next._root = _sieve<true>(_root, other._root, 0, removed);
            next._size -= removed;
            return next;
        }

        // This trie's elements whose keys other has not
        Hamt subtracted(const Hamt& other) const noexcept(NothrowCopy) {
            if (!_root || !other._root) {
                return *this;
            }
            size_t removed = 0;
            Hamt next(*this);
            next._root = _sieve<false>(_root, other._root, 0, removed);
            next._size -= removed;
            return next;
        }

        // The elements pred accepts: the nodes on the paths to the others
        // copied, a node left with one element folded into its parent (as
        // erase leaves it), the trie itself when pred accepts them all
        template<class Pred>
        Hamt filtered(Pred& pred) const {
            if (!_root) {
                return *this;
            }
            size_t removed = 0;
            Hamt next(*this);
            next._root = _filtered(_root, pred, removed);
            next._size -= removed;
            return next;
        }

        // Each element f gives a new one for (an optional<value_type> of
        // the same key; empty: the element kept) in its place: the nodes on
        // the paths to the changed elements copied, the trie itself when
        // none changed
        template<class F>
        Hamt updated(F& f) const {
            if (!_root) {
                return *this;
            }
            bool changed = false;
            Hamt next(*this);
            next._root = _updated(_root, f, changed);
            return next;
        }

        // The differences from this trie to other, each element reported
        // once: added(e) for an element of other whose key this one has
        // not, removed(e) for one of this trie whose key other has not,
        // changed(mine, theirs) for a key both have whose elements
        // same(mine, theirs) says differ. A subtrie the two share is
        // skipped: the cost is the parts that differ.
        template<class Same, class Added, class Removed, class Changed>
        void diff(const Hamt& other, Same& same, Added& added, Removed& removed, Changed& changed) const {
            if (_root == other._root) {
                return;
            }
            if (!_root) {
                _each_in(other._root.get(), added);
                return;
            }
            if (!other._root) {
                _each_in(_root.get(), removed);
                return;
            }
            _diff(*_root, *other._root, 0, same, added, removed, changed);
        }

        // Whether two tries are one (one root): a version and its copy
        SGCL_INLINE_HOT bool same_root(const Hamt& other) const noexcept {
            return _root == other._root;
        }

        // The element under key, null when absent, as find (for the
        // three-way merge, which asks the base and the two sides)
        template<class K>
        SGCL_INLINE_HOT const value_type* get(const K& key) const noexcept(NothrowLookup<K>) {
            return find(key);
        }

    private:
        using Entry = HamtEntry<value_type>;
        using Chain = HamtChain<value_type>;
        using Link = tracked_ptr<HamtHead>;
        using Node = unique_ptr<HamtHead>;   // a node being built: deterministic until it is linked

        static constexpr unsigned Bits = 5;
        static constexpr unsigned MaxShift = sizeof(size_t) * 8 - 1;

        SGCL_INLINE_HOT static uint32_t _bit(size_t hash, unsigned shift) noexcept {
            assert(shift <= MaxShift);
            return uint32_t(1) << ((hash >> shift) & 31);
        }

        SGCL_INLINE_HOT static unsigned _position(uint32_t bitmap, uint32_t bit) noexcept {
            return std::popcount(bitmap & (bit - 1));
        }

        SGCL_INLINE_HOT static const Chain* _chain(const HamtHead* link) noexcept {
            return static_cast<const Chain*>(link);
        }

        // An element placed for the build from a range: its position in
        // the trie's order, its hash and its index in the buffer
        struct Placed {
            size_t order;
            size_t hash;
            size_t index;
        };

        // The hash with its chunks in the trie's order: the low chunk,
        // which the root consumes, highest, so that hashes sorted by this
        // are elements in the order of the trie's slots at every level
        static size_t _trie_order(size_t hash) noexcept {
            constexpr unsigned Width = sizeof(size_t) * 8;
            size_t order = 0;
            unsigned shift = 0;
            for (; shift + Bits <= Width; shift += Bits) {
                order = (order << Bits) | ((hash >> shift) & 31);
            }
            return (order << (Width - shift)) | (hash >> shift);   // the last chunk, the bits left
        }

        // The node at `shift` over the elements [first, last), sorted in
        // the trie's order: a slot per chunk value, holding the element
        // when the chunk is one element's, the element with the chain of
        // the others when they share the whole hash, a subtrie built
        // below otherwise. The elements are moved out of the buffer.
        template<class P>
        static Node _build(sgcl::vector<value_type>& items, P first, P last, unsigned shift) noexcept(std::is_nothrow_move_constructible_v<value_type>) {
            uint32_t bitmap = 0, subtries = 0;
            for (auto p = first; p != last;) {
                auto bit = _bit(p->hash, shift);
                auto q = p + 1;
                while (q != last && _bit(q->hash, shift) == bit) {
                    ++q;
                }
                bitmap |= bit;
                if ((q - 1)->hash != p->hash) {   // sorted: the first and the last apart means not all one hash
                    subtries |= bit;
                }
                p = q;
            }
            auto p = first;
            return _make(bitmap, subtries, [&](Entry* at, uint32_t bit) noexcept(std::is_nothrow_move_constructible_v<value_type>) {
                auto q = p + 1;
                while (q != last && _bit(q->hash, shift) == bit) {
                    ++q;
                }
                if (subtries & bit) {
                    Link sub = _build(items, p, q, shift + Bits);
                    _subtrie(at, sub);
                } else {
                    Link chain;
                    for (auto r = p + 1; r != q; ++r) {
                        chain = make_tracked<Chain>(static_pointer_cast<Chain>(chain), std::move(items[r->index]));
                    }
                    _element(at, chain, std::move(items[p->index]));
                }
                p = q;
            });
        }

        // A node with room for `count` entries: the smallest size that holds them
        template<unsigned N>
        SGCL_INLINE_HOT static Node _allocate() noexcept {
            return HamtNode<value_type, N>::make();
        }

        static Node _allocate(unsigned count) noexcept {
            if (count <= 1) return _allocate<1>();
            if (count <= 2) return _allocate<2>();
            if (count <= 4) return _allocate<4>();
            if (count <= 8) return _allocate<8>();
            if (count <= 16) return _allocate<16>();
            return _allocate<32>();
        }

        // A node of the given layout, its entries constructed in slot order
        // by fill(entry storage, bit); `built` follows each, so that an
        // exception leaves a node whose destructor knows what to destroy.
        // `room`: entries more than the layout's that the node has room
        // for, for a builder's node that grows in place
        template<class F>
        static Node _make(uint32_t bitmap, uint32_t subtries, F&& fill, unsigned room = 0) noexcept(std::is_nothrow_invocable_v<F&, Entry*, uint32_t>) {
            Node node = _allocate(std::popcount(bitmap) + room);
            node->bitmap = bitmap;
            node->subtries = subtries;
            auto entries = hamt_entries<value_type>(node.get());
            auto bits = bitmap;
            for (unsigned i = 0; bits; ++i) {
                auto bit = bits & (0u - bits);
                bits &= bits - 1;
                fill(entries + i, bit);
                ++node->built;
            }
            return node;
        }

        // An entry constructed in its storage: a subtrie, or an element
        // built from a... with its chain
        SGCL_INLINE_HOT static void _subtrie(Entry* at, const Link& sub) noexcept {
            ::new (static_cast<void*>(at)) Entry(sub);
        }

        template<class... A>
        SGCL_INLINE_HOT static void _element(Entry* at, const Link& chain, A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A...>) {
            ::new (static_cast<void*>(at)) Entry(chain, std::in_place, std::forward<A>(a)...);
        }

        // The entry of slot `bit` of `node`, whose entries are `from`,
        // copied into `at`
        // The source node of a copy made reachable in this cycle, through
        // a tracked_ptr to it, whose construction is the barrier: the
        // marking visits the node, which never changes, and marks every
        // link the copy took unshaded — one barrier for the node in place
        // of one per entry. The node is held by the version being copied
        // throughout.
        SGCL_INLINE_HOT static void _shade(const HamtHead& node) noexcept {
            ((tracked_ptr<const HamtHead>)&node).shade();
        }

        // The entry of slot `bit` of `node`, whose entries are `from`,
        // copied into `at`: the link unshaded, the element as any copy;
        // the node shaded once by the copying helper, after the copy
        SGCL_INLINE_HOT static void _copy(Entry* at, const HamtHead& node, const Entry* from, uint32_t bit) noexcept(NothrowCopy) {
            auto& entry = from[_position(node.bitmap, bit)];
            if (node.subtries & bit) {
                ::new (static_cast<void*>(at)) Entry(entry, barrier::off);
            } else {
                ::new (static_cast<void*>(at)) Entry(entry, barrier::off, std::in_place, entry.value);
            }
        }

        // The node with an element added in the free slot `bit`
        template<class... A>
        static Node _copy_adding(const HamtHead& node, uint32_t bit, A&&... a) noexcept(NothrowInsert<A...>) {
            auto from = hamt_entries<value_type>(&node);
            Node copy = _make(node.bitmap | bit, node.subtries, [&](Entry* at, uint32_t b) noexcept(NothrowInsert<A...>) {
                if (b == bit) {
                    _element(at, nullptr, std::forward<A>(a)...);
                } else {
                    _copy(at, node, from, b);
                }
            });
            _shade(node);
            return copy;
        }

        // The node with the element of slot `bit` replaced by one built
        // from a..., its chain being `chain`
        template<class... A>
        static Node _copy_replacing(const HamtHead& node, uint32_t bit, const Link& chain, A&&... a) noexcept(NothrowInsert<A...>) {
            auto from = hamt_entries<value_type>(&node);
            Node copy = _make(node.bitmap, node.subtries & ~bit, [&](Entry* at, uint32_t b) noexcept(NothrowInsert<A...>) {
                if (b == bit) {
                    _element(at, chain, std::forward<A>(a)...);
                } else {
                    _copy(at, node, from, b);
                }
            });
            _shade(node);
            return copy;
        }

        // The node with slot `bit` holding the subtrie `sub`
        static Node _copy_linking(const HamtHead& node, uint32_t bit, const Link& sub) noexcept(NothrowCopy) {
            auto from = hamt_entries<value_type>(&node);
            Node copy = _make(node.bitmap, node.subtries | bit, [&](Entry* at, uint32_t b) noexcept(NothrowCopy) {
                if (b == bit) {
                    _subtrie(at, sub);
                } else {
                    _copy(at, node, from, b);
                }
            });
            _shade(node);
            return copy;
        }

        // The node with the element of slot `bit` kept and its chain
        // replaced by `chain`
        static Node _copy_chaining(const HamtHead& node, uint32_t bit, const Link& chain) noexcept(NothrowCopy) {
            auto from = hamt_entries<value_type>(&node);
            Node copy = _make(node.bitmap, node.subtries, [&](Entry* at, uint32_t b) noexcept(NothrowCopy) {
                if (b == bit) {
                    _element(at, chain, from[_position(node.bitmap, bit)].value);
                } else {
                    _copy(at, node, from, b);
                }
            });
            _shade(node);
            return copy;
        }

        // The node without slot `bit`; null when it was the last one
        static Node _copy_removing(const HamtHead& node, uint32_t bit) noexcept(NothrowCopy) {
            if (node.bitmap == bit) {
                return nullptr;
            }
            auto from = hamt_entries<value_type>(&node);
            Node copy = _make(node.bitmap & ~bit, node.subtries & ~bit, [&](Entry* at, uint32_t b) noexcept(NothrowCopy) {
                _copy(at, node, from, b);
            });
            _shade(node);
            return copy;
        }

        // The node with slot `bit` holding the element (and chain) of
        // `entry`, an element pulled up out of a subtrie
        static Node _copy_hoisting(const HamtHead& node, uint32_t bit, const Entry& entry) noexcept(NothrowCopy) {
            auto from = hamt_entries<value_type>(&node);
            Node copy = _make(node.bitmap, node.subtries & ~bit, [&](Entry* at, uint32_t b) noexcept(NothrowCopy) {
                if (b == bit) {
                    _element(at, entry.link, entry.value);
                } else {
                    _copy(at, node, from, b);
                }
            });
            _shade(node);
            return copy;
        }

        // A subtrie at `shift` holding the element of `entry` (hash
        // `ehash`, its chain kept) and a new element built from a...
        // (hash `hash`): one node when their bits at this level differ,
        // a node over another when they agree
        template<class... A>
        static Node _split(unsigned shift, const Entry& entry, size_t ehash, size_t hash, A&&... a) noexcept(NothrowInsert<A...>) {
            auto ebit = _bit(ehash, shift);
            auto bit = _bit(hash, shift);
            if (ebit == bit) {
                Link sub = _split(shift + Bits, entry, ehash, hash, std::forward<A>(a)...);
                return _make(bit, bit, [&](Entry* at, uint32_t) noexcept {
                    _subtrie(at, sub);
                });
            }
            return _make(ebit | bit, 0, [&](Entry* at, uint32_t b) noexcept(NothrowInsert<A...>) {
                if (b == bit) {
                    _element(at, nullptr, std::forward<A>(a)...);
                } else {
                    _element(at, entry.link, entry.value);
                }
            });
        }

        // The nodes of a chain walked, in order: a few in place, more on
        // the heap. Plain pointers into the trie, which holds the nodes
        // while the walk lasts. The chain helpers walk a chain once and
        // build its copied part from the back, never by recursion: the
        // elements of one full hash form a chain (a hash that drops bits,
        // keys an attacker chose for an unseeded hash), and a recursion as
        // deep as the chain ended a thread's stack at a few thousand
        class ChainPath {
        public:
            void push(const Chain* c) {
                if (_n < Inline) {
                    _in[_n] = c;
                } else {
                    _more.push_back(c);
                }
                ++_n;
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                return _n;
            }

            SGCL_INLINE_HOT const Chain* operator[](size_t i) const noexcept {
                return i < Inline ? _in[i] : _more[i - Inline];
            }

        private:
            static constexpr size_t Inline = 8;
            const Chain* _in[Inline];
            size_t _n = 0;
            std::vector<const Chain*> _more;
        };

        // The chain with the element under `key` replaced by one built
        // from a...: the nodes before it copied, the rest shared; null
        // when the key is not in it
        template<class K, class... A>
        Link _chain_replacing(const Chain* chain, const K& key, A&&... a) const noexcept(NothrowLookup<K> && NothrowInsert<A...>) {
            ChainPath before;
            const Chain* at = chain;
            while (at && !_equal(key, Traits::key(at->value))) {
                before.push(at);
                at = at->next.get();
            }
            if (!at) {
                return nullptr;
            }
            Link rest = make_tracked<Chain>(at->next, std::forward<A>(a)...);
            for (size_t i = before.size(); i-- > 0;) {
                rest = make_tracked<Chain>(static_pointer_cast<Chain>(rest), before[i]->value);
            }
            return rest;
        }

        // The chain without the element under `key`; `removed` whether
        // it was there (the chain may become empty: null)
        template<class K>
        Link _chain_removing(const Chain* chain, const K& key, bool& removed) const noexcept(NothrowLookup<K> && NothrowCopy) {
            ChainPath before;
            const Chain* at = chain;
            while (at && !_equal(key, Traits::key(at->value))) {
                before.push(at);
                at = at->next.get();
            }
            if (!at) {
                removed = false;
                return nullptr;
            }
            removed = true;
            Link rest = at->next;
            for (size_t i = before.size(); i-- > 0;) {
                rest = make_tracked<Chain>(static_pointer_cast<Chain>(rest), before[i]->value);
            }
            return rest;
        }

        // The node with an element built from a... under `key`: added
        // (`added`) or replacing the one under the key
        template<class K, class... A>
        Node _insert(const HamtHead& node, unsigned shift, size_t hash, const K& key, bool& added, A&&... a) const noexcept(NothrowLookup<K> && NothrowInsert<A...>) {
            auto bit = _bit(hash, shift);
            if (!(node.bitmap & bit)) {
                added = true;
                return _copy_adding(node, bit, std::forward<A>(a)...);
            }
            auto& entry = hamt_entries<value_type>(&node)[_position(node.bitmap, bit)];
            if (node.subtries & bit) {
                Link sub = _insert(*entry.link, shift + Bits, hash, key, added, std::forward<A>(a)...);
                return _copy_linking(node, bit, sub);
            }
            if (_equal(key, Traits::key(entry.value))) {
                added = false;
                return _copy_replacing(node, bit, entry.link, std::forward<A>(a)...);
            }
            auto ehash = _hash(Traits::key(entry.value));
            if (ehash != hash) {   // apart from here on: a subtrie in place of the element
                added = true;
                Link sub = _split(shift + Bits, entry, ehash, hash, std::forward<A>(a)...);
                return _copy_linking(node, bit, sub);
            }
            // the same hash to the last bit: the chain of the entry
            if (Link chain = _chain_replacing(_chain(entry.link.get()), key, std::forward<A>(a)...)) {
                added = false;
                return _copy_chaining(node, bit, chain);
            }
            added = true;
            Link chain = make_tracked<Chain>(static_pointer_cast<Chain>(entry.link), std::forward<A>(a)...);
            return _copy_chaining(node, bit, chain);
        }

        // The node without the element under `key` (`removed` whether it
        // was there): the same node when it was not, null when the node
        // is emptied
        template<class K>
        Link _erase(const Link& self, unsigned shift, size_t hash, const K& key, bool& removed) const noexcept(NothrowLookup<K> && NothrowCopy) {
            auto& node = *self;
            auto bit = _bit(hash, shift);
            if (!(node.bitmap & bit)) {
                removed = false;
                return self;
            }
            auto& entry = hamt_entries<value_type>(&node)[_position(node.bitmap, bit)];
            if (node.subtries & bit) {
                Link sub = _erase(entry.link, shift + Bits, hash, key, removed);
                if (!removed) {
                    return self;
                }
                if (!sub) {
                    return _copy_removing(node, bit);
                }
                if (std::popcount(sub->bitmap) == 1 && !sub->subtries) {   // one element left below: it takes the slot
                    return _copy_hoisting(node, bit, hamt_entries<value_type>(sub.get())[0]);
                }
                return _copy_linking(node, bit, sub);
            }
            if (_equal(key, Traits::key(entry.value))) {
                removed = true;
                if (auto chain = _chain(entry.link.get())) {   // the chain's first element takes the entry
                    return _copy_replacing(node, bit, chain->next, chain->value);
                }
                return _copy_removing(node, bit);
            }
            Link chain = _chain_removing(_chain(entry.link.get()), key, removed);
            if (!removed) {
                return self;
            }
            return _copy_chaining(node, bit, chain);
        }

        // An element moved and its slot kept whole: the builder moves the
        // entries of a node it owns along when it adds or takes one out.
        // Without a move that cannot throw it copies the node instead,
        // as a map's insert does.
        static constexpr bool Relocatable = std::is_nothrow_move_constructible_v<value_type>;

        // The entry `from` moved into the free storage `at`, `from` left
        // destroyed (its words null): the link stored through the barrier
        // like any store, so that the marking, wherever it is in the node,
        // loses nothing it holds; the element moved
        SGCL_INLINE_HOT static void _relocate(Entry* at, Entry& from, bool element) noexcept {
            if (element) {
                ::new (static_cast<void*>(at)) Entry(from.link, std::in_place, std::move(from.value));
                from.value.~value_type();
            } else {
                ::new (static_cast<void*>(at)) Entry(from.link);
            }
            from.~Entry();
        }

        // The node of `link` this trie's own: itself when owned, else a
        // copy with room for one entry more put in its place, marked, the
        // source shaded as every copy's is
        static HamtHead& _own(Link& link) noexcept(NothrowCopy) {
            auto& node = *link;
            if (node.owned) {
                return node;
            }
            auto from = hamt_entries<value_type>(&node);
            Node copy = _make(node.bitmap, node.subtries, [&](Entry* at, uint32_t b) noexcept(NothrowCopy) {
                _copy(at, node, from, b);
            }, 1);
            _shade(node);
            copy->owned = 1;
            link = std::move(copy);
            return *link;
        }

        // A node made for this trie by a helper that copies, put in the
        // place of the one at `link`
        SGCL_INLINE_HOT static void _put_owned(Link& link, Node node) noexcept {
            node->owned = 1;
            link = std::move(node);
        }

        template<class K, class... A>
        void _insert_in_place(Link& link, unsigned shift, size_t hash, const K& key, bool& added, A&&... a) noexcept(NothrowLookup<K> && NothrowInsert<A...>) {
            auto& node = _own(link);
            auto bit = _bit(hash, shift);
            if (!(node.bitmap & bit)) {
                added = true;
                _add_in_place(link, bit, std::forward<A>(a)...);
                return;
            }
            auto& entry = hamt_entries<value_type>(&node)[_position(node.bitmap, bit)];
            if (node.subtries & bit) {
                _insert_in_place(entry.link, shift + Bits, hash, key, added, std::forward<A>(a)...);
                return;
            }
            if (_equal(key, Traits::key(entry.value))) {
                added = false;
                if constexpr (Relocatable) {
                    value_type made(std::forward<A>(a)...);   // what may throw, before the element is touched
                    entry.value.~value_type();
                    ::new (static_cast<void*>(&entry.value)) value_type(std::move(made));
                } else {
                    _put_owned(link, _copy_replacing(node, bit, entry.link, std::forward<A>(a)...));
                }
                return;
            }
            auto ehash = _hash(Traits::key(entry.value));
            if (ehash != hash) {   // apart from here on: a subtrie in place of the element, which takes its chain
                added = true;
                Node sub = _split(shift + Bits, entry, ehash, hash, std::forward<A>(a)...);
                sub->owned = 1;
                entry.value.~value_type();
                entry.link = std::move(sub);
                node.subtries |= bit;
                return;
            }
            // the same hash to the last bit: the chain of the entry, a chain being small and rare, copied as a map's is
            if (Link chain = _chain_replacing(_chain(entry.link.get()), key, std::forward<A>(a)...)) {
                added = false;
                entry.link = chain;
                return;
            }
            added = true;
            entry.link = make_tracked<Chain>(static_pointer_cast<Chain>(entry.link), std::forward<A>(a)...);
        }

        // An element built from a... in the free slot `bit` of the owned
        // node at `link`: in place when the node has room, the entries
        // after the slot moved up one, last first; a node one entry
        // larger (of the next size, with room to spare) in its place
        // otherwise
        template<class... A>
        void _add_in_place(Link& link, uint32_t bit, A&&... a) noexcept(NothrowInsert<A...>) {
            auto& node = *link;
            unsigned count = std::popcount(node.bitmap);
            if constexpr (Relocatable) {
                if (count < node.capacity) {
                    value_type made(std::forward<A>(a)...);   // what may throw, before the node is touched
                    auto entries = hamt_entries<value_type>(&node);
                    for (auto above = node.bitmap & ~(bit | (bit - 1)); above;) {
                        auto top = uint32_t(1) << (31 - std::countl_zero(above));
                        auto i = _position(node.bitmap, top);
                        _relocate(entries + i + 1, entries[i], !(node.subtries & top));
                        above &= ~top;
                    }
                    ::new (static_cast<void*>(entries + _position(node.bitmap, bit))) Entry(Link(), std::in_place, std::move(made));
                    node.bitmap |= bit;
                    ++node.built;
                    return;
                }
            }
            _put_owned(link, _copy_adding(node, bit, std::forward<A>(a)...));
        }

        // Slot `bit` of the owned node at `link` taken out: the entry
        // destroyed and those after it moved down one, first first; the
        // link nulled when it was the node's last
        void _remove_in_place(Link& link, uint32_t bit) noexcept(NothrowCopy) {
            auto& node = *link;
            if (node.bitmap == bit) {
                link = nullptr;
                return;
            }
            if constexpr (Relocatable) {
                auto entries = hamt_entries<value_type>(&node);
                auto i = _position(node.bitmap, bit);
                if (!(node.subtries & bit)) {
                    entries[i].value.~value_type();
                }
                entries[i].~Entry();
                for (auto above = node.bitmap & ~(bit | (bit - 1)); above; above &= above - 1) {
                    auto low = above & (0u - above);
                    auto j = _position(node.bitmap, low);
                    _relocate(entries + j - 1, entries[j], !(node.subtries & low));
                }
                node.bitmap &= ~bit;
                node.subtries &= ~bit;
                --node.built;
            } else {
                _put_owned(link, _copy_removing(node, bit));
            }
        }

        // The element under `key`, which is in the trie, taken out: a
        // subtrie emptied drops its slot, a subtrie left with one element
        // and no subtrie hands that element up to the slot, as erase does.
        // Nothing the trie holds changes before the last step that may
        // throw, so that an exception leaves the trie as it was (the nodes
        // made its own on the way down hold what they held): a node below
        // the root that the erase would leave with one element and no
        // subtrie is not changed but returns that element's entry, and the
        // first level up that keeps other slots, or the root, takes it
        // into its slot, the nodes below dropped whole. Null when the
        // change is done. The entry returned is in a node made this trie's
        // own on the way down, so the element is moved up when its move
        // cannot throw, and copied with the node that takes it otherwise.
        template<class K>
        Entry* _erase_in_place(Link& link, unsigned shift, size_t hash, const K& key) noexcept(NothrowLookup<K> && NothrowCopy) {
            auto& node = _own(link);
            auto bit = _bit(hash, shift);
            auto& entry = hamt_entries<value_type>(&node)[_position(node.bitmap, bit)];
            if (node.subtries & bit) {
                auto lone = _erase_in_place(entry.link, shift + Bits, hash, key);
                if (!lone) {
                    if (!entry.link) {
                        _remove_in_place(link, bit);
                    }
                    return nullptr;
                }
                if (shift && node.bitmap == bit) {   // this node too left with that one element: up again
                    return lone;
                }
                Link sub = entry.link;   // held while its element comes up into the slot
                if constexpr (Relocatable) {
                    ::new (static_cast<void*>(&entry.value)) value_type(std::move(lone->value));
                    entry.link = lone->link;
                    node.subtries &= ~bit;
                } else {
                    _put_owned(link, _copy_hoisting(node, bit, *lone));
                }
                return nullptr;
            }
            if (_equal(key, Traits::key(entry.value))) {
                if (auto chain = _chain(entry.link.get())) {   // the chain's first element takes the entry
                    if constexpr (Relocatable) {
                        Link keep = entry.link;
                        value_type made(chain->value);
                        entry.value.~value_type();
                        ::new (static_cast<void*>(&entry.value)) value_type(std::move(made));
                        entry.link = chain->next;
                    } else {
                        _put_owned(link, _copy_replacing(node, bit, chain->next, chain->value));
                    }
                    return nullptr;
                }
                if (shift && std::popcount(node.bitmap) == 2 && !node.subtries) {   // the other element left alone: up to the slot above
                    return hamt_entries<value_type>(&node) + (1 - _position(node.bitmap, bit));
                }
                _remove_in_place(link, bit);
                return nullptr;
            }
            bool removed = false;
            entry.link = _chain_removing(_chain(entry.link.get()), key, removed);
            assert(removed && "erase_in_place looked the key up first");
            return nullptr;
        }

        static void _disown(HamtHead& node) noexcept {
            if (!node.owned) {
                return;
            }
            node.owned = 0;
            auto entries = hamt_entries<value_type>(&node);
            for (auto bits = node.subtries; bits; bits &= bits - 1) {
                _disown(*entries[_position(node.bitmap, bits & (0u - bits))].link);
            }
        }

        //--------------------------------------------------------------
        // The walks of two tries and of one with a function

        // The element of this trie kept where both have a key
        struct KeepMine {};

        // What a slot of a node being made holds: a subtrie (`link`), or an
        // element with its chain (`link`) — a copy of `value`, or `fresh`
        // moved in — and the node the element lies in, held while it is
        // copied (a subtrie folded into its parent's slot)
        struct Planned {
            Link link;
            const value_type* value = nullptr;
            optional<value_type> fresh;
            Link holder;
        };

        // A slot of node `from` planned as it is
        SGCL_INLINE_HOT static void _plan_copy(Planned& p, const HamtHead& from, const Entry& e, uint32_t bit, uint32_t& subtries) noexcept {
            p.link = e.link;
            if (from.subtries & bit) {
                subtries |= bit;
            } else {
                p.value = &e.value;
            }
        }

        // A subtrie made for a slot, planned: an element alone in it (with
        // its chain) folded into the slot, as erase folds it
        SGCL_INLINE_HOT static void _plan_subtrie(Planned& p, Link sub, uint32_t bit, uint32_t& subtries) noexcept {
            if (std::popcount(sub->bitmap) == 1 && !sub->subtries) {
                auto& e = hamt_entries<value_type>(sub.get())[0];
                p.link = e.link;
                p.value = &e.value;
                p.holder = std::move(sub);
            } else {
                p.link = std::move(sub);
                subtries |= bit;
            }
        }

        // The node of the planned slots, in slot order
        static Node _make_planned(uint32_t bitmap, uint32_t subtries, Planned* plan) noexcept(NothrowCopy && std::is_nothrow_move_constructible_v<value_type>) {
            unsigned i = 0;
            return _make(bitmap, subtries, [&](Entry* at, uint32_t bit) noexcept(NothrowCopy && std::is_nothrow_move_constructible_v<value_type>) {
                Planned& p = plan[i++];
                if (subtries & bit) {
                    _subtrie(at, p.link);
                } else if (p.fresh) {
                    _element(at, p.link, std::move(*p.fresh));
                } else {
                    _element(at, p.link, *p.value);
                }
            });
        }

        // The elements of an element entry (its own, then its chain's), of
        // a subtrie, of a slot (either)
        SGCL_INLINE_HOT static size_t _chain_size(const Entry& e) noexcept {
            size_t n = 1;
            for (auto c = _chain(e.link.get()); c; c = c->next.get()) {
                ++n;
            }
            return n;
        }

        static size_t _count(const HamtHead* node) noexcept {
            size_t n = 0;
            auto entries = hamt_entries<value_type>(node);
            unsigned i = 0;
            for (auto bits = node->bitmap; bits; bits &= bits - 1, ++i) {
                auto bit = bits & (0u - bits);
                n += (node->subtries & bit) ? _count(entries[i].link.get()) : _chain_size(entries[i]);
            }
            return n;
        }

        SGCL_INLINE_HOT static size_t _count_at(const HamtHead& node, const Entry& e, uint32_t bit) noexcept {
            return (node.subtries & bit) ? _count(e.link.get()) : _chain_size(e);
        }

        template<class F>
        static void _each_in_entry(const Entry& e, F&& f) {
            f(e.value);
            for (auto c = _chain(e.link.get()); c; c = c->next.get()) {
                f(c->value);
            }
        }

        template<class F>
        static void _each_in(const HamtHead* node, F&& f) {
            auto entries = hamt_entries<value_type>(node);
            unsigned i = 0;
            for (auto bits = node->bitmap; bits; bits &= bits - 1, ++i) {
                auto bit = bits & (0u - bits);
                if (node->subtries & bit) {
                    _each_in(entries[i].link.get(), f);
                } else {
                    _each_in_entry(entries[i], f);
                }
            }
        }

        template<class F>
        SGCL_INLINE_HOT static void _each_at(const HamtHead& node, const Entry& e, uint32_t bit, F&& f) {
            if (node.subtries & bit) {
                _each_in(e.link.get(), f);
            } else {
                _each_in_entry(e, f);
            }
        }

        // The element under key in the subtrie whose root is at `shift`,
        // null when absent (find's walk from a node below the root)
        template<class K>
        const value_type* _find_in(const HamtHead* node, unsigned shift, size_t hash, const K& key) const noexcept(NothrowLookup<K>) {
            for (;; shift += Bits) {
                auto bit = _bit(hash, shift);
                if (!(node->bitmap & bit)) {
                    return nullptr;
                }
                auto& entry = hamt_entries<value_type>(node)[_position(node->bitmap, bit)];
                if (node->subtries & bit) {
                    node = entry.link.get();
                    continue;
                }
                return _find_in_entry(entry, key);
            }
        }

        template<class K>
        const value_type* _find_in_entry(const Entry& entry, const K& key) const noexcept(NothrowLookup<K>) {
            if (_equal(key, Traits::key(entry.value))) {
                return &entry.value;
            }
            for (auto chain = _chain(entry.link.get()); chain; chain = chain->next.get()) {
                if (_equal(key, Traits::key(chain->value))) {
                    return &chain->value;
                }
            }
            return nullptr;
        }

        // The element under key in slot `bit` of a node at `shift`
        template<class K>
        SGCL_INLINE_HOT const value_type* _find_at(const HamtHead& node, const Entry& e, uint32_t bit, unsigned shift, size_t hash, const K& key) const noexcept(NothrowLookup<K>) {
            return (node.subtries & bit) ? _find_in(e.link.get(), shift + Bits, hash, key) : _find_in_entry(e, key);
        }

        // A subtrie at `shift` of the elements given, inserted one by one
        Link _subtrie_of(const value_type* const* values, size_t n, unsigned shift) const noexcept(NothrowCopy) {
            Link sub;
            for (size_t k = 0; k < n; ++k) {
                auto& v = *values[k];
                auto h = _hash(Traits::key(v));
                if (!sub) {
                    sub = _make(_bit(h, shift), 0, [&](Entry* at, uint32_t) noexcept(NothrowCopy) {
                        _element(at, nullptr, v);
                    });
                } else {
                    bool added;
                    sub = _insert(*sub, shift, h, Traits::key(v), added, v);
                }
            }
            return sub;
        }

        template<class Resolve>
        Hamt _merged(const Hamt& other, Resolve& resolve) const {
            if (!other._root) {
                return *this;
            }
            if (!_root) {
                return other;
            }
            size_t added = 0;
            Hamt next(*this);
            next._root = _merge(_root, other._root, 0, resolve, added);
            next._size += added;
            return next;
        }

        // One element of the other trie into the node at `shift`: added,
        // or, its key there, this trie's kept or the two resolved
        template<class Resolve>
        Link _merge_one(Link n, unsigned shift, const value_type& v, Resolve& resolve, size_t& added) const {
            auto h = _hash(Traits::key(v));
            auto found = _find_in(n.get(), shift, h, Traits::key(v));
            bool add;
            if (found) {
                if constexpr (std::is_same_v<Resolve, KeepMine>) {
                    return n;
                } else {
                    value_type r(resolve(*found, v));
                    return _insert(*n, shift, h, Traits::key(v), add, std::move(r));
                }
            }
            ++added;
            return _insert(*n, shift, h, Traits::key(v), add, v);
        }

        // The union of two subtries at `shift`; `added` counts the
        // elements of b whose keys a has not
        template<class Resolve>
        Link _merge(const Link& a, const Link& b, unsigned shift, Resolve& resolve, size_t& added) const {
            if (a == b) {   // one subtrie: every key in both
                if constexpr (std::is_same_v<Resolve, KeepMine>) {
                    return a;
                } else {
                    auto both = [&](const value_type& v) { return optional<value_type>(resolve(v, v)); };
                    bool changed = false;
                    return _updated(a, both, changed);
                }
            }
            const HamtHead& na = *a;
            const HamtHead& nb = *b;
            auto ea = hamt_entries<value_type>(&na);
            auto eb = hamt_entries<value_type>(&nb);
            uint32_t bitmap = na.bitmap | nb.bitmap, subtries = 0, deferred = 0;
            bool same_a = !(nb.bitmap & ~na.bitmap);   // nothing of b's alone: a's node, if nothing else changed
            bool same_b = !(na.bitmap & ~nb.bitmap);
            Planned plan[32];
            unsigned i = 0;
            for (auto bits = bitmap; bits; bits &= bits - 1, ++i) {
                auto bit = bits & (0u - bits);
                if (!(nb.bitmap & bit)) {
                    _plan_copy(plan[i], na, ea[_position(na.bitmap, bit)], bit, subtries);
                    continue;
                }
                auto& y = eb[_position(nb.bitmap, bit)];
                if (!(na.bitmap & bit)) {
                    _plan_copy(plan[i], nb, y, bit, subtries);
                    added += _count_at(nb, y, bit);
                    continue;
                }
                auto& x = ea[_position(na.bitmap, bit)];
                if ((na.subtries & bit) && (nb.subtries & bit)) {
                    Link sub = _merge(x.link, y.link, shift + Bits, resolve, added);
                    same_a = same_a && sub == x.link;
                    same_b = same_b && sub == y.link;
                    plan[i].link = std::move(sub);
                    subtries |= bit;
                    continue;
                }
                // an element on one side: merged element by element below,
                // a's entry in the slot meanwhile
                deferred |= bit;
                same_a = same_b = false;
                _plan_copy(plan[i], na, x, bit, subtries);
            }
            if (same_a) {
                return a;
            }
            if (same_b) {
                return b;
            }
            Link n = _make_planned(bitmap, subtries, plan);
            for (auto bits = deferred; bits; bits &= bits - 1) {
                auto bit = bits & (0u - bits);
                auto& y = eb[_position(nb.bitmap, bit)];
                if (!(nb.subtries & bit)) {   // b's elements into the slot
                    _each_in_entry(y, [&](const value_type& v) {
                        n = _merge_one(std::move(n), shift, v, resolve, added);
                    });
                    continue;
                }
                // a's elements into b's subtrie, a's kept or resolved where b has the key
                auto& x = ea[_position(na.bitmap, bit)];
                Link sub = y.link;
                size_t found = 0;
                _each_in_entry(x, [&](const value_type& v) {
                    auto h = _hash(Traits::key(v));
                    auto in_b = _find_in(sub.get(), shift + Bits, h, Traits::key(v));
                    bool add;
                    if (in_b) {
                        ++found;
                        if constexpr (std::is_same_v<Resolve, KeepMine>) {
                            sub = _insert(*sub, shift + Bits, h, Traits::key(v), add, v);
                        } else {
                            value_type r(resolve(v, *in_b));
                            sub = _insert(*sub, shift + Bits, h, Traits::key(v), add, std::move(r));
                        }
                    } else {
                        sub = _insert(*sub, shift + Bits, h, Traits::key(v), add, v);
                    }
                });
                added += _count(y.link.get()) - found;
                n = _copy_linking(*n, bit, sub);
            }
            return n;
        }

        // The subtrie of a's elements whose keys b's subtrie has (Keep) or
        // has not (!Keep), null when none; `removed` counts a's others
        template<bool Keep>
        Link _sieve(const Link& a, const Link& b, unsigned shift, size_t& removed) const noexcept(NothrowCopy) {
            if (a == b) {
                if constexpr (Keep) {
                    return a;
                } else {
                    removed += _count(a.get());
                    return nullptr;
                }
            }
            const HamtHead& na = *a;
            const HamtHead& nb = *b;
            auto ea = hamt_entries<value_type>(&na);
            auto eb = hamt_entries<value_type>(&nb);
            uint32_t bitmap = 0, subtries = 0;
            bool changed = false;
            Planned plan[32];
            unsigned k = 0, i = 0;
            std::vector<const value_type*> kept;   // pointers into a's nodes, which a holds: plain scratch
            for (auto bits = na.bitmap; bits; bits &= bits - 1, ++i) {
                auto bit = bits & (0u - bits);
                auto& x = ea[i];
                if (!(nb.bitmap & bit)) {
                    if constexpr (Keep) {
                        removed += _count_at(na, x, bit);
                        changed = true;
                    } else {
                        _plan_copy(plan[k++], na, x, bit, subtries);
                        bitmap |= bit;
                    }
                    continue;
                }
                auto& y = eb[_position(nb.bitmap, bit)];
                if ((na.subtries & bit) && (nb.subtries & bit)) {
                    Link sub = _sieve<Keep>(x.link, y.link, shift + Bits, removed);
                    if (sub == x.link) {
                        _plan_copy(plan[k++], na, x, bit, subtries);
                        bitmap |= bit;
                        continue;
                    }
                    changed = true;
                    if (sub) {
                        _plan_subtrie(plan[k++], std::move(sub), bit, subtries);
                        bitmap |= bit;
                    }
                    continue;
                }
                if (!Keep && (na.subtries & bit)) {   // a's subtrie less b's few keys: erased from it, the rest shared
                    Link sub = x.link;
                    _each_in_entry(y, [&](const value_type& w) {
                        if (sub) {
                            bool gone = false;
                            sub = _erase(sub, shift + Bits, _hash(Traits::key(w)), Traits::key(w), gone);
                            removed += gone;
                        }
                    });
                    if (sub == x.link) {
                        _plan_copy(plan[k++], na, x, bit, subtries);
                        bitmap |= bit;
                        continue;
                    }
                    changed = true;
                    if (sub) {
                        _plan_subtrie(plan[k++], std::move(sub), bit, subtries);
                        bitmap |= bit;
                    }
                    continue;
                }
                kept.clear();
                size_t total = 0;
                _each_at(na, x, bit, [&](const value_type& v) {
                    ++total;
                    if ((_find_at(nb, y, bit, shift, _hash(Traits::key(v)), Traits::key(v)) != nullptr) == Keep) {
                        kept.push_back(&v);
                    }
                });
                removed += total - kept.size();
                if (kept.size() == total) {
                    _plan_copy(plan[k++], na, x, bit, subtries);
                    bitmap |= bit;
                    continue;
                }
                changed = true;
                if (!kept.empty()) {
                    if (na.subtries & bit) {
                        _plan_subtrie(plan[k++], _subtrie_of(kept.data(), kept.size(), shift + Bits), bit, subtries);
                    } else {
                        // a's element and its chain, all of one full hash:
                        // the first kept in the entry, the others its chain,
                        // in their order, as _filtered keeps them (a subtrie
                        // of them one level down was at shift 65 below the
                        // last level, 60)
                        Link chain;
                        for (size_t j = kept.size(); j-- > 1;) {
                            chain = make_tracked<Chain>(static_pointer_cast<Chain>(chain), *kept[j]);
                        }
                        plan[k].link = std::move(chain);
                        plan[k++].value = kept[0];
                    }
                    bitmap |= bit;
                }
            }
            if (!changed) {
                return a;
            }
            if (!bitmap) {
                return nullptr;
            }
            return _make_planned(bitmap, subtries, plan);
        }

        // The subtrie of the elements pred accepts, null when none
        template<class Pred>
        Link _filtered(const Link& self, Pred& pred, size_t& removed) const {
            const HamtHead& node = *self;
            auto entries = hamt_entries<value_type>(&node);
            uint32_t bitmap = 0, subtries = 0;
            bool changed = false;
            Planned plan[32];
            unsigned k = 0, i = 0;
            std::vector<const value_type*> kept;
            for (auto bits = node.bitmap; bits; bits &= bits - 1, ++i) {
                auto bit = bits & (0u - bits);
                auto& e = entries[i];
                if (node.subtries & bit) {
                    Link sub = _filtered(e.link, pred, removed);
                    if (sub == e.link) {
                        _plan_copy(plan[k++], node, e, bit, subtries);
                        bitmap |= bit;
                        continue;
                    }
                    changed = true;
                    if (sub) {
                        _plan_subtrie(plan[k++], std::move(sub), bit, subtries);
                        bitmap |= bit;
                    }
                    continue;
                }
                kept.clear();
                size_t total = 0;
                _each_in_entry(e, [&](const value_type& v) {
                    ++total;
                    if (pred(v)) {
                        kept.push_back(&v);
                    }
                });
                removed += total - kept.size();
                if (kept.size() == total) {
                    _plan_copy(plan[k++], node, e, bit, subtries);
                    bitmap |= bit;
                    continue;
                }
                changed = true;
                if (!kept.empty()) {   // the first kept in the entry, the others its chain, in their order
                    Link chain;
                    for (size_t j = kept.size(); j-- > 1;) {
                        chain = make_tracked<Chain>(static_pointer_cast<Chain>(chain), *kept[j]);
                    }
                    plan[k].link = std::move(chain);
                    plan[k++].value = kept[0];
                    bitmap |= bit;
                }
            }
            if (!changed) {
                return self;
            }
            if (!bitmap) {
                return nullptr;
            }
            return _make_planned(bitmap, subtries, plan);
        }

        // The subtrie with f's elements in place of those f gives one for;
        // `changed` whether any; the subtrie itself when none
        template<class F>
        Link _updated(const Link& self, F& f, bool& changed) const {
            const HamtHead& node = *self;
            auto entries = hamt_entries<value_type>(&node);
            uint32_t subtries = 0;
            bool any = false;
            Planned plan[32];
            unsigned i = 0;
            for (auto bits = node.bitmap; bits; bits &= bits - 1, ++i) {
                auto bit = bits & (0u - bits);
                auto& e = entries[i];
                if (node.subtries & bit) {
                    bool below = false;
                    plan[i].link = _updated(e.link, f, below);
                    subtries |= bit;
                    any = any || below;
                    continue;
                }
                bool rest = false;
                Link chain = _chain_updated(_chain(e.link.get()), f, rest);
                plan[i].link = rest ? std::move(chain) : e.link;
                auto mine = f(e.value);
                if (mine) {
                    plan[i].fresh.emplace(std::move(*mine));
                    any = true;
                } else {
                    plan[i].value = &e.value;
                }
                any = any || rest;
            }
            if (!any) {
                return self;
            }
            changed = true;
            return _make_planned(node.bitmap, subtries, plan);
        }

        // A chain with f's elements in place; `changed` whether any (the
        // chain itself kept when none). f is asked of the last element
        // first, as the chain is rebuilt from its end; walked, not
        // recursed into (ChainPath)
        template<class F>
        Link _chain_updated(const Chain* chain, F& f, bool& changed) const {
            ChainPath path;
            for (const Chain* at = chain; at; at = at->next.get()) {
                path.push(at);
            }
            Link tail;           // the chain after the element at i, rebuilt
            bool rest = false;   // whether anything after the element at i changed
            for (size_t i = path.size(); i-- > 0;) {
                const Chain* at = path[i];
                auto mine = f(at->value);
                if (!mine && !rest) {
                    continue;   // unchanged from here on: the original's nodes
                }
                Link next = rest ? std::move(tail) : Link(at->next);
                if (mine) {
                    tail = make_tracked<Chain>(static_pointer_cast<Chain>(next), std::move(*mine));
                } else {
                    tail = make_tracked<Chain>(static_pointer_cast<Chain>(next), at->value);
                }
                rest = true;
            }
            if (!rest) {
                return nullptr;   // unchanged: the caller keeps its link
            }
            changed = true;
            return tail;
        }

        template<class Same, class Added, class Removed, class Changed>
        void _diff(const HamtHead& na, const HamtHead& nb, unsigned shift, Same& same, Added& added, Removed& removed, Changed& changed) const {
            auto ea = hamt_entries<value_type>(&na);
            auto eb = hamt_entries<value_type>(&nb);
            size_t pa = 0, pb = 0;   // the entries of the slots so far: the bits go up, so do the positions
            for (auto bits = na.bitmap | nb.bitmap; bits; bits &= bits - 1) {
                auto bit = bits & (0u - bits);
                if (!(nb.bitmap & bit)) {
                    _each_at(na, ea[pa++], bit, removed);
                    continue;
                }
                auto& y = eb[pb++];
                if (!(na.bitmap & bit)) {
                    _each_at(nb, y, bit, added);
                    continue;
                }
                auto& x = ea[pa++];
                if ((na.subtries & bit) && (nb.subtries & bit)) {
                    if (x.link != y.link) {
                        _diff(*x.link, *y.link, shift + Bits, same, added, removed, changed);
                    }
                    continue;
                }
                if (!((na.subtries | nb.subtries) & bit) && !x.link && !y.link) {
                    // an element on each side, no chain: the same key or
                    // two different ones, told by one comparison (the slot
                    // is the only place either side can hold either key)
                    if (_equal(Traits::key(x.value), Traits::key(y.value))) {
                        if (!same(x.value, y.value)) {
                            changed(x.value, y.value);
                        }
                    } else {
                        removed(x.value);
                        added(y.value);
                    }
                    continue;
                }
                _each_at(na, x, bit, [&](const value_type& v) {
                    auto theirs = _find_at(nb, y, bit, shift, _hash(Traits::key(v)), Traits::key(v));
                    if (!theirs) {
                        removed(v);
                    } else if (!same(v, *theirs)) {
                        changed(v, *theirs);
                    }
                });
                _each_at(nb, y, bit, [&](const value_type& w) {
                    if (!_find_at(na, x, bit, shift, _hash(Traits::key(w)), Traits::key(w))) {
                        added(w);
                    }
                });
            }
        }

    public:
        // The word that keeps the trie whole (sgcl::detail::HeldAccess,
        // through the map's or the set's own; DESIGN 1511)
        SGCL_INLINE_HOT size_t _sgcl_hold_version(tracked_ptr<const void>* out) const noexcept {
            out[0] = _root;
            return 1;
        }

    private:
        size_t _size = 0;
        Link _root;   // null when empty
        [[no_unique_address]] hasher _hash;
        [[no_unique_address]] key_equal _equal;
    };
}
