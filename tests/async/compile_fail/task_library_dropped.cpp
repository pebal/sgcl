//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The design review's case (A2.15): a library's async_ form written as a
// statement of its own wrote no file and said nothing; the compiler names it
// (DESIGN 1457).
// expect: ignoring return value of type '[A-Za-z0-9_:]*task<[^']*expected<void, [^']*>' declared with 'nodiscard' attribute
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::async_write_file("never-written.txt", "text");
}
