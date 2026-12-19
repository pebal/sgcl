//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fuzzing infrastructure's own check (tests/fuzz/exclusion_check.sh, not
// a harness of the library: no _fuzz.cpp, run_all.sh does not take it): the
// frees of blocks allocated while sgcl_fuzz::unmetered lives must take
// nothing off the input's live bytes. The memory mode (memory.cpp) once
// remembered at most 49 152 such blocks so as to skip their frees, and
// before fuzz-mem's review a block past that was neither counted nor
// remembered, so that its free lowered the live bytes below the truth,
// hiding what came after it. Since fix-fuzz-memory-meter the meter takes
// off only the frees of blocks it counted (no limit); the check stays.
//
// The input "overflow": 50 000 blocks of 64 bytes allocated unmetered (848
// past the old set), all freed metered, then a block of 1 MiB allocated and
// freed. The peak the report gives must be 1 MiB at least; with the frees
// of the 848 taken off what was never added it was 54 272 bytes short.
// Every other input returns at once.
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 8 || std::memcmp(data, "overflow", 8) != 0) {
        return 0;
    }
    constexpr size_t Count = 50000;
    static void* kept[Count];   // static: the list itself is no block of the count
    {
        sgcl_fuzz::unmetered off;
        for (size_t i = 0; i < Count; ++i) {
            kept[i] = std::malloc(64);
        }
    }
    for (size_t i = 0; i < Count; ++i) {
        std::free(kept[i]);
    }
    void* volatile big = std::malloc(size_t(1) << 20);   // volatile: not optimized away
    std::free(big);
    return 0;
}
