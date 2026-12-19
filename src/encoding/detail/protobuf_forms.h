//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>   // ViewSet

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

// The fields protobuf has no form for (DESIGN 1653): a repeated field or a
// map where the format has one value (an element of a repeated field, a map's
// value, what an optional or a pointer holds, a oneof's alternative, what a
// value form gives), and a pair, a tuple, a json value or a variant that is
// no oneof anywhere. The writers refuse a message of a type with such a field
// before its first field is written, decided from the types (an empty list as
// a full one); the readers refuse the field where the input gives it.
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

namespace sgcl::inline v1::encoding::detail {
    // What protobuf says of a repeated field and of a map where it has one
    // value, the writers and the readers alike
    inline constexpr const char* PbRepeatedInside = "a repeated field inside another";
    inline constexpr const char* PbMapInside = "a map inside another field";

    // Why protobuf has no form for a value of ops where it has one value,
    // under the views in force (a value form in force over the type gives
    // its own value's type), or nullptr. views comes back as it was given
    const char* pb_no_single(ViewSet& views, const ValueOps* ops);

    // The same of an entry's field in a table, under the entry's own view:
    // its repetition, its presence and its map looked through once. A
    // oneof's alternatives are not looked at: a variant's table gives the
    // type of the one it holds, which the writers ask about when they write it
    const char* pb_no_field(ViewSet& views, const MapperTable& list, const MapperEntry& f);

    // invalid_argument "<call>: the field "<name>" of <type>: <why>"
    [[noreturn]] void pb_refuse_field(const char* call, const MapperTable& list, std::string_view name, const char* why);

    // The tables found to hold no such field with no view in force: the
    // answer belongs to the type, so it is worked out at the type's first
    // message in the process, and a later message costs one load. A type's
    // default table alone, which core keeps for the rest of the program
    // (DefaultTable); never a view's, which a program lets go of, nor one
    // made object by object. Open addressing of PbFormsProbes places, a
    // place written once and never again, so threads writing messages share
    // only what they read; a table that finds no free place is looked at
    // again at each message. A place: the table's address, and in its lowest
    // bit whether the fields with a number and a getter lie in the order of
    // their numbers with no oneof among them, whose number is each message's
    inline constexpr size_t PbFormsRoom = 1024;
    inline constexpr size_t PbFormsProbes = 4;
    extern constinit std::atomic<uintptr_t> pb_forms_known[PbFormsRoom];

    SGCL_INLINE_HOT size_t pb_forms_place(const MapperTable* t) noexcept {
        return size_t((reinterpret_cast<uintptr_t>(t) >> 4) * 0x9E3779B97F4A7C15ull >> 54);
    }

    // pb_check_fields' slow way: the table's fields looked at, the first
    // one refused thrown, the table noted where it may be
    bool pb_look_at_fields(const char* call, const MapperTable& t, const ValueOps* record, ViewSet& views);

    // A message of the table about to be written: a std::invalid_argument
    // naming the field where protobuf has no form for one; called per
    // message. Whether the fields are known to lie in the order of their
    // numbers, no oneof among them (false: to be found out)
    SGCL_INLINE_HOT bool pb_check_fields(const char* call, const MapperTable* t, const ValueOps* record, ViewSet& views) {
        if (views.empty()) [[likely]] {
            const uintptr_t known = pb_forms_known[pb_forms_place(t)].load(std::memory_order_relaxed);
            if ((known & ~uintptr_t(1)) == reinterpret_cast<uintptr_t>(t)) [[likely]] {
                return known & 1;
            }
        }
        return pb_look_at_fields(call, *t, record, views);
    }
}
