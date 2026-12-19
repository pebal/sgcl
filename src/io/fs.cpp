//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/fs.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/detail/levels.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <src/io/fs.h>
#include <src/io/detail/c_text.h>
#include <src/io/detail/sys_fs.h>
#include <src/io/simulated_disk_state.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <climits>   // IWYU pragma: keep (PATH_MAX: <limits.h> declares it on Linux and under GCC, <sys/syslimits.h> here)
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io::detail {
    // std::filesystem, the library's own: <filesystem> stays out of the
    // header (DESIGN 571 addendum)
    namespace fs = std::filesystem;

    inline fs::path fs_path(std::string_view p) noexcept {
        return fs::path(p);
    }
}

namespace sgcl::inline v1::io {
    expected<void, error> set_modified(string_view path, file_time t) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("set_modified", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_set_modified(*sd, string(path), t);
        }

        // whole seconds rounded down and the nanoseconds past them, 0 to
        // 999999999: a time before 1970 with a fraction has a negative
        // remainder, which utimensat refuses, or takes for UTIME_NOW (-1)
        // and UTIME_OMIT (-2)
        auto secs = std::chrono::floor<std::chrono::seconds>(t.time_since_epoch());
        struct timespec times[2];
        times[0].tv_sec = 0;
        times[0].tv_nsec = UTIME_OMIT;
        times[1].tv_sec = static_cast<time_t>(secs.count());
        times[1].tv_nsec = static_cast<long>((t.time_since_epoch() - secs).count());
        if (::utimensat(AT_FDCWD, detail::CText(path).c_str(), times, 0) != 0) {
            return detail::fail(last_error("set_modified", string(path)));
        }
        return {};
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        file_type type_of(mode_t m) noexcept {
            switch (m & S_IFMT) {
                case S_IFREG: return file_type::regular;
                case S_IFDIR: return file_type::directory;
                case S_IFLNK: return file_type::symlink;
                case S_IFBLK: return file_type::block;
                case S_IFCHR: return file_type::character;
                case S_IFIFO: return file_type::fifo;
                case S_IFSOCK: return file_type::socket;
            }
            return file_type::unknown;
        }

        namespace {
            file_info info_fields(const struct ::stat& st) noexcept {
                file_info i;
                i.size = static_cast<uint64_t>(st.st_size);
                i.type = type_of(st.st_mode);
                i.mode = static_cast<permissions>(st.st_mode & 07777);
#if defined(__APPLE__)
                auto& ts = st.st_mtimespec;
#else
                auto& ts = st.st_mtim;
#endif
                i.modified = file_time(std::chrono::seconds(ts.tv_sec) + std::chrono::nanoseconds(ts.tv_nsec));
#if defined(__APPLE__)
                auto& as = st.st_atimespec;
#else
                auto& as = st.st_atim;
#endif
                i.accessed = file_time(std::chrono::seconds(as.tv_sec) + std::chrono::nanoseconds(as.tv_nsec));
                i.device = static_cast<uint64_t>(st.st_dev);
                i.inode = static_cast<uint64_t>(st.st_ino);
                i.links = static_cast<uint64_t>(st.st_nlink);
                i.uid = static_cast<uint32_t>(st.st_uid);
                i.gid = static_cast<uint32_t>(st.st_gid);
                return i;
            }
        }

        file_info info_of(const struct ::stat& st, std::string_view path) noexcept {
            file_info i = info_fields(st);
            i.name = string(io::path::detail::base_view(path));
            return i;
        }

        file_info info_of(const struct ::stat& st, const string& path) noexcept {
            file_info i = info_fields(st);
            const std::string_view piece = io::path::detail::base_view(path);
            i.name = piece.size() == path.size() ? path : string(piece);   // a name without a separator: the string itself
            return i;
        }
    }

    expected<void, error> mkdir_all(string_view path, permissions p) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("mkdir_all", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            string clean = io::path::clean(string(path));
            size_t at = 0;
            while (at < clean.size()) {
                size_t next = clean.find('/', at + 1);
                string prefix = clean.substr(0, next);   // the whole of clean: its own object
                if (auto r = detail::sim_mkdir(*sd, prefix, p); !r && !r.error().is_exists()) {
                    return r;
                }
                if (next == string::npos) {
                    break;
                }
                at = next;
            }
            auto info = detail::sim_stat(*sd, clean, true);
            if (!info || !info->is_directory()) {
                return detail::fail(error(std::make_error_code(std::errc::not_a_directory), "mkdir", string(path)));
            }
            return {};
        }

        string clean = io::path::clean(string(path));
        size_t pos = 0;
        while (pos < clean.size()) {
            size_t next = clean.find('/', pos + 1);
            string prefix = clean.substr(0, next);   // the whole of clean: its own object
            if (::mkdir(prefix.c_str(), static_cast<mode_t>(p)) != 0 && errno != EEXIST) {
                return detail::fail(last_error("mkdir", prefix));
            }
            if (next == string::npos) {
                break;
            }
            pos = next;
        }
        if (!is_directory(clean)) {
            return detail::fail(error(std::make_error_code(std::errc::not_a_directory), "mkdir", string(path)));
        }
        return {};
    }

    namespace detail {
        error_code _remove_all(std::string_view given) noexcept {
            while (given.size() > 1 && given.back() == '/') {
                given.remove_suffix(1);
            }
            const std::string owned(given);
            const char* path = owned.c_str();
            error_code first;
            auto record = [&](int e) {
                if (!first) {
                    first = error_code(e, std::system_category());
                }
            };
            const int top = ::open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (top < 0) {
                const int e = errno;
                if (e == ENOENT) {
                    return first;
                }
                if (e == ENOTDIR || e == ELOOP || e == EMLINK) {   // a file or a link: unlinked
                    if (::unlink(path) != 0 && errno != ENOENT) {
                        record(errno);
                    }
                    return first;
                }
                record(e);
                return first;
            }
            std::vector<RemoveName> names;
            Levels<RemoveLevel> levels;
            // a directory's descriptor taken: its names read whole, its level pushed
            auto enter = [&](int fd) {
                RemoveLevel l{fd, 0, 0, names.size(), names.size()};
                const int copy = ::dup(fd);
                DIR* d = copy >= 0 ? ::fdopendir(copy) : nullptr;
                if (d) {
                    for (;;) {
                        errno = 0;
                        struct ::dirent* e = ::readdir(d);
                        if (!e) {
                            if (errno) {
                                record(errno);
                            }
                            break;
                        }
                        if ((e->d_name[0] == '.' && e->d_name[1] == 0) || (e->d_name[0] == '.' && e->d_name[1] == '.' && e->d_name[2] == 0)) {
                            continue;
                        }
                        names.push_back(RemoveName{e->d_name, e->d_type});
                    }
                    l.end = names.size();
                    ::closedir(d);   // the copy closed with it; the level keeps fd
                } else {
                    record(errno);   // nothing listed: the directory stays, its removal fails after
                    if (copy >= 0) {
                        ::close(copy);
                    }
                }
                levels.push(l);
                if (levels.size() > RemoveOpenLevels) {
                    RemoveLevel& above = levels[levels.size() - 1 - RemoveOpenLevels];
                    struct ::stat st;
                    if (above.fd >= 0 && ::fstat(above.fd, &st) == 0) {
                        above.dev = st.st_dev;
                        above.ino = st.st_ino;
                        _close_level(above);
                    }
                }
            };
            auto close_all = [&] {
                for (size_t i = 0; i < levels.size(); ++i) {
                    _close_level(levels[i]);
                }
            };
            enter(top);
            for (;;) {
                RemoveLevel& l = levels.top();
                if (l.next < l.end) {
                    const RemoveName& n = names[l.next++];
                    if (n.type != DT_DIR && n.type != DT_UNKNOWN) {
                        // not a directory by the listing: unlinked at once;
                        // one made a directory since then is entered below
                        if (::unlinkat(l.fd, n.name.c_str(), 0) == 0 || errno == ENOENT) {
                            continue;
                        }
                        if (errno != EPERM && errno != EISDIR) {
                            record(errno);
                            continue;
                        }
                    }
                    const int fd = ::openat(l.fd, n.name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                    if (fd >= 0) {
                        enter(fd);
                        continue;
                    }
                    const int e = errno;
                    if (e == ENOTDIR || e == ELOOP || e == EMLINK) {
                        if (::unlinkat(l.fd, n.name.c_str(), 0) != 0 && errno != ENOENT) {
                            record(errno);
                        }
                    } else if (e != ENOENT) {
                        record(e);
                    }
                    continue;
                }
                // the directory emptied: closed and removed from its parent
                if (levels.size() == 1) {
                    _close_level(l);
                    levels.pop();
                    if (::rmdir(path) != 0 && errno != ENOENT) {
                        record(errno);
                    }
                    return first;
                }
                RemoveLevel& parent = levels[levels.size() - 2];
                if (parent.fd < 0) {
                    // closed by the window: opened again through "..", and
                    // only if it is the same directory; a tree moved under
                    // the removal ends it, nothing removed elsewhere
                    struct ::stat st;
                    const int up = l.fd >= 0 ? ::openat(l.fd, "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
                    if (up >= 0 && ::fstat(up, &st) == 0 && st.st_dev == parent.dev && st.st_ino == parent.ino) {
                        parent.fd = up;
                    } else {
                        if (up >= 0) {
                            ::close(up);
                        }
                        record(up >= 0 ? EBUSY : errno);
                        close_all();
                        return first;
                    }
                }
                _close_level(l);
                if (::unlinkat(parent.fd, names[parent.next - 1].name.c_str(), AT_REMOVEDIR) != 0 && errno != ENOENT) {
                    record(errno);
                }
                levels.pop();
                names.resize(levels.top().end);
            }
        }
    }

    expected<void, error> remove_all(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("remove_all", path);
        }
        std::string_view last(path);
        while (last.size() > 1 && last.back() == '/') {
            last.remove_suffix(1);
        }
        if (auto slash = last.rfind('/'); slash != std::string_view::npos) {
            last.remove_prefix(slash + 1);
        }
        if (last == "." || last == "..") {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "remove_all", string(path)));
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_remove_all(*sd, string(path));
        }
        if (error_code ec = detail::_remove_all(path)) {
            return detail::fail(detail::fs_error(ec, "remove_all", string(path)));
        }
        return {};
    }

    namespace detail {
        // The type readdir gave an entry; DT_UNKNOWN (and a type io has no
        // name for) asked through the directory's descriptor, unknown when
        // that fails too (the entry gone since the listing)
        file_type _listed_type(DIR* d, const struct ::dirent* de) noexcept {
            switch (de->d_type) {
                case DT_REG: return file_type::regular;
                case DT_DIR: return file_type::directory;
                case DT_LNK: return file_type::symlink;
                case DT_BLK: return file_type::block;
                case DT_CHR: return file_type::character;
                case DT_FIFO: return file_type::fifo;
                case DT_SOCK: return file_type::socket;
                case DT_UNKNOWN: break;
                default: return file_type::unknown;
            }
            struct ::stat st;
            return ::fstatat(::dirfd(d), de->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 ? type_of(st.st_mode) : file_type::unknown;
        }

        expected<void, error> _read_dir_into(std::string_view path, vector<directory_entry>& entries, bool with_paths) noexcept {
            if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
                return detail::nul_refused("read_dir", path);
            }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_read_dir_into(*sd, string(path), entries, with_paths);
        }

        auto failed = [&](int e) {
            return detail::fail(detail::fs_error(error_code(e, std::generic_category()), "read_dir", string(path)));
        };
        const CText name(path);
        int fd;
        do {
            fd = ::open(name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
        DIR* d = fd >= 0 ? ::fdopendir(fd) : nullptr;
        if (!d) {
            const int e = errno;
            if (fd >= 0) {
                ::close(fd);
            }
            return failed(e);
        }
        const size_t begin = entries.size();
        for (;;) {
            errno = 0;
            const struct ::dirent* de = ::readdir(d);
            if (!de) {
                if (const int e = errno) {
                    entries.resize(begin);
                    ::closedir(d);
                    return failed(e);
                }
                break;
            }
            const char* n = de->d_name;
            if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) {
                continue;
            }
            directory_entry e;
            e.name = string(std::string_view(n));
            if (with_paths) {
                e.path = io::path::join(path, e.name);
            }
            e.type = _listed_type(d, de);
            entries.push_back(std::move(e));
        }
        ::closedir(d);
        std::sort(entries.begin() + std::ptrdiff_t(begin), entries.end(), [](const directory_entry& a, const directory_entry& b) { return a.name < b.name; });
        return {};
    }

        string WalkPaths::child(const string& name) const {
            if (_ends.empty()) {
                return io::path::join(_root, name);   // the root as given: cleaned with its entry's name
            }
            _buf.resize(_ends.back());
            _buf += '/';
            _buf.append(name.data(), name.size());
            return string(_buf);
        }

        string WalkPaths::current() const {
            return _ends.empty() ? _root : string(std::string_view(_buf).substr(0, _ends.back()));
        }

        void WalkPaths::enter(const string& name) {
            if (_ends.empty()) {
                const string first = io::path::join(_root, name);
                _buf.assign(first.data(), first.size());
            } else {
                _buf.resize(_ends.back());
                _buf += '/';
                _buf.append(name.data(), name.size());
            }
            _ends.push_back(_buf.size());
        }

        expected<vector<directory_entry>, error> _block_read_dir(std::string_view path) noexcept {
        vector<directory_entry> entries;
        if (auto r = _read_dir_into(path, entries); !r) {
            return detail::fail(r);
        }
        return entries;
    }

        namespace {
            // fchmod and futimens, the two calls every system has
            bool set_mode_and_times_apart(int fd, mode_t mode, const struct ::stat& st) noexcept {
                struct timespec times[2];
                stat_times(st, times);
                return ::fchmod(fd, mode) == 0 && ::futimens(fd, times) == 0;
            }
        }

#if defined(__APPLE__)
        bool set_mode_and_times_refused(int fd, unsigned mode, const struct ::stat& st, int refused) noexcept {
            if (refused != ENOTSUP && refused != EINVAL) {
                errno = refused;
                return false;
            }
            return set_mode_and_times_apart(fd, mode_t(mode), st);
        }
#endif

        namespace {
            // A new file's mode and times, set on its descriptor after its
            // bytes: on macOS one fsetattrlist(2) given the permission bits
            // beside the two times (one system call a file fewer than
            // fchmod and futimens: copy_dir's walk over 200 files of 4 KB
            // spent 6.2 % of its samples in fchmod), the two calls where the
            // volume refuses it (set_mode_and_times_refused), and for the
            // rest of the walk once it has (`refused`: a refusal of the
            // volume's, ENOTSUP or EINVAL, is not asked again a file);
            // elsewhere those two. false and errno when the system refused
            bool set_mode_and_times(int fd, mode_t mode, const struct ::stat& st, [[maybe_unused]] bool& refused) noexcept {
#if defined(__APPLE__)
                if (refused) [[unlikely]] {
                    return set_mode_and_times_apart(fd, mode, st);
                }
                sysfs::AttrList list{sysfs::AttrBitMapCount, 0, sysfs::AttrCommonModTime | sysfs::AttrCommonAccTime | sysfs::AttrCommonAccessMask, 0, 0, 0, 0};
                sysfs::ModeAndTimes values{st.st_mtimespec.tv_sec, st.st_mtimespec.tv_nsec, st.st_atimespec.tv_sec, st.st_atimespec.tv_nsec, uint32_t(mode)};
                if (sysfs::fs_set_attributes(fd, &list, &values, sizeof values, 0) == 0) [[likely]] {
                    return true;
                }
                const int e = errno;
                refused = e == ENOTSUP || e == EINVAL;
                return set_mode_and_times_refused(fd, mode, st, e);
#else
                return set_mode_and_times_apart(fd, mode, st);
#endif
            }
        }

        auto DirCopy::clear(const string& to, bool directory) const noexcept -> expected<bool, error> {
            struct ::stat st;
            if (::lstat(to.c_str(), &st) != 0) {
                return errno == ENOENT ? expected<bool, error>(false) : fail(last_error("copy_dir", to));
            }
            if (directory && S_ISDIR(st.st_mode)) {
                return true;
            }
            if (!overwrite || S_ISDIR(st.st_mode)) {
                return fail(error(std::make_error_code(std::errc::file_exists), "copy_dir", to));
            }
            if (::unlink(to.c_str()) != 0) {
                return fail(last_error("copy_dir", to));
            }
            return false;
        }

        int DirCopy::small_file(const string& from, const string& to, expected<void, error>& result, bool any_size) const noexcept {
            int in;
            do {
                in = ::open(from.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | (follow ? 0 : O_NOFOLLOW));   // O_NONBLOCK: a FIFO met since the listing does not wait for a writer
            } while (in < 0 && errno == EINTR);
            if (in < 0) {
                if (errno == ELOOP) {
                    return 1;
                }
                result = fail(last_error("copy_dir", from));
                return 0;
            }
            struct ::stat st;
            if (::fstat(in, &st) != 0 || !S_ISREG(st.st_mode) || (st.st_size > Small && !any_size)) {
                ::close(in);
                return 1;
            }
            const auto mode = static_cast<mode_t>(safe_mode(st.st_mode, false));
            int out = -1;
            for (int attempt = 0; attempt < 2; ++attempt) {
                do {
                    out = ::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode | 0600);
                } while (out < 0 && errno == EINTR);
                if (out >= 0 || errno != EEXIST || attempt) {
                    break;
                }
                if (auto c = clear(to, false); !c) {   // overwrite: a file or a link there removed, else EEXIST
                    ::close(in);
                    result = fail(c);
                    return 0;
                }
            }
            if (out < 0) {
                ::close(in);
                result = fail(last_error("copy_dir", to));
                return 0;
            }
            result = copy_bytes_of(in, out, from, to);
            if (result && !set_mode_and_times(out, mode, st, attributes_refused)) {
                result = fail(last_error("copy_dir", to));
            }
            ::close(in);
            if (::close(out) != 0 && result) {
                result = fail(last_error("copy_dir", to));
            }
            return 0;
        }

        auto DirCopy::copy_bytes_of(int in, int out, const string& from, const string& to) const noexcept -> expected<void, error> {
            for (;;) {
                ssize_t n = ::read(in, buffer.get(), BufferSize);
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    return fail(last_error("copy_dir", from));
                }
                if (n == 0) {
                    return {};
                }
                for (ssize_t done = 0; done < n;) {
                    const ssize_t w = ::write(out, buffer.get() + done, static_cast<size_t>(n - done));
                    if (w < 0) {
                        if (errno == EINTR) {
                            continue;
                        }
                        return fail(last_error("copy_dir", to));
                    }
                    done += w;
                }
            }
        }

        auto DirCopy::entry(const string& from, const string& to) const noexcept -> expected<void, error> {
            struct ::stat st;
            if (stat_of(from, st) != 0) {
                return fail(last_error("copy_dir", from));
            }
            if (!S_ISDIR(st.st_mode)) {
                return _not_directory(from, to, st);
            }
            vector<directory_entry> entries;   // the listings of the directories being copied: names and types
            // the paths of the directories being copied and of their copies
            // (pitfall 10: a level's path its parent's and a name, in one
            // buffer each, not a path kept for every entry and level)
            WalkPaths sources(from), targets(to);
            Levels<CopyLevel, 8> levels;
            if (auto r = _enter(from, to, st, entries, levels); !r) {
                return r;
            }
            while (!levels.empty()) {
                CopyLevel& level = levels.top();
                if (level.next == level.end) {
                    // the directory's mode and times, after its contents
                    const string done = targets.current();
                    if (::chmod(done.c_str(), level.mode) != 0 || ::utimensat(AT_FDCWD, done.c_str(), level.times, 0) != 0) {
                        return fail(last_error("copy_dir", done));
                    }
                    levels.pop();
                    sources.leave();
                    targets.leave();
                    entries.resize(levels.empty() ? 0 : levels.top().end);
                    continue;
                }
                const directory_entry& e = entries[level.next++];
                const string name = e.name;   // a copy: _enter's listing may move the entries
                const string source = sources.child(name);
                const string target = targets.child(name);
                if (e.type == file_type::regular || (follow && e.type == file_type::symlink)) {
                    expected<void, error> r;
                    if (small_file(source, target, r) == 0) {
                        if (!r) {
                            return r;
                        }
                        continue;
                    }
                }
                if (stat_of(source, st) != 0) {
                    return fail(last_error("copy_dir", source));
                }
                const bool directory = S_ISDIR(st.st_mode);
                auto r = directory ? _enter(source, target, st, entries, levels) : _not_directory(source, target, st);
                if (!r) {
                    return r;
                }
                if (directory) {
                    sources.enter(name);
                    targets.enter(name);
                }
            }
            return {};
        }

        auto DirCopy::_enter(const string& from, const string& to, const struct ::stat& st, vector<directory_entry>& entries,
                                     Levels<CopyLevel, 8>& levels) const noexcept -> expected<void, error> {
            // a directory met again below itself: a link followed to
            // one of its ancestors, which would be copied into itself
            // until the path grew too long (audit io-slog 18)
            for (size_t i = 0; i < levels.size(); ++i) {
                if (levels[i].dev == st.st_dev && levels[i].ino == st.st_ino) {
                    return fail(error(error_code(ELOOP, std::system_category()), "copy_dir", from));
                }
            }
            auto there = clear(to, true);
            if (!there) {
                return fail(there);
            }
            // made writable for its contents, given its mode and times
            // after them (a read-only directory is copied too); one that
            // is there is merged into, with no mkdir to refuse it
            const auto mode = static_cast<mode_t>(safe_mode(st.st_mode, true));
            if (!*there && ::mkdir(to.c_str(), 0700) != 0 && errno != EEXIST) {
                return fail(last_error("copy_dir", to));
            }
            if (::chmod(to.c_str(), mode | 0700) != 0) {
                return fail(last_error("copy_dir", to));
            }
            const size_t begin = entries.size();
            if (auto r = _read_dir_into(from, entries, false); !r) {
                return fail(r);
            }
            CopyLevel level{begin, entries.size(), st.st_dev, st.st_ino, mode, {}};
            stat_times(st, level.times);
            levels.push(level);
            return {};
        }

        auto DirCopy::_not_directory(const string& from, const string& to, const struct ::stat& st) const noexcept -> expected<void, error> {
            struct timespec times[2];
            stat_times(st, times);
            const auto mode = static_cast<mode_t>(safe_mode(st.st_mode, false));
            if (S_ISLNK(st.st_mode)) {
                auto target = read_link(from);
                if (!target) {
                    return fail(target);
                }
                if (auto c = clear(to, false); !c) {
                    return fail(c);
                }
                if (::symlink(target->c_str(), to.c_str()) != 0) {
                    return fail(last_error("copy_dir", to));
                }
                (void)::utimensat(AT_FDCWD, to.c_str(), times, AT_SYMLINK_NOFOLLOW);   // a system that keeps no times of a link refuses: the link stays
                return {};
            }
            if (!S_ISREG(st.st_mode)) {
                return fail(error(std::make_error_code(std::errc::not_supported), "copy_dir", from));
            }
            // a set-id file by the descriptors at any size: made with
            // its safe mode at once, never for a moment with the bits
            // by the system's copy and chmod after it
            if (st.st_size <= Small || (st.st_mode & (S_ISUID | S_ISGID))) {
                expected<void, error> r;
                if (small_file(from, to, r, true) == 0) {
                    return r;
                }
            }
            if (auto c = clear(to, false); !c) {
                return fail(c);
            }
            if (auto c = _copy_regular(from, to, mode); !c) {
                return c;
            }
            if (::utimensat(AT_FDCWD, to.c_str(), times, 0) != 0) {
                return fail(last_error("copy_dir", to));
            }
            return {};
        }

        auto DirCopy::_copy_regular(const string& from, const string& to, mode_t mode) noexcept -> expected<void, error> {
            std::error_code ec;
            fs::copy_file(fs_path(from), fs_path(to), fs::copy_options::none, ec);
            if (ec) {
                return fail(fs_error(ec, "copy_dir", from));
            }
            if (::chmod(to.c_str(), mode) != 0) {
                return fail(last_error("copy_dir", to));
            }
            return {};
        }

        std::string scanned_rel(const std::vector<ScannedDir>& dirs, size_t i) {
            size_t length = 0;
            for (size_t k = i; k != SIZE_MAX; k = dirs[k].parent) {
                length += dirs[k].name.size() + (dirs[k].parent != SIZE_MAX && !dirs[dirs[k].parent].name.empty() ? 1 : 0);
            }
            std::string rel(length, '/');
            for (size_t k = i, end = length; k != SIZE_MAX; k = dirs[k].parent) {
                const std::string& name = dirs[k].name;
                end -= name.size();
                rel.replace(end, name.size(), name);
                if (dirs[k].parent != SIZE_MAX && !dirs[dirs[k].parent].name.empty()) {
                    --end;   // the separator, there already
                }
            }
            return rel;
        }

        expected<void, error> scan_tree(const string& root, const std::string& rel, std::vector<ScannedDir>& dirs) noexcept {
            vector<directory_entry> entries;   // names and types
            Levels<ScanLevel> levels;
            // the path of the directory being entered (pitfall 10: a level's
            // its parent's and a name, not a path kept for every directory)
            const string start = rel.empty() ? root : io::path::join(root, string(rel));
            WalkPaths paths(start);
            // a directory: its stat into dirs, its listing, its level
            auto enter = [&](const string& here, size_t parent, std::string name) -> expected<void, error> {
                struct ::stat st;
                if (::lstat(here.c_str(), &st) != 0) {
                    return fail(last_error("copy_dir", here));
                }
                std::array<struct timespec, 2> times;
                struct timespec pair[2];
                stat_times(st, pair);
                times[0] = pair[0];
                times[1] = pair[1];
                dirs.push_back({parent, std::move(name), times, st.st_mode});
                const size_t begin = entries.size();
                if (auto r = _read_dir_into(here, entries, false); !r) {
                    return fail(r);
                }
                levels.push(ScanLevel{begin, entries.size(), dirs.size() - 1});
                return {};
            };
            if (auto r = enter(start, SIZE_MAX, rel); !r) {
                return r;
            }
            while (!levels.empty()) {
                ScanLevel& level = levels.top();
                if (level.next == level.end) {
                    levels.pop();
                    paths.leave();
                    entries.resize(levels.empty() ? 0 : levels.top().end);
                    continue;
                }
                const directory_entry& e = entries[level.next++];
                if (e.type == file_type::directory) {
                    const string name = e.name;   // a copy: the listing below may move the entries
                    if (auto r = enter(paths.child(name), level.dir, name.str()); !r) {
                        return r;
                    }
                    paths.enter(name);
                } else if (e.type != file_type::regular && e.type != file_type::symlink) {
                    return fail(error(std::make_error_code(std::errc::not_supported), "copy_dir", paths.child(e.name)));
                }
            }
            return {};
        }

        bool copies_into_itself(const string& from, const string& to) noexcept {
            char real[PATH_MAX];
            if (!::realpath(from.c_str(), real)) {
                return false;
            }
            std::string source(real);
            // the destination's nearest existing ancestor, resolved, and the
            // rest of it lexically
            std::string rest;
            string at = io::path::clean(to);
            for (;;) {
                if (::realpath(at.c_str(), real)) {
                    break;
                }
                string parent = io::path::dir(at);
                rest = "/" + std::string(io::path::base(at).as_string_view()) + rest;
                if (parent == at) {
                    return false;
                }
                at = parent;
            }
            std::string target = std::string(real) + rest;
            return target == source || (target.size() > source.size() && target.compare(0, source.size(), source) == 0 &&
                                        (source.back() == '/' || target[source.size()] == '/'));
        }
    }

    expected<void, error> copy_dir(string_view from_path, string_view to_path, const copy_dir_options& o) noexcept {
        if (detail::nul_inside(from_path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("copy_dir", from_path);
        }
        if (detail::nul_inside(to_path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("copy_dir", to_path);
        }
        const string from(from_path), to(to_path);   // the walk joins them to every entry
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            // throws nothing (DESIGN 1151): the files it opens are the
            // simulated disk's, whose reads and writes file::read and write
            // hand to the model (sim_read, sim_write, under the disk's lock),
            // never to the reactor's wait those two throw from
            // rules-lint: ok E7: a simulated disk's reads and writes go to the model under its lock, never to the reactor (DESIGN 1151)
            return detail::sim_copy_dir(*sd, from, to, o.overwrite, o.follow_links);
        }

        struct ::stat st;
        if ((o.follow_links ? ::stat(from.c_str(), &st) : ::lstat(from.c_str(), &st)) != 0) {
            return detail::fail(last_error("copy_dir", from));
        }
        if (!S_ISDIR(st.st_mode)) {
            return detail::fail(error(std::make_error_code(std::errc::not_a_directory), "copy_dir", from));
        }
        if (detail::copies_into_itself(from, to)) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "copy_dir", to));
        }
#if defined(__APPLE__)
        if (!o.follow_links) {
            struct ::stat there;
            if (::lstat(to.c_str(), &there) != 0 && errno == ENOENT) {
                namespace sys = detail::sysfs;
                std::vector<detail::ScannedDir> dirs;
                if (auto scanned = detail::scan_tree(from, "", dirs); !scanned) {
                    return scanned;
                }
                if (sys::fs_clone(from.c_str(), to.c_str(), sys::CloneNoFollow | sys::CloneNoOwnerCopy) == 0) {
                    for (size_t k = dirs.size(); k-- > 0;) {   // the deepest first: a parent's time set after its children's
                        const auto it = &dirs[k];
                        const std::string rel = detail::scanned_rel(dirs, k);
                        const string d = rel.empty() ? to : io::path::join(to, string(rel));
                        if ((it->mode & (S_ISUID | S_ISGID)) && ::chmod(d.c_str(), static_cast<mode_t>(detail::safe_mode(it->mode, true))) != 0) {   // the walk's mode: no set-id bit
                            return detail::fail(last_error("copy_dir", d));
                        }
                        if (::utimensat(AT_FDCWD, d.c_str(), it->times.data(), 0) != 0) {
                            return detail::fail(last_error("copy_dir", d));
                        }
                    }
                    return {};
                }
                if (errno != ENOTSUP && errno != EXDEV && errno != EINVAL && errno != EPERM) {   // anything else the walk would meet too
                    return detail::fail(last_error("copy_dir", to));
                }
            }
        }
#endif
        return detail::DirCopy{o.overwrite, o.follow_links}.entry(from, to);
    }

    expected<disk_space, error> disk_usage(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("disk_usage", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_disk_usage(*sd, string(path));
        }

#if defined(__APPLE__)
        detail::sysfs::StatFs s;
        if (detail::sysfs::fs_stat(detail::CText(path).c_str(), &s) != 0) {
            return detail::fail(last_error("disk_usage", string(path)));
        }
        const uint64_t block = s.f_bsize;
#else
        detail::sysfs::StatVfs s;
        if (detail::sysfs::fs_stat_vfs(detail::CText(path).c_str(), &s) != 0) {
            return detail::fail(last_error("disk_usage", path));
        }
        const uint64_t block = s.f_frsize ? s.f_frsize : s.f_bsize;
#endif
        disk_space d;
        d.total = uint64_t(s.f_blocks) * block;
        d.used = (uint64_t(s.f_blocks) - uint64_t(s.f_bfree)) * block;
        d.available = uint64_t(s.f_bavail) * block;
        return d;
    }
}

namespace sgcl::inline v1::io {
    expected<file_info, error> stat(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("stat", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_stat(*sd, string(path), true);
        }

        struct ::stat st;
        if (::stat(detail::CText(path).c_str(), &st) != 0) {
            return detail::fail(last_error("stat", string(path)));
        }
        return detail::info_of(st, path);
    }

    expected<file_info, error> lstat(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("lstat", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_stat(*sd, string(path), false);
        }

        struct ::stat st;
        if (::lstat(detail::CText(path).c_str(), &st) != 0) {
            return detail::fail(last_error("lstat", string(path)));
        }
        return detail::info_of(st, path);
    }

    bool exists(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return false;
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return bool(detail::sim_stat(*sd, string(path), true));
        }

        struct ::stat st;
        return ::stat(detail::CText(path).c_str(), &st) == 0;
    }

    bool is_directory(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return false;
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            auto i = detail::sim_stat(*sd, string(path), true);
            return i && i->is_directory();
        }

        struct ::stat st;
        return ::stat(detail::CText(path).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    }

    bool is_regular(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return false;
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            auto i = detail::sim_stat(*sd, string(path), true);
            return i && i->is_regular();
        }

        struct ::stat st;
        return ::stat(detail::CText(path).c_str(), &st) == 0 && S_ISREG(st.st_mode);
    }

    expected<void, error> mkdir(string_view path, permissions p) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("mkdir", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_mkdir(*sd, string(path), p);
        }

        if (::mkdir(detail::CText(path).c_str(), static_cast<mode_t>(p)) != 0) {
            return detail::fail(last_error("mkdir", string(path)));
        }
        return {};
    }

    expected<void, error> remove(string_view path) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("remove", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_remove(*sd, string(path));
        }

        error_code ec;
        bool removed = detail::fs::remove(detail::fs_path(path), ec);
        if (ec) {
            return detail::fail(detail::fs_error(ec, "remove", string(path)));
        }
        if (!removed) {
            return detail::fail(error(std::make_error_code(std::errc::no_such_file_or_directory), "remove", string(path)));
        }
        return {};
    }

    namespace detail {
        void _close_level(RemoveLevel& l) noexcept {
            if (l.fd >= 0) {
                ::close(l.fd);
            }
            l.fd = -1;
        }
    }

    expected<void, error> rename(string_view from, string_view to) noexcept {
        if (detail::nul_inside(from)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("rename", from);
        }
        if (detail::nul_inside(to)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("rename", to);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_rename(*sd, string(from), string(to));
        }

        if (::rename(detail::CText(from).c_str(), detail::CText(to).c_str()) != 0) {
            return detail::fail(last_error("rename", string(from)));
        }
        return {};
    }

    expected<void, error> copy_file(string_view from, string_view to) noexcept {
        if (detail::nul_inside(from)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("copy_file", from);
        }
        if (detail::nul_inside(to)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("copy_file", to);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            // rules-lint: ok E7: a simulated disk's reads and writes go to the model under its lock, never to the reactor (DESIGN 1151)
            return detail::sim_copy_file(*sd, string(from), string(to));   // throws nothing (DESIGN 1151): copy_dir says why
        }

        error_code ec;
        detail::fs::copy_file(detail::fs_path(from), detail::fs_path(to), detail::fs::copy_options::overwrite_existing, ec);
        if (ec) {
            return detail::fail(detail::fs_error(ec, "copy_file", string(from)));
        }
        return {};
    }

    expected<void, error> symlink(string_view target, string_view link) noexcept {
        if (detail::nul_inside(link)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("symlink", link);
        }
        if (detail::nul_inside(target)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("symlink", target);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_symlink(*sd, string(target), string(link));
        }

        if (::symlink(detail::CText(target).c_str(), detail::CText(link).c_str()) != 0) {
            return detail::fail(last_error("symlink", string(link)));
        }
        return {};
    }

    expected<void, error> link(string_view target, string_view link) noexcept {
        if (detail::nul_inside(target)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("link", target);
        }
        if (detail::nul_inside(link)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("link", link);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_link(*sd, string(target), string(link));
        }

        if (::link(detail::CText(target).c_str(), detail::CText(link).c_str()) != 0) {
            return detail::fail(last_error("link", string(link)));
        }
        return {};
    }

    expected<void, error> chown(string_view path, int uid, int gid) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("chown", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_chown(*sd, string(path), uid, gid, true);
        }

        if (::chown(detail::CText(path).c_str(), static_cast<uid_t>(uid), static_cast<gid_t>(gid)) != 0) {
            return detail::fail(last_error("chown", string(path)));
        }
        return {};
    }

    expected<void, error> lchown(string_view path, int uid, int gid) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("lchown", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_chown(*sd, string(path), uid, gid, false);
        }

        if (::lchown(detail::CText(path).c_str(), static_cast<uid_t>(uid), static_cast<gid_t>(gid)) != 0) {
            return detail::fail(last_error("lchown", string(path)));
        }
        return {};
    }

    expected<string, error> read_link(string_view link) noexcept {
        if (detail::nul_inside(link)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("read_link", link);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_read_link(*sd, string(link));
        }

        error_code ec;
        auto target = detail::fs::read_symlink(detail::fs_path(link), ec);
        if (ec) {
            return detail::fail(detail::fs_error(ec, "read_link", string(link)));
        }
        return string(target.native());
    }

    expected<void, error> chmod(string_view path, permissions p) noexcept {
        if (detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("chmod", path);
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_chmod(*sd, string(path), p);
        }

        if (::chmod(detail::CText(path).c_str(), static_cast<mode_t>(p)) != 0) {
            return detail::fail(last_error("chmod", string(path)));
        }
        return {};
    }

    namespace detail {
        void stat_times(const struct ::stat& st, struct timespec (&times)[2]) noexcept {
#if defined(__APPLE__)
            times[0] = st.st_atimespec;
            times[1] = st.st_mtimespec;
#else
            times[0] = st.st_atim;
            times[1] = st.st_mtim;
#endif
        }
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        async::task<expected<vector<directory_entry>, error>> _co_read_dir(string path) noexcept {   // by value: a task is lazy, the caller's string may be gone before it runs
        co_return co_await async::spawn_blocking(detail::on_disk([path] { return _block_read_dir(path); }));
    }

        async::task<expected<vector<directory_entry>, error>> _co_walk_listing(string path, bool with_paths) noexcept {   // by value: a task is lazy
            co_return co_await async::spawn_blocking(detail::on_disk([path, with_paths]() -> expected<vector<directory_entry>, error> {
                vector<directory_entry> entries;
                if (auto r = _read_dir_into(path, entries, with_paths); !r) {
                    return detail::fail(r);
                }
                return entries;
            }));
        }
    }
}

namespace sgcl::inline v1::io {
    auto directory_entry::info() const noexcept -> expected<file_info, error> {
        return lstat(path);
    }
}

namespace sgcl::inline v1::io {
    async::task<expected<file_info, error>> async_stat(const string& path) noexcept {
        return detail::on_pool(detail::on_disk([path] { return stat(path); }));
    }

    async::task<expected<file_info, error>> async_lstat(const string& path) noexcept {
        return detail::on_pool(detail::on_disk([path] { return lstat(path); }));
    }

    async::task<expected<void, error>> async_mkdir(const string& path, permissions p) noexcept {
        return detail::on_pool(detail::on_disk([path, p] { return mkdir(path, p); }));
    }

    async::task<expected<void, error>> async_mkdir_all(const string& path, permissions p) noexcept {
        return detail::on_pool(detail::on_disk([path, p] { return mkdir_all(path, p); }));
    }

    async::task<expected<void, error>> async_remove(const string& path) noexcept {
        return detail::on_pool(detail::on_disk([path] { return remove(path); }));
    }

    async::task<expected<void, error>> async_remove_all(const string& path) noexcept {
        return detail::on_pool(detail::on_disk([path] { return remove_all(path); }));
    }

    async::task<expected<void, error>> async_rename(const string& from, const string& to) noexcept {
        return detail::on_pool(detail::on_disk([from, to] { return rename(from, to); }));
    }

    async::task<expected<void, error>> async_copy_file(const string& from, const string& to) noexcept {
        return detail::on_pool(detail::on_disk([from, to] { return copy_file(from, to); }));
    }

    async::task<expected<void, error>> async_symlink(const string& target, const string& link) noexcept {
        return detail::on_pool(detail::on_disk([target, link] { return symlink(target, link); }));
    }

    async::task<expected<void, error>> async_link(const string& target, const string& link) noexcept {
        return detail::on_pool(detail::on_disk([target, link] { return io::link(target, link); }));
    }

    async::task<expected<void, error>> async_chown(const string& path, int uid, int gid) noexcept {
        return detail::on_pool(detail::on_disk([path, uid, gid] { return chown(path, uid, gid); }));
    }

    async::task<expected<void, error>> async_chmod(const string& path, permissions p) noexcept {
        return detail::on_pool(detail::on_disk([path, p] { return chmod(path, p); }));
    }

    expected<vector<directory_entry>, error> read_dir(string_view path) noexcept {
        return detail::_block_read_dir(path);
    }

    async::task<expected<vector<directory_entry>, error>> async_read_dir(const string& path) noexcept {
        return detail::_co_read_dir(path);
    }

    async::task<expected<void, error>> async_copy_dir(const string& from, const string& to, copy_dir_options o) noexcept {
        return detail::on_pool(detail::on_disk([from, to, o] { return copy_dir(from, to, o); }));
    }

    async::task<expected<disk_space, error>> async_disk_usage(const string& path) noexcept {
        return detail::on_pool(detail::on_disk([path] { return disk_usage(path); }));
    }
}
