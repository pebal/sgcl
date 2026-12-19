//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program's own C functions (and one object) under the short C-linkage
// names the public headers once declared for system functions (DESIGN 1228,
// 1231), each with a signature other than the library's: a C-linkage name is
// one entity in every namespace, so the library's declaration and these
// would be one function with two types, which does not compile. The library
// names them `sgcl_` and the system's C name now. Defined in
// tests/io/c_names_first.cpp, included before the public headers there and
// after them in tests/io/c_names_after.cpp; both are compiled without the
// precompiled header (tests/CMakeLists.txt), which is read as a system
// header and would excuse the conflict.
#pragma once

#include <gtest/gtest.h>

extern "C" {
    const char* log_create(int id);                 // slog/os_log.h: os_log_create
    int log_type_enabled(int a, int b);             // os_log_type_enabled
    int log_impl(int id);                           // _os_log_impl
    extern int dso_handle;                          // __dso_handle
    long sysctl_by_name(long id);                   // io/system.h: sysctlbyname
    int sysdir_start(const char* id);               // io/os.h: sysdir_start_search_path_enumeration
    int sysdir_next(const char* id);                // sysdir_get_next_search_path_enumeration
    int log_gamma_reentrant(int id);                // math/random.h: lgamma_r
    int tty_get_attributes(const char* id);         // io/detail/posix_tty.h: tcgetattr
    int tty_set_attributes(const char* id);         // tcsetattr
    int tty_ioctl(const char* id);                  // ioctl
    int tty_drain(const char* id);                  // io/detail/posix_serial.h: tcdrain
    int tty_flush(const char* id);                  // tcflush
    int tty_set_input_speed(const char* id);        // cfsetispeed
    int tty_set_output_speed(const char* id);       // cfsetospeed
    int resource_get_limit(const char* id);         // core/detail/resource_limit.h: getrlimit
    int resource_set_limit(const char* id);         // setrlimit
    int resource_sysctl_by_name(const char* id);    // sysctlbyname
}

// Every one of the eighteen called: each answers the number the program's
// definition gives it (tests/io/c_names_first.cpp), which no system function
// of the library's labels would
inline void expect_the_programs_c_names() {
    EXPECT_STREQ(log_create(1), "program");
    EXPECT_EQ(log_type_enabled(1, 1), 2);
    EXPECT_EQ(log_impl(1), 3);
    EXPECT_EQ(dso_handle, 4);
    EXPECT_EQ(sysctl_by_name(1), 5);
    EXPECT_EQ(sysdir_start("a"), 6);
    EXPECT_EQ(sysdir_next("a"), 7);
    EXPECT_EQ(log_gamma_reentrant(1), 8);
    EXPECT_EQ(tty_get_attributes("a"), 9);
    EXPECT_EQ(tty_set_attributes("a"), 10);
    EXPECT_EQ(tty_ioctl("a"), 11);
    EXPECT_EQ(tty_drain("a"), 12);
    EXPECT_EQ(tty_flush("a"), 13);
    EXPECT_EQ(tty_set_input_speed("a"), 14);
    EXPECT_EQ(tty_set_output_speed("a"), 15);
    EXPECT_EQ(resource_get_limit("a"), 16);
    EXPECT_EQ(resource_set_limit("a"), 17);
    EXPECT_EQ(resource_sysctl_by_name("a"), 18);
}
