//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a harness tells the fuzzing's memory mode (tests/fuzz/memory.cpp,
// DESIGN 556, 558), for the harnesses of decoders and of those that hold the
// library against a reference library:
//
//   sgcl_fuzz::output(raw->size());           // bytes the library produced
//   {
//       sgcl_fuzz::unmetered off;             // a reference library's call,
//       z = zlib_inflate(data, size, ok);     // a buffer of the harness's own
//   }
//
// A decode of codec that fails returns no image: what its decoder made for
// its result (an image, the rows or pixels gathered before it) is counted
// on the thread by the library (src/codec/detail/input.h: output_made), and
// the meter takes that as the output when it is more than the harness
// reported (quality-1 Q11), with no call of the harness.
//
// output(): a decoder's memory is bounded per byte of what it produced, not
// of its input (tests/fuzz/memory_bounds.txt, unit `output`: ratio × (input
// + output) + slack); every call adds, over one input. unmetered: what is
// allocated while one lives is not the library's: neither counted then nor
// when it is freed later (any number of blocks), and managed memory
// allocated meanwhile is left out too; unmetered blocks nest (the
// outermost one ends the pause: an exact of input.h, itself unmetered, made
// inside a harness's own). A pause is the whole process's: what any thread
// allocates while it is open is left out, so a harness opens one only where
// no library work of the input runs on another thread meanwhile (memory.cpp,
// pause_depth). Both cost nothing with the
// memory mode off. Defined in memory.cpp, which run.sh links into every
// harness (and the driver's command line names, driver.cpp).
#pragma once

#include <cstddef>

extern "C" void sgcl_fuzz_memory_output(size_t bytes);
extern "C" void sgcl_fuzz_memory_pause(bool paused);
extern "C" void sgcl_fuzz_memory_hold_lock(unsigned n);   // tests/fuzz/timeout_check.cpp's (memory.cpp)

namespace sgcl_fuzz {
    inline void output(size_t bytes) {
        sgcl_fuzz_memory_output(bytes);
    }

    class unmetered {
    public:
        unmetered() {
            sgcl_fuzz_memory_pause(true);
        }

        unmetered(const unmetered&) = delete;
        unmetered& operator=(const unmetered&) = delete;

        ~unmetered() {
            sgcl_fuzz_memory_pause(false);
        }
    };
}
