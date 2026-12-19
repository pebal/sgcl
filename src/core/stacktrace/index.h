//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own (src/, never installed): the index of one file's DWARF
// as a stacktrace builds it (stacktrace.cpp: the units and their ranges, the
// line tables made when an address falls in them, one per line program,
// the units without ranges asked when no range holds the address), for the
// tests and the fuzzing to build from bytes and measure.
#pragma once

#include <src/core/stacktrace/object_file.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail::stacktrace_index {
    // What the cache of the images holds in all, indexes and decompressed
    // sections together
    inline constexpr size_t MaxIndexBytes = size_t(64) << 20;

    struct Probe {
        size_t bytes = 0;    // what the index holds after the lookups
        size_t tables = 0;   // the line tables made
        size_t found = 0;    // the addresses given a line
        uint64_t work = 0;   // the line tables' work, all of them: at most 16 a byte of .debug_line and 4096
    };

    // The index of the file's DWARF, at most `limit` bytes, asked about each
    // address of the file's own space
    Probe probe(object::Bytes file, const uint64_t* addresses, size_t count, size_t limit = MaxIndexBytes);
}
