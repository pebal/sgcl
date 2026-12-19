//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/io/reader.h alone, first in its unit and without the precompiled headers (tests/CMakeLists.txt): a program awaiting
// a task through it links with the library alone (DESIGN 1104; before it, an undefined enqueue)
#include <sgcl/io/reader.h>

#include <tests/task_closure/await.h>

#include <cstddef>
#include <cstdio>

namespace {
    // The header's own task: a reader made of a lambda (two bytes a call, three calls), its text read by the
    // asynchronous form, awaited in a task
    sgcl::async::task<int> read_through_the_header() {
        int left = 3;
        sgcl::io::reader r = [left](sgcl::span<sgcl::byte> b) mutable -> size_t {
            if (left-- == 0) {
                return 0;
            }
            b[0] = sgcl::byte('a');
            b[1] = sgcl::byte(' ');
            return 2;
        };
        auto text = co_await r.async_read_all_text();
        co_return text && *text == "a a a " ? 0 : 1;
    }
}

int main() {
    if (read_through_the_header().wait() != 0) {
        std::fprintf(stderr, "task_closure: io::reader's async_read_all_text gave the wrong text\n");
        return 1;
    }
    return task_closure::run();
}
