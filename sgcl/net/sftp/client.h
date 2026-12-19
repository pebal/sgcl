//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/sftp/types.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/ssh/client.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/seeker.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/stream.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

// An SFTP client (version 3 with OpenSSH's extensions) over an SSH
// connection's "sftp" subsystem, in the manner of the io module: files
// opened, read, written and seeked as io streams, stat, the directory
// listings, the changes of the file system; and whole files in one call
// (read_file, write_file, upload, download) with many requests in flight,
// as OpenSSH's sftp sends them.
//
//   auto fs = net::sftp::client::connect("host:22", {.user = "me"});
//   fs->upload("report.pdf", "/incoming/report.pdf");
namespace sgcl::inline v1::net::sftp {
    class client;
    class file;

    namespace detail {

        // An SFTP session: its streams, the requests waiting for their
        // answers by id, what the server's VERSION and limits said
        class SftpConn;   // src/net/sftp/client_state.h (the library's alone)

        SGCL_API async::task<expected<Bytes, io::error>> co_call(tracked_ptr<SftpConn> c, uint8_t type, Bytes fields) noexcept;

        // An answer that should be a STATUS OK
        SGCL_API expected<void, io::error> expect_ok(const expected<Bytes, io::error>& reply, const char* op, std::string_view path);

        SGCL_INLINE_HOT Bytes fields() {
            return Bytes();
        }

        SGCL_API Bytes path_fields(std::string_view p);

        // The answer of a request that names one entry (REALPATH, READLINK,
        // expand-path, home-directory): its name
        SGCL_API expected<string, io::error> one_name(const expected<Bytes, io::error>& reply, const char* op, std::string_view path);

        struct FileState;   // src/net/sftp/client_state.h (the library's alone)

        // The times of attributes a client sets, as SFTP version 3 carries
        // them (draft-ietf-secsh-filexfer-02 §5: uint32 seconds since 1970):
        // a time before 1970-01-01T00:00:00Z or from 2106-02-07T06:28:16Z on
        // is std::invalid_argument naming `who`, before anything is sent
        // (module review D2: it wrapped modulo 2^32)
        SGCL_API void check_times(const attributes& a, const char* who);

        struct ClientAccess;
        struct FileAccess;
    }

    // A file open on the server: a handle of one word over its SFTP handle,
    // read and written as an io stream from its position, or at offsets.
    // close() lets the server's handle go; a file not closed holds it until
    // the connection ends
    class file final
    : public io::mixin::reader<file>
    , public io::mixin::seeker<file>
    , public io::mixin::writer<file> {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader, io::family::reader_at, io::family::seeker, io::family::writer, io::family::writer_at>;

        using io::mixin::writer<file>::write;
        using io::mixin::writer<file>::async_write;

        // No file: operator bool is false; every other operation throws
        // std::logic_error at the call, an async form before a task is made
        // (DESIGN 782)
        file() noexcept = default;

        // Up to buffer.size() bytes from the position (one request, at most
        // the server's largest read), 0 at the end
        // `read(...)` on this thread, `co_await async_read(...)` in a task
        expected<size_t, io::error> read(span<byte> buffer) const {
            return _co_read_lent(_get(), buffer, true, 0).wait();
        }

        async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) const {
            return _co_read(_get(), buffer, true, 0);
        }

        // All of data at the position, which moves past it (in requests of
        // the server's largest write, all in flight at once)
        // `write(...)` on this thread, `co_await async_write(...)` in a task
        expected<size_t, io::error> write(span<const byte> data) const {
            return _co_write_lent(_get(), data, true, 0).wait();
        }

        async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const {
            return _co_write(_get(), data, true, 0);
        }

        // At an offset, the position untouched
        // `read_at(...)` on this thread, `co_await async_read_at(...)` in a task
        expected<size_t, io::error> read_at(span<byte> buffer, uint64_t offset) const {
            return _co_read_lent(_get(), buffer, false, offset).wait();
        }

        async::task<expected<size_t, io::error>> async_read_at(const slice<byte>& buffer, uint64_t offset) const {
            return _co_read(_get(), buffer, false, offset);
        }

        // `write_at(...)` on this thread, `co_await async_write_at(...)` in a task
        expected<size_t, io::error> write_at(span<const byte> data, uint64_t offset) const {
            return _co_write_lent(_get(), data, false, offset).wait();
        }

        async::task<expected<size_t, io::error>> async_write_at(const slice<const byte>& data, uint64_t offset) const {
            return _co_write(_get(), data, false, offset);
        }

        // The position moved (seek_from::end asks the server for the size):
        // the new position
        SGCL_API expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from = io::seek_from::begin) const;

        // The file's size as the server's stat gives it (one FSTAT), the
        // position untouched (DESIGN 732 point 2, 783)
        SGCL_API expected<uint64_t, io::error> stream_size() const;

        // What the server says about the open file (FSTAT)
        // `stat(...)` on this thread, `co_await async_stat(...)` in a task
        expected<file_info, io::error> stat() const {
            return async_stat().wait();
        }

        async::task<expected<file_info, io::error>> async_stat() const {
            return _co_stat(_get());
        }

        // The attributes set (FSETSTAT); a time outside what SFTP version 3
        // carries (1970-01-01 to 2106-02-07T06:28:15Z) is
        // std::invalid_argument, before anything is sent
        // `set_stat(...)` on this thread, `co_await async_set_stat(...)` in a task
        expected<void, io::error> set_stat(const attributes& a) const {
            return async_set_stat(a).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_set_stat(const attributes& a) const;

        // The size changed to `size` (FSETSTAT of the size)
        // `truncate(...)` on this thread, `co_await async_truncate(...)` in a task
        expected<void, io::error> truncate(uint64_t size) const {
            return async_truncate(size).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_truncate(uint64_t size) const;

        // The file's data on the server's disk (fsync@openssh.com);
        // ENOTSUP from a server without it
        // `sync(...)` on this thread, `co_await async_sync(...)` in a task
        expected<void, io::error> sync() const {
            return async_sync().wait();
        }

        async::task<expected<void, io::error>> async_sync() const {
            return _co_sync(_get());
        }

        // The server's handle let go (CLOSE); a second close does nothing
        // `close(...)` on this thread, `co_await async_close(...)` in a task
        expected<void, io::error> close() const {
            return async_close().wait();
        }

        async::task<expected<void, io::error>> async_close() const {
            return _co_close(_get());
        }

        SGCL_API bool is_closed() const;

        // The path the file was opened by
        SGCL_API const string& path() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

    private:
        friend struct detail::FileAccess;
        friend struct sgcl::detail::HandleWord;
        friend struct io::detail::HandleAccess;

        SGCL_INLINE_HOT explicit file(tracked_ptr<detail::FileState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT file(sgcl::detail::FromWord, const tracked_ptr<detail::FileState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::FileState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::FileState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static detail::Bytes _handle_fields(const detail::FileState& s);

        SGCL_API static io::error _closed_error(const detail::FileState& s, const char* op) noexcept;

        // The async forms' work, the frame holding the slice and so its
        // owner; the synchronous forms' over memory the caller lends and
        // keeps to the end, since it waits for it (DESIGN 825 point 2, 833)
        SGCL_API static async::task<expected<size_t, io::error>> _co_read(tracked_ptr<detail::FileState> s, slice<byte> buffer, bool at_pos, uint64_t offset) noexcept;

        SGCL_API static async::task<expected<size_t, io::error>> _co_read_lent(tracked_ptr<detail::FileState> s, span<byte> buffer, bool at_pos, uint64_t offset) noexcept;

        SGCL_API static async::task<expected<size_t, io::error>> _co_write(tracked_ptr<detail::FileState> s, slice<const byte> data, bool at_pos, uint64_t offset) noexcept;

        SGCL_API static async::task<expected<size_t, io::error>> _co_write_lent(tracked_ptr<detail::FileState> s, span<const byte> data, bool at_pos, uint64_t offset) noexcept;

        // The two forms' one body (src/net/sftp/client.cpp, instantiated there alone)
        template<class B>
        static async::task<expected<size_t, io::error>> _co_read_into(tracked_ptr<detail::FileState> s, B buffer, bool at_pos, uint64_t offset) noexcept;

        template<class B>
        static async::task<expected<size_t, io::error>> _co_write_from(tracked_ptr<detail::FileState> s, B data, bool at_pos, uint64_t offset) noexcept;

        SGCL_API static async::task<expected<file_info, io::error>> _co_stat(tracked_ptr<detail::FileState> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_set_stat(tracked_ptr<detail::FileState> s, attributes at) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_sync(tracked_ptr<detail::FileState> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_close(tracked_ptr<detail::FileState> s) noexcept;

        // What an io::reader or io::writer made of the handle binds
        SGCL_INLINE_HOT const tracked_ptr<detail::FileState>& _stream_state() const noexcept {
            return _s;
        }

        // The state, or the logic_error of an empty handle: the one test of
        // the word each operation passes on
        SGCL_INLINE_HOT const tracked_ptr<detail::FileState>& _get() const {
            return io::detail::held(_s, "net::sftp::file");
        }

        tracked_ptr<detail::FileState> _s;
    };

    namespace detail {
        struct FileAccess {
            SGCL_INLINE_HOT static file make(const tracked_ptr<FileState>& s) noexcept {
                return file(s);
            }

            SGCL_INLINE_HOT static tracked_ptr<FileState> make_state(const file& f) noexcept {
                return f._s;
            }

            // A write at an offset of memory the caller lends and keeps to
            // the end (it awaits the task)
            SGCL_INLINE_HOT static async::task<expected<size_t, io::error>> write_lent(const file& f, span<const byte> data, uint64_t offset) noexcept {
                return file::_co_write_lent(f._s, data, false, offset);
            }
        };
    }

    // An SFTP session: a handle of one word, its copies the same session,
    // safe from many tasks and threads (their requests in flight together,
    // each answer to its own). close() ends it, and the SSH connection with
    // it when the client made that too
    class client {
    public:
        client() noexcept = default;

        // The "sftp" subsystem of a connection there is, its VERSION and
        // limits read; an empty connection throws std::logic_error at the call
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const ssh::client& c) {
            return async_connect(c).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(ssh::client c);

        // An SSH connection to "host:port" made (ssh::client::connect) and
        // the subsystem over it; close() closes both. An empty key in
        // o.keys throws std::logic_error at the call
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& address, const ssh::client::options& o = {}) {
            return async_connect(address, o).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string address, ssh::client::options o = {});

        // A file opened with io's flags (read by default; write, append,
        // create, truncate, exclusive), a new one made with the permissions
        // (the server's umask applies)
        // `open(...)` on this thread, `co_await async_open(...)` in a task
        [[nodiscard]] expected<file, io::error> open(const string& path, io::open_flags flags = io::open_flags::read, io::permissions p = io::permissions(0666)) const {
            return async_open(path, flags, p).wait();
        }

        SGCL_API async::task<expected<file, io::error>> async_open(const string& path, io::open_flags flags = io::open_flags::read,
                                                          io::permissions p = io::permissions(0666)) const;

        // A file made empty for writing, as io::create: write, create, truncate
        // `create(...)` on this thread, `co_await async_create(...)` in a task
        expected<file, io::error> create(const string& path, io::permissions p = io::permissions(0666)) const {
            return async_create(path, p).wait();
        }

        async::task<expected<file, io::error>> async_create(const string& path, io::permissions p = io::permissions(0666)) const {
            return _co_open(_get(), path, detail::FxfWrite | detail::FxfCreat | detail::FxfTrunc, p);
        }

        // What the server says about a path, a symlink followed (stat) or
        // not (lstat)
        // `stat(...)` on this thread, `co_await async_stat(...)` in a task
        expected<file_info, io::error> stat(const string& path) const {
            return async_stat(path).wait();
        }

        async::task<expected<file_info, io::error>> async_stat(const string& path) const {
            return _co_stat(_get(), path, detail::FxpStat);
        }

        // `lstat(...)` on this thread, `co_await async_lstat(...)` in a task
        expected<file_info, io::error> lstat(const string& path) const {
            return async_lstat(path).wait();
        }

        async::task<expected<file_info, io::error>> async_lstat(const string& path) const {
            return _co_stat(_get(), path, detail::FxpLstat);
        }

        // Whether a path is there (a stat that succeeds)
        // `exists(...)` on this thread, `co_await async_exists(...)` in a task
        expected<bool, io::error> exists(const string& path) const {
            return async_exists(path).wait();
        }

        async::task<expected<bool, io::error>> async_exists(const string& path) const {
            return _co_exists(_get(), path);
        }

        // The attributes set (SETSTAT): what `a` holds, the rest left; a
        // time outside what SFTP version 3 carries (1970-01-01 to
        // 2106-02-07T06:28:15Z) is std::invalid_argument, before anything
        // is sent
        // `set_stat(...)` on this thread, `co_await async_set_stat(...)` in a task
        expected<void, io::error> set_stat(const string& path, const attributes& a) const {
            return async_set_stat(path, a).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_set_stat(const string& path, const attributes& a) const;

        // The mode bits set, as io::chmod
        // `chmod(...)` on this thread, `co_await async_chmod(...)` in a task
        expected<void, io::error> chmod(const string& path, io::permissions p) const {
            return async_chmod(path, p).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_chmod(const string& path, io::permissions p) const;

        // The modification time set (whole seconds), as io::set_modified;
        // SFTP version 3 carries 1970-01-01 to 2106-02-07T06:28:15Z, a time
        // outside is std::invalid_argument, before anything is sent
        // `set_modified(...)` on this thread, `co_await async_set_modified(...)` in a task
        expected<void, io::error> set_modified(const string& path, io::file_time t) const {
            return async_set_modified(path, t).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_set_modified(const string& path, io::file_time t) const;

        // The entries of a directory (without "." and ".."), each with its
        // attributes, in the server's order
        // `read_dir(...)` on this thread, `co_await async_read_dir(...)` in a task
        expected<vector<file_info>, io::error> read_dir(const string& path) const {
            return async_read_dir(path).wait();
        }

        async::task<expected<vector<file_info>, io::error>> async_read_dir(const string& path) const {
            return _co_read_dir(_get(), path);
        }

        // A directory made (MKDIR); as io::mkdir, the parent must be there
        // `mkdir(...)` on this thread, `co_await async_mkdir(...)` in a task
        expected<void, io::error> mkdir(const string& path, io::permissions p = io::permissions(0777)) const {
            return async_mkdir(path, p).wait();
        }

        async::task<expected<void, io::error>> async_mkdir(const string& path, io::permissions p = io::permissions(0777)) const {
            return _co_mkdir(_get(), path, p);
        }

        // A directory made with every parent that is not there; one that is
        // there is no error
        // `mkdir_all(...)` on this thread, `co_await async_mkdir_all(...)` in a task
        expected<void, io::error> mkdir_all(const string& path, io::permissions p = io::permissions(0777)) const {
            return async_mkdir_all(path, p).wait();
        }

        async::task<expected<void, io::error>> async_mkdir_all(const string& path, io::permissions p = io::permissions(0777)) const {
            return _co_mkdir_all(_get(), path, p);
        }

        // An empty directory removed (RMDIR)
        // `rmdir(...)` on this thread, `co_await async_rmdir(...)` in a task
        expected<void, io::error> rmdir(const string& path) const {
            return async_rmdir(path).wait();
        }

        async::task<expected<void, io::error>> async_rmdir(const string& path) const {
            return _co_path_op(_get(), detail::FxpRmdir, path, "rmdir");
        }

        // A file removed (REMOVE), or an empty directory (then RMDIR), as
        // io::remove
        // `remove(...)` on this thread, `co_await async_remove(...)` in a task
        expected<void, io::error> remove(const string& path) const {
            return async_remove(path).wait();
        }

        async::task<expected<void, io::error>> async_remove(const string& path) const {
            return _co_remove(_get(), path);
        }

        // A path removed with everything under it; one that is not there is
        // no error
        // `remove_all(...)` on this thread, `co_await async_remove_all(...)` in a task
        expected<void, io::error> remove_all(const string& path) const {
            return async_remove_all(path).wait();
        }

        async::task<expected<void, io::error>> async_remove_all(const string& path) const {
            return _co_remove_all(_get(), path, 0);
        }

        // A file or directory renamed, as io::rename: one at `to` replaced
        // (posix-rename@openssh.com; a server without it is sent RENAME,
        // which refuses a `to` that is there)
        // `rename(...)` on this thread, `co_await async_rename(...)` in a task
        expected<void, io::error> rename(const string& from, const string& to) const {
            return async_rename(from, to).wait();
        }

        async::task<expected<void, io::error>> async_rename(const string& from, const string& to) const {
            return _co_rename(_get(), from, to);
        }

        // A symlink at `link` to `target` (the target's text kept as it is)
        // `symlink(...)` on this thread, `co_await async_symlink(...)` in a task
        expected<void, io::error> symlink(const string& target, const string& link) const {
            return async_symlink(target, link).wait();
        }

        async::task<expected<void, io::error>> async_symlink(const string& target, const string& link) const {
            return _co_symlink(_get(), target, link);
        }

        // A hard link at `link` to the file `target` (hardlink@openssh.com)
        // `hard_link(...)` on this thread, `co_await async_hard_link(...)` in a task
        expected<void, io::error> hard_link(const string& target, const string& link) const {
            return async_hard_link(target, link).wait();
        }

        async::task<expected<void, io::error>> async_hard_link(const string& target, const string& link) const {
            return _co_two_paths_ext(_get(), "hardlink@openssh.com", target, link, "hard_link");
        }

        // The text of a symlink
        // `read_link(...)` on this thread, `co_await async_read_link(...)` in a task
        expected<string, io::error> read_link(const string& path) const {
            return async_read_link(path).wait();
        }

        async::task<expected<string, io::error>> async_read_link(const string& path) const {
            return _co_name(_get(), detail::FxpReadlink, path, "read_link");
        }

        // The server's absolute, canonical form of a path (REALPATH): "." is
        // the session's directory
        // `real_path(...)` on this thread, `co_await async_real_path(...)` in a task
        expected<string, io::error> real_path(const string& path) const {
            return async_real_path(path).wait();
        }

        async::task<expected<string, io::error>> async_real_path(const string& path) const {
            return _co_name(_get(), detail::FxpRealpath, path, "real_path");
        }

        // The user's home on the server (home-directory, or the canonical
        // "." of a server without it)
        // `home_dir(...)` on this thread, `co_await async_home_dir(...)` in a task
        expected<string, io::error> home_dir() const {
            return async_home_dir().wait();
        }

        async::task<expected<string, io::error>> async_home_dir() const {
            return _co_home(_get());
        }

        // What the file system of a path says (statvfs@openssh.com)
        // `stat_fs(...)` on this thread, `co_await async_stat_fs(...)` in a task
        expected<file_system_info, io::error> stat_fs(const string& path) const {
            return async_stat_fs(path).wait();
        }

        async::task<expected<file_system_info, io::error>> async_stat_fs(const string& path) const {
            return _co_stat_fs(_get(), path);
        }

        // A whole remote file, its reads in flight together
        // `read_file(...)` on this thread, `co_await async_read_file(...)` in a task
        expected<vector<byte>, io::error> read_file(const string& path) const {
            return async_read_file(path).wait();
        }

        async::task<expected<vector<byte>, io::error>> async_read_file(const string& path) const {
            return _co_read_file(_get(), path);
        }

        // The same as text
        // `read_text(...)` on this thread, `co_await async_read_text(...)` in a task
        expected<string, io::error> read_text(const string& path) const {
            return async_read_text(path).wait();
        }

        async::task<expected<string, io::error>> async_read_text(const string& path) const {
            return _co_read_text(_get(), path);
        }

        // A remote file made (or emptied) with data, its writes in flight
        // together. Bytes: the synchronous form reads the span where it lies
        // for the call, which waits for the writes; the task holds the slice
        // (its owner) until it ends; neither copies them. Text written as
        // its bytes, kept with its owner (a member of family::text), or
        // copied into a string first (a view, a literal: RULES §4 "Text in")
        // `write_file(...)` on this thread, `co_await async_write_file(...)` in a task
        expected<void, io::error> write_file(const string& path, span<const byte> data, io::permissions p = io::permissions(0666)) const {
            return _co_write_file_lent(_get(), path, data, p).wait();
        }

        expected<void, io::error> write_file(const string& path, const sgcl::req::declares<sgcl::family::text> auto& text, io::permissions p = io::permissions(0666)) const {
            return async_write_file(path, text, p).wait();
        }

        // An expected of such a text, passed whole (write_file(path,
        // io::read_text(p))), is taken as its value: written as the text is;
        // without a value, bad_expected_access<E> with the error's message, as
        // write_file(path, *e) throws (DESIGN 1078, 1082)
        template<class B, class E>
        requires sgcl::req::declares<B, sgcl::family::text>
        expected<void, io::error> write_file(const string& path, const expected<B, E>& text, io::permissions p = io::permissions(0666)) const {
            return write_file(path, text.value(), p);
        }

        SGCL_API expected<void, io::error> write_file(const string& path, string_view text, io::permissions p = io::permissions(0666)) const;

        async::task<expected<void, io::error>> async_write_file(const string& path, slice<const byte> data, io::permissions p = io::permissions(0666)) const {
            return _co_write_file(_get(), path, std::move(data), p);
        }

        async::task<expected<void, io::error>> async_write_file(const string& path, const sgcl::req::declares<sgcl::family::text> auto& text, io::permissions p = io::permissions(0666)) const {
            if constexpr (requires { string_slice(text); }) {
                return _co_write_file(_get(), path, slice<const byte>(string_slice(text)), p);   // the text's slice, with its owner: no copy
            } else {
                return _co_write_file(_get(), path, slice<const byte>(string(text)), p);   // a text that only builds a string (as_string() alone)
            }
        }

        // An expected of such a text, passed whole, is taken as its value, as
        // write_file's is; without a value, bad_expected_access<E> at the
        // call, before a task is made (DESIGN 1078, 1082)
        template<class B, class E>
        requires sgcl::req::declares<B, sgcl::family::text>
        async::task<expected<void, io::error>> async_write_file(const string& path, const expected<B, E>& text, io::permissions p = io::permissions(0666)) const {
            return async_write_file(path, text.value(), p);
        }

        SGCL_API async::task<expected<void, io::error>> async_write_file(const string& path, string_view text, io::permissions p = io::permissions(0666)) const;   // the view copied into a string before the task starts

        // A local file sent to a remote path (made or emptied), its writes in
        // flight together: what sftp's put does. The bytes sent
        // `upload(...)` on this thread, `co_await async_upload(...)` in a task
        expected<uint64_t, io::error> upload(const string& local, const string& remote) const {
            return async_upload(local, remote).wait();
        }

        async::task<expected<uint64_t, io::error>> async_upload(const string& local, const string& remote) const {
            return _co_upload(_get(), local, remote);
        }

        // A remote file fetched to a local path (made or emptied), its reads
        // in flight together: what sftp's get does. The bytes fetched
        // `download(...)` on this thread, `co_await async_download(...)` in a task
        expected<uint64_t, io::error> download(const string& remote, const string& local) const {
            return async_download(remote, local).wait();
        }

        async::task<expected<uint64_t, io::error>> async_download(const string& remote, const string& local) const {
            return _co_download(_get(), remote, local);
        }

        // The server's limits (limits@openssh.com; zeros from a server
        // without it)
        SGCL_API sftp::limits limits() const;

        // Whether the server offers an extension by its name
        // ("posix-rename@openssh.com" …)
        SGCL_API bool has_extension(string_view name) const;

        // The session ended (and the SSH connection, when the client made
        // it): the requests in progress end with io::errc::closed
        SGCL_API expected<void, io::error> close() const;

        SGCL_API bool is_closed() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_c;
        }

    private:
        friend struct detail::ClientAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit client(tracked_ptr<detail::SftpConn> c) noexcept
        : _c(std::move(c)) {
        }

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::SftpConn>& w) noexcept
        : _c(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SftpConn>& _handle_word() noexcept {
            return _c;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SftpConn>& _handle_word() const noexcept {
            return _c;
        }

        using C = tracked_ptr<detail::SftpConn>;

        // The session, or the logic_error of an empty client (DESIGN 781,
        // 782): one test of the word each operation passes on, an async
        // form's before its task is made
        SGCL_INLINE_HOT const tracked_ptr<detail::SftpConn>& _get() const {
            return io::detail::held(_c, "net::sftp::client");
        }

        SGCL_API static async::task<expected<client, io::error>> _co_connect_address(string address, ssh::client::options o) noexcept;

        SGCL_API static async::task<expected<client, io::error>> _co_connect(ssh::client ssh, bool owns) noexcept;

        SGCL_API static async::task<expected<file, io::error>> _co_open(C c, string path, uint32_t pflags, io::permissions p) noexcept;

        SGCL_API static async::task<expected<file_info, io::error>> _co_stat(C c, string path, uint8_t type) noexcept;

        SGCL_API static async::task<expected<bool, io::error>> _co_exists(C c, string path) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_set_stat(C c, string path, attributes at) noexcept;

        SGCL_API static async::task<expected<vector<file_info>, io::error>> _co_read_dir(C c, string path) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_mkdir(C c, string path, io::permissions p) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_mkdir_all(C c, string path, io::permissions p) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_path_op(C c, uint8_t type, string path, const char* op) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_remove(C c, string path) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_remove_all(C c, string path, int depth) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_rename(C c, string from, string to) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_symlink(C c, string target, string link) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_two_paths_ext(C c, const char* name, string a, string b, const char* op) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_name(C c, uint8_t type, string path, const char* op) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_home(C c) noexcept;

        SGCL_API static async::task<expected<file_system_info, io::error>> _co_stat_fs(C c, string path) noexcept;

        // A remote file read with requests in flight, each piece handed to
        // sink(offset, data) as it comes (in any order); a short answer asks
        // for the rest again. The file's size (the end of what was read)
        SGCL_API static async::task<expected<uint64_t, io::error>> _co_pull(C c, string path, function<async::task<optional<io::error>>(uint64_t offset, const uint8_t* p, size_t n)> sink) noexcept;

        SGCL_API static async::task<expected<vector<byte>, io::error>> _co_read_file(C c, string path) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_read_text(C c, string path) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_write_file(C c, string path, slice<const byte> data, io::permissions p) noexcept;

        // The synchronous form's work over the caller's memory, which the
        // caller keeps to the end since it waits for it (DESIGN 825 point 2)
        SGCL_API static async::task<expected<void, io::error>> _co_write_file_lent(C c, string path, span<const byte> data, io::permissions p) noexcept;

        SGCL_API static async::task<expected<uint64_t, io::error>> _co_upload(C c, string local, string remote) noexcept;

        SGCL_API static async::task<expected<uint64_t, io::error>> _co_download(C c, string remote, string local) noexcept;

        tracked_ptr<detail::SftpConn> _c;
    };

    namespace detail {
        struct ClientAccess {
            SGCL_INLINE_HOT static const tracked_ptr<SftpConn>& conn(const client& c) noexcept {
                return c._c;
            }
        };
    }
}

namespace sgcl::inline v1::io::detail {
    // An SFTP file is a stream handle (io/stream.h): a stream made of one
    // binds its state, as one made of an io::file binds the file's
    template<>
    inline constexpr bool IsStreamHandle<net::sftp::file> = true;

    // An empty file: the provider's forms throw at the call (DESIGN 782)
    template<>
    struct EmptyHandle<net::sftp::file> {
        static constexpr const char* name = "net::sftp::file";
    };

    // its tables of methods, made by the library where the state is
    // complete (stream.h: make_reader_table; DESIGN 571 point 2)
    template<>
    SGCL_API const ReaderTable& reader_table<net::sftp::detail::FileState>() noexcept;

    template<>
    SGCL_API const WriterTable& writer_table<net::sftp::detail::FileState>() noexcept;

    // and of an io::random_source made of one (DESIGN 783)
    template<>
    SGCL_API const RandomTable& random_table<net::sftp::detail::FileState>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::sftp::client) == 8);
    static_assert(alignof(sgcl::net::sftp::client) == 8);
}
#endif
// ABI layout end
