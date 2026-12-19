//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The trees the SFTP and WebDAV tests serve (DESIGN 625: io::fs in place of
// the servers' own MemoryFs and DiskFs): a tree in memory with the limits
// the old one had, and a file of it made for a test's setup.
#include <src/net/sftp/detail/tree.h>
#include <src/io/fs_file_state.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/virtual_fs.h>

#include <string>
#include <string_view>

namespace sftp_test {
    // The old test tree's limits: a file at most 16 MB, 4096 nodes, the
    // files' bytes together the budget
    inline constexpr uint64_t MaxFile = uint64_t(16) << 20;
    inline constexpr uint64_t MaxNodes = 4096;
    inline constexpr uint64_t DefaultBudget = uint64_t(64) << 20;

    // A fuzzer's tree: what a harness's memory bound (64 x the input + 1 MB)
    // holds whatever the requests say
    inline constexpr uint64_t FuzzBudget = uint64_t(256) << 10;

    inline sgcl::io::fs memory_tree(uint64_t budget = DefaultBudget) {
        return sgcl::io::memory_fs(sgcl::io::memory_fs_options{.max_bytes = budget, .max_file = MaxFile, .max_nodes = MaxNodes});
    }

    // A tree of the disk closed at the scope's end (RULES 3.13): its root
    // descriptor is never left to the collector's sweep, which would close
    // it in the middle of a later test's count of the process's descriptors
    // (SftpAuditApi.TwoPathRequestsWithTheWalksKept: 5 after against 6
    // before under load, the descriptor of an earlier test's dir_fs)
    struct DiskTree {
        sgcl::io::fs fs;

        explicit DiskTree(std::string_view root)
        : fs(sgcl::io::dir_fs(root).value()) {
        }

        DiskTree(const DiskTree&) = delete;
        DiskTree& operator=(const DiskTree&) = delete;

        ~DiskTree() {
            (void)fs.close();
        }
    };

    // A tree the test made closed at the scope's end, whatever it is (a
    // memory_fs's close does nothing), as DiskTree does
    struct ClosedAtEnd {
        const sgcl::io::fs& fs;

        ~ClosedAtEnd() {
            (void)fs.close();
        }
    };

    // A file made (the directories on the way too), for a test's setup:
    // false when the tree refused it
    inline bool put(const sgcl::io::fs& fs, std::string_view rel, std::string_view content) {
        const size_t slash = rel.rfind('/');
        if (slash != std::string_view::npos && !fs.mkdir_all(rel.substr(0, slash))) {
            return false;
        }
        return bool(fs.write_file(rel, sgcl::string(content)));
    }

    inline bool put(sgcl::net::sftp::detail::Tree& t, std::string_view rel, std::string_view content) {
        return put(t.fs(), rel, content);
    }

    // A file whose calls go to another: a test's file overrides what it changes
    struct ForwardFile : sgcl::io::detail::FsFileState {
        ForwardFile(sgcl::io::fs_file f, const sgcl::string& n) noexcept
        : FsFileState(n)
        , in(std::move(f)) {
        }

        sgcl::expected<size_t, sgcl::io::error> read_at(sgcl::span<sgcl::byte> b, uint64_t off) override {
            return in.read_at(b, off);
        }
        sgcl::expected<size_t, sgcl::io::error> write_at(sgcl::span<const sgcl::byte> d, uint64_t off) override {
            return in.write_at(d, off);
        }
        sgcl::expected<sgcl::io::file_info, sgcl::io::error> stat() override {
            return in.stat();
        }
        sgcl::expected<void, sgcl::io::error> set_info(const sgcl::io::info_change& c) override {
            return in.set_info(c);
        }
        sgcl::expected<void, sgcl::io::error> sync() override {
            return in.sync();
        }
        sgcl::expected<void, sgcl::io::error> close() override {
            return in.close();
        }

        sgcl::io::fs_file in;
    };

    template<class F, class... A>
    sgcl::io::fs_file file_of(A&&... a) {
        return sgcl::io::detail::FsFileAccess::make(sgcl::tracked_ptr<sgcl::io::detail::FsFileState>(sgcl::make_tracked<F>(std::forward<A>(a)...)));
    }

    // The calls of a tree a test may change: each goes to `in` (a tree in
    // memory) unless the test's type overrides it. A managed object
    // (make_tracked): it holds the tree's tracked words
    struct TreeHooks {
        sgcl::io::fs in = memory_tree();

        virtual ~TreeHooks() = default;

        using info = sgcl::expected<sgcl::io::file_info, sgcl::io::error>;
        using done = sgcl::expected<void, sgcl::io::error>;
        using S = sgcl::string;

        virtual info stat(const S& n) { return in.stat(n); }
        virtual sgcl::expected<sgcl::vector<sgcl::io::directory_entry>, sgcl::io::error> read_dir(const S& n) { return in.read_dir(n); }
        virtual sgcl::expected<sgcl::vector<sgcl::byte>, sgcl::io::error> read_file(const S& n) { return in.read_file(n); }
        virtual info lstat(const S& n) { return in.lstat(n); }
        virtual sgcl::expected<S, sgcl::io::error> read_link(const S& n) { return in.read_link(n); }
        virtual sgcl::expected<sgcl::io::fs_file, sgcl::io::error> open_file(const S& n, const sgcl::io::open_mode& m) { return in.open_file(n, m); }
        virtual done write_file(const S& n, const sgcl::slice<const sgcl::byte>& d) { return in.write_file(n, d); }
        virtual done mkdir(const S& n, sgcl::io::permissions p) { return in.mkdir(n, p); }
        virtual done remove(const S& n) { return in.remove(n); }
        virtual done rename(const S& a, const S& b, bool replace) { return in.rename(a, b, replace); }
        virtual done symlink(const S& t, const S& n) { return in.symlink(t, n); }
        virtual done link(const S& a, const S& n) { return in.link(a, n); }
        virtual done set_info(const S& n, const sgcl::io::info_change& c, bool follow) { return in.set_info(n, c, follow); }
        virtual sgcl::expected<sgcl::io::disk_space, sgcl::io::error> space(const S& n) { return in.space(n); }
    };

    // TreeHooks as an io::fs: a member of the family reads a name as a
    // string_view (DESIGN 976); the hooks a test overrides keep their string
    // forms, so each call makes the name's string for its hook
    struct HookedFs {
        using families = sgcl::families<sgcl::io::family::file_system>;   // a value binds a member of the family alone (DESIGN 763)

        sgcl::tracked_ptr<TreeHooks> h;

        using S = sgcl::string;
        using V = sgcl::string_view;

        TreeHooks::info stat(V n) const { return h->stat(S(n)); }
        sgcl::expected<sgcl::vector<sgcl::io::directory_entry>, sgcl::io::error> read_dir(V n) const { return h->read_dir(S(n)); }
        sgcl::expected<sgcl::vector<sgcl::byte>, sgcl::io::error> read_file(V n) const { return h->read_file(S(n)); }
        TreeHooks::info lstat(V n) const { return h->lstat(S(n)); }
        sgcl::expected<S, sgcl::io::error> read_link(V n) const { return h->read_link(S(n)); }
        sgcl::expected<sgcl::io::fs_file, sgcl::io::error> open_file(const S& n, const sgcl::io::open_mode& m) const { return h->open_file(n, m); }
        TreeHooks::done write_file(V n, const sgcl::slice<const sgcl::byte>& d) const { return h->write_file(S(n), d); }
        TreeHooks::done mkdir(V n) const { return h->mkdir(S(n), sgcl::io::permissions(0755)); }
        TreeHooks::done mkdir(V n, sgcl::io::permissions p) const { return h->mkdir(S(n), p); }
        TreeHooks::done remove(V n) const { return h->remove(S(n)); }
        TreeHooks::done rename(V a, V b) const { return h->rename(S(a), S(b), true); }
        TreeHooks::done rename(V a, V b, bool replace) const { return h->rename(S(a), S(b), replace); }
        TreeHooks::done symlink(const S& t, V n) const { return h->symlink(t, S(n)); }
        TreeHooks::done link(V a, V n) const { return h->link(S(a), S(n)); }
        TreeHooks::done set_info(V n, const sgcl::io::info_change& c, bool follow) const { return h->set_info(S(n), c, follow); }
        sgcl::expected<sgcl::io::disk_space, sgcl::io::error> space(V n) const { return h->space(S(n)); }
    };

    inline sgcl::io::fs hooked(const sgcl::tracked_ptr<TreeHooks>& h) {
        return sgcl::io::fs(HookedFs{h});
    }
}
