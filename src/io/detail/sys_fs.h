//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>

#if defined(__APPLE__)
#include <sys/stat.h>   // struct stat, of set_mode_and_times_refused
#endif

#if defined(_WIN32)
#include <sgcl/io/detail/win_mapping.h>

union _ULARGE_INTEGER;
#endif

// The file-system calls io's disk_usage and copy_dir make (statfs on macOS,
// statvfs on Linux, GetDiskFreeSpaceExW on Windows; clonefile and
// fsetattrlist on macOS),
// declared here under names of their own, bound to the system's symbols by
// asm labels, rather than through <sys/mount.h>, <sys/statvfs.h> and
// <sys/clonefile.h> (and <sys/attr.h>): those bring MNT_*, ST_RDONLY, ST_NOSUID, CLONE_* and
// <sys/ucred.h>'s and <sys/queue.h>'s macros (LIST_HEAD, TAILQ_ENTRY …) into
// every program that includes sgcl/io.h (the rule for platform headers,
// the pattern of posix_tty.h). The layouts are copies of the system's
// (tests/io/disk_usage.cpp holds them and the symbols against the real
// headers on macOS, checked against the macOS 26.5 SDK; the Linux one is the C library's ABI as statvfs(3)
// documents it, the Windows ones are from the Win32 documentation,
// untested here).
namespace sgcl::inline v1::io::detail::sysfs {
#if defined(__APPLE__)
    struct FsId {                                       // fsid_t
        int32_t val[2];
    };

    struct StatFs {                                     // struct statfs (64-bit inodes: every arm64 build, x86-64 since 10.6)
        uint32_t f_bsize;
        int32_t f_iosize;
        uint64_t f_blocks;
        uint64_t f_bfree;
        uint64_t f_bavail;
        uint64_t f_files;
        uint64_t f_ffree;
        FsId f_fsid;
        uint32_t f_owner;
        uint32_t f_type;
        uint32_t f_flags;
        uint32_t f_fssubtype;
        char f_fstypename[16];
        char f_mntonname[1024];
        char f_mntfromname[1024];
        uint32_t f_flags_ext;
        uint32_t f_reserved[7];
    };

    inline constexpr uint32_t CloneNoFollow = 0x0001;       // CLONE_NOFOLLOW
    inline constexpr uint32_t CloneNoOwnerCopy = 0x0002;    // CLONE_NOOWNERCOPY

    struct AttrList {                                   // struct attrlist (setattrlist(2))
        uint16_t bitmapcount;
        uint16_t reserved;
        uint32_t commonattr;
        uint32_t volattr;
        uint32_t dirattr;
        uint32_t fileattr;
        uint32_t forkattr;
    };

    inline constexpr uint16_t AttrBitMapCount = 5;              // ATTR_BIT_MAP_COUNT
    inline constexpr uint32_t AttrCommonModTime = 0x00000400;   // ATTR_CMN_MODTIME
    inline constexpr uint32_t AttrCommonAccTime = 0x00001000;   // ATTR_CMN_ACCTIME
    inline constexpr uint32_t AttrCommonAccessMask = 0x00020000;   // ATTR_CMN_ACCESSMASK

    // The values of those three, packed as setattrlist(2) reads them: in
    // the order of their bits, each on a 4-byte boundary, a timespec of
    // two 64-bit words (getattrlist(2))
    struct ModeAndTimes {
        int64_t modified_sec;
        int64_t modified_nsec;
        int64_t accessed_sec;
        int64_t accessed_nsec;
        uint32_t mode;
    } __attribute__((aligned(4), packed));

    extern "C" {
#if defined(__x86_64__)
        int fs_stat(const char* path, StatFs* out) noexcept __asm__("_statfs$INODE64");
#else
        int fs_stat(const char* path, StatFs* out) noexcept __asm__("_statfs");
#endif
        int fs_clone(const char* from, const char* to, uint32_t flags) noexcept __asm__("_clonefile");
        int fs_set_attributes(int fd, AttrList* list, void* buffer, size_t size, unsigned int options) noexcept __asm__("_fsetattrlist");
    }
#elif defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
    struct StatVfs {                                    // struct statvfs (glibc, 64-bit)
        unsigned long f_bsize;
        unsigned long f_frsize;
        unsigned long f_blocks;
        unsigned long f_bfree;
        unsigned long f_bavail;
        unsigned long f_files;
        unsigned long f_ffree;
        unsigned long f_favail;
        unsigned long f_fsid;
        unsigned long f_flag;
        unsigned long f_namemax;
        int f_spare[6];
    };

    extern "C" {
        // lint-rules-grep: ok I12: Linux only, held against <sys/statvfs.h> on the Linux machine (untested here)
        int fs_stat_vfs(const char* path, StatVfs* out) noexcept __asm__("statvfs");
    }
#endif
}

#if defined(__APPLE__)
namespace sgcl::inline v1::io::detail {
    // copy_dir's walk where fsetattrlist(2) refused a new file's mode and
    // times with errno `refused`: setattrlist(2) says the call is supported
    // only by certain volume formats (ENOTSUP) and that a volume may refuse
    // an attribute it cannot set (EINVAL), so there the mode and the times
    // are set by fchmod and futimens; any other refusal stands. false and
    // errno when the system refused (src/io/fs.cpp; tests/io/copy_dir.cpp
    // calls it with each refusal)
    SGCL_API bool set_mode_and_times_refused(int fd, unsigned mode, const struct ::stat& st, int refused) noexcept;
}
#endif

#if defined(_WIN32)
namespace sgcl::inline v1::io::detail::win {
    extern "C" {
        __declspec(dllimport) Bool __stdcall GetDiskFreeSpaceExW(const wchar_t* directory, ::_ULARGE_INTEGER* available,
                                                                 ::_ULARGE_INTEGER* total, ::_ULARGE_INTEGER* free);
    }

    // ULARGE_INTEGER is a union over one 64-bit word
    inline Bool disk_free_space(const wchar_t* directory, uint64_t& available, uint64_t& total, uint64_t& free) noexcept {
        return GetDiskFreeSpaceExW(directory, reinterpret_cast<::_ULARGE_INTEGER*>(&available),
                                   reinterpret_cast<::_ULARGE_INTEGER*>(&total), reinterpret_cast<::_ULARGE_INTEGER*>(&free));
    }
}
#endif
