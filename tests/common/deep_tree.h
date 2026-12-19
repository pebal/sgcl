//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// deep_tree: a chain of directories, each in the one before, made and removed
// through descriptors (mkdirat, openat, unlinkat), one level at a time, so
// that the test's own PATH_MAX is no limit to it: as deep as the walkers of
// the library can go (DESIGN 545: the walks without recursion, tested on a
// small stack at the deepest tree the platform lets them walk), or deeper.
//
//     size_t n = deep_tree::deepest(root, "d", "leaf");    // root/d/d/.../d/leaf a path still
//     deep_tree::make_chain(root, n, "d", "leaf");
//     ...
//     deep_tree::remove_chain(root, n, "d");              // files at any level removed too
#pragma once

#if !defined(_WIN32)

#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace deep_tree {
    // root/name/name/... `levels` deep, as a path, then "/" and leaf when given
    inline std::string chain_path(const std::string& root, size_t levels, const std::string& name, const std::string& leaf = "") {
        std::string path = root;
        path.reserve(root.size() + levels * (1 + name.size()) + 1 + leaf.size());
        for (size_t i = 0; i < levels; ++i) {
            path += '/';
            path += name;
        }
        if (!leaf.empty()) {
            path += '/';
            path += leaf;
        }
        return path;
    }

    // How many levels of `name` fit under root so that the deepest
    // directory's path, with "/" and leaf when one is given, is still one a
    // system call takes. Asked of the system, not computed: the limit
    // applies to the path as the kernel reads it, its links replaced, and
    // how it counts a path a link lengthened is its own (macOS's /var and
    // /tmp lead into /private: there the expanded path may be one byte
    // longer than a written one, so a computed depth was one level short
    // for a root of one parity, 2026-10-16). The deepest is the last depth
    // at which access() of the path answers anything but ENAMETOOLONG
    // (ENOENT: the levels are not made yet, nothing is). It starts from the
    // written path's own bound (shorter than PATH_MAX, its NUL counted) and
    // goes down a level at a time: a few calls
    inline size_t deepest(const std::string& root, const std::string& name, const std::string& leaf = "") {
        const size_t used = root.size() + (leaf.empty() ? 0 : 1 + leaf.size());
        if (used >= PATH_MAX - 1) {
            return 0;
        }
        for (size_t levels = (PATH_MAX - 1 - used) / (1 + name.size());; --levels) {
            const std::string path = chain_path(root, levels, name, leaf);
            if (::access(path.c_str(), F_OK) == 0 || errno != ENAMETOOLONG || levels == 0) {
                return levels;
            }
        }
    }

    // `levels` directories `name` one in another under root (which
    // exists), and in the deepest a file `leaf` of four bytes when given
    inline bool make_chain(const std::string& root, size_t levels, const std::string& name, const std::string& leaf = "") {
        int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) {
            return false;
        }
        for (size_t i = 0; i < levels; ++i) {
            if (::mkdirat(fd, name.c_str(), 0755) != 0) {
                ::close(fd);
                return false;
            }
            const int next = ::openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            ::close(fd);
            if (next < 0) {
                return false;
            }
            fd = next;
        }
        bool ok = true;
        if (!leaf.empty()) {
            const int f = ::openat(fd, leaf.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            ok = f >= 0 && ::write(f, "leaf", 4) == 4;
            if (f >= 0) {
                ::close(f);
            }
        }
        ::close(fd);
        return ok;
    }

    // Every entry of the directory at fd that is not a directory unlinked
    inline void remove_files(int fd) {
        const int copy = ::dup(fd);
        if (copy < 0) {
            return;
        }
        DIR* d = ::fdopendir(copy);
        if (!d) {
            ::close(copy);
            return;
        }
        std::string names;   // NUL-separated: unlinked after the listing is closed
        while (struct dirent* e = ::readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == "..") {
                continue;
            }
            struct ::stat st;
            if (::fstatat(fd, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISDIR(st.st_mode)) {
                names += n;
                names += '\0';
            }
        }
        ::closedir(d);
        for (size_t at = 0; at < names.size();) {
            const size_t end = names.find('\0', at);
            ::unlinkat(fd, names.c_str() + at, 0);
            at = end + 1;
        }
    }

    // The chain under root removed, with the files in its directories: down
    // it through openat as far as it goes (at most `levels`), then up through
    // "..", each directory emptied of its files and removed from its parent.
    // A bounded loop, two descriptors at a time; root itself stays. False
    // when a directory could not be removed (something left in it)
    inline bool remove_chain(const std::string& root, size_t levels, const std::string& name) {
        int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) {
            return false;
        }
        size_t depth = 0;
        while (depth < levels) {
            const int next = ::openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (next < 0) {
                break;
            }
            ::close(fd);
            fd = next;
            ++depth;
        }
        bool ok = true;
        for (;;) {
            remove_files(fd);
            if (depth == 0) {
                break;
            }
            const int parent = ::openat(fd, "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            ::close(fd);
            if (parent < 0) {
                return false;
            }
            fd = parent;
            ok = ::unlinkat(fd, name.c_str(), AT_REMOVEDIR) == 0 && ok;
            --depth;
        }
        ::close(fd);
        return ok;
    }
}

#endif
