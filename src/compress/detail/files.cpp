//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/files.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/time/datetime.h>

#include <sgcl/compress/detail/files.h>
#include <sgcl/async/blocking.h>
#include <chrono>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    error archive_error(const io::error& e) noexcept {
        if (&e.code().category() == &compress_category()) {
            return no_place(errc(e.code().value()), string(e.message()));
        }
        return no_place(e);
    }

    async::task<expected<SourceFile, error>> async_open_source(string path, string name, const char* format) noexcept {
        // the format's name a string of the job's own (a job for the pool
        // holds what it touches, RULES 3.9), a C string read by the call
        co_return co_await async::spawn_blocking([path, name, kind = string(format)]() {
            return open_source(path.as_string_view(), name.as_string_view(), kind.c_str());
        });
    }

    expected<SourceFile, error> open_source(string_view path, string_view name, const char* format) noexcept {
        if (!name.empty() && name.back() == '/') {
            return unexpected(no_place(errc::invalid_argument, string(std::string(format) + ": a file's entry named as a directory: " + std::string(name))));
        }
        auto not_regular = [&] {
            return unexpected(no_place(errc::invalid_argument, string(std::string(format) + ": not a regular file: " + std::string(path))));
        };
        auto st = io::stat(path);
        if (!st) {
            return unexpected(no_place(st.error()));
        }
        if (!st->is_regular()) {
            return not_regular();
        }
        auto f = io::open(string(path));   // the file closed by the caller before it returns: the path's copy beside the open (DESIGN 967)
        if (!f) {
            return unexpected(no_place(f.error()));
        }
        auto info = f->stat();
        if (!info || !info->is_regular()) {
            (void)f->close();
            if (!info) {
                return unexpected(no_place(info.error()));
            }
            return not_regular();
        }
        return SourceFile{*f, *info};
    }

    expected<std::vector<TreeEntry>, error> list_tree(string_view dir) noexcept {
        std::vector<TreeEntry> out;
        std::string root(dir);
        while (root.size() > 1 && root.back() == '/') {
            root.pop_back();
        }
        optional<error> failed;
        auto walked = io::walk_dir(string(root), [&](const io::directory_entry& d, const optional<io::error>& e) noexcept {
            if (e) {
                failed = no_place(*e);
                return io::walk_action::stop;
            }
            if (d.type != io::file_type::directory && d.type != io::file_type::regular && d.type != io::file_type::symlink) {
                return io::walk_action::next;
            }
            auto info = d.info();
            if (!info) {
                failed = no_place(info.error());
                return io::walk_action::stop;
            }
            TreeEntry t;
            t.path = std::string(d.path.as_string_view());
            t.name = t.path.substr(root.size() + 1);
            t.type = d.type;
            t.mode = info->mode;
            t.modified = info->modified;
            t.size = d.type == io::file_type::regular ? info->size : 0;
            if (d.type == io::file_type::symlink) {
                auto target = io::read_link(d.path);
                if (!target) {
                    failed = no_place(target.error());
                    return io::walk_action::stop;
                }
                t.target = std::string(target->as_string_view());
            }
            out.push_back(std::move(t));
            return io::walk_action::next;
        });
        if (failed) {
            return unexpected(*failed);
        }
        if (!walked) {
            return unexpected(no_place(walked.error()));
        }
        return out;
    }

    void ArchiveLinks::hardlink(std::string_view name, std::string_view target) noexcept {
        _links.push_back(Link{clean(name), std::string(target), true});
        _held += heap_bytes(_links.back().name) + heap_bytes(_links.back().target);
    }

    void ArchiveLinks::symlink(std::string_view name, std::string_view target) noexcept {
        std::string n = clean(name);
        std::vector<std::string_view>& parts = _scratch_parts;
        if (sgcl::io::detail::beneath_parts(name, parts) && !parts.empty()) {
            size_t node = Root;
            for (auto p : parts) {
                node = _make_child(node, p);
            }
            _flags[node] |= Symlink;
            _any_symlink = true;
        }
        _links.push_back(Link{std::move(n), std::string(target), false});
        _held += heap_bytes(_links.back().name) + heap_bytes(_links.back().target);
    }

    void ArchiveLinks::name(std::string_view name, bool whole) noexcept {
        while (!name.empty() && name.back() == '/') {
            name.remove_suffix(1);
        }
        std::vector<size_t>& at = _scratch_nodes;
        at.clear();
        while (!name.empty()) {
            const auto slash = name.find('/');
            const std::string_view part = name.substr(0, slash);
            const bool more = slash != std::string_view::npos;
            name.remove_prefix(more ? slash + 1 : name.size());
            if (part.empty() || part == ".") {
                continue;
            }
            if (part == "..") {
                if (at.empty()) {
                    return;   // not local: refused by its own check
                }
                at.pop_back();
                continue;
            }
            if (!more && !whole) {
                break;        // the name itself: not gone through
            }
            const size_t node = _make_child(at.empty() ? Root : at.back(), part);
            _flags[node] |= GoneThrough;
            at.push_back(node);
        }
    }

    bool ArchiveLinks::named_through(std::string_view link) const noexcept {
        std::vector<std::string_view>& parts = _scratch_parts;
        if (!sgcl::io::detail::beneath_parts(link, parts) || parts.empty()) {
            return false;
        }
        size_t node = Root;
        for (auto p : parts) {
            node = _child(node, p);
            if (node == None) {
                return false;
            }
        }
        return (_flags[node] & GoneThrough) != 0;
    }

    bool ArchiveLinks::through_link(std::string_view name) const noexcept {
        while (!name.empty() && name.back() == '/') {
            name.remove_suffix(1);
        }
        return passes(name, false);
    }

    auto ArchiveLinks::escaping() const noexcept -> const std::string* {
        std::string joined;
        for (const auto& l : _links) {
            if (l.hard) {
                if (passes(l.target, true)) {
                    return &l.name;
                }
                continue;
            }
            const auto slash = l.name.rfind('/');
            joined.assign(l.name, 0, slash == std::string::npos ? 0 : slash + 1);
            joined += l.target;
            if (passes(joined, false)) {
                return &l.name;
            }
        }
        return nullptr;
    }

    auto ArchiveLinks::clean(std::string_view name) noexcept -> std::string {
        std::vector<std::string_view> parts;
        std::string out;
        if (!sgcl::io::detail::beneath_parts(name, parts)) {
            return std::string(name);   // not local: refused by its own check before it counts
        }
        for (auto p : parts) {
            if (!out.empty()) {
                out += '/';
            }
            out.append(p);
        }
        return out;
    }

    void ArchiveLinks::_key_of(size_t parent, std::string_view part) const noexcept {
        const uint64_t n = parent;
        _key.clear();
        for (int i = 0; i < 8; ++i) {
            _key += char(uint8_t(n >> (8 * i)));
        }
        _key.append(part);
    }

    size_t ArchiveLinks::_make_child(size_t parent, std::string_view part) noexcept {
        _key_of(parent, part);
        const auto [it, made] = _children.try_emplace(_key, _flags.size());
        if (made) {
            _flags.push_back(0);
            // a node of the map: its key and number, the link to the next
            // node and the hash kept beside them, and the key's own block
            _held += sizeof(std::pair<const std::string, size_t>) + 2 * sizeof(void*) + heap_bytes(it->first);
        }
        return it->second;
    }

    bool ArchiveLinks::passes(std::string_view path, bool whole) const noexcept {
        if (!_any_symlink) {
            return false;
        }
        std::vector<size_t>& at = _scratch_nodes;   // the node of each part so far, None past the tree
        at.clear();
        while (!path.empty()) {
            const auto slash = path.find('/');
            const std::string_view part = path.substr(0, slash);
            const bool more = slash != std::string_view::npos;
            path.remove_prefix(more ? slash + 1 : path.size());
            if (part.empty() || part == ".") {
                continue;
            }
            if (part == "..") {
                if (at.empty()) {
                    return true;
                }
                at.pop_back();
                continue;
            }
            const size_t parent = at.empty() ? Root : at.back();
            const size_t node = parent == None ? None : _child(parent, part);
            at.push_back(node);
            if ((more || whole) && node != None && (_flags[node] & Symlink)) {
                return true;
            }
        }
        return false;
    }

    const char* WrittenNames::_take(std::string_view name, Kind kind, std::string_view target) noexcept {
        while (name.size() > 1 && name.back() == '/') {
            name.remove_suffix(1);
        }
        if (_links.through_link(name)) {
            return "a name that goes through a symbolic link of the archive";
        }
        if (kind == Kind::symlink) {
            if (_links.named_through(name)) {
                return "a symbolic link that a path of the archive written before it goes through";
            }
            _links.symlink(name, std::string_view());
            // the target from the link's directory, through any link
            // written, the link itself among them
            const auto slash = name.rfind('/');
            _joined.assign(slash == std::string_view::npos ? std::string_view() : name.substr(0, slash + 1));
            _joined.append(target);
            if (_links.through_link(_joined)) {
                return "a link's target that goes through a symbolic link of the archive";
            }
            _links.name(_joined);
        } else if (kind == Kind::hardlink) {
            if (_links.reaches_link(target)) {
                return "a hard link's target that is or goes through a symbolic link of the archive";
            }
            _links.name(target, true);
        }
        _links.name(name);
        return nullptr;
    }

    auto TreeWriter::start(string_view directory) noexcept -> expected<void, error> {
        _root = std::string(directory);
        if (!_root.empty() && _root.back() != '/') {
            _root += '/';
        }
        if (auto made = io::mkdir_all(string(_root)); !made) {
            return unexpected(no_place(made.error()));
        }
        int fd;
        do {
            fd = ::open(_root.c_str(), sgcl::io::detail::BeneathDirectoryFlags & ~O_NOFOLLOW);   // the caller's path, followed as given
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            return _fail("open", "");
        }
        _dir.reset(fd);
        return {};
    }

    auto TreeWriter::directory(std::string_view name, io::permissions mode) noexcept -> expected<void, error> {
        if (_too_long(name)) {
            return _fail("mkdir", name);
        }
        std::vector<std::string_view>& parts = _parts;
        if (!sgcl::io::detail::beneath_parts(name, parts)) {
            return _insecure(name);
        }
        if (parts.empty()) {
            return {};   // the directory itself
        }
        const int parent = _parent(parts, parts.size() - 1);
        if (parent < 0) {
            return _fail("mkdir", name);
        }
        const std::string leaf(parts.back());
        const unsigned m = sgcl::io::detail::safe_mode(unsigned(mode), true);
        const bool new_one = ::mkdirat(parent, leaf.c_str(), mode_t(m ? m | 0700 : 0755)) == 0;
        if (!new_one && errno != EEXIST) {
            return _fail("mkdir", name);
        }
        // there already: a directory is taken as it is, anything else (a link among them) is not one
        sgcl::io::detail::UniqueFd made(sgcl::io::detail::beneath::openat_retry(parent, leaf.c_str(), sgcl::io::detail::BeneathDirectoryFlags));
        if (!made) {
            sgcl::io::detail::beneath::name_the_link(parent, leaf.c_str());
            return _fail("mkdir", name);
        }
        if (new_one && (m & S_ISVTX)) {
            _sticky(parent, leaf, made.get());
        }
        _keep(parts, parts.size(), std::move(made));   // what the archive lists next is in it
        return {};
    }

    auto TreeWriter::create(std::string_view name, io::permissions mode) noexcept -> expected<io::file, error> {
        if (_too_long(name)) {
            return _fail("create", name);
        }
        std::vector<std::string_view>& parts = _parts;
        if (!sgcl::io::detail::beneath_parts(name, parts)) {
            return _insecure(name);
        }
        if (parts.empty()) {
            errno = EISDIR;
            return _fail("create", name);
        }
        const int parent = _parent(parts, parts.size() - 1);
        if (parent < 0) {
            return _fail("create", name);
        }
        const std::string leaf(parts.back());
        const unsigned m = sgcl::io::detail::safe_mode(unsigned(mode), false);
        const int flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC;
        int fd = sgcl::io::detail::beneath::openat_retry(parent, leaf.c_str(), flags, mode_t(m ? m : 0644));
        if (fd < 0 && errno == EEXIST) {
            if (::unlinkat(parent, leaf.c_str(), 0) != 0 && errno != ENOENT) {
                if (errno == EPERM) {
                    // macOS's answer to unlink of a directory; Linux's
                    // for a sticky directory or an immutable file, kept
                    struct ::stat st;
                    if (::fstatat(parent, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode)) {
                        errno = EISDIR;
                    } else {
                        errno = EPERM;
                    }
                }
                return _fail("create", name);
            }
            fd = sgcl::io::detail::beneath::openat_retry(parent, leaf.c_str(), flags, mode_t(m ? m : 0644));
        }
        if (fd < 0) {
            return _fail("create", name);
        }
        return io::from_fd(fd, string(_root + std::string(name)));
    }

    void TreeWriter::set_modified(const io::file& f, const time::datetime& t) noexcept {
        const io::file_time ft(t.to_sys());
        const auto secs = std::chrono::floor<std::chrono::seconds>(ft.time_since_epoch());
        struct timespec times[2];
        times[0].tv_sec = 0;
        times[0].tv_nsec = UTIME_OMIT;
        times[1].tv_sec = static_cast<time_t>(secs.count());
        times[1].tv_nsec = static_cast<long>((ft.time_since_epoch() - secs).count());
        (void)::futimens(f.fd(), times);
    }

    void TreeWriter::symlink(std::string_view name, std::string_view target) noexcept {
        _links.symlink(name, target);
    }

    auto TreeWriter::finish() noexcept -> expected<void, error> {
        if (const std::string* bad = _links.escaping()) {
            return unexpected(no_place(errc::insecure_path, string("a link's target goes through a symbolic link of the archive: " + *bad)));
        }
        std::vector<std::string_view>& parts = _parts;
        std::vector<std::string_view> target_parts;
        for (const auto& l : _links.all()) {
            if (_too_long(l.name)) {
                return _fail("link", l.name);
            }
            if (!sgcl::io::detail::beneath_parts(l.name, parts)) {
                return _insecure(l.name);
            }
            if (parts.empty()) {
                errno = EEXIST;
                return _fail("link", l.name);
            }
            // the link's directory made first: the walk refuses a link in it, so the resolution below starts from real directories
            const int parent = _parent(parts, parts.size() - 1);
            if (parent < 0) {
                return _fail("link", l.name);
            }
            if (!l.hard && !sgcl::io::detail::link_resolves_beneath_at(parent, parts.size() - 1, l.target)) {
                return unexpected(no_place(errc::insecure_path, string("a link's target leaves the directory: " + l.name)));
            }
            const std::string leaf(parts.back());
            if (l.hard) {
                if (_too_long(l.target)) {
                    return _fail("link", l.target);
                }
                if (!sgcl::io::detail::beneath_parts(l.target, target_parts) || target_parts.empty()) {
                    return _insecure(l.target);
                }
                sgcl::io::detail::UniqueFd from(sgcl::io::detail::open_parts_beneath(_dir.get(), target_parts, target_parts.size() - 1, false));
                if (!from) {
                    return _fail("link", l.target);
                }
                const std::string from_leaf(target_parts.back());
                struct ::stat st;
                if (::fstatat(from.get(), from_leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
                    return _fail("link", l.target);
                }
                if (S_ISLNK(st.st_mode)) {
                    return _insecure(l.name);   // a hard link to a symbolic link: its text read from another directory
                }
                struct ::stat there;
                if (::fstatat(parent, leaf.c_str(), &there, AT_SYMLINK_NOFOLLOW) == 0 && there.st_dev == st.st_dev && there.st_ino == st.st_ino) {
                    continue;   // the same file already (a link to itself, or the name in another case): nothing to unlink
                }
                _replace(parent, leaf);
                if (::linkat(from.get(), from_leaf.c_str(), parent, leaf.c_str(), 0) != 0) {
                    return _fail("link", l.name);
                }
                continue;
            }
            // a symbolic link there already is never replaced by another
            // one: a link checked before may go through it, and would be
            // turned where the new one points (sub/ and a -> "sub", then
            // t -> "a/..", then a -> "."; or one name in other bytes,
            // case or Unicode normalization). The same text is the same
            // link: a second extraction of one archive
            struct ::stat there;
            if (::fstatat(parent, leaf.c_str(), &there, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(there.st_mode)) {
                char text[4096];
                const ssize_t n = ::readlinkat(parent, leaf.c_str(), text, sizeof text);
                if (n >= 0 && std::string_view(text, size_t(n)) == l.target) {
                    continue;
                }
                return unexpected(no_place(errc::insecure_path, string("a symbolic link there already would be replaced by another: " + l.name)));
            }
            _replace(parent, leaf);
            if (::symlinkat(l.target.c_str(), parent, leaf.c_str()) != 0) {
                return _fail("symlink", l.name);
            }
        }
        return {};
    }

    bool TreeWriter::_too_long(std::string_view name) noexcept {
        if (name.size() < NameMax) {
            return false;
        }
        errno = ENAMETOOLONG;
        return true;
    }

    int TreeWriter::_parent(const std::vector<std::string_view>& parts, size_t count) noexcept {
        _key.clear();
        size_t kept_length = size_t(-1);   // the length of the key's first _kept_depth parts
        for (size_t i = 0; i < count; ++i) {
            if (i == _kept_depth) {
                kept_length = _key.size();
            }
            if (i) {
                _key += '/';
            }
            _key.append(parts[i]);
        }
        if (count == _kept_depth) {
            kept_length = _key.size();
        }
        // the kept directory's parts are the first ones: one comparison
        // (no part is empty or holds a '/', so equal text is equal parts)
        if (_kept && kept_length == _kept_name.size() && _key.compare(0, kept_length, _kept_name) == 0) {
            if (count == _kept_depth) {
                return _kept.get();
            }
            return _hold(sgcl::io::detail::open_parts_from(_kept.get(), parts, _kept_depth, count, true), count);
        }
        return _hold(sgcl::io::detail::open_parts_from(_dir.get(), parts, 0, count, true), count);
    }

    int TreeWriter::_hold(int fd, size_t depth) noexcept {
        if (fd < 0) {
            _kept.reset();   // errno kept
            _kept_name.clear();
            _kept_depth = 0;
            return -1;
        }
        _kept.reset(fd);
        std::swap(_kept_name, _key);
        _kept_depth = depth;
        return fd;
    }

    void TreeWriter::_keep(const std::vector<std::string_view>& parts, size_t count, sgcl::io::detail::UniqueFd&& fd) noexcept {
        _key.clear();
        for (size_t i = 0; i < count; ++i) {
            if (i) {
                _key += '/';
            }
            _key.append(parts[i]);
        }
        _hold(fd.release(), count);
    }

    void TreeWriter::_sticky(int parent, const std::string& leaf, int dir) noexcept {
        struct ::stat st;
        if (::fstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || (st.st_mode & S_ISVTX)) {
            return;
        }
        const mode_t mode = mode_t((st.st_mode & 0777) | S_ISVTX);
        if (::fchmod(dir, mode) != 0) {
            (void)::fchmodat(parent, leaf.c_str(), mode, AT_SYMLINK_NOFOLLOW);
        }
    }

    auto TreeWriter::_fail(const char* op, std::string_view name) const noexcept -> unexpected<error> {
        const int e = errno;
        if (e == ELOOP) {
            return unexpected(no_place(errc::insecure_path, string("an entry's path goes through a symbolic link: " + std::string(name))));
        }
        return unexpected(no_place(io::error(error_code(e, std::system_category()), string(op), string(_root + std::string(name)))));
    }
}

namespace sgcl::inline v1::compress::detail {
    size_t ArchiveLinks::_child(size_t parent, std::string_view part) const noexcept {
        _key_of(parent, part);
        const auto it = _children.find(_key);
        return it == _children.end() ? None : it->second;
    }
}
