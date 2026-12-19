//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/hash/detail/xxh3.h>
#include <sgcl/hash/family.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>

// Consistent hashing: a key mapped to one of n buckets or nodes so that a
// change of the set moves as few keys as can be.
//
// jump: Lamping and Veach's jump consistent hash ("A Fast, Minimal Memory,
// Consistent Hash Algorithm", 2014): a 64-bit key to a bucket of 0..n-1, no
// memory, about ln n steps; growing n to n + 1 moves 1/(n + 1) of the keys,
// all of them to the new bucket. For buckets numbered by the program
// (shards, partitions) that only grow or shrink at the end.
//
// rendezvous: highest random weight (Thaler and Ravishankar, 1998): the
// node whose hash with the key scores highest, the score of a weighted node
// -w / ln u (u the hash taken into (0, 1), Schindelhauer and Schomaker's
// weighted form), so a node takes a share of the keys in proportion to its
// weight. Any node may go or come: only its keys move. A pick walks every
// node: for tens of nodes, and for the n best of a key (replicas).
//
// ring: the hash ring of Karger et al. with virtual nodes: each node at
// `replicas` points of the ring per unit of weight (160, as ketama), a key
// going to the first point at or after its hash. A pick is a binary search,
// for hundreds of nodes; a node's going moves only its keys, each to the
// next point's node.
//
// The keys and the nodes are hashed by XXH3-64, fixed and the same on
// every machine. A rendezvous and a ring are handles of one word: copies
// share the nodes, clone() copies them; an atomic<rendezvous> (atomic<ring>)
// is the word's atomic. Not synchronized: any number of
// threads pick at once, a change excludes them (a lock of the program's, or
// a new one built and published, rcu-like).
namespace sgcl::inline v1::hash {
    // The bucket of 0..buckets-1 the key goes to; 0 when buckets is 0
    SGCL_INLINE_HOT constexpr uint32_t jump(uint64_t key, uint32_t buckets) noexcept {
        int64_t b = -1, j = 0;
        while (j < int64_t(buckets)) {
            b = j;
            key = key * 2862933555777941757ull + 1;
            j = int64_t(double(b + 1) * (double(int64_t(1) << 31) / double((key >> 33) + 1)));
        }
        return b < 0 ? 0 : uint32_t(b);
    }

    // The same for a key of bytes or text, hashed by XXH3-64
    SGCL_INLINE_HOT uint32_t jump(string_view key, uint32_t buckets) noexcept {
        return jump(detail::xxh3_64(reinterpret_cast<const unsigned char*>(key.data()), key.size(), 0), buckets);
    }
}

namespace sgcl::inline v1::hash::detail {
    struct RendezvousState;   // src/hash/consistent_state.h (the library's alone)
    struct RingState;         // the same
}

namespace sgcl::inline v1::hash {
    class rendezvous {
    public:
        using families = sgcl::families<hash::family::consistent_hash>;

        SGCL_API rendezvous();

        // A node by its name, of a weight (a share of the keys in proportion
        // to it, > 0); a name already there takes the new weight
        SGCL_API void add(const string& node, double weight = 1.0);

        // Whether the node was there
        SGCL_API bool remove(string_view node) noexcept;

        // The node of the key; none when there are no nodes
        SGCL_API optional<string> pick(string_view key) const noexcept;

        // The `count` nodes of the key, the best first (all of them when
        // there are fewer): where its replicas go
        SGCL_API vector<string> pick(string_view key, size_t count) const;

        SGCL_API size_t size() const noexcept;

        SGCL_API bool empty() const noexcept;

        // The nodes and their weights in the order they were added
        SGCL_API vector<pair<string, double>> nodes() const;

        // A rendezvous of the same nodes that changes on its own
        SGCL_API rendezvous clone() const;

        // The same set: the same state (a copy shares it, clone() makes another)
        SGCL_INLINE_HOT friend bool operator==(const rendezvous& a, const rendezvous& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT rendezvous(sgcl::detail::FromWord, const tracked_ptr<detail::RendezvousState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::RendezvousState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::RendezvousState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::RendezvousState> _s;
    };

    class ring {
    public:
        using families = sgcl::families<hash::family::consistent_hash>;

        // A ring of `replicas` points a node per unit of weight (160, as
        // ketama; more spread the keys more evenly, at a larger ring)
        SGCL_API explicit ring(size_t replicas = 160);

        // A node by its name, its points `replicas * weight`; a name already
        // there takes the new weight. The node found by an index of the
        // names; only its own points are hashed and sorted, then merged into
        // the ring's: linear in the ring's points, a log for each of its own
        SGCL_API void add(const string& node, unsigned weight = 1);

        // The node's points dropped in one pass: linear in the ring's points
        SGCL_API bool remove(string_view node) noexcept;

        // The node of the first point at or after the key's hash (the
        // first of the ring past the last); none when there are no nodes
        SGCL_API optional<string> pick(string_view key) const noexcept;

        // The `count` distinct nodes the ring meets from the key on (all of
        // them when there are fewer): where its replicas go
        SGCL_API vector<string> pick(string_view key, size_t count) const;

        SGCL_API size_t size() const noexcept;

        SGCL_API bool empty() const noexcept;

        SGCL_API size_t replicas() const noexcept;

        SGCL_API vector<pair<string, unsigned>> nodes() const;

        SGCL_API ring clone() const;

        // The same ring: the same state (a copy shares it, clone() makes another)
        SGCL_INLINE_HOT friend bool operator==(const ring& a, const ring& b) noexcept {
            return a._s == b._s;
        }

    private:
        SGCL_API size_t _first(uint64_t h) const noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT ring(sgcl::detail::FromWord, const tracked_ptr<detail::RingState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::RingState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::RingState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::RingState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::rendezvous) == 8);
    static_assert(alignof(sgcl::hash::rendezvous) == 8);
    static_assert(sizeof(sgcl::hash::ring) == 8);
    static_assert(alignof(sgcl::hash::ring) == 8);
}
#endif
// ABI layout end
