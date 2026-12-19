//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program built with -g and given a dSYM by dsymutil (tests/CMakeLists.txt),
// run by tests_stacktrace: it takes a stacktrace through a chain of its own
// and prints, a frame a line, the frame's file address (the call's: its
// return address less one, less the image's slide), the line the source
// recorded, and what the library read: the description, the file, the line
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>

#include <cstdio>
#include <mach-o/dyld.h>

namespace {
    int lines[2];

    SGCL_NOINLINE sgcl::stacktrace leaf() {
        sgcl::stacktrace t = sgcl::stacktrace::current(); lines[0] = __LINE__;
        asm volatile("" ::: "memory");
        return t;
    }

    SGCL_NOINLINE sgcl::stacktrace top() {
        sgcl::stacktrace t = leaf(); lines[1] = __LINE__;
        asm volatile("" ::: "memory");
        return t;
    }
}

int main() {
    const sgcl::stacktrace t = top();
    const intptr_t slide = _dyld_get_image_vmaddr_slide(0);
    for (size_t i = 0; i < 2; ++i) {
        const auto e = t[i];
        std::printf("0x%llx|%d|%s|%s|%u\n", (unsigned long long)(e.native_handle() - 1 - uintptr_t(slide)), lines[i], e.description().c_str(),
                    e.source_file().c_str(), e.source_line());
    }
}
