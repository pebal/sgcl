//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/txt/regex.h>

#include <cstddef>
#include <string>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

// The constraints of a field (min, max, length, pattern, one_of) weighed
// against its value: what JSON's typed reads check as they read a field, and
// what validate() checks over a whole value.
namespace sgcl::inline v1::encoding::detail {
    // The patterns compiled once a thread, found by their text (a mapper's
    // pattern is a copy in the mapper's state, freed with it, so its address
    // may come back as another pattern's: never a key; DESIGN 1543): at most
    // ConstraintPatternsCap a thread, a new pattern past it taking the place
    // of the one used least recently, which is compiled again when it comes
    // back (the cache in constraints.cpp)
    inline constexpr size_t ConstraintPatternsCap = 64;

    SGCL_API const optional<txt::regex>& constraint_pattern(const char* pattern) noexcept;

    // How many compiled patterns the calling thread's cache holds (tests)
    SGCL_API size_t constraint_patterns_held() noexcept;

    // A bound as the words write it: the shortest digits that read back
    SGCL_API std::string constraint_number(double d);

    // Whether the value meets the constraint (one_of's values in the
    // table's names); the words of the failure in why. ran is set where the
    // check called the program's code, decided by what it called (RULES
    // pitfall 35): a text type's to_text (a length, a pattern, one_of) and
    // the count of a container that is neither on the library's closed list
    // nor std's vector or deque (container_class: a program's own, and std's
    // node containers, counted as the program's, which costs a re-find and
    // is safe; a fixed array's count is its extent). A walk
    // that keeps a place across the check asks it again where ran is set
    // (DESIGN 1543)
    SGCL_API bool constraint_holds(const MapperTable& t, const FieldConstraint& c, const void* p, const ValueOps* ops, std::string& why, bool& ran);
}
