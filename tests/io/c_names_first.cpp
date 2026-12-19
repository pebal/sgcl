//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program's own C functions under the short names the public headers once
// gave system functions (tests/io/c_names_program.h), declared and defined
// before every public header that declares system functions; the library's
// names are `sgcl_` and the system's C name (DESIGN 1231), so the two never
// meet: this unit compiles, and the program's calls reach the program's
// functions. tests/io/c_names_after.cpp is the other order. Compiled without
// the precompiled header (tests/CMakeLists.txt).
#if defined(__APPLE__) || defined(__linux__)

#include <tests/io/c_names_program.h>

extern "C" {
    const char* log_create(int) { return "program"; }
    int log_type_enabled(int, int) { return 2; }
    int log_impl(int) { return 3; }
    int dso_handle = 4;
    long sysctl_by_name(long) { return 5; }
    int sysdir_start(const char*) { return 6; }
    int sysdir_next(const char*) { return 7; }
    int log_gamma_reentrant(int) { return 8; }
    int tty_get_attributes(const char*) { return 9; }
    int tty_set_attributes(const char*) { return 10; }
    int tty_ioctl(const char*) { return 11; }
    int tty_drain(const char*) { return 12; }
    int tty_flush(const char*) { return 13; }
    int tty_set_input_speed(const char*) { return 14; }
    int tty_set_output_speed(const char*) { return 15; }
    int resource_get_limit(const char*) { return 16; }
    int resource_set_limit(const char*) { return 17; }
    int resource_sysctl_by_name(const char*) { return 18; }
}

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/io.h>
#include <sgcl/io/detail/posix_serial.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/os.h>
#include <sgcl/io/system.h>
#include <sgcl/math/random.h>
#include <sgcl/slog/os_log.h>

#include <cmath>

TEST(IoCNames_Tests, ProgramsNamesBeforeTheLibrarysStayTheProgramsOwn) {
    expect_the_programs_c_names();
    // and the library's inline calls compiled in this unit still reach the
    // system's functions: lgamma_r (ln Γ(4.5) = ln(11.631728...)), sysctlbyname
    EXPECT_NEAR(sgcl::math::detail::log_gamma(4.5), std::lgamma(4.5), 1e-12);
#if defined(__APPLE__)
    int cpus = 0;
    EXPECT_TRUE(sgcl::io::detail::mach::sysctl_value("hw.ncpu", cpus));
    EXPECT_GT(cpus, 0);
#endif
}

#endif
