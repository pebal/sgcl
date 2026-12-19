//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tests/io/c_names_first.cpp in the other order: every public header that
// declares system functions, then a program's own C declarations under the
// short names those headers once used (tests/io/c_names_program.h, defined
// in c_names_first.cpp). Compiled without the precompiled header
// (tests/CMakeLists.txt).
#if defined(__APPLE__) || defined(__linux__)

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/io.h>
#include <sgcl/io/detail/posix_serial.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/os.h>
#include <sgcl/io/system.h>
#include <sgcl/math/random.h>
#include <sgcl/slog/os_log.h>

#include <tests/io/c_names_program.h>

TEST(IoCNames_Tests, ProgramsNamesAfterTheLibrarysStayTheProgramsOwn) {
    expect_the_programs_c_names();
}

#endif
