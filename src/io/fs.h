//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the walks of io's remove_all
// and copy_dir, which no inline code of sgcl/io/fs.h needs (RULES 5 "The
// compiled library"; moved out of the public header, DESIGN 997 D1)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/detail/levels.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <vector>

namespace sgcl::inline v1::io {
    namespace detail {
        // An entry of a directory being removed: its name and its type as
        // readdir gave it (DT_UNKNOWN where the file system does not say)
        struct RemoveName {
            std::string name;
            unsigned char type;
        };

        // A directory being removed: its descriptor (-1 while the window
        // keeps it closed; its listing is read through a copy of it, whose
        // stream is closed at once, so a level holds no stream's buffer),
        // the directory itself (dev, ino: a descriptor opened again through
        // ".." is checked against them), and its names' run in the names (it
        // begins where its parent's ends)
        struct RemoveLevel {
            int fd;
            dev_t dev;
            ino_t ino;
            size_t next;
            size_t end;
        };

        // The levels whose descriptors stay open: the deepest ones; a level
        // above them is closed and opened again from its child through ".."
        // when its turn comes, so a tree of any depth holds this many
        // descriptors at most
        inline constexpr size_t RemoveOpenLevels = 32;

        SGCL_API void _close_level(RemoveLevel& l) noexcept;

        // Everything under the path and the path itself removed through
        // descriptors (openat, fdopendir, unlinkat), never by a path below
        // the one given: the depth is bounded neither by PATH_MAX nor by the
        // thread's stack (a level an element of an explicit stack, DESIGN
        // 545), nor by the descriptors (RemoveOpenLevels). Go's RemoveAll:
        // everything that can be removed is, and the first error met is
        // given back; nothing at the path is no error, nor an entry gone
        // meanwhile; a link is removed, never followed, the path's own last
        // element too: the separators after it are dropped first (Go's
        // splitPath; "link/" would name the link's target), "/" kept
        SGCL_API error_code _remove_all(std::string_view given) noexcept;
    }

    namespace detail {
        // The access and modification times of a stat, for utimensat
        SGCL_API void stat_times(const struct ::stat& st, struct timespec (&times)[2]) noexcept;

        // A directory being copied: its listing's next entry and end in the
        // copy's listings (its listing begins where its parent's ends), the
        // directory itself (one met again under itself, a link followed to
        // an ancestor, is ELOOP), and the mode and times its copy is given
        // after its contents
        struct CopyLevel {
            size_t next;
            size_t end;
            dev_t dev;
            ino_t ino;
            mode_t mode;
            struct timespec times[2];
        };

        struct DirCopy {
            bool overwrite;
            bool follow;
            mutable bool attributes_refused = false;   // the volume refused fsetattrlist (ENOTSUP, EINVAL): the walk's later files by fchmod and futimens
            std::unique_ptr<char[]> buffer = std::unique_ptr<char[]>(new char[BufferSize]);   // the bytes of a small file pass through it

            static constexpr size_t BufferSize = 64 * 1024;
            static constexpr off_t Small = 1024 * 1024;   // larger: the system's copy

            SGCL_INLINE_HOT int stat_of(const string& p, struct ::stat& st) const noexcept {
                return follow ? ::stat(p.c_str(), &st) : ::lstat(p.c_str(), &st);
            }

            // A path to be made at `to`: free, or (overwrite) emptied of a
            // file or a link; a directory there is merged into (`directory`):
            // true, so that the caller makes none
            SGCL_API expected<bool, error> clear(const string& to, bool directory) const noexcept;

            // A regular file of up to 1 MiB (of any size with `any_size`)
            // copied by its descriptors: opened (no link followed unless
            // `follow`), made at `to` with O_EXCL (which tells a path taken
            // without a stat of it first), its bytes through the buffer, its
            // mode (safe_mode: the permission bits, no set-id bit) and times
            // set on the new descriptor (one fsetattrlist on macOS, fchmod
            // and futimens elsewhere and after a volume refused it); the
            // path is not looked up again. 1
            // when it is not such a file (a link, a directory, a large file
            // met since the listing): the general way, entry, takes it
            SGCL_API int small_file(const string& from, const string& to, expected<void, error>& result, bool any_size = false) const noexcept;

            // What `in` holds, to its end, written to `out`
            SGCL_API expected<void, error> copy_bytes_of(int in, int out, const string& from, const string& to) const noexcept;

            // A path and everything under it copied to `to`: the
            // directories by a walk without recursion (DESIGN 545), the
            // listings of the directories being copied one after another
            // in one vector, a level each on an explicit stack, so that the
            // depth is bounded by the tree and never by the thread's stack.
            // An entry of a directory being copied: a regular file by its
            // descriptors with no stat of the path first, anything else by
            // a stat. The same steps in the same order as a call a
            // directory took them; the first error ends the copy
            SGCL_API expected<void, error> entry(const string& from, const string& to) const noexcept;

            // A directory to be copied: made at `to`, writable for its
            // contents, its listing appended and its level pushed
            SGCL_API expected<void, error> _enter(const string& from, const string& to, const struct ::stat& st, vector<directory_entry>& entries,
                                         Levels<CopyLevel, 8>& levels) const noexcept;

            // What is not a directory: a link made again (or followed), a
            // regular file, anything else ENOTSUP
            SGCL_API expected<void, error> _not_directory(const string& from, const string& to, const struct ::stat& st) const noexcept;

            // The bytes of a regular file into a new one of the mode: the
            // system's copy (copyfile's clone on APFS, Linux's
            // copy_file_range under std::filesystem), the mode set after it
            SGCL_API static expected<void, error> _copy_regular(const string& from, const string& to, mode_t mode) noexcept;
        };

        // A directory of a tree to clone: its path under the root ("" for
        // the root), its times, its mode
        // its name and its parent's place in the scan's result (SIZE_MAX:
        // the root, whose name is the scan's `rel`), the path made when it
        // is used (scanned_rel): no path kept for every directory
        struct ScannedDir {
            size_t parent;
            std::string name;
            std::array<struct timespec, 2> times;
            mode_t mode;
        };

        // A scanned directory's path under the root ("" for the root)
        SGCL_API std::string scanned_rel(const std::vector<ScannedDir>& dirs, size_t i);

        // A directory being scanned: its listing's next entry and end in the
        // scan's listings (its listing begins where its parent's ends) and
        // its place in the scan's result
        struct ScanLevel {
            size_t next;
            size_t end;
            size_t dir;
        };

        // What a clone of the tree needs from it first: no special file in
        // it (the walk refuses one; clonefile would copy a FIFO), and the
        // times of its directories, which clonefile does not keep (a
        // directory it fills has the time of its filling), and their modes
        // (clonefile(2) clears the set-id bits of regular files and says
        // nothing of a directory's, which are cleared after it as the walk
        // clears them): each directory, parents first. A walk without
        // recursion (DESIGN 545): the listings one after another in one
        // vector, a level each on an explicit stack; the directories in the
        // order a call a directory met them, the same first error
        SGCL_API expected<void, error> scan_tree(const string& root, const std::string& rel, std::vector<ScannedDir>& dirs) noexcept;

        // `to` inside `from` (or the same): the copy would never end
        SGCL_API bool copies_into_itself(const string& from, const string& to) noexcept;
    }
}
