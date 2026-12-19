//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rule for platform headers: sgcl/io/system.h declares the calls
// io::memory, logical_cores, physical_cores and uptime make on macOS
// (mach_host_self, host_statistics64, sysctlbyname) under names of its own,
// bound by asm labels to the system's symbols, rather than through <mach/
// mach.h> and <sys/sysctl.h>, whose macros and names (host_t, CTL_*, the
// whole of Mach's interface) would reach every program that includes
// sgcl/io.h. This file includes the real headers (a test may) and holds the
// declarations against them: each function the same symbol and the same type
// as the calling convention passes it (tests/common/platform_abi.h); the two
// structures the calls fill, vm_statistics64 in its first revision (the
// count the library passes) and struct timeval (kern.boottime), by size and
// by the offset and type of every field; HOST_VM_INFO64; and the calls made
// both ways give the same answers. Checked against the macOS 26.5 SDK
// (Xcode's MacOSX.sdk). The SDK's headers come first, as a program writes
// them, in a source compiled without the precompiled headers
// (tests/CMakeLists.txt): the precompiled header is read as a system
// header, and clang lets a system header's C function be declared again
// with another exception specification, which hid the library's
// host_statistics, one function with <mach/mach_host.h>'s (DESIGN 1228).
// sgcl/core/detail/cpu.h's and resource_limit.h's declarations of
// sysctlbyname, the same function under the same name, are held here too
// (DESIGN 1231).
#if defined(__APPLE__)

#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/time.h>

#include <tests/types.h>

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/io/system.h>
#include <tests/common/platform_abi.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace mach = sgcl::io::detail::mach;
namespace shape = sgcl_test::abi;

// struct vm_statistics64 up to its first revision's end: the count the
// library passes (sizeof / sizeof(int)) is HOST_VM_INFO64_REV0_COUNT
static_assert(sizeof(mach::VmStatistics64) == HOST_VM_INFO64_REV0_COUNT * sizeof(integer_t));
static_assert(sizeof(mach::VmStatistics64) == offsetof(vm_statistics64, decompressions));
static_assert(alignof(mach::VmStatistics64) == alignof(vm_statistics64));
#define SGCL_SAME_FIELD(ours, theirs)                                                        \
    static_assert(offsetof(mach::VmStatistics64, ours) == offsetof(vm_statistics64, theirs)); \
    static_assert(std::is_same_v<decltype(mach::VmStatistics64::ours), decltype(vm_statistics64::theirs)>)
SGCL_SAME_FIELD(free_count, free_count);
SGCL_SAME_FIELD(active_count, active_count);
SGCL_SAME_FIELD(inactive_count, inactive_count);
SGCL_SAME_FIELD(wire_count, wire_count);
SGCL_SAME_FIELD(zero_fill_count, zero_fill_count);
SGCL_SAME_FIELD(reactivations, reactivations);
SGCL_SAME_FIELD(pageins, pageins);
SGCL_SAME_FIELD(pageouts, pageouts);
SGCL_SAME_FIELD(faults, faults);
SGCL_SAME_FIELD(cow_faults, cow_faults);
SGCL_SAME_FIELD(lookups, lookups);
SGCL_SAME_FIELD(hits, hits);
SGCL_SAME_FIELD(purges, purges);
SGCL_SAME_FIELD(purgeable_count, purgeable_count);
SGCL_SAME_FIELD(speculative_count, speculative_count);
#undef SGCL_SAME_FIELD
static_assert(mach::HostVmInfo64 == HOST_VM_INFO64);

// struct timeval
static_assert(sizeof(mach::TimeValue) == sizeof(struct timeval));
static_assert(alignof(mach::TimeValue) == alignof(struct timeval));
static_assert(offsetof(mach::TimeValue, tv_sec) == offsetof(struct timeval, tv_sec));
static_assert(offsetof(mach::TimeValue, tv_usec) == offsetof(struct timeval, tv_usec));
static_assert(shape::same_value<decltype(mach::TimeValue::tv_sec), decltype(timeval::tv_sec)>());
static_assert(shape::same_value<decltype(mach::TimeValue::tv_usec), decltype(timeval::tv_usec)>());

// the functions' types
static_assert(shape::same_function(&mach::sgcl_mach_host_self, &::mach_host_self));
static_assert(shape::same_function(&mach::sgcl_host_statistics64, &::host_statistics64));
static_assert(shape::same_function(&mach::sgcl_sysctlbyname, &::sysctlbyname));
// sysctlbyname is declared by core/detail/cpu.h and core/detail/resource_limit.h too, as one C-linkage function
// under one spelling and one signature (DESIGN 1231): the three are the same function type
static_assert(std::is_same_v<decltype(&::sgcl_sysctlbyname), decltype(&mach::sgcl_sysctlbyname)>);
static_assert(std::is_same_v<decltype(&sgcl::detail::os::sgcl_sysctlbyname), decltype(&mach::sgcl_sysctlbyname)>);

// Every declaration the system's symbol
TEST(IoSystemPlatform_Tests, TheDeclarationsAreTheSdks) {
    EXPECT_TRUE(shape::same_symbol(&mach::sgcl_mach_host_self, &::mach_host_self, "mach_host_self"));
    EXPECT_TRUE(shape::same_symbol(&mach::sgcl_host_statistics64, &::host_statistics64, "host_statistics64"));
    EXPECT_TRUE(shape::same_symbol(&mach::sgcl_sysctlbyname, &::sysctlbyname, "sysctlbyname"));
    EXPECT_TRUE(shape::same_symbol(&::sgcl_sysctlbyname, &::sysctlbyname, "sysctlbyname"));   // core/detail/cpu.h's
}

// The calls made through the declarations and through the SDK's: the same
// port, the first revision's count taken by the kernel as it is, the
// counters of the structure where the SDK's reads them, the same boot time.
// The pair whose order is asserted asks with the first revision's count
// both ways: the system answers each count from a snapshot of its own, and
// the full count's can be older than an answer of the first count made
// before it (probe 1617-B: 24 words then 38, the second lower in 30 of 200
// pairs in one process and in 27 of 30 fresh processes; 24 then 24, in 0
// of 200 and 0 of 30). The full count's call, the SDK's declaration as a
// program makes it, is held without an order against the others
TEST(IoSystemPlatform_Tests, ReadBothWaysTheSame) {
    const unsigned ours_host = mach::sgcl_mach_host_self();
    const mach_port_t sdk_host = ::mach_host_self();
    EXPECT_EQ(ours_host, sdk_host);

    mach::VmStatistics64 ours = {};
    unsigned count = sizeof ours / sizeof(int);
    ASSERT_EQ(mach::sgcl_host_statistics64(ours_host, mach::HostVmInfo64, reinterpret_cast<int*>(&ours), &count), KERN_SUCCESS);
    EXPECT_EQ(count, HOST_VM_INFO64_REV0_COUNT);
    vm_statistics64 sdk = {};
    mach_msg_type_number_t sdk_count = HOST_VM_INFO64_REV0_COUNT;
    ASSERT_EQ(::host_statistics64(sdk_host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&sdk), &sdk_count), KERN_SUCCESS);
    EXPECT_EQ(sdk_count, HOST_VM_INFO64_REV0_COUNT);
    // the counters that only grow: ours read first, so never above the SDK's
    EXPECT_GT(ours.wire_count, 0u);
    EXPECT_GT(ours.faults, 0u);
    EXPECT_LE(ours.faults, sdk.faults);
    EXPECT_LE(ours.pageins, sdk.pageins);
    EXPECT_LE(ours.zero_fill_count, sdk.zero_fill_count);
    EXPECT_LE(ours.cow_faults, sdk.cow_faults);
    // and a tenth of the machine's pages at most apart (the free and wired counts move between the calls)
    const auto apart = [](const auto& a, const auto& b) {
        const uint64_t x = uint64_t(a.free_count) + a.active_count + a.inactive_count + a.wire_count;
        const uint64_t y = uint64_t(b.free_count) + b.active_count + b.inactive_count + b.wire_count;
        return std::pair{x > y ? x - y : y - x, y};
    };
    const auto [rev0_apart, pages] = apart(ours, sdk);
    EXPECT_LE(rev0_apart, pages / 10);
    // the full count: an answer of the same structure, its counters in no order against the two above
    vm_statistics64 full = {};
    mach_msg_type_number_t full_count = HOST_VM_INFO64_COUNT;
    ASSERT_EQ(::host_statistics64(sdk_host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&full), &full_count), KERN_SUCCESS);
    EXPECT_GT(full.wire_count, 0u);
    EXPECT_GT(full.faults, 0u);
    const auto [full_apart, full_pages] = apart(ours, full);
    EXPECT_LE(full_apart, full_pages / 10);
    ::mach_port_deallocate(::mach_task_self(), ours_host);
    ::mach_port_deallocate(::mach_task_self(), sdk_host);

    mach::TimeValue boot = {};
    ASSERT_TRUE(mach::sysctl_value("kern.boottime", boot));
    struct timeval sdk_boot = {};
    size_t size = sizeof sdk_boot;
    ASSERT_EQ(::sysctlbyname("kern.boottime", &sdk_boot, &size, nullptr, 0), 0);
    EXPECT_EQ(size, sizeof boot);
    EXPECT_EQ(boot.tv_sec, sdk_boot.tv_sec);
    EXPECT_EQ(boot.tv_usec, sdk_boot.tv_usec);
    EXPECT_GT(boot.tv_sec, 0);
}

#endif
