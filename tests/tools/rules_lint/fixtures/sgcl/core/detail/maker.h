// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint under the path of an engine file: the engine's fills stay with libc (DESIGN 384,
// 639), its copies do not.
#pragma once
#include <cstddef>
#include <cstring>

inline void fixture_engine_fill(char* p, size_t n) {
    std::memset(p, 0, n);  // expect: none: an engine fill
}

inline void fixture_engine_copy(char* to, const char* from, size_t n) {
    std::memcpy(to, from, n);  // expect: B1: only the engine's fills are the rule's exception
}

#include <atomic>

inline std::atomic<int> fixture_engine_word{0};
inline void fixture_engine_wait() {
    fixture_engine_word.wait(0);  // expect: none: the engine's own wait (its threads are the collector's)
}
