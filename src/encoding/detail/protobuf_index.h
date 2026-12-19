//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/small_vector.h>
#include <src/encoding/detail/plain_copies.h>   // TestCount

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail {
    struct MapperTable;
    struct ValueOps;
}

namespace sgcl::inline v1::encoding::detail {
    // The messages protobuf::decode put in their fields' order by the
    // general form (their fields out of order, or pb_general_index set)
    // while a test armed the count (package 1242): the fuzz harness asserts
    // that its inputs reach it (a program on the static library)
    extern constinit TestCount pb_general_indexed;
    // The general form's work while pb_general_indexed is armed: each
    // occurrence it puts in order and each field's slot it fills, a message
    // the occurrences of its known fields and its table's size
    extern constinit TestCount pb_general_steps;
    // The holds protobuf::decode took on what a pointer leads to
    // (PbReader::_hold_pointed) while a test armed the count: none in a call
    // whose type reaches no code of the program (DESIGN 1609)
    extern constinit TestCount pb_pointer_holds;
    // The calls that decided whether to hold what a pointer leads to
    // (PbReader::_decide_holds: the walk of the call's type, at its first
    // pointer) while a test armed the count: none for a call that meets no
    // pointer (package 1242, round 1)
    extern constinit TestCount pb_holds_decided;

    // Why the holds' walk counts a record's table as the program's code
    // (DESIGN 1609): none (its entries of a kind it looks into put on the
    // walk's list), no table, a table not plain (made per object, a getter,
    // a setter, a value form, an entry whose type runs the program's code),
    // an entry with a view of its own, an entry whose type reads the
    // program's code, the list past its bound. Its entries are looked at in
    // one pass: a boolean, a number, an enumeration or a string judged
    // where it is met (package 1242, round 2).
    // The walk meets a type's default table, which describe makes plain or
    // per object; a mapper's tables, the setter's and the entry views', are
    // reached only with a view in force, which takes the holds for the call
    // before any walk: the tests call this on them directly (package 1242,
    // round 1, review D5)
    enum class PbTableCode : uint8_t {
        none,
        no_table,
        not_plain,
        viewed,
        entry_code,
        past_bound,
    };
    // The walk's list of the types waiting to be looked into, inline
    inline constexpr size_t PbPendingMost = 64;
    using PbPending = sgcl::detail::SmallVector<const sgcl::detail::ValueOps*, PbPendingMost>;
    PbTableCode pb_table_entries(const sgcl::detail::MapperTable* t, PbPending& todo) noexcept;
    PbTableCode pb_table_code(const sgcl::detail::MapperTable* t) noexcept;   // the same with a list of its own
}
