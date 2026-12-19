//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/txt/detail/cldr.h>

#include <atomic>
#include <cstdint>
#include <string_view>

// The registry of the rules of spelling numbers out: each header of
// sgcl/txt/spell/ holds one CLDR file's rule sets as constant texts and
// registers them when it is included — an inline variable whose
// initialization pushes a node onto a lock-free list, once a program however
// many translation units include the header (the pattern of the display
// names, DESIGN 494). A locale whose header is not included is not found,
// and its numbers are written in digits.
namespace sgcl::inline v1::txt::detail::spell {
    using cldr::Packed;
    using cldr::Text;

    // One file's rule sets: a text each (sgcl/txt/spell/<locale>.h says
    // their form), and the file whose rule sets the others are looked up in
    struct Table {
        const char* key;      // the file's name: pl, en_001, zh_Hant
        const char* parent;   // its parent's file, or null
        Text texts;           // the rule sets at 1..count
        uint32_t count;
    };

    struct Node {
        const Table* table;
        Node* next;
    };

    SGCL_API std::atomic<Node*>& head() noexcept;

    struct Registration {
        Node node;

        SGCL_API explicit Registration(const Table* table) noexcept;

        Registration(const Registration&) = delete;
        Registration& operator=(const Registration&) = delete;
    };

    // The table of a file's name, or none
    SGCL_API const Table* table_of(std::string_view key) noexcept;
}
