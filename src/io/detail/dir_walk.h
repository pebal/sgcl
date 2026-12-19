//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): io::fs::resolve's walk (DESIGN
// 625; the chroot rule SFTP and WebDAV served by, now io's). A path taken as
// a chroot takes it — "/" the root, ".." stopping there — and walked a
// component at a time from the root: each looked at without being followed,
// a symbolic link read and its target walked in its place (an absolute one
// from the root again, a relative one from the link's directory, 40 at
// most), so that the result, a name of plain components with no link on its
// way, never leaves the tree whatever the request's names, links or "..".
// The walk is the same for every tree; what it looks at is the tree's (a
// directory of the disk by descriptors, a tree in memory by its nodes, any
// io::fs by names).
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::io::detail {
    // The longest name a call takes, and the longest path a walk takes and
    // makes (symbolic links may lengthen a path past its own length, and
    // every level costs the walk): the system's PATH_MAX less its NUL, 1023
    // bytes on macOS, 4095 on Linux — what the system itself refuses
    // (ENAMETOOLONG) before it looks at a name (review c1-g1 R2: past it a
    // walk of 2000 levels cost ~107 ms a request)
#if defined(PATH_MAX)
    inline constexpr size_t FsMaxResolved = PATH_MAX - 1;
#else
    inline constexpr size_t FsMaxResolved = 4095;
#endif

    // The longest component of a name (NAME_MAX)
    inline constexpr size_t FsMaxComponent = 255;

    // The links one walk follows at most (Linux's MAXSYMLINKS)
    inline constexpr int FsMaxLinks = 40;

    // The components one walk takes at most, ".." and those of the links'
    // targets included (twice the most a name has): past them ELOOP, so
    // that links leading back into a deep chain cannot make a walk repeat
    // it (review c1-g1 R2: 40 links of 500 levels, 131 ms a request)
    inline constexpr size_t FsWalkSteps = FsMaxResolved + 1;

    // What a walk asks of a tree, at the directory it stands in. `done` is
    // the name of that directory ("" for the root), the components walked
    // so far; each call answers 0 or an errno value
    class FsWalker {
    public:
        enum class kind : uint8_t { missing, directory, link, other };

        virtual ~FsWalker() = default;

        // Whether the walker looks by the names it is given (an io::fs of
        // the program's, by lstat of each name): a walker below another's
        // root is then given the names under that root, joined
        virtual bool by_names() const noexcept {
            return false;
        }

        // Back at the root (an absolute link's target)
        virtual int root() = 0;

        // The component of the directory, not followed
        virtual int look(std::string_view done, std::string_view component, kind& k) = 0;

        // The target of a component that is a link
        virtual int read_link(std::string_view done, std::string_view component, std::string& target) = 0;

        // Into a component that is a directory (looked at just before)
        virtual int enter(std::string_view done, std::string_view component) = 0;

        // Back to the directory above (never above the root: the walk
        // stops there); `done` is the name of that directory
        virtual int up(std::string_view done) = 0;

        // Of the next components (`parts`, plain ones: no "." or ".."), how
        // many from the first are directories with no link (`k`), told in a
        // few calls and walked into as enter would walk each; 0 for a walker
        // that looks at one at a time (the default). An errno value for a
        // call that failed otherwise
        virtual bool skips() const noexcept {
            return false;
        }

        virtual int skip(std::string_view done, const std::string_view* parts, size_t n, size_t& k) {
            (void)done;
            (void)parts;
            (void)n;
            k = 0;
            return 0;
        }
    };

    // The path walked: its result in `out` ("." for the root), or an
    // errno value — EINVAL for a NUL, ENAMETOOLONG for a path or a link's
    // expansion past FsMaxResolved or a component past FsMaxComponent
    // (before any look), ELOOP past FsMaxLinks links or FsWalkSteps
    // components, ENOENT for
    // a directory on the way that is not there (a last element that is not
    // there is named: a name to make), ENOTDIR for a file on the way; a
    // look's own error as it is. The last element is looked at (and a link
    // there followed) only when follow_last
    SGCL_API int fs_walk(FsWalker& w, std::string_view path, bool follow_last, std::string& out);

    // A walk's own answer: a link on the way to the root it was asked to
    // walk below (resolve_within's): errc::insecure_path
    inline constexpr int WalkLinkToRoot = -2;

    // A path as a chroot reads it, by its text alone (Go's path.Clean from
    // "/"): "/" or "" the root, "." and empty parts left out, ".." taking
    // the part before it back and stopping at the root. The result a valid
    // name ("." for the root), or EINVAL for a NUL, ENAMETOOLONG past
    // FsMaxResolved bytes or for a component past FsMaxComponent
    SGCL_API int fs_clean(std::string_view path, std::string& out);

    // The root a name was mapped under: `mapped` with the components of
    // `name` taken off its end ("." when nothing is left; `mapped` itself
    // for the name "."). False when `mapped` does not end with them (a
    // mapping that renames)
    SGCL_API bool fs_mapped_root(std::string_view mapped, std::string_view name, std::string& root);

    // The system calls of a dir_fs walk (openat, fstatat, readlinkat),
    // counted for the tests of its cost (a path of n components: about 2n
    // at most)
    SGCL_API extern std::atomic<uint64_t> dir_walk_calls;

    // The walk of a directory of the disk whose descriptor is root_fd
    // (dir_fs's, held) by descriptors: each component looked at with
    // fstatat in the descriptor of the one before, entered by openat with
    // O_NOFOLLOW, ".." by the directory's own ".." (the result is a name
    // joined from the components, so a directory moved meanwhile costs a
    // wrong name, never one outside the root: what is done with the name
    // opens it again without following any link). Where the system refuses
    // a link anywhere in a path (AT_SYMLINK_NOFOLLOW_ANY, O_NOFOLLOW_ANY:
    // macOS) a directory is entered by its name, not opened: a component is
    // looked at by the path from the last directory opened (one opened every
    // 32 levels, and for a link's read), a link on that path refused
    // (ELOOP), ".." taking the name's part back; and a run of directories
    // is told in one fstatat of the run (skip; a link in it found in at
    // most ~10 by halving). macOS's open costs O(the depth) in the kernel
    // (~0.2 µs a level, review c1-g1 R2), the descriptor walk opened every
    // level: O(d^2) for a path of d levels, 2.9 ms at 511
    class DiskWalker final : public FsWalker {
    public:
        explicit DiskWalker(int root_fd) noexcept
        : _root(root_fd) {
        }

        ~DiskWalker() override;

        SGCL_API int root() override;
        SGCL_API int look(std::string_view done, std::string_view component, kind& k) override;
        SGCL_API int read_link(std::string_view done, std::string_view component, std::string& target) override;
        SGCL_API int enter(std::string_view done, std::string_view component) override;
        SGCL_API int up(std::string_view done) override;
        SGCL_API bool skips() const noexcept override;
        SGCL_API int skip(std::string_view done, const std::string_view* parts, size_t n, size_t& k) override;

    private:
        int _at() const noexcept {
            return _cur >= 0 ? _cur : _root;
        }

        // the path from _at() of a component of the directory walked to
        const char* _path(std::string_view component);

        // the directory walked to opened (_rel emptied); 0 or errno
        int _anchor();

        int _root;
        int _cur = -1;        // the directory opened last, owned; -1: the root's
        std::string _name;    // a path as a C string
        std::string _rel;     // the directories walked into past _cur, by name (macOS)
        size_t _rel_parts = 0;
    };

    SGCL_API int dir_walk(int root_fd, std::string_view path, bool follow_last, std::string& out);
}
