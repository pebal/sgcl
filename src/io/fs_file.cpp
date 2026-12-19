//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/fs_file.h and of its states (src/io/fs_file_state.h)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/virtual_fs.h>
#include <src/io/fs_file_state.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/io/detail/bind.h>   // held

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace sgcl::inline v1::io {
    namespace {
        // The state held by the task's frame while the call waits (the
        // handle may go meanwhile), the slice by value
        async::task<expected<size_t, error>> co_read_at(tracked_ptr<detail::FsFileState> s, slice<byte> buffer, uint64_t offset) noexcept {
            co_return co_await s->async_read_at(buffer, offset);
        }

        async::task<expected<size_t, error>> co_write_at(tracked_ptr<detail::FsFileState> s, slice<const byte> data, uint64_t offset) noexcept {
            co_return co_await s->async_write_at(data, offset);
        }
    }

    auto fs_file::read_at(span<byte> buffer, uint64_t offset) const -> expected<size_t, error> {
        return _held()->read_at(buffer, offset);
    }

    auto fs_file::write_at(span<const byte> data, uint64_t offset) const -> expected<size_t, error> {
        return _held()->write_at(data, offset);
    }

    auto fs_file::async_read_at(const slice<byte>& buffer, uint64_t offset) const -> async::task<expected<size_t, error>> {
        return co_read_at(_held(), buffer, offset);
    }

    auto fs_file::async_write_at(const slice<const byte>& data, uint64_t offset) const -> async::task<expected<size_t, error>> {
        return co_write_at(_held(), data, offset);
    }

    auto fs_file::stat() const -> expected<file_info, error> {
        return _held()->stat();
    }

    auto fs_file::stream_size() const -> expected<uint64_t, error> {
        auto s = stat();
        if (!s) {
            return detail::fail(s);
        }
        return s->size;
    }

    auto fs_file::set_info(const info_change& c) const -> expected<void, error> {
        return _held()->set_info(c);
    }

    auto fs_file::sync() const -> expected<void, error> {
        return _held()->sync();
    }

    auto fs_file::close() const -> expected<void, error> {
        return _held()->close();
    }

    auto fs_file::_held() const -> const tracked_ptr<detail::FsFileState>& {
        return detail::held(_s, "io::fs_file");
    }
}

namespace sgcl::inline v1::io::detail {
    namespace {
        unexpected<error> bad(const char* op, const string& name) noexcept {
            return fs_fail(std::errc::bad_file_descriptor, op, name);
        }

        // The times of a change as timespecs (UTIME_OMIT for one not given)
        void times_of(const info_change& c, struct timespec (&ts)[2]) noexcept {
            auto set = [](const optional<file_time>& t, struct timespec& out) {
                if (!t) {
                    out.tv_sec = 0;
                    out.tv_nsec = UTIME_OMIT;
                    return;
                }
                const int64_t ns = t->time_since_epoch().count();
                int64_t s = ns / 1000000000;
                int64_t r = ns % 1000000000;
                if (r < 0) {
                    r += 1000000000;
                    --s;
                }
                out.tv_sec = time_t(s);
                out.tv_nsec = long(r);
            };
            set(c.accessed, ts[0]);
            set(c.modified, ts[1]);
        }
    }

    // --- the base: blocking calls answered in the task -----------------------

    async::task<expected<size_t, error>> FsFileState::async_read_at(slice<byte> buffer, uint64_t offset) noexcept {
        co_return read_at(buffer, offset);
    }

    async::task<expected<size_t, error>> FsFileState::async_write_at(slice<const byte> data, uint64_t offset) noexcept {
        co_return write_at(data, offset);
    }

    // --- a file of the disk ---------------------------------------------------

    auto DiskFsFile::read_at(span<byte> buffer, uint64_t offset) -> expected<size_t, error> {
        if (file.is_closed()) {
            return bad("read_at", name);
        }
        auto r = file.read_at(buffer, offset);
        if (!r) {
            return fail(error(r.error().code(), "read_at", name));
        }
        return r;
    }

    auto DiskFsFile::write_at(span<const byte> data, uint64_t offset) -> expected<size_t, error> {
        if (file.is_closed()) {
            return bad("write_at", name);
        }
        size_t done = 0;
        while (done < data.size()) {
            const span<const byte> rest = data.subspan(done);
            auto r = append ? file.write(rest) : file.write_at(rest, offset + done);
            if (!r) {
                return fail(error(r.error().code(), "write_at", name));
            }
            if (*r == 0) {
                return fs_fail(std::errc::no_space_on_device, "write_at", name);
            }
            done += *r;
        }
        return done;
    }

    async::task<expected<size_t, error>> DiskFsFile::async_read_at(slice<byte> buffer, uint64_t offset) noexcept {
        if (file.is_closed()) {
            co_return bad("read_at", name);
        }
        auto r = co_await file.async_read_at(buffer, offset);
        if (!r) {
            co_return fail(error(r.error().code(), "read_at", name));
        }
        co_return r;
    }

    async::task<expected<size_t, error>> DiskFsFile::async_write_at(slice<const byte> data, uint64_t offset) noexcept {
        if (file.is_closed()) {
            co_return bad("write_at", name);
        }
        size_t done = 0;
        while (done < data.size()) {
            const slice<const byte> rest = data.subspan(done);
            auto r = append ? co_await file.async_write(rest) : co_await file.async_write_at(rest, offset + done);
            if (!r) {
                co_return fail(error(r.error().code(), "write_at", name));
            }
            if (*r == 0) {
                co_return fs_fail(std::errc::no_space_on_device, "write_at", name);
            }
            done += *r;
        }
        co_return done;
    }

    auto DiskFsFile::stat() -> expected<file_info, error> {
        if (file.is_closed()) {
            return bad("stat", name);
        }
        auto s = file.stat();
        if (!s) {
            return fail(error(s.error().code(), "stat", name));
        }
        s->name = name.as_string_view() == "." ? string(".") : string(io::path::base(name));
        return s;
    }

    auto DiskFsFile::set_info(const info_change& c) -> expected<void, error> {
        if (file.is_closed()) {
            return bad("set_info", name);
        }
        const int fd = file.fd();
        if (c.size && ::ftruncate(fd, off_t(*c.size)) != 0) {
            return fail(last_error("set_info", name));
        }
        if (c.mode && ::fchmod(fd, mode_t(unsigned(*c.mode) & 07777)) != 0) {
            return fail(last_error("set_info", name));
        }
        if ((c.uid || c.gid) && ::fchown(fd, c.uid ? uid_t(*c.uid) : uid_t(-1), c.gid ? gid_t(*c.gid) : gid_t(-1)) != 0) {
            return fail(last_error("set_info", name));
        }
        if (c.accessed || c.modified) {
            struct timespec ts[2];
            times_of(c, ts);
            if (::futimens(fd, ts) != 0) {
                return fail(last_error("set_info", name));
            }
        }
        return {};
    }

    auto DiskFsFile::sync() -> expected<void, error> {
        if (file.is_closed()) {
            return bad("sync", name);
        }
        auto r = file.sync();
        if (!r) {
            return fail(error(r.error().code(), "sync", name));
        }
        return {};
    }

    auto DiskFsFile::close() -> expected<void, error> {
        if (file.is_closed()) {
            return {};
        }
        auto r = file.close();
        if (!r && !file.is_closed()) {
            return fail(error(r.error().code(), "close", name));
        }
        return {};
    }

    // --- a node of a tree in memory --------------------------------------------

    void memory_unlink(MemoryTree& t, MemoryNode& n) noexcept {
        if (t.nodes > 1) {
            --t.nodes;
        }
        if (n.links > 0) {
            --n.links;
        }
        if (n.links == 0 && n.handles == 0) {
            t.bytes -= std::min<uint64_t>(t.bytes, n.data.size() + n.target.size());   // a file's bytes, a link's target
        }
    }

    int memory_resize(MemoryTree& t, MemoryNode& n, uint64_t size) {
        const uint64_t was = n.data.size();
        if (size > t.max_file || size > uint64_t(SIZE_MAX / 2)) {
            return EFBIG;
        }
        const bool counted = n.links > 0 || n.handles > 0;
        if (size > was && counted && size - was > t.max_bytes - std::min(t.bytes, t.max_bytes)) {
            return ENOSPC;
        }
        if (n.shared) {
            // a reader of open() holds the bytes: new ones, the old left to it
            vector<byte> fresh;
            fresh.reserve(size_t(size));
            const size_t keep = size_t(std::min(was, size));
            sgcl::detail::VectorOverwrite::resize(fresh, keep);
            if (keep) {
                sgcl::detail::copy_bytes(fresh.data(), n.data.data(), keep);
            }
            fresh.resize(size_t(size));
            n.data = std::move(fresh);
            n.shared = false;
        } else if (size > was) {
            if (size > n.data.capacity()) {
                // doubling for writes in sequence (n writes: O(n) bytes
                // copied), never past what the file may still grow to (its
                // limit, the tree's bytes left) or what is asked when that
                // is more
                const uint64_t twice = uint64_t(n.data.capacity()) * 2;
                const uint64_t room = t.max_bytes - std::min(t.bytes, t.max_bytes);
                const uint64_t may = std::min(t.max_file, was > UINT64_MAX - room ? UINT64_MAX : was + room);
                n.data.reserve(size_t(std::max(size, std::min(twice, may))));
            }
            n.data.resize(size_t(size));
        } else if (size < was) {
            n.data.resize(size_t(size));
            if (size < n.data.capacity() / 4) {
                n.data.shrink_to_fit();   // the room given back with the bytes
            }
        }
        if (counted) {
            t.bytes = t.bytes - std::min(t.bytes, was) + size;
        }
        return 0;
    }

    auto MemoryFsFile::read_at(span<byte> buffer, uint64_t offset) -> expected<size_t, error> {
        std::lock_guard g(tree->lock);
        if (closed || !readable) {
            return bad("read_at", name);
        }
        const auto& d = node->data;
        const size_t got = offset >= d.size() ? 0 : std::min<size_t>(buffer.size(), d.size() - size_t(offset));
        if (got) {
            sgcl::detail::copy_bytes(buffer.data(), d.data() + offset, got);
        }
        node->accessed = MemoryTree::now();
        return got;
    }

    auto MemoryFsFile::write_at(span<const byte> data, uint64_t offset) -> expected<size_t, error> {
        std::lock_guard g(tree->lock);
        if (closed || !writable) {
            return bad("write_at", name);
        }
        if (append) {
            offset = node->data.size();
        }
        const uint64_t n = data.size();
        if (offset > UINT64_MAX - n) {
            return fs_fail(std::errc::file_too_large, "write_at", name);
        }
        const uint64_t end = offset + n;
        if (end > node->data.size() || (node->shared && n)) {
            if (int e = memory_resize(*tree, *node, std::max<uint64_t>(end, node->data.size())); e) {
                return fail(error(error_code(e, std::generic_category()), "write_at", name));
            }
        }
        if (n) {
            sgcl::detail::copy_bytes(node->data.data() + offset, data.data(), size_t(n));
        }
        node->modified = MemoryTree::now();
        return size_t(n);
    }

    auto MemoryFsFile::stat() -> expected<file_info, error> {
        std::lock_guard g(tree->lock);
        if (closed) {
            return bad("stat", name);
        }
        return MemoryTree::info_of(name, *node);
    }

    int memory_set(MemoryTree& t, MemoryNode& n, const info_change& c) {
        if (c.size) {
            if (n.directory || n.symlink) {
                return n.directory ? EISDIR : EINVAL;
            }
            if (int e = memory_resize(t, n, *c.size); e) {
                return e;
            }
            n.modified = MemoryTree::now();
        }
        if (c.mode) {
            n.mode = permissions(unsigned(*c.mode) & 07777);
        }
        if (c.uid) {
            n.uid = *c.uid;
        }
        if (c.gid) {
            n.gid = *c.gid;
        }
        if (c.accessed) {
            n.accessed = *c.accessed;
        }
        if (c.modified) {
            n.modified = *c.modified;
        }
        return 0;
    }

    auto MemoryFsFile::set_info(const info_change& c) -> expected<void, error> {
        std::lock_guard g(tree->lock);
        if (closed) {
            return bad("set_info", name);
        }
        if (c.size && !writable) {
            return fs_fail(std::errc::bad_file_descriptor, "set_info", name);   // ftruncate of a file not open to write
        }
        if (int e = memory_set(*tree, *node, c); e) {
            return fail(error(error_code(e, std::generic_category()), "set_info", name));
        }
        return {};
    }

    auto MemoryFsFile::sync() -> expected<void, error> {
        std::lock_guard g(tree->lock);
        if (closed) {
            return bad("sync", name);
        }
        return {};
    }

    auto MemoryFsFile::close() -> expected<void, error> {
        std::lock_guard g(tree->lock);
        if (closed) {
            return {};
        }
        closed = true;
        if (node->handles > 0) {
            --node->handles;
        }
        if (node->links == 0 && node->handles == 0) {
            tree->bytes -= std::min<uint64_t>(tree->bytes, node->data.size());   // the last of a removed file
        }
        return {};
    }

    // --- bytes ------------------------------------------------------------------

    auto BytesFsFile::read_at(span<byte> buffer, uint64_t offset) -> expected<size_t, error> {
        if (closed.load(std::memory_order_acquire)) {
            return bad("read_at", name);
        }
        const size_t got = offset >= bytes.size() ? 0 : std::min<size_t>(buffer.size(), bytes.size() - size_t(offset));
        if (got) {
            sgcl::detail::copy_bytes(buffer.data(), bytes.data() + offset, got);
        }
        return got;
    }

    auto BytesFsFile::write_at(span<const byte>, uint64_t) -> expected<size_t, error> {
        return bad("write_at", name);   // opened to read
    }

    auto BytesFsFile::stat() -> expected<file_info, error> {
        if (closed.load(std::memory_order_acquire)) {
            return bad("stat", name);
        }
        file_info i;
        i.name = name.as_string_view() == "." ? string(".") : string(io::path::base(name));
        i.size = bytes.size();
        i.type = file_type::regular;
        i.mode = permissions(0444);
        i.links = 1;
        return i;
    }

    auto BytesFsFile::set_info(const info_change&) -> expected<void, error> {
        return fs_fail(std::errc::read_only_file_system, "set_info", name);
    }

    auto BytesFsFile::sync() -> expected<void, error> {
        if (closed.load(std::memory_order_acquire)) {
            return bad("sync", name);
        }
        return {};
    }

    auto BytesFsFile::close() -> expected<void, error> {
        closed.store(true, std::memory_order_release);
        return {};
    }

    expected<fs_file, error> fs_file_of_bytes(expected<vector<byte>, error> bytes, const string& name, const open_mode& m) {
        (void)m;
        if (!bytes) {
            return fail(error(bytes.error().code(), "open_file", name));
        }
        return FsFileAccess::make(tracked_ptr<FsFileState>(make_tracked<BytesFsFile>(std::move(*bytes), name)));
    }
}
