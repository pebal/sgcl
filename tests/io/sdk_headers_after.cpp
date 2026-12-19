//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tests/io/sdk_headers_first.cpp in the other order: every public header of
// the library that declares system functions under C-linkage names of its
// own, then the SDK's headers a program commonly includes. A name of the
// library's that an SDK header also declares fails to compile here when the
// two declarations differ, and where they agree takes the program's own call
// (DESIGN 1228); compiled without the precompiled header
// (tests/CMakeLists.txt). Checked against the macOS 26.5 SDK (Xcode's
// MacOSX.sdk).
#if defined(__APPLE__)

#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/io.h>
#include <sgcl/io/detail/posix_serial.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/os.h>
#include <sgcl/io/system.h>
#include <sgcl/math/random.h>
#include <sgcl/slog/os_log.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <Security/Security.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <os/log.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sysdir.h>
#include <termios.h>

#include <gtest/gtest.h>

namespace {
    const void* resolved(const void* p) {
        const void* volatile v = p;
        return v;
    }
}

// The program's names are the SDK's symbols, whatever came first
TEST(IoSdkHeaders_Tests, AfterTheSdksNamesStayTheSdks) {
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::host_statistics)), ::dlsym(RTLD_DEFAULT, "host_statistics"));
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::host_statistics64)), ::dlsym(RTLD_DEFAULT, "host_statistics64"));
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::sysctlbyname)), ::dlsym(RTLD_DEFAULT, "sysctlbyname"));
    EXPECT_EQ(resolved(reinterpret_cast<const void*>(&::os_log_create)), ::dlsym(RTLD_DEFAULT, "os_log_create"));
    EXPECT_NE(::dlsym(RTLD_DEFAULT, "host_statistics"), ::dlsym(RTLD_DEFAULT, "host_statistics64"));
}

#endif
