//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/io/detail/dir_walk.h>
#include <sgcl/io/detail/beneath.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io::detail {
    std::atomic<uint64_t> dir_walk_calls{0};

    namespace {
        // The components of a text pushed so that the first is taken next
        // (the pending ones are a stack, its top the next)
        void push_parts(std::string_view text, std::vector<std::string>& pending) {
            size_t end = text.size();
            while (end > 0) {
                const size_t slash = text.rfind('/', end - 1);
                const size_t from = slash == std::string_view::npos ? 0 : slash + 1;
                if (end > from) {
                    pending.emplace_back(text.substr(from, end - from));
                }
                if (slash == std::string_view::npos) {
                    break;
                }
                end = slash;
            }
        }

        // Whether no component of a text is longer than FsMaxComponent
        bool parts_fit(std::string_view text) noexcept {
            size_t from = 0;
            for (;;) {
                const size_t slash = text.find('/', from);
                const size_t end = slash == std::string_view::npos ? text.size() : slash;
                if (end - from > FsMaxComponent) {
                    return false;
                }
                if (slash == std::string_view::npos) {
                    return true;
                }
                from = slash + 1;
            }
        }
    }

    int fs_walk(FsWalker& w, std::string_view path, bool follow_last, std::string& out) {
        if (path.find('\0') != std::string_view::npos) {
            return EINVAL;
        }
        if (path.size() > FsMaxResolved || !parts_fit(path)) {
            return ENAMETOOLONG;   // before any look: what the system would refuse
        }
        std::vector<std::string> pending;   // the next component at the back
        push_parts(path, pending);
        // the components walked, joined by "/" as they come (n of them cost
        // n, not n^2/2 bytes rebuilt), and where each begins, for ".."
        std::string done;
        std::vector<size_t> starts;
        if (int e = w.root(); e) {
            return e;
        }
        int links = 0;
        size_t steps = 0;                 // the components taken (FsWalkSteps)
        bool may_skip = w.skips();        // a run not yet offered to skip
        std::vector<std::string_view> run;
        while (!pending.empty()) {
            if (may_skip) {
                // the plain components on top, the last of what is left
                // given its own look below: as many directories as the
                // walker tells at once, walked into
                may_skip = false;
                size_t m = 0;
                while (m < pending.size()) {
                    const std::string& p = pending[pending.size() - 1 - m];
                    if (p == "." || p == "..") {
                        break;
                    }
                    ++m;
                }
                if (m == pending.size()) {
                    --m;
                }
                m = std::min(m, FsWalkSteps - steps);
                if (m >= 2) {
                    run.clear();
                    for (size_t i = 0; i < m; ++i) {
                        run.push_back(pending[pending.size() - 1 - i]);
                    }
                    size_t k = 0;
                    if (int e = w.skip(done, run.data(), m, k); e) {
                        return e;
                    }
                    for (size_t i = 0; i < k; ++i) {
                        starts.push_back(done.size());
                        if (!done.empty()) {
                            done += '/';
                        }
                        done += run[i];
                    }
                    steps += k;
                    pending.resize(pending.size() - k);
                    if (pending.empty()) {
                        break;
                    }
                }
            }
            std::string c = std::move(pending.back());
            pending.pop_back();
            if (c == ".") {
                may_skip = w.skips();
                continue;
            }
            if (++steps > FsWalkSteps) {
                return ELOOP;   // links leading back into a walk past what a name holds
            }
            if (c == "..") {
                may_skip = w.skips();
                if (!starts.empty()) {
                    done.resize(starts.back());
                    starts.pop_back();
                    if (int e = w.up(done); e) {
                        return e;
                    }
                }
                continue;
            }
            const bool last = pending.empty();
            if (last && !follow_last) {
                starts.push_back(done.size());
                if (!done.empty()) {
                    done += '/';
                }
                done += c;
                break;
            }
            FsWalker::kind k = FsWalker::kind::missing;
            if (int e = w.look(done, c, k); e) {
                return e;
            }
            if (k == FsWalker::kind::missing) {
                if (!last) {
                    return ENOENT;
                }
                starts.push_back(done.size());
                if (!done.empty()) {
                    done += '/';
                }
                done += c;
                break;   // a name to make
            }
            if (k == FsWalker::kind::link) {
                if (++links > FsMaxLinks) {
                    return ELOOP;
                }
                std::string target;
                if (int e = w.read_link(done, c, target); e) {
                    return e;
                }
                if (target.find('\0') != std::string::npos) {
                    return EINVAL;
                }
                if (!target.empty() && target[0] == '/') {
                    done.clear();   // within the root, as a chroot reads it
                    starts.clear();
                    if (int e = w.root(); e) {
                        return e;
                    }
                }
                // what may still be walked bounded once a link (at most 40
                // a walk): the walked part, the target, what follows it
                size_t bytes = done.size() + target.size();
                for (const auto& rest : pending) {
                    bytes += rest.size() + 1;
                }
                if (bytes > FsMaxResolved || !parts_fit(target)) {
                    return ENAMETOOLONG;
                }
                push_parts(target, pending);
                may_skip = w.skips();
                continue;
            }
            if (k != FsWalker::kind::directory) {
                if (!last) {
                    return ENOTDIR;
                }
                starts.push_back(done.size());
                if (!done.empty()) {
                    done += '/';
                }
                done += c;
                break;
            }
            if (!last) {
                if (int e = w.enter(done, c); e) {
                    return e;
                }
            }
            starts.push_back(done.size());
            if (!done.empty()) {
                done += '/';
            }
            done += c;
        }
        if (done.empty()) {
            out = ".";
        } else {
            out = std::move(done);
        }
        return 0;
    }

    int fs_clean(std::string_view path, std::string& out) {
        if (path.find('\0') != std::string_view::npos) {
            return EINVAL;
        }
        if (path.size() > FsMaxResolved || !parts_fit(path)) {
            return ENAMETOOLONG;
        }
        out.clear();
        size_t at = 0;
        while (at <= path.size()) {
            size_t slash = path.find('/', at);
            if (slash == std::string_view::npos) {
                slash = path.size();
            }
            const std::string_view c = path.substr(at, slash - at);
            at = slash + 1;
            if (c.empty() || c == ".") {
                continue;
            }
            if (c == "..") {
                const size_t back = out.rfind('/');
                out.resize(back == std::string::npos ? 0 : back);
                continue;
            }
            if (!out.empty()) {
                out += '/';
            }
            out.append(c);
        }
        if (out.empty()) {
            out = ".";
        }
        return 0;
    }

    bool fs_mapped_root(std::string_view mapped, std::string_view name, std::string& root) {
        if (name == ".") {
            root.assign(mapped);
            return true;
        }
        if (mapped == name) {
            root = ".";
            return true;
        }
        if (mapped.size() > name.size() + 1 && mapped.substr(mapped.size() - name.size()) == name && mapped[mapped.size() - name.size() - 1] == '/') {
            root.assign(mapped.substr(0, mapped.size() - name.size() - 1));
            return true;
        }
        return false;
    }

#if defined(AT_SYMLINK_NOFOLLOW_ANY) && defined(O_NOFOLLOW_ANY)
#define SGCL_DISK_WALK_BY_NAME 1
#else
#define SGCL_DISK_WALK_BY_NAME 0
#endif

    namespace {
        // A directory entered by its name is opened once this many are
        // (each look then costs a path of at most this many components)
        constexpr size_t AnchorEvery = 32;

#if SGCL_DISK_WALK_BY_NAME
        // a directory opened by a path with no link anywhere on it (with
        // O_NOFOLLOW the call is EINVAL)
        constexpr int AnchorFlags = (BeneathDirectoryFlags & ~O_NOFOLLOW) | O_NOFOLLOW_ANY;
#endif
    }

    DiskWalker::~DiskWalker() {
        if (_cur >= 0) {
            ::close(_cur);
        }
    }

    const char* DiskWalker::_path(std::string_view component) {
        if (_rel.empty()) {
            _name.assign(component);
        } else {
            _name.assign(_rel);
            _name += '/';
            _name.append(component);
        }
        return _name.c_str();
    }

    int DiskWalker::_anchor() {
#if SGCL_DISK_WALK_BY_NAME
        if (_rel.empty()) {
            return 0;
        }
        ++dir_walk_calls;
        const int fd = beneath::openat_retry(_at(), _rel.c_str(), AnchorFlags);
        if (fd < 0) {
            const int e = errno;
            return e == ENOTDIR ? ELOOP : e;   // a link put there since the look
        }
        if (_cur >= 0) {
            ::close(_cur);
        }
        _cur = fd;
        _rel.clear();
        _rel_parts = 0;
#endif
        return 0;
    }

    int DiskWalker::root() {
        if (_cur >= 0) {
            ::close(_cur);
            _cur = -1;
        }
        _rel.clear();
        _rel_parts = 0;
        return _root >= 0 ? 0 : EBADF;
    }

    int DiskWalker::look(std::string_view, std::string_view component, kind& k) {
        struct ::stat st;
        ++dir_walk_calls;
#if SGCL_DISK_WALK_BY_NAME
        // the path from the directory opened last: a link on it (put there
        // since it was walked) is ELOOP
        const int r = ::fstatat(_at(), _path(component), &st, AT_SYMLINK_NOFOLLOW_ANY);
#else
        _name.assign(component);
        const int r = ::fstatat(_at(), _name.c_str(), &st, AT_SYMLINK_NOFOLLOW);
#endif
        if (r != 0) {
            if (errno == ENOENT) {
                k = kind::missing;
                return 0;
            }
            return errno;
        }
        k = S_ISDIR(st.st_mode) ? kind::directory : S_ISLNK(st.st_mode) ? kind::link : kind::other;
        return 0;
    }

    int DiskWalker::read_link(std::string_view, std::string_view component, std::string& target) {
        if (int e = _anchor(); e) {   // read from its own directory's descriptor
            return e;
        }
        _name.assign(component);
        char buf[FsMaxResolved + 1];
        ++dir_walk_calls;
        const ssize_t n = ::readlinkat(_at(), _name.c_str(), buf, sizeof buf);
        if (n < 0) {
            return errno;
        }
        if (size_t(n) > FsMaxResolved) {
            return ENAMETOOLONG;
        }
        target.assign(buf, size_t(n));
        return 0;
    }

    int DiskWalker::enter(std::string_view, std::string_view component) {
#if SGCL_DISK_WALK_BY_NAME
        if (!_rel.empty()) {
            _rel += '/';
        }
        _rel.append(component);
        if (++_rel_parts >= AnchorEvery) {
            return _anchor();
        }
        return 0;
#else
        _name.assign(component);
        ++dir_walk_calls;
        const int fd = beneath::openat_retry(_at(), _name.c_str(), BeneathDirectoryFlags);
        if (fd < 0) {
            const int e = errno;
            return e == ENOTDIR ? ELOOP : e;   // a link put there since the look (Linux: ENOTDIR on O_DIRECTORY)
        }
        if (_cur >= 0) {
            ::close(_cur);
        }
        _cur = fd;
        return 0;
#endif
    }

    int DiskWalker::up(std::string_view) {
        if (_rel_parts > 0) {   // a directory entered by its name: the name's part back
            const size_t slash = _rel.rfind('/');
            _rel.resize(slash == std::string::npos ? 0 : slash);
            --_rel_parts;
            return 0;
        }
        ++dir_walk_calls;
        const int fd = beneath::openat_retry(_at(), "..", BeneathDirectoryFlags);
        if (fd < 0) {
            return errno;
        }
        if (_cur >= 0) {
            ::close(_cur);
        }
        _cur = fd;
        return 0;
    }

    bool DiskWalker::skips() const noexcept {
        return SGCL_DISK_WALK_BY_NAME != 0;
    }

    int DiskWalker::skip(std::string_view, const std::string_view* parts, size_t n, size_t& k) {
        k = 0;
#if SGCL_DISK_WALK_BY_NAME
        // the run's paths from the directory opened last, each prefix's end
        std::string& full = _name;
        full.assign(_rel);
        std::vector<size_t> ends(n + 1);
        ends[0] = full.size();
        for (size_t i = 0; i < n; ++i) {
            if (!full.empty()) {
                full += '/';
            }
            full.append(parts[i]);
            ends[i + 1] = full.size();
        }
        // whether the first j are directories with no link: one fstatat of
        // their path (a link anywhere on it ELOOP, a link at its end lstat's
        // answer); any failure a no, which the walk's own look then tells
        struct ::stat st;
        auto dirs = [&](size_t j) {
            const char saved = full[ends[j]];   // the NUL when j == n
            full[ends[j]] = '\0';
            ++dir_walk_calls;
            const bool yes = ::fstatat(_at(), full.c_str(), &st, AT_SYMLINK_NOFOLLOW_ANY) == 0 && S_ISDIR(st.st_mode);
            full[ends[j]] = saved;
            return yes;
        };
        size_t yes = 0;   // dirs(yes) holds (dirs(0) by itself)
        if (dirs(n)) {
            yes = n;
        } else {
            size_t no = n;
            while (no - yes > 1) {
                const size_t mid = yes + (no - yes) / 2;
                if (dirs(mid)) {
                    yes = mid;
                } else {
                    no = mid;
                }
            }
        }
        if (yes == 0) {
            return 0;
        }
        _rel.assign(full, 0, ends[yes]);
        _rel_parts += yes;
        k = yes;
        if (_rel_parts >= AnchorEvery) {
            return _anchor();
        }
#else
        (void)parts;
        (void)n;
#endif
        return 0;
    }

    int dir_walk(int root_fd, std::string_view path, bool follow_last, std::string& out) {
        DiskWalker w(root_fd);
        return fs_walk(w, path, follow_last, out);
    }
}
