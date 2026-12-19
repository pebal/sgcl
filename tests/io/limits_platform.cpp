//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rule for platform headers: sgcl/core/detail/resource_limit.h declares
// getrlimit, setrlimit (and sysctlbyname on macOS) under names of its own,
// bound by asm labels, rather than through <sys/resource.h>, whose RLIMIT_*
// macros would reach every program that includes the async module. This
// file includes the real headers and holds the declarations against them:
// the layout of struct rlimit, every number the system's, every function
// the same symbol, a limit read both ways the same. Checked against the
// macOS 26.5 SDK (Xcode's MacOSX.sdk); Linux's is the Linux machine's.
#if !defined(_WIN32)

#include <tests/types.h>

#include <cstddef>
#include <dlfcn.h>
#include <sys/resource.h>
#if defined(__APPLE__)
#include <sys/syslimits.h>
#include <sys/sysctl.h>
#endif

#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/io/limits.h>

namespace os = sgcl::detail::os;

static_assert(sizeof(os::ResourceLimit) == sizeof(struct rlimit));
static_assert(alignof(os::ResourceLimit) == alignof(struct rlimit));
static_assert(offsetof(os::ResourceLimit, soft) == offsetof(struct rlimit, rlim_cur));
static_assert(offsetof(os::ResourceLimit, hard) == offsetof(struct rlimit, rlim_max));
static_assert(sizeof(rlim_t) == sizeof(uint64_t));
static_assert(os::LimitInfinity == RLIM_INFINITY);
static_assert(os::LimitCpu == RLIMIT_CPU);
static_assert(os::LimitFileSize == RLIMIT_FSIZE);
static_assert(os::LimitData == RLIMIT_DATA);
static_assert(os::LimitStack == RLIMIT_STACK);
static_assert(os::LimitCore == RLIMIT_CORE);
static_assert(os::LimitResident == RLIMIT_RSS);
static_assert(os::LimitProcesses == RLIMIT_NPROC);
static_assert(os::LimitOpenFiles == RLIMIT_NOFILE);
static_assert(os::LimitLocked == RLIMIT_MEMLOCK);
static_assert(os::LimitAddressSpace == RLIMIT_AS);
#if defined(__APPLE__)
static_assert(os::OpenMax == OPEN_MAX);
#endif

namespace {
    void* symbol(const char* name) {
        return ::dlsym(RTLD_DEFAULT, name);
    }
}

TEST(IoLimitsPlatform_Tests, TheSameSymbols) {
    EXPECT_EQ(reinterpret_cast<void*>(&os::sgcl_getrlimit), symbol("getrlimit"));
    EXPECT_EQ(reinterpret_cast<void*>(&os::sgcl_setrlimit), symbol("setrlimit"));
#if defined(__APPLE__)
    EXPECT_EQ(reinterpret_cast<void*>(&os::sgcl_sysctlbyname), symbol("sysctlbyname"));
#endif
}

TEST(IoLimitsPlatform_Tests, ReadBothWaysTheSame) {
    for (int r : {RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK, RLIMIT_CORE, RLIMIT_RSS, RLIMIT_NPROC, RLIMIT_NOFILE, RLIMIT_MEMLOCK, RLIMIT_AS}) {
        struct rlimit system;
        os::ResourceLimit own;
        ASSERT_EQ(::getrlimit(r, &system), 0);
        ASSERT_EQ(os::sgcl_getrlimit(r, &own), 0);
        EXPECT_EQ(own.soft, system.rlim_cur) << r;
        EXPECT_EQ(own.hard, system.rlim_max) << r;
    }
#if defined(__APPLE__)
    int system = 0;
    int own = 0;
    size_t size = sizeof system;
    ASSERT_EQ(::sysctlbyname("kern.maxfilesperproc", &system, &size, nullptr, 0), 0);
    size = sizeof own;
    ASSERT_EQ(os::sgcl_sysctlbyname("kern.maxfilesperproc", &own, &size, nullptr, 0), 0);
    EXPECT_EQ(own, system);
    EXPECT_GT(own, 256);
#endif
}

#endif
