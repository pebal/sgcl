//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/time/detail/files.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/time/detail/files.h>

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::time::detail {
    FileBytes read_small_file(const std::string& path, size_t cap) noexcept {
        FileBytes out;
        int fd;
        do {
            fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            out.error = errno;
            return out;
        }
        char buffer[16384];
        for (;;) {
            ssize_t n = ::read(fd, buffer, sizeof buffer);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0) {
                out.error = errno;
                break;
            }
            if (n == 0) {
                break;
            }
            if (out.bytes.size() + size_t(n) > cap) {
                out.error = EFBIG;
                break;
            }
            out.bytes.append(buffer, size_t(n));
        }
        ::close(fd);
        return out;
    }

    bool starts_with(const std::string& path, std::string_view head) noexcept {
        int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) {
            return false;
        }
        char buffer[16];
        size_t got = 0;
        while (got < head.size() && got < sizeof buffer) {
            ssize_t n = ::read(fd, buffer + got, head.size() - got);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                break;
            }
            got += size_t(n);
        }
        ::close(fd);
        return got == head.size() && std::string_view(buffer, got) == head;
    }

    std::vector<std::string> files_under(const std::string& root, const std::vector<std::string>& skip) noexcept {
        // readdir's own type of each entry, a stat only for a link or a
        // file system that gives none, the directories on an explicit
        // stack: std::filesystem's iterator with relative() made two
        // realpaths and a stat per entry, 60 ms for the database's 600
        // names, which zone::load now lists at its first call (DESIGN 1015)
        std::vector<std::string> out;
        std::string base = root;
        if (!base.empty() && base.back() != '/') {
            base += '/';
        }
        std::vector<std::string> pending{std::string()};   // directories to read, relative to root ("" the root)
        std::string full;
        while (!pending.empty()) {
            std::string dir = std::move(pending.back());
            pending.pop_back();
            full = base + dir;
            DIR* d = ::opendir(full.empty() ? "." : full.c_str());
            if (!d) {
                continue;
            }
            while (const dirent* e = ::readdir(d)) {
                const std::string_view name(e->d_name);
                if (name == "." || name == "..") {
                    continue;
                }
                std::string relative = dir + std::string(name);
                unsigned char type = e->d_type;
                if (type == DT_UNKNOWN) {
                    struct stat st;
                    if (::lstat((base + relative).c_str(), &st) != 0) {
                        continue;
                    }
                    type = S_ISDIR(st.st_mode) ? DT_DIR : S_ISLNK(st.st_mode) ? DT_LNK : DT_REG;
                }
                if (type == DT_DIR) {
                    if (!(dir.empty() && std::find(skip.begin(), skip.end(), relative) != skip.end())) {
                        pending.push_back(relative + '/');
                    }
                    continue;
                }
                if (type == DT_LNK) {
                    // a link to a directory is not followed, nor listed
                    struct stat st;
                    if (::stat((base + relative).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                        continue;
                    }
                }
                out.push_back(std::move(relative));
            }
            ::closedir(d);
        }
        return out;
    }
}
