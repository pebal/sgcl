//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// One engine per process (DESIGN 570): the library holds the heap, the
// collector and the thread registry, and a process has one of them when
// every image that uses sgcl links the same library. The static library
// linked into two images of one process (a program and its plugin, a
// .so/.dylib/.dll, each built with sgcl inside) gives each image a copy of
// the engine: two heaps and two collectors, each blind to the other's
// pointers and threads. With the library's symbols of default visibility
// (its Debug build) the dynamic linker merges part of the two copies, the
// inline state (the thread-locals of the allocation path) and not the rest:
// one engine running on two copies of its state. Each copy claims the
// process when its image is loaded (a static initializer of the library),
// and again, should an allocation of a static initializer come first, when
// its heap is built (Heap::Heap), through a marker no symbol's visibility
// can hide: the environment of the process (SGCL_ENGINE; on Windows the
// process's environment block, read and written under a mutex named after
// the process). The marker names the claiming copy's identity, an address
// in that copy (of internal linkage: never merged) and a random nonce kept
// there; a copy that finds the marker naming another identity, alive in
// this process, ends the program with a line telling to link sgcl as a
// shared library. A marker the process inherited (an exec keeps the
// environment, and the pid too) names memory that no longer holds the
// nonce: read back in a way that fails instead of faulting, it is taken for
// an old one and replaced. The child of a fork keeps the parent's engine,
// whose identity it holds as well.
//
// What the marker does not see: a copy loaded while the program has removed
// the variable from its environment; a copy whose claim itself the dynamic
// linker sends to another copy's code (a Debug library on Linux, its
// functions interposed by a program that exports them: -rdynamic).

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstdint>

namespace sgcl::inline v1::detail {
    // The marker's name in the environment
    inline constexpr const char* EngineMarkerName = "SGCL_ENGINE";

    // What the marker says: the identity's address and its nonce. Its text
    // is "1:" and the three fields in hexadecimal, separated by ':'
    struct EngineMarker {
        uint64_t address = 0;
        uint64_t nonce[2] = {0, 0};
    };

    // Called at the load of the library's image and by the heap's
    // constructor, done once per copy of the engine: ends the program when
    // another copy in this process claimed it first
    SGCL_API void engine_claim() noexcept;

    // The marker's text read (false for another format), and whether it
    // names an identity alive in this process (the tests)
    SGCL_API bool parse_engine_marker(const char* text, EngineMarker& m) noexcept;
    SGCL_API bool engine_alive(const EngineMarker& m) noexcept;

    // This copy's identity, null before its claim (the tests)
    SGCL_API const void* engine_identity() noexcept;
}
