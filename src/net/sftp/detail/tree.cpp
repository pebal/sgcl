//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/sftp/detail/tree.h
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/sftp/types.h>
#include <src/net/sftp/detail/protocol.h>
#include <src/net/sftp/detail/tree.h>
#include <src/io/detail/fs_server.h>
#include <src/net/ssh/detail/wire.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace sgcl::inline v1::net::sftp::detail {
    namespace {
        // A path of the protocols ("" the root) as io names it ("." the root)
        string io_name(const std::string& rel) {
            return rel.empty() ? string(".") : string(rel);
        }

        // A file's time as SFTP version 3 carries it (draft-ietf-secsh-
        // filexfer-02 §5: uint32 seconds since 1970-01-01), floored to the
        // second; false for a time it cannot carry, before 1970-01-01 or
        // after 2106-02-07T06:28:15Z (module review X3: clamped silently
        // before; the client refuses such a time to send, DESIGN 1007 D2)
        bool seconds_of(const io::file_time& t, uint32_t& out) noexcept {
            const int64_t s = std::chrono::floor<std::chrono::seconds>(t.time_since_epoch()).count();
            if (s < 0 || s > int64_t(UINT32_MAX)) {
                return false;
            }
            out = uint32_t(s);
            return true;
        }

        io::info_change change_of(const Attrs& a) {
            io::info_change c;
            if (a.flags & AttrSize) {
                c.size = a.size;
            }
            if (a.flags & AttrPermissions) {
                c.mode = io::permissions(a.permissions & 07777);
            }
            if (a.flags & AttrUidGid) {
                c.uid = a.uid;
                c.gid = a.gid;
            }
            if (a.flags & AttrAcModTime) {
                c.accessed = io::file_time(std::chrono::seconds(a.atime));
                c.modified = io::file_time(std::chrono::seconds(a.mtime));
            }
            return c;
        }
    }

    Attrs attrs_of_info(const io::file_info& i) noexcept {
        Attrs a;
        a.flags = AttrSize | AttrUidGid | AttrPermissions;
        a.size = i.size;
        a.uid = i.uid;
        a.gid = i.gid;
        a.permissions = mode_of_type(i.type) | (unsigned(i.mode) & 07777);
        // the two times share one flag (ACMODTIME): an entry with a time
        // that version 3 cannot carry goes out without both, never with a
        // value it does not have (OpenSSH's sftp-server sends the time's
        // low 32 bits)
        if (seconds_of(i.accessed, a.atime) && seconds_of(i.modified, a.mtime)) {
            a.flags |= AttrAcModTime;
        } else {
            a.atime = 0;
            a.mtime = 0;
        }
        return a;
    }

    int errno_of(const io::error& e) noexcept {
        const error_code c = e.code();
        if (c.category() == std::generic_category() || c.category() == std::system_category()) {
            return c.value() ? c.value() : EIO;
        }
        if (c == io::make_error_code(io::errc::insecure_path)) {
            return ELOOP;   // a link put on the way meanwhile, as an openat with O_NOFOLLOW answers it
        }
        if (c == io::make_error_code(io::errc::invalid_path)) {
            return EINVAL;
        }
        return EIO;
    }

    Tree::Tree(const io::fs& fs)
    : _fs(io::detail::strict_fs(fs)) {
    }

    const io::fs_file* Tree::_file(int handle) const noexcept {
        auto it = _files.find(handle);
        return it == _files.end() ? nullptr : &it->second;
    }

    int Tree::lstat(const std::string& rel, Attrs& out) {
        ++_lstats;
        auto s = _fs.lstat(io_name(rel));
        if (!s) {
            return errno_of(s.error());
        }
        out = attrs_of_info(*s);
        return 0;
    }

    int Tree::readlink(const std::string& rel, std::string& out) {
        auto r = _fs.read_link(io_name(rel));
        if (!r) {
            return errno_of(r.error());
        }
        out.assign(r->data(), r->size());
        return 0;
    }

    int Tree::open(const std::string& rel, uint32_t pflags, uint32_t mode, int& handle) {
        io::open_mode m;
        m.read = (pflags & FxfRead) != 0;
        m.write = (pflags & FxfWrite) != 0;
        m.append = (pflags & FxfAppend) != 0;
        m.create = (pflags & FxfCreat) != 0;
        m.truncate = (pflags & FxfTrunc) != 0;
        m.exclusive = (pflags & FxfExcl) != 0;
        m.mode = io::permissions(mode & 07777);
        auto f = _fs.open_file(io_name(rel), m);
        if (!f) {
            return errno_of(f.error());
        }
        // a number not in use, 1 again after INT_MAX (a session's handles
        // open and close without end)
        while (_files.find(_next) != _files.end()) {
            _next = _next == INT_MAX ? 1 : _next + 1;
        }
        handle = _next;
        _next = _next == INT_MAX ? 1 : _next + 1;
        _files.insert_or_assign(handle, *f);
        return 0;
    }

    int Tree::read(int handle, uint64_t offset, uint8_t* buf, size_t n, size_t& got) {
        const io::fs_file* f = _file(handle);
        if (!f) {
            return EBADF;
        }
        auto r = f->read_at(ssh::detail::mutable_bytes_of(buf, n), offset);
        if (!r) {
            return errno_of(r.error());
        }
        got = *r;
        return 0;
    }

    int Tree::write(int handle, uint64_t offset, const uint8_t* data, size_t n) {
        const io::fs_file* f = _file(handle);
        if (!f) {
            return EBADF;
        }
        auto r = f->write_at(ssh::detail::bytes_of(data, n), offset);
        return r ? 0 : errno_of(r.error());
    }

    int Tree::fstat(int handle, Attrs& out) {
        const io::fs_file* f = _file(handle);
        if (!f) {
            return EBADF;
        }
        auto s = f->stat();
        if (!s) {
            return errno_of(s.error());
        }
        out = attrs_of_info(*s);
        return 0;
    }

    int Tree::fsetstat(int handle, const Attrs& a) {
        const io::fs_file* f = _file(handle);
        if (!f) {
            return EBADF;
        }
        auto r = f->set_info(change_of(a));
        return r ? 0 : errno_of(r.error());
    }

    int Tree::fsync(int handle) {
        const io::fs_file* f = _file(handle);
        if (!f) {
            return EBADF;
        }
        auto r = f->sync();
        return r ? 0 : errno_of(r.error());
    }

    void Tree::close(int handle) {
        auto it = _files.find(handle);
        if (it != _files.end()) {
            (void)it->second.close();
            _files.erase(it);
        }
    }

    void Tree::close_all() noexcept {
        for (auto& [h, f] : _files) {
            (void)f.close();
        }
        _files.clear();
    }

    int Tree::list(const std::string& rel, std::vector<DirEntry>& out) {
        const string dir = io_name(rel);
        auto entries = _fs.read_dir(dir);
        if (!entries) {
            return errno_of(entries.error());
        }
        out.reserve(out.size() + entries->size());
        for (const io::directory_entry& e : *entries) {
            auto s = _fs.lstat(e.path);
            if (!s) {
                continue;   // gone meanwhile
            }
            out.push_back(DirEntry{std::string(e.name.as_string_view()), attrs_of_info(*s)});
        }
        return 0;
    }

    int Tree::names(const std::string& rel, std::string& out, size_t& count) {
        count = 0;
        auto entries = _fs.read_dir(io_name(rel));
        if (!entries) {
            return errno_of(entries.error());
        }
        size_t bytes = 0;
        for (const io::directory_entry& e : *entries) {
            bytes += e.name.size() + 1;
        }
        out.reserve(out.size() + bytes);
        for (const io::directory_entry& e : *entries) {
            out.append(e.name.as_string_view());
            out.push_back('\0');
        }
        count = entries->size();
        return 0;
    }

    int Tree::setstat(const std::string& rel, const Attrs& a, bool follow) {
        auto r = _fs.set_info(io_name(rel), change_of(a), follow);
        return r ? 0 : errno_of(r.error());
    }

    int Tree::remove(const std::string& rel) {
        if (rel.empty()) {
            return EPERM;
        }
        auto s = _fs.lstat(io_name(rel));
        if (!s) {
            return errno_of(s.error());
        }
        if (s->is_directory()) {
            return EISDIR;
        }
        auto r = _fs.remove(io_name(rel));
        return r ? 0 : errno_of(r.error());
    }

    int Tree::mkdir(const std::string& rel, uint32_t mode) {
        if (rel.empty()) {
            return EEXIST;   // the root is there
        }
        auto r = _fs.mkdir(io_name(rel), io::permissions(mode & 07777));
        return r ? 0 : errno_of(r.error());
    }

    int Tree::rmdir(const std::string& rel) {
        if (rel.empty()) {
            return EPERM;   // the root itself
        }
        auto s = _fs.lstat(io_name(rel));
        if (!s) {
            return errno_of(s.error());
        }
        if (!s->is_directory()) {
            return ENOTDIR;
        }
        auto r = _fs.remove(io_name(rel));
        return r ? 0 : errno_of(r.error());
    }

    int Tree::rename(const std::string& from, const std::string& to, bool replace) {
        if (from.empty() || to.empty()) {
            return EPERM;
        }
        auto r = _fs.rename(io_name(from), io_name(to), replace);
        return r ? 0 : errno_of(r.error());
    }

    int Tree::symlink(const std::string& target, const std::string& link) {
        if (link.empty()) {
            return EEXIST;
        }
        auto r = _fs.symlink(string(target), io_name(link));
        return r ? 0 : errno_of(r.error());
    }

    int Tree::link(const std::string& from, const std::string& to) {
        if (from.empty()) {
            return EPERM;
        }
        if (to.empty()) {
            return EEXIST;
        }
        auto r = _fs.link(io_name(from), io_name(to));
        return r ? 0 : errno_of(r.error());
    }

    int Tree::statvfs(const std::string& rel, file_system_info& out) {
        auto d = _fs.space(io_name(rel));
        if (!d) {
            return errno_of(d.error());
        }
        // io's space in bytes, as statvfs's blocks of 4 KiB (the counts of
        // files and the flags are not io's: zero)
        constexpr uint64_t Block = 4096;
        out = file_system_info{};
        out.block_size = Block;
        out.fragment_size = Block;
        out.blocks = d->total / Block;
        out.blocks_free = (d->total - std::min(d->used, d->total)) / Block;
        out.blocks_available = d->available / Block;
        out.max_name_length = 255;
        return 0;
    }

    int resolve(Tree& t, std::string_view path, std::string_view home, bool follow_last, std::string& rel) {
        if (path.find('\0') != std::string_view::npos || path.size() > MaxResolved) {
            return EINVAL;
        }
        std::string full;
        if ((path.empty() || path[0] != '/') && home.find_first_not_of('/') != std::string_view::npos) {
            full.reserve(home.size() + 1 + path.size());
            full.append(home).append(1, '/');
        }
        full.append(path);
        auto r = t.fs().resolve(string(full), follow_last);
        if (!r) {
            return errno_of(r.error());
        }
        if (r->as_string_view() == ".") {
            rel.clear();
        } else {
            rel.assign(r->data(), r->size());
        }
        return 0;
    }
}
