//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/catalog.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <src/txt/detail/catalog.h>   // the plural rule, the reader

#include <cstdint>

namespace sgcl::inline v1::txt {
    namespace detail {
        // The catalog's tables in managed memory, as the state that holds
        // them (DESIGN 886): a catalog let go of keeps nothing the
        // collector's trigger does not count
        struct CatalogData {
            dynamic_array<string> ids;
            dynamic_array<string> contexts;
            dynamic_array<string> plurals;
            dynamic_array<string> forms;
            vector<uint32_t> first;          // per message its first form; one more at the end
            vector<uint64_t> hashes;
            vector<uint8_t> has_context;
            vector<uint32_t> index;          // message + 1, 0 empty
            string header;                   // the translation of "", the header entry
            bool has_header = false;
            PluralRule rule;
        };
    }
}
