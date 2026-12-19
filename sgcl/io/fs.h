//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/io/path.h>
#include <sgcl/io/detail/levels.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/file_status.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/time.h>
#include <system_error>
#include <time.h>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io {
    // The file system (os, io/fs): what is at a path, and making,
    // moving and removing things there. Paths are strings; the
    // operations are std::filesystem's and the platform's under a
    // thin layer that returns expected<T, error> and speaks in this module's
    // types. A function that takes a path follows symlinks, its l-
    // variant does not, as on POSIX.

    // The mode bits of a file (rwxrwxrwx and the set-id and sticky
    // bits), as an octal in the code: permissions(0644)
    enum class permissions : unsigned {
        none = 0,
        owner_read = 0400, owner_write = 0200, owner_exec = 0100,
        group_read = 040, group_write = 020, group_exec = 010,
        others_read = 04, others_write = 02, others_exec = 01,
        set_uid = 04000, set_gid = 02000, sticky = 01000,
        all = 0777
    };

    SGCL_INLINE_HOT constexpr permissions operator|(permissions a, permissions b) noexcept {
        return static_cast<permissions>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
    }

    SGCL_INLINE_HOT constexpr permissions operator&(permissions a, permissions b) noexcept {
        return static_cast<permissions>(static_cast<unsigned>(a) & static_cast<unsigned>(b));
    }

    enum class file_type { unknown, regular, directory, symlink, block, character, fifo, socket };

    using file_time = std::chrono::time_point<std::chrono::system_clock, std::chrono::nanoseconds>;

    // What stat says about a path: its name (the last element of the
    // path), size, type, permissions and modification time
    struct file_info
    : public mixin::file_status<file_info> {
        using families = sgcl::families<family::file_status>;

        string name;
        uint64_t size = 0;
        file_type type = file_type::unknown;
        permissions mode = permissions::none;
        file_time modified;
        uint64_t links = 0;   // the hard links to the file (st_nlink)
        uint32_t uid = 0;     // the owner (st_uid)
        uint32_t gid = 0;     // the group (st_gid)
        file_time accessed;   // the last access (st_atime)
        uint64_t device = 0;  // the file system it is on (st_dev): with inode, the file's identity
        uint64_t inode = 0;   // its number there (st_ino): another file at the same path has another

        // is_regular(), is_directory(), is_symlink(): from mixin::file_status
    };

    SGCL_API expected<file_info, error> stat(string_view path) noexcept;
    SGCL_API expected<file_info, error> lstat(string_view path) noexcept;

    // An entry of a directory listing: the name and the type come from
    // the listing itself, the rest (info()) from a stat when asked
    struct directory_entry {
        string name;
        string path;   // dir joined with name
        file_type type = file_type::unknown;

        SGCL_INLINE_HOT bool is_directory() const noexcept { return type == file_type::directory; }

        SGCL_API expected<file_info, error> info() const noexcept;
    };

    namespace detail {
        SGCL_API file_type type_of(mode_t m) noexcept;

        // A stat's fields, the name the path's last element: a string of
        // the piece of a view; of a string, the string itself when it is
        // the whole (a name without a separator), else its piece copied:
        // one string at most
        SGCL_API file_info info_of(const struct ::stat& st, std::string_view path) noexcept;

        SGCL_API file_info info_of(const struct ::stat& st, const string& path) noexcept;

        inline error fs_error(error_code ec, const char* op, const string& path) noexcept {
            return error(ec, op, path);
        }

        // A blocking call of this module in a task, on the blocking pool:
        // f holds copies of the arguments (a task is lazy, the caller's
        // may be gone before it runs)
        template<class F>
        async::task<std::invoke_result_t<F&>> on_pool(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            co_return co_await async::spawn_blocking(std::move(f));
        }
    }

    SGCL_API expected<file_info, error> stat(string_view path) noexcept;

    SGCL_API expected<file_info, error> lstat(string_view path) noexcept;

    // `stat(...)` on this thread, `co_await async_stat(...)` in a task (a
    // stat of a path on a slow or network disk waits as a read does)
    SGCL_API async::task<expected<file_info, error>> async_stat(const string& path) noexcept;

    SGCL_API async::task<expected<file_info, error>> async_lstat(const string& path) noexcept;

    // Whether something is at the path; whether it is a directory or a
    // regular file (false when nothing is there or on any error: the
    // question is the shortcut, stat() is the answer with the error)
    SGCL_API bool exists(string_view path) noexcept;

    SGCL_API bool is_directory(string_view path) noexcept;

    SGCL_API bool is_regular(string_view path) noexcept;

    // One directory (an error when the parent is missing or it exists);
    // the whole chain, existing ones left alone (mkdir -p)
    SGCL_API expected<void, error> mkdir(string_view path, permissions p = permissions(0777)) noexcept;

    // `mkdir(...)` on this thread, `co_await async_mkdir(...)` in a task
    SGCL_API async::task<expected<void, error>> async_mkdir(const string& path, permissions p = permissions(0777)) noexcept;

    SGCL_API expected<void, error> mkdir_all(string_view path, permissions p = permissions(0777)) noexcept;

    // `mkdir_all(...)` on this thread, `co_await async_mkdir_all(...)` in a task
    SGCL_API async::task<expected<void, error>> async_mkdir_all(const string& path, permissions p = permissions(0777)) noexcept;

    // A file, a symlink or an empty directory; everything under the path
    // and the path itself, nothing there being no error for remove_all
    SGCL_API expected<void, error> remove(string_view path) noexcept;

    // `remove(...)` on this thread, `co_await async_remove(...)` in a task
    SGCL_API async::task<expected<void, error>> async_remove(const string& path) noexcept;

    // A path whose last element is "." or ".." is refused before anything is
    // removed: rmdir refuses it at the end, after the entries under it are
    // gone (Go's RemoveAll refuses ".")
    SGCL_API expected<void, error> remove_all(string_view path) noexcept;

    // `remove_all(...)` on this thread, `co_await async_remove_all(...)` in a task
    SGCL_API async::task<expected<void, error>> async_remove_all(const string& path) noexcept;

    // Moves, replacing what is at the new path (rename(2)); copies the
    // bytes and the permissions of a regular file, replacing the target
    SGCL_API expected<void, error> rename(string_view from, string_view to) noexcept;

    // `rename(...)` on this thread, `co_await async_rename(...)` in a task
    SGCL_API async::task<expected<void, error>> async_rename(const string& from, const string& to) noexcept;

    SGCL_API expected<void, error> copy_file(string_view from, string_view to) noexcept;

    // `copy_file(...)` on this thread, `co_await async_copy_file(...)` in a task
    SGCL_API async::task<expected<void, error>> async_copy_file(const string& from, const string& to) noexcept;

    SGCL_API expected<void, error> symlink(string_view target, string_view link) noexcept;

    // `symlink(...)` on this thread, `co_await async_symlink(...)` in a task
    SGCL_API async::task<expected<void, error>> async_symlink(const string& target, const string& link) noexcept;

    // A hard link: `link` a second name of the file `target` names (link(2),
    // Go's os.Link): the same file, its count of links (file_info::links)
    // one more; a directory refused (EPERM), a name taken refused (EEXIST)
    SGCL_API expected<void, error> link(string_view target, string_view link) noexcept;

    // `link(...)` on this thread, `co_await async_link(...)` in a task
    SGCL_API async::task<expected<void, error>> async_link(const string& target, const string& link) noexcept;

    // The owner and the group of a file (chown(2), Go's os.Chown): a uid
    // or gid of -1 keeps that one; lchown changes a symbolic link itself,
    // not what it names. EPERM for a process that may not give a file away
    SGCL_API expected<void, error> chown(string_view path, int uid, int gid) noexcept;

    // `chown(...)` on this thread, `co_await async_chown(...)` in a task
    SGCL_API async::task<expected<void, error>> async_chown(const string& path, int uid, int gid) noexcept;

    SGCL_API expected<void, error> lchown(string_view path, int uid, int gid) noexcept;

    SGCL_API expected<string, error> read_link(string_view link) noexcept;

    SGCL_API expected<void, error> chmod(string_view path, permissions p) noexcept;

    // `chmod(...)` on this thread, `co_await async_chmod(...)` in a task
    SGCL_API async::task<expected<void, error>> async_chmod(const string& path, permissions p) noexcept;

    SGCL_API expected<void, error> set_modified(string_view path, file_time t) noexcept;

    // The entries of a directory, sorted by name, "." and ".." left out
    namespace detail {
    // The listing appended to `entries`, sorted among itself; on an error
    // nothing appended. The walks keep the listings of the directories
    // they are in one after another in one vector (detail/levels.h). Read
    // with readdir: an entry's type is the one the listing gives (d_type),
    // no stat per entry; where the file system gives none (DT_UNKNOWN) it
    // is asked through the directory's descriptor (fstatat), so an entry
    // whose path is past PATH_MAX has its type too (DESIGN 550: a
    // directory there is one a walk then fails to enter, and reports,
    // rather than an entry of no type it passes over). Without
    // `with_paths` an entry has its name and type only: a walk makes the
    // path of the entry it visits (WalkPaths), so that the listings it
    // keeps hold no path of a pending entry
    SGCL_API expected<void, error> _read_dir_into(std::string_view path, vector<directory_entry>& entries, bool with_paths = true) noexcept;

    SGCL_API expected<vector<directory_entry>, error> _block_read_dir(std::string_view path) noexcept;
    }

    namespace detail {
    SGCL_API async::task<expected<vector<directory_entry>, error>> _co_read_dir(string path) noexcept;
    }

    // `read_dir(...)` on this thread, `co_await async_read_dir(...)` in a task
    SGCL_API expected<vector<directory_entry>, error> read_dir(string_view path) noexcept;

    SGCL_API async::task<expected<vector<directory_entry>, error>> async_read_dir(const string& path) noexcept;

    // What the function given to walk_dir returns for an entry: go on,
    // do not enter this directory, stop the walk
    enum class walk_action { next, skip_dir, stop };

    namespace detail {
        // Whether the function given to a walk cannot throw (the program's
        // own: a lambda may)
        template<class F>
        inline constexpr bool NothrowWalk = std::is_nothrow_invocable_v<F&, directory_entry&, optional<error>>
                                         && std::is_nothrow_invocable_v<F&, const directory_entry&, optional<error>>
                                         && std::is_nothrow_invocable_v<F&, directory_entry, optional<error>>;

        // A directory being walked: the place of its listing's next entry
        // and of its end in the walk's listings. Its listing begins where
        // its parent's ends: the listings of the levels below it are gone
        // (cut off when they ended) before it takes its next entry
        struct WalkLevel {
            size_t next;
            size_t end;
        };

        // The paths of the directories a walk is in (pitfall 10): the root
        // as given, each directory below it its parent's path, a separator
        // and its name, in one buffer, a level its end in it. An entry's
        // path is made when it is visited, not kept for every pending entry
        // of every level (a chain of 400 directories held 2.3 MB of paths,
        // quadratic in the depth). The same paths path::join makes: the
        // root's entries joined to it and cleaned, those below a clean
        // path, a separator and a name
        class WalkPaths {
        public:
            SGCL_INLINE_HOT explicit WalkPaths(const string& root) noexcept
            : _root(root) {
            }

            // The path of the entry `name` of the innermost directory
            SGCL_API string child(const string& name) const;

            // The innermost directory's path
            SGCL_API string current() const;

            // Its entry `name`, a directory, entered
            SGCL_API void enter(const string& name);

            // The innermost directory left (the root: nothing)
            SGCL_INLINE_HOT void leave() noexcept {
                if (!_ends.empty()) {
                    _ends.pop_back();
                }
            }

        private:
            string _root;
            mutable std::string _buf;
            std::vector<size_t> _ends;   // each entered directory's (the root's is _root)
        };

        // The walk without recursion (DESIGN 545): the listings of the
        // directories it is in, one after another in one vector, a level
        // each on an explicit stack; the depth is bounded by the tree, never
        // by the thread's stack. The same entries in the same order, the
        // same calls of f, as a call a directory had them
        template<class F>
        walk_action walk(const string& dir, F& f) noexcept(NothrowWalk<F>) {
            vector<directory_entry> entries;   // names and types: a path is made for the entry visited
            if (auto r = _read_dir_into(dir, entries, false); !r) {
                return f(directory_entry{io::path::base(dir), dir, file_type::directory}, optional<error>(r.error())) == walk_action::stop ? walk_action::stop : walk_action::next;
            }
            WalkPaths paths(dir);
            Levels<WalkLevel> levels;
            levels.push(WalkLevel{0, entries.size()});
            while (!levels.empty()) {
                WalkLevel& level = levels.top();
                if (level.next == level.end) {
                    levels.pop();
                    paths.leave();
                    entries.resize(levels.empty() ? 0 : levels.top().end);
                    continue;
                }
                const size_t at = level.next++;
                directory_entry& e = entries[at];
                e.path = paths.child(e.name);
                auto a = f(e, optional<error>());
                if (a == walk_action::stop) {
                    return a;
                }
                // copies: the listing below may move the entries; the entry's
                // path not kept in the listing past its visit
                const string path = e.path;
                const string name = e.name;
                const bool enter = e.is_directory() && a != walk_action::skip_dir;
                e.path = string();
                if (enter) {
                    const size_t begin = entries.size();
                    if (auto r = _read_dir_into(path, entries, false); !r) {
                        if (f(directory_entry{io::path::base(path), path, file_type::directory}, optional<error>(r.error())) == walk_action::stop) {
                            return walk_action::stop;
                        }
                        continue;
                    }
                    levels.push(WalkLevel{begin, entries.size()});
                    paths.enter(name);
                }
            }
            return walk_action::next;
        }
    }

    // Every entry under root, in lexical order, the directory before its
    // contents, f called with each: walk_action(const directory_entry&, const
    // optional<error>&). A directory that cannot be read is reported
    // once, as the error with its entry, and the walk goes on; root
    // itself is not reported. Symlinks are not followed.
    template<class F>
    SGCL_INLINE_HOT expected<void, error> walk_dir(string_view root, F f) noexcept(detail::NothrowWalk<F>) {
        auto info = lstat(root);
        if (!info) {
            return detail::fail(info);
        }
        if (!info->is_directory()) {
            return detail::fail(error(std::make_error_code(std::errc::not_a_directory), "walk_dir", string(root)));
        }
        detail::walk(string(root), f);
        return {};
    }

    namespace detail {
        // A listing of a walk on the blocking pool: an entry whose path is
        // past PATH_MAX typed as walk() types it
        SGCL_API async::task<expected<vector<directory_entry>, error>> _co_walk_listing(string path, bool with_paths = true) noexcept;

        // The walk of a task: each directory read on the blocking pool, f
        // called in the task, in the same order as walk(); a stack of the
        // listings instead of recursion
        template<class F>
        async::task<expected<void, error>> _co_walk_dir(string root, F f) noexcept(std::is_nothrow_move_constructible_v<F>) {   // by value: a task is lazy
            auto info = co_await async_lstat(root);
            if (!info) {
                co_return detail::fail(info);
            }
            if (!info->is_directory()) {
                co_return detail::fail(error(std::make_error_code(std::errc::not_a_directory), "walk_dir", root));
            }
            struct level {
                vector<directory_entry> entries;   // names and types: a path is made for the entry visited (WalkPaths)
                size_t next = 0;
            };
            vector<level> levels;
            auto first = co_await _co_walk_listing(root, false);
            if (!first) {
                f(directory_entry{io::path::base(root), root, file_type::directory}, optional<error>(first.error()));
                co_return expected<void, error>();
            }
            WalkPaths paths(root);
            levels.push_back(level{std::move(*first)});
            while (!levels.empty()) {
                if (levels.back().next == levels.back().entries.size()) {
                    levels.pop_back();
                    paths.leave();
                    continue;
                }
                directory_entry& e = levels.back().entries[levels.back().next++];   // the listing unchanged until the push below, e's last use
                e.path = paths.child(e.name);
                auto a = f(e, optional<error>());
                if (a == walk_action::stop) {
                    break;
                }
                const string path = e.path;
                const string name = e.name;
                const bool enter = e.is_directory() && a != walk_action::skip_dir;
                e.path = string();   // not kept in the listing past its visit
                if (enter) {
                    auto sub = co_await _co_walk_listing(path, false);
                    if (!sub) {
                        if (f(directory_entry{io::path::base(path), path, file_type::directory}, optional<error>(sub.error())) == walk_action::stop) {
                            break;
                        }
                        continue;
                    }
                    levels.push_back(level{std::move(*sub)});
                    paths.enter(name);
                }
            }
            co_return expected<void, error>();
        }
    }

    // `walk_dir(...)` on this thread, `co_await async_walk_dir(...)` in a
    // task: the directories read on the blocking pool, f called in the task
    template<class F>
    SGCL_INLINE_HOT async::task<expected<void, error>> async_walk_dir(const string& root, F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
        return detail::_co_walk_dir(root, std::move(f));
    }

    // How copy_dir copies: whether a file already at a destination path is
    // replaced (false: the copy fails at it with EEXIST, nothing replaced),
    // whether a symbolic link is copied as what it points to (false: made
    // again as a link, its target's text as it is)
    struct copy_dir_options {
        bool overwrite = false;
        bool follow_links = false;
    };

    // A directory and everything under it copied to `to` (Go's os.CopyFS,
    // Python's shutil.copytree): directories and regular files with their
    // permission bits and their access and modification times, symbolic
    // links as links (copy_dir_options::follow_links: as what they point
    // to, a link back to a directory being copied ELOOP); the owners are
    // the caller's, as cp without -p, and so the set-user-id and
    // set-group-id bits are never copied (a file the caller would own and
    // run as the caller; a directory keeps its sticky bit); the umask is
    // not applied, the bits are the source's as copytree's are. A destination
    // directory that exists is merged into. A special file (a FIFO, a
    // socket, a device) stops the copy with ENOTSUP naming it; the first
    // error stops it, what was copied stays. On macOS a destination that
    // does not exist is made by clonefile(2), the whole tree copy-on-write
    // in one call, where the volume supports it (APFS)
    SGCL_API expected<void, error> copy_dir(string_view from, string_view to, const copy_dir_options& o = {}) noexcept;

    // `copy_dir(...)` on this thread, `co_await async_copy_dir(...)` in a task
    SGCL_API async::task<expected<void, error>> async_copy_dir(const string& from, const string& to, copy_dir_options o = {}) noexcept;

    // The space of a file system in bytes: all of it, what is used (the
    // blocks not free, the system's reserve among them), and what a process
    // without privileges can still write
    struct disk_space {
        uint64_t total = 0;
        uint64_t used = 0;
        uint64_t available = 0;

        friend bool operator==(const disk_space&, const disk_space&) noexcept = default;
    };

    // The space of the file system the path is on (Python's
    // shutil.disk_usage): statfs on macOS (its statvfs has 32-bit counts),
    // statvfs on Linux
    SGCL_API expected<disk_space, error> disk_usage(string_view path) noexcept;

    // `disk_usage(...)` on this thread, `co_await async_disk_usage(...)` in a task
    SGCL_API async::task<expected<disk_space, error>> async_disk_usage(const string& path) noexcept;
}
