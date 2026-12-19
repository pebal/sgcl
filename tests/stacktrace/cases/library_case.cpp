//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A shared library built with -g and without sgcl (one engine per process:
// the test program's): it calls back on a line it records, so that the
// callback's stacktrace holds a frame of this image
extern "C" __attribute__((visibility("default"), noinline)) int stacktrace_library_case(void (*callback)(void*), void* arg, int* line) {
    callback(arg); *line = __LINE__;
    asm volatile("" ::: "memory");
    return *line;
}
