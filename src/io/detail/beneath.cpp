//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/beneath.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/detail/path.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io::detail {
    bool beneath_parts(std::string_view rel, std::vector<std::string_view>& parts) noexcept {
        parts.clear();
        if (rel.empty() || rel == ".") {
            return true;
        }
        if (!is_local_path(rel)) {
            return false;
        }
        while (!rel.empty()) {
            const auto slash = rel.find('/');
            const std::string_view part = rel.substr(0, slash);
            rel.remove_prefix(slash == std::string_view::npos ? rel.size() : slash + 1);
            if (part.empty() || part == ".") {
                continue;
            }
            if (part == "..") {
                parts.pop_back();   // is_local_path: never above the start
                continue;
            }
            parts.push_back(part);
        }
        return true;
    }

    namespace beneath {
        int openat_retry(int dir, const char* name, int flags, mode_t mode) noexcept {
            int fd;
            do {
                fd = ::openat(dir, name, flags, mode);
            } while (fd < 0 && errno == EINTR);
            return fd;
        }

        void name_the_link(int dir, const char* name) noexcept {
            const int saved = errno;
            struct ::stat st;
            if ((saved == ENOTDIR || saved == ELOOP) && ::fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode)) {
                errno = ELOOP;
                return;
            }
            errno = saved;
        }
    }

    int open_parts_from(int dir_fd, const std::vector<std::string_view>& parts, size_t first, size_t count, bool make, mode_t mode) noexcept {
        UniqueFd dir;
        int at = dir_fd;
        std::string part;
        for (size_t i = first; i < count; ++i) {
            part.assign(parts[i]);
            int next = beneath::openat_retry(at, part.c_str(), BeneathDirectoryFlags);
            if (next < 0 && errno == ENOENT && make) {
                if (::mkdirat(at, part.c_str(), mode) != 0 && errno != EEXIST) {
                    return -1;
                }
                next = beneath::openat_retry(at, part.c_str(), BeneathDirectoryFlags);
            }
            if (next < 0) {
                beneath::name_the_link(at, part.c_str());
                return -1;
            }
            dir.reset(next);
            at = next;
        }
        if (!dir) {
            return ::fcntl(dir_fd, F_DUPFD_CLOEXEC, 0);
        }
        return dir.release();
    }

    bool link_resolves_beneath_at(int dir_fd, size_t depth, std::string_view target) noexcept {
        if (target.empty() || target[0] == '/') {
            return false;
        }
        UniqueFd owned;      // the directory reached, once it is not dir_fd
        int here = dir_fd;
        std::string part;
        std::vector<std::string> rest;   // the parts still to walk, the next one last
        auto push_rest = [&rest](std::string_view text) {
            const size_t at = rest.size();
            while (!text.empty()) {
                const auto slash = text.find('/');
                rest.emplace_back(text.substr(0, slash));
                text.remove_prefix(slash == std::string_view::npos ? text.size() : slash + 1);
            }
            std::reverse(rest.begin() + std::ptrdiff_t(at), rest.end());
        };
        push_rest(target);
        int links = 0;
        bool text_only = false;   // past a part that is missing or not a directory
        char buffer[4096];
        while (!rest.empty()) {
            part = std::move(rest.back());
            rest.pop_back();
            if (part.empty() || part == ".") {
                continue;
            }
            if (part == "..") {
                if (text_only || depth == 0) {
                    return false;
                }
                UniqueFd up(beneath::openat_retry(here, "..", BeneathDirectoryFlags));
                if (!up) {
                    return false;
                }
                owned = std::move(up);
                here = owned.get();
                --depth;
                continue;
            }
            if (text_only) {
                continue;
            }
            struct ::stat st;
            if (::fstatat(here, part.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
                if (errno == ENOENT || errno == ENOTDIR) {
                    text_only = true;
                    continue;
                }
                return false;
            }
            if (S_ISLNK(st.st_mode)) {
                if (++links > 40) {
                    return false;
                }
                const ssize_t n = ::readlinkat(here, part.c_str(), buffer, sizeof buffer);
                if (n <= 0 || size_t(n) >= sizeof buffer || buffer[0] == '/') {
                    return false;
                }
                push_rest(std::string_view(buffer, size_t(n)));   // the link's text goes on from the link's directory
                continue;
            }
            if (!S_ISDIR(st.st_mode)) {
                text_only = true;
                continue;
            }
            UniqueFd next(beneath::openat_retry(here, part.c_str(), BeneathDirectoryFlags));
            if (!next) {
                return false;   // a directory a moment ago: replaced meanwhile, or not searchable
            }
            owned = std::move(next);
            here = owned.get();
            ++depth;
        }
        return true;
    }

    bool link_resolves_beneath(int root_fd, std::string_view dir, std::string_view target) noexcept {
        if (target.empty() || target[0] == '/') {
            return false;
        }
        std::vector<std::string_view> start;
        if (!beneath_parts(dir, start)) {
            return false;
        }
        UniqueFd here(open_parts_beneath(root_fd, start, start.size(), false));
        if (!here) {
            return false;   // the link's own directory is made before the check: always there
        }
        return link_resolves_beneath_at(here.get(), start.size(), target);
    }

    void temp_name_beside(std::string_view base, std::string& name) noexcept {
        // seeded from the clock, the process and the thread's own state's
        // address: nothing that can fail (std::random_device can throw)
        static thread_local uint64_t state = [] {
            return uint64_t(std::chrono::system_clock::now().time_since_epoch().count()) ^ (uint64_t(::getpid()) << 40) ^ uint64_t(reinterpret_cast<uintptr_t>(&state));
        }();
        static constexpr size_t NameMax = 255;
        static constexpr size_t Added = 1 + 5 + 10;   // ".", ".tmp-" and the ten characters
        if (base.size() > NameMax - Added) {
            size_t cut = NameMax - Added;
            while (cut > 0 && (static_cast<unsigned char>(base[cut]) & 0xC0) == 0x80) {
                --cut;   // base[cut] would start the part cut off: no sequence split
            }
            base = base.substr(0, cut);
        }
        // splitmix64: a full period over the 64-bit state, one step a name
        state += 0x9E3779B97F4A7C15ull;
        uint64_t v = state;
        v = (v ^ (v >> 30)) * 0xBF58476D1CE4E5B9ull;
        v = (v ^ (v >> 27)) * 0x94D049BB133111EBull;
        v ^= v >> 31;
        static constexpr char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
        name.assign(1, '.');
        name.append(base);
        name.append(".tmp-");
        for (int i = 0; i < 10; ++i) {
            name += digits[v % 36];
            v /= 36;
        }
    }

    int create_exclusive_temp(int dir_fd, std::string_view base, std::string& name, mode_t mode) noexcept {
        for (int attempt = 0; attempt < 100; ++attempt) {
            temp_name_beside(base, name);
            const int fd = beneath::openat_retry(dir_fd, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
            if (fd >= 0 || errno != EEXIST) {
                return fd;
            }
        }
        errno = EEXIST;
        return -1;
    }

    int TempBeside::open(std::string_view path, mode_t mode, bool sync_directory) noexcept {
        discard();
        const size_t slash = path.rfind('/');
        const std::string_view leaf = slash == std::string_view::npos ? path : path.substr(slash + 1);
        if (leaf.empty() || leaf == "." || leaf == "..") {
            errno = EISDIR;
            return -1;
        }
        std::string dir;
        if (slash == std::string_view::npos) {
            dir = ".";
        } else if (slash == 0) {
            dir = "/";
        } else {
            dir.assign(path.substr(0, slash));
        }
        int d = beneath::openat_retry(AT_FDCWD, dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#if defined(O_SEARCH)
        if (d < 0 && errno == EACCES && !sync_directory) {
            d = beneath::openat_retry(AT_FDCWD, dir.c_str(), O_SEARCH | O_DIRECTORY | O_CLOEXEC);
        }
#elif defined(O_PATH)
        if (d < 0 && errno == EACCES && !sync_directory) {
            d = beneath::openat_retry(AT_FDCWD, dir.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
        }
#endif
        if (d < 0) {
            return -1;
        }
        _dir.reset(d);
        _leaf.assign(leaf);
        const int fd = create_exclusive_temp(_dir.get(), leaf, _temp, mode);
        if (fd < 0) {
            _temp.clear();
            _dir.reset();
            return -1;
        }
        return fd;
    }

    bool TempBeside::commit() noexcept {
        if (_temp.empty()) {
            errno = EBADF;
            return false;
        }
        if (::renameat(_dir.get(), _temp.c_str(), _dir.get(), _leaf.c_str()) != 0) {
            return false;
        }
        _temp.clear();
        return true;
    }

    int open_own_regular(const char* path, int flags, mode_t mode) noexcept {
        UniqueFd fd(beneath::openat_retry(AT_FDCWD, path, flags | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, mode));
        if (!fd) {
            return -1;
        }
        struct ::stat st;
        if (::fstat(fd.get(), &st) != 0) {
            return -1;
        }
        if (!S_ISREG(st.st_mode)) {
            errno = EINVAL;
            return -1;
        }
        if (st.st_uid != ::geteuid() || st.st_nlink != 1) {
            errno = EPERM;
            return -1;
        }
        const int status = ::fcntl(fd.get(), F_GETFL);
        if (status < 0 || ::fcntl(fd.get(), F_SETFL, status & ~O_NONBLOCK) != 0) {
            return -1;
        }
        return fd.release();
    }

    int create_fresh(const char* path, mode_t mode) noexcept {
        if (::unlink(path) != 0 && errno != ENOENT) {
            return -1;
        }
        return beneath::openat_retry(AT_FDCWD, path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    }
}

namespace sgcl::inline v1::io::detail {
    void UniqueFd::reset(int fd) noexcept {
        if (_fd >= 0) {
            const int saved = errno;
            ::close(_fd);
            errno = saved;
        }
        _fd = fd;
    }

    void TempBeside::discard() noexcept {
        if (!_temp.empty()) {
            const int saved = errno;
            (void)::unlinkat(_dir.get(), _temp.c_str(), 0);
            errno = saved;
            _temp.clear();
        }
    }
}

namespace sgcl::inline v1::io::detail {
    unsigned safe_mode(unsigned mode, bool directory, bool keep_special) noexcept {
        if (keep_special) {
            return mode & 07777;
        }
        return mode & (directory ? 01777u : 0777u);
    }
}

namespace sgcl::inline v1::io::detail {
    UniqueFd& UniqueFd::operator=(UniqueFd&& o) noexcept {
        if (this != &o) {
            reset(std::exchange(o._fd, -1));
        }
        return *this;
    }
}
