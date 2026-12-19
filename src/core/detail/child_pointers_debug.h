//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

// The library's own (src/, never installed): the diagnostic state of a
// ChildPointers, out of the type the programs see (DESIGN 571: no field of
// it depends on NDEBUG or a setting). Made with the map by the diagnostic
// build of the library alone (SGCL_DIAGNOSTICS=1, library_settings.h,
// DESIGN 670; child_pointers.cpp), read by the collector's rule 2 check
// (collector.cpp: _check_removed_offsets). Every other build, one with
// assertions included, leaves ChildPointers::debug null.

namespace sgcl::inline v1::detail {
    struct ChildPointersDebug {
        explicit ChildPointersDebug(size_t words)
        : removed(words) {
        }
        std::vector<std::atomic<uint64_t>> removed;   // the offsets removed from the map
        std::atomic<bool> warned = {false};           // the type was reported once
    };
}
