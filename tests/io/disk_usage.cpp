//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::disk_usage against Python's shutil.disk_usage (statvfs), and the
// declarations of io/detail/sys_fs.h against the system's headers (macOS
// SDK 26.5: statfs, clonefile, fsetattrlist and struct attrlist).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>
#include <tests/common/temp_dir.h>

#include <cstddef>
#include <dlfcn.h>
#include <sstream>
#include <string>
#if defined(__APPLE__)
#include <sys/attr.h>
#include <sys/clonefile.h>
#include <sys/mount.h>
#else
#include <sys/statvfs.h>
#endif

#include <src/io/detail/sys_fs.h>   // the statfs/statvfs shapes read (the library's, DESIGN 571)

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    namespace sys = sgcl::io::detail::sysfs;
}

#if defined(__APPLE__)
static_assert(sizeof(sys::StatFs) == sizeof(struct statfs));
static_assert(offsetof(sys::StatFs, f_bsize) == offsetof(struct statfs, f_bsize));
static_assert(offsetof(sys::StatFs, f_blocks) == offsetof(struct statfs, f_blocks));
static_assert(offsetof(sys::StatFs, f_bfree) == offsetof(struct statfs, f_bfree));
static_assert(offsetof(sys::StatFs, f_bavail) == offsetof(struct statfs, f_bavail));
static_assert(offsetof(sys::StatFs, f_fstypename) == offsetof(struct statfs, f_fstypename));
static_assert(offsetof(sys::StatFs, f_mntonname) == offsetof(struct statfs, f_mntonname));
static_assert(offsetof(sys::StatFs, f_flags_ext) == offsetof(struct statfs, f_flags_ext));
static_assert(sys::CloneNoFollow == CLONE_NOFOLLOW);
static_assert(sys::CloneNoOwnerCopy == CLONE_NOOWNERCOPY);
static_assert(sizeof(sys::AttrList) == sizeof(struct attrlist));
static_assert(offsetof(sys::AttrList, bitmapcount) == offsetof(struct attrlist, bitmapcount));
static_assert(offsetof(sys::AttrList, commonattr) == offsetof(struct attrlist, commonattr));
static_assert(offsetof(sys::AttrList, volattr) == offsetof(struct attrlist, volattr));
static_assert(offsetof(sys::AttrList, dirattr) == offsetof(struct attrlist, dirattr));
static_assert(offsetof(sys::AttrList, fileattr) == offsetof(struct attrlist, fileattr));
static_assert(offsetof(sys::AttrList, forkattr) == offsetof(struct attrlist, forkattr));
static_assert(sys::AttrBitMapCount == ATTR_BIT_MAP_COUNT);
static_assert(sys::AttrCommonModTime == ATTR_CMN_MODTIME);
static_assert(sys::AttrCommonAccTime == ATTR_CMN_ACCTIME);
static_assert(sys::AttrCommonAccessMask == ATTR_CMN_ACCESSMASK);

// The values packed as getattrlist(2)'s examples pack them: the two
// timespecs and the u_int32_t of the mask, aligned to 4 bytes
namespace {
    struct SystemModeAndTimes {
        struct timespec modified;
        struct timespec accessed;
        u_int32_t mode;
    } __attribute__((aligned(4), packed));
}
static_assert(sizeof(sys::ModeAndTimes) == sizeof(SystemModeAndTimes));
static_assert(offsetof(sys::ModeAndTimes, modified_sec) == offsetof(SystemModeAndTimes, modified) + offsetof(struct timespec, tv_sec));
static_assert(offsetof(sys::ModeAndTimes, modified_nsec) == offsetof(SystemModeAndTimes, modified) + offsetof(struct timespec, tv_nsec));
static_assert(offsetof(sys::ModeAndTimes, accessed_sec) == offsetof(SystemModeAndTimes, accessed) + offsetof(struct timespec, tv_sec));
static_assert(offsetof(sys::ModeAndTimes, accessed_nsec) == offsetof(SystemModeAndTimes, accessed) + offsetof(struct timespec, tv_nsec));
static_assert(offsetof(sys::ModeAndTimes, mode) == offsetof(SystemModeAndTimes, mode));

TEST(IoSysFsPlatform_Tests, TheSameSymbols) {
    EXPECT_EQ(reinterpret_cast<void*>(&sys::fs_stat), reinterpret_cast<void*>(static_cast<int (*)(const char*, struct statfs*)>(&::statfs)));
    EXPECT_EQ(reinterpret_cast<void*>(&sys::fs_clone), ::dlsym(RTLD_DEFAULT, "clonefile"));
    EXPECT_EQ(reinterpret_cast<void*>(&sys::fs_set_attributes), ::dlsym(RTLD_DEFAULT, "fsetattrlist"));   // dlsym, as for clonefile: the compiler folds a comparison of two declared functions to false
    sys::StatFs own;
    struct statfs system;
    ASSERT_EQ(sys::fs_stat("/", &own), 0);
    ASSERT_EQ(::statfs("/", &system), 0);
    EXPECT_EQ(own.f_blocks, system.f_blocks);
    EXPECT_EQ(own.f_bsize, system.f_bsize);
    EXPECT_STREQ(own.f_fstypename, system.f_fstypename);
    EXPECT_STREQ(own.f_mntonname, system.f_mntonname);
}
#else
static_assert(sizeof(sys::StatVfs) == sizeof(struct statvfs));
static_assert(offsetof(sys::StatVfs, f_frsize) == offsetof(struct statvfs, f_frsize));
static_assert(offsetof(sys::StatVfs, f_blocks) == offsetof(struct statvfs, f_blocks));
static_assert(offsetof(sys::StatVfs, f_bavail) == offsetof(struct statvfs, f_bavail));
#endif

// Python's shutil.disk_usage is the oracle: total = f_blocks * f_frsize,
// used = (f_blocks - f_bfree) * f_frsize, free = f_bavail * f_frsize of one
// statvfs. Its reading and the library's are two instants, and between
// them other processes change the free blocks by any amount (APFS shares
// them among the volumes of a container: a deleted file or a purge frees
// gigabytes at once; the integration run of 2026-10-31 saw 2 GB between the
// two readings). So only what each reading fixes by itself is compared
// (fix-io-fd, DESIGN 922): the size, a constant of the file system, and the
// blocks kept back from the unprivileged, total - used - free = (f_bfree -
// f_bavail) * f_frsize, another (0 here on APFS, the root's reserve on ext4),
// both exactly; each figure a whole number of Python's blocks, and each
// reading consistent in itself. A library that took used or available from
// another field or another block size answers another size or another
// reserve, or a figure off the block (a free count of the moment does not)
TEST(IoDiskUsage_Tests, AsPythonSaysIt) {
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-disk-*").value();
    for (const string& p : {string("/"), dir, io::temp_dir()}) {
        auto d = io::disk_usage(p);
        ASSERT_TRUE(d) << d.error().message();
        io::command py = io_capped::command(io_capped::query_cap, "python3", "-c",
                                            "import os, shutil, sys; u = shutil.disk_usage(sys.argv[1]); print(u.total, u.used, u.free, os.statvfs(sys.argv[1]).f_frsize)", p);
        auto said = py.output();
        if (io_capped::dropped(py, io_capped::query_cap)) {
            continue;   // failed by dropped(); the directory still removed below
        }
        std::istringstream in(std::string(said.value().as_string_view()));
        uint64_t total = 0, used = 0, free = 0, block = 0;
        in >> total >> used >> free >> block;
        ASSERT_GT(block, 0u) << p.str();
        ASSERT_LE(used + free, total) << p.str();
        EXPECT_EQ(d->total, total) << p.str();
        ASSERT_LE(d->used, d->total) << p.str();
        ASSERT_LE(d->available, d->total - d->used) << p.str();
        EXPECT_EQ(d->total - d->used - d->available, total - used - free) << p.str() << ": the blocks kept back";
        EXPECT_EQ(d->used % block, 0u) << p.str();
        EXPECT_EQ(d->available % block, 0u) << p.str();
        EXPECT_GT(d->total, 0u);
    }
    io::remove_all(dir);
}

TEST(IoDiskUsage_Tests, AFileIsOnItsFileSystem) {
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-disk-*").value();
    auto file = io::path::join(dir, "f");
    ASSERT_TRUE(io::write_file(file, "x"));
    EXPECT_EQ(io::disk_usage(file).value().total, io::disk_usage(dir).value().total);
    io::remove_all(dir);
}

TEST(IoDiskUsage_Tests, Failures) {
    auto r = io::disk_usage("/no/such/path/sgcl");
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_not_found());
    EXPECT_EQ(r.error().op(), "disk_usage");
    EXPECT_EQ(r.error().path(), "/no/such/path/sgcl");
    auto empty = io::disk_usage("");
    ASSERT_FALSE(empty);
    EXPECT_TRUE(empty.error().is_not_found());
}

TEST(IoDiskUsage_Tests, Compared) {
    io::disk_space a{1, 2, 3};
    io::disk_space b;
    EXPECT_NE(a, b);
    EXPECT_EQ(b, (io::disk_space{0, 0, 0}));
}

TEST(IoDiskUsage_Tests, TheTaskForm) {
    auto t = []() -> async::task<uint64_t> {
        auto d = co_await io::async_disk_usage("/");
        co_return d ? d->total : 0;
    };
    EXPECT_EQ(async::spawn(t()).wait(), io::disk_usage("/").value().total);
}

#endif
