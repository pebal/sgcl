//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The counted plain memory the library holds (collector::statistics::
// plain_bytes, DESIGN 1399), for the tests of the holders whose members take
// their blocks from the counted allocator (src/core/detail/counted_memory.h):
// what a loop of holders let go of keeps until the collector takes them,
// read from the count itself rather than from the system allocator's bytes
// in use (memory_meter::process_heap_in_use).
//
// The count is the shared one: every thread's bytes, less what each
// thread's word has not brought to it yet, at most 64 KB a thread (the
// calling thread's is brought first here; a thread's end brings its own).
// A test reads it on a thread whose counted work is its own and measures
// against a figure taken at its start:
//
//     counted_plain_peak peak;            // the count now, the calling thread's word brought
//     for (size_t i = 0; i < n; ++i) {
//         let_go_of_one();
//         peak.sample();
//     }
//     EXPECT_LE(peak.growth(), bound);    // the most it rose above the start
//
// And what a counted block takes of the malloc heap, which the count does
// not say: the count takes the bytes a block asked for, the heap gives the
// system allocator's size class of what the counted allocator asked malloc
// for, which in a library built with assertions is the block and a head of
// 16 bytes before it (counted_block below; DESIGN 1438).
#pragma once

#include <sgcl/core/collector.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

// The heap bytes a block that asked malloc for `bytes` takes: the system
// allocator's size class (macOS: malloc_good_size, 8 193 to 10 240 B taking
// 10 240; glibc: its chunk, the request and a header word rounded to 16, at
// least 32, untested here). Zero bytes: no block. The model of an ordinary
// allocation (a std container's, a std::string's); a counted block is
// counted_block's
inline double allocator_block(size_t bytes) noexcept {
    if (bytes == 0) {
        return 0.0;
    }
#if defined(__APPLE__)
    return double(malloc_good_size(bytes));
#else
    const size_t chunk = (bytes + sizeof(size_t) + 15) & ~size_t(15);
    return double(chunk < 32 ? 32 : chunk);
#endif
}

// The bytes the counted allocator asks malloc for before each block in a
// library built with assertions: the size the block was taken with and a
// check word (src/core/detail/counted_memory.cpp, CountedHead), so that a
// block given back with another size, or twice, is caught. The library's
// build decides, read from the library itself (sgcl::detail::counted_sized,
// the constant the allocator's own inline path tests), never from the NDEBUG
// of the program that includes this header. The 16 is core's private
// constant, which no test may include: CountedBlockModel
// (tests/common/memory_meter/counted_block.cpp) holds it, and the build's
// choice, equal to what the allocator takes of the heap, in both builds
inline constexpr size_t CountedHeadBytes = 16;

inline size_t counted_head_bytes() noexcept {
    return sgcl::detail::counted_sized ? CountedHeadBytes : 0;
}

// The heap bytes a counted block that asked for `bytes` takes: the size
// class of the request and the head (an 8 192-byte block takes 8 192 B in a
// library without assertions and 10 240 B in one with them, on macOS).
// Zero bytes: no block
inline double counted_block(size_t bytes) noexcept {
    return bytes ? allocator_block(bytes + counted_head_bytes()) : 0.0;
}

// The counted plain bytes held now, the calling thread's count brought first
inline size_t counted_plain_bytes() noexcept {
    sgcl::detail::counted_flush();
    return sgcl::collector::get_statistics().plain_bytes;
}

// The most the count rose above what it held when the meter was made: a
// sample() after each unit of the loop, the calling thread's word brought
// each time (a load and a store when it holds nothing)
struct counted_plain_peak {
    size_t start = counted_plain_bytes();
    size_t peak = start;

    void sample() noexcept {
        peak = std::max(peak, counted_plain_bytes());
    }

    size_t growth() const noexcept {
        return peak > start ? peak - start : 0;
    }
};
