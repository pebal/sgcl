//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The SDK's headers a program commonly includes, then every public header of
// the library that declares system functions under C-linkage names of its
// own (the rule for platform headers): the two must never meet. A C-linkage
// name is one function in every namespace, so a name of the library's that
// an SDK header also declares fails to compile here, or, where both agree,
// takes the program's own call (sgcl/io/system.h's host_statistics, DESIGN
// 1228, which the precompiled header hid: this source and
// tests/io/sdk_headers_after.cpp, the other order, are compiled without it,
// tests/CMakeLists.txt). The SDK's own names stay the SDK's: a program's call
// of host_statistics is _host_statistics. Checked against the macOS 26.5 SDK
// (Xcode's MacOSX.sdk).
#if defined(__APPLE__)

#if !defined(_REENTRANT)
#define _REENTRANT 1   // lgamma_r, which sgcl/math/random.h declares under a name of its own
#endif
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <Security/Security.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <math.h>
#include <os/log.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sysdir.h>
#include <termios.h>

#include <gtest/gtest.h>

#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/io.h>
#include <sgcl/io/detail/posix_serial.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/os.h>
#include <sgcl/io/system.h>
#include <sgcl/math/random.h>
#include <sgcl/slog/os_log.h>

namespace {
    const void* resolved(const void* p) {
        const void* volatile v = p;
        return v;
    }
}

// The SDK's functions whose names the library once shared or shares with a
// label of its own: the program's names are the SDK's symbols
TEST(IoSdkHeaders_Tests, FirstTheSdksNamesStayTheSdks) {
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::host_statistics)), ::dlsym(RTLD_DEFAULT, "host_statistics"));
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::host_statistics64)), ::dlsym(RTLD_DEFAULT, "host_statistics64"));
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::sysctlbyname)), ::dlsym(RTLD_DEFAULT, "sysctlbyname"));
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::os_log_create)), ::dlsym(RTLD_DEFAULT, "os_log_create"));
    EXPECT_NE(::dlsym(RTLD_DEFAULT, "host_statistics"), ::dlsym(RTLD_DEFAULT, "host_statistics64"));
}

#endif
