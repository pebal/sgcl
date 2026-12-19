//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    // The sets of more than eight elements a comparison meets (GraphEqual):
    // the hashes of those under way, and what is kept of a set met again
    // (DESIGN 1657). An element by value is hashed with all it holds, so a
    // set in an object that many others are compared with, or in an element
    // of a set in an element of a set, was read again each time.
    //
    // A set is known by its place, which stays its own to the call's end,
    // its type, and the views in force over it, which its hashes are made
    // by: two fields may give one set under two views. Met once it is only
    // noted, in four words, the first four sets of a call in the object
    // itself. Met again, the hashes of its elements are kept in the order
    // its walk gives them, a word an element, or the hash of it whole. So
    // each element is hashed twice a call at the most for its own set, and
    // twice for a set its set lies in.
    //
    // Nothing is decided by a hash: elements are compared where theirs are
    // equal, and those left over with every free one. A set the program's
    // code changes, or another at a place given again (a copy that is
    // written over), so has hashes that are not its own, which costs
    // comparisons and changes no answer; and what is kept is read by its
    // index, never as an element's place
    class GraphSets {
    public:
        static constexpr size_t Few = 8;   // a set of so many is matched without hashes

        struct Kept {
            std::vector<size_t> elements;   // their hashes, as far as they were asked for
            std::optional<size_t> whole;
        };

        GraphSets() noexcept = default;
        GraphSets(const GraphSets&) = delete;
        GraphSets& operator=(const GraphSets&) = delete;

        // A set met: where what is known of it is kept, null the first time
        Kept* meet(const void* set, const ValueOps* ops, const ViewLink* views);

        // What is kept was made by hashes that are no longer asked for
        void forget() noexcept;

        std::vector<size_t> hashes;                           // of the sets under way (GraphEqual::SetMatch)
        std::vector<std::pair<size_t, const void*>> sorted;   // a set's elements under their hashes, while they are put in order
        size_t bits = SIZE_MAX;                               // those of a hash that are looked at (graph_class_hash_bits)
        std::vector<std::optional<size_t>*> keeping;          // of the sets hashed by frames whose hash is to be kept (GraphHash::K_set_kept): where

    private:
        struct Slot {
            const void* at = nullptr;
            const ValueOps* ops = nullptr;
            uint64_t views = 0;           // the links' hash, of the first of them: two chains of one hash cost what a changed set does
            std::unique_ptr<Kept> kept;   // null: met once
        };

        static constexpr size_t First = 4;   // so many sets lie in the object itself, one free slot past them

        Slot& _slot(const void* at, const ValueOps* ops, uint64_t views) noexcept;
        void _grow();

        std::unique_ptr<Slot[]> _slots;   // open addressing, at most three quarters full; none while _first serves
        size_t _cap = 0;
        size_t _n = 0;
        Slot _first[First + 1];
    };
}
