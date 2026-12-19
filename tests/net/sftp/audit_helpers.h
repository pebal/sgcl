//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of the audit's repairs of net::sftp share (DESIGN 540, P8):
// the server's requests over a tree on the disk, a chain of directories
// thousands deep made and taken apart without a path longer than a few
// bytes (macOS's PATH_MAX is 1024), the descriptors a process holds. Only
// what the module had before the repairs is used, so that audit_fixes.cpp
// compiles against the unchanged headers too.
#pragma once

#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/net/sftp/tree_helpers.h>
#include <src/net/sftp/detail/protocol.h>
#include <src/net/sftp/detail/server_core.h>
#include <sgcl/net/sftp.h>

#include <cerrno>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace sgcl_sftp_audit {
    using namespace sgcl;
    namespace d = sgcl::net::sftp::detail;
    namespace fsys = std::filesystem;

    inline fsys::path temp_root(const std::string& name) {
        auto p = sgcl_test::temp_root() / ("sgcl_sftp_audit_" + name + "_" + std::to_string(::getpid()));
        fsys::remove_all(p);
        fsys::create_directories(p);
        return p;
    }

    // Requests built and their answers read, against a server over a
    // directory of the disk
    struct DiskSession {
        sftp_test::DiskTree disk;            // closed after the core (members go in reverse order)
        std::optional<d::ServerCore> core;   // on the stack: it holds the tree's tracked words
        uint32_t id = 1;

        explicit DiskSession(const fsys::path& root, const net::sftp::server_options& o = {})
        : disk(root.string()) {
            core.emplace(disk.fs, o);
            d::Bytes init, out;
            d::Writer w(init);
            w.u8(d::FxpInit).u32(3);
            EXPECT_TRUE(core->handle(init.data(), init.size(), out));
        }

        // A request's answer: its type, its id, the rest
        d::Bytes call(uint8_t type, const d::Bytes& fields) {
            d::Bytes p, out;
            d::Writer w(p);
            w.u8(type).u32(id++);
            w.raw(fields.data(), fields.size());
            EXPECT_TRUE(core->handle(p.data(), p.size(), out));
            EXPECT_GE(out.size(), 9u);
            if (out.size() < 9) {
                return d::Bytes{0, 0, 0, 0, 0};
            }
            return d::Bytes(out.begin() + 4, out.end());
        }

        // A request answered by a status: its code (~0u for another answer)
        uint32_t status(uint8_t type, const d::Bytes& fields) {
            auto r = call(type, fields);
            return r[0] == d::FxpStatus && r.size() >= 9 ? d::load32(r.data() + 5) : ~0u;
        }

        // A file opened: its handle, empty when refused
        std::string open(std::string_view path, uint32_t pflags, const d::Attrs& a = d::Attrs{}) {
            d::Bytes f;
            d::Writer w(f);
            w.string(path).u32(pflags);
            d::write_attrs(w, a);
            auto r = call(d::FxpOpen, f);
            if (r[0] != d::FxpHandle) {
                return "";
            }
            d::Reader rd(r.data() + 5, r.size() - 5);
            return std::string(rd.string().view());
        }
    };

    inline d::Bytes str(std::string_view s) {
        d::Bytes b;
        d::Writer w(b);
        w.string(s);
        return b;
    }

    inline d::Bytes two(std::string_view a, std::string_view b) {
        d::Bytes x;
        d::Writer w(x);
        w.string(a).string(b);
        return x;
    }

    inline d::Bytes with_attrs(std::string_view path_or_handle, const d::Attrs& a) {
        d::Bytes b;
        d::Writer w(b);
        w.string(path_or_handle);
        d::write_attrs(w, a);
        return b;
    }

    inline d::Attrs mode(uint32_t m) {
        d::Attrs a;
        a.flags = d::AttrPermissions;
        a.permissions = m;
        return a;
    }

    inline d::Attrs owner(uint32_t uid, uint32_t gid) {
        d::Attrs a;
        a.flags = d::AttrUidGid;
        a.uid = uid;
        a.gid = gid;
        return a;
    }

    // The twelve mode bits of a file, not followed
    inline unsigned mode_of(const fsys::path& p) {
        struct stat st {};
        if (::lstat(p.c_str(), &st) != 0) {
            return ~0u;
        }
        return unsigned(st.st_mode & 07777);
    }

    // "a/a/…/a", n components
    inline std::string chain_path(size_t n) {
        std::string s;
        s.reserve(2 * n);
        for (size_t i = 0; i < n; ++i) {
            if (i) {
                s += '/';
            }
            s += 'a';
        }
        return s;
    }

    // A chain of directories "a" n deep under root, made by descriptors
    inline bool make_chain(const fsys::path& root, size_t n) {
        int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) {
            return false;
        }
        for (size_t i = 0; i < n; ++i) {
            if (::mkdirat(fd, "a", 0755) != 0 && errno != EEXIST) {
                ::close(fd);
                return false;
            }
            const int next = ::openat(fd, "a", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            ::close(fd);
            if (next < 0) {
                return false;
            }
            fd = next;
        }
        ::close(fd);
        return true;
    }

    // The chain under root taken apart from the top: "a/a" moved up beside
    // "a", the emptied "a" removed, the moved one named "a" again; a few
    // calls a level, every path two components long
    inline void remove_chain(const fsys::path& root) {
        const int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) {
            return;
        }
        for (;;) {
            if (::renameat(fd, "a/a", fd, "b") != 0) {
                break;
            }
            ::unlinkat(fd, "a", AT_REMOVEDIR);
            ::renameat(fd, "b", fd, "a");
        }
        ::unlinkat(fd, "a", AT_REMOVEDIR);
        ::close(fd);
    }

    // The descriptors the process holds now
    inline int open_descriptors() {
        int n = 0;
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        while (::readdir(dir)) {
            ++n;
        }
        ::closedir(dir);
        return n;
    }
}
