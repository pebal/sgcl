//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/seeker.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <pthread.h>
#include <string_view>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
#include <utility>

namespace sgcl::inline v1::io {
    // How a file is opened: a set of flags, combined with |. read is the
    // default; write alone truncates nothing and creates nothing (an
    // error when the file is not there), so a file to write is opened
    // with write | create | truncate, which `create(path)` spells, or
    // write | create | append for a log. exclusive with create fails
    // when the file exists (O_EXCL); sync makes every write reach the
    // disk before it returns (O_SYNC).
    enum class open_flags : unsigned {
        read = 1,
        write = 2,
        create = 4,
        truncate = 8,
        append = 16,
        exclusive = 32,
        sync = 64
    };

    SGCL_INLINE_HOT constexpr open_flags operator|(open_flags a, open_flags b) noexcept {
        return static_cast<open_flags>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
    }

    SGCL_INLINE_HOT constexpr bool operator&(open_flags a, open_flags b) noexcept {
        return (static_cast<unsigned>(a) & static_cast<unsigned>(b)) != 0;
    }

    class file;

    namespace detail {
        class FileState;
        struct FileAccess;
    }

    // A file: one class for every descriptor (a regular file, a pipe, a
    // terminal, later a socket), a stream with a position. A read or
    // write is the system call on the descriptor. The async form of an
    // operation goes one of two ways, chosen when the file is made: a
    // regular file's (and a terminal's) runs the call on the blocking
    // pool (blocking.h: a disk has no readiness to wait for), a
    // non-blocking descriptor's (a pipe from pipe(), a socket) waits for
    // readiness on the reactor (reactor.h) and makes the call when it
    // will not block; the synchronous form on such a descriptor polls
    // instead. read_at and write_at are pread and pwrite: the position
    // given, the file's own untouched, so that tasks share a file
    // without a seek between them. The descriptor is released by
    // close() or, failing that, by the destructor on the collector's
    // thread after the sweep that finds the file dead.
    //
    // The state of a file, the object its handles share (io::file below):
    // the descriptor and what the operations need. Managed; the handle is
    // one tracked word to it.
    //
    // A write to a pipe whose read end is closed is the error EPIPE, never
    // the signal SIGPIPE, which would end the process (net's sockets the
    // same). Where the descriptor has a flag for it (F_SETNOSIGPIPE: macOS,
    // the BSDs), the flag is set when io makes the file and a write costs
    // nothing more; elsewhere (Linux) a write to a pipe or a socket holds
    // the signal back on its thread and takes one it raised off before
    // letting it go, as net's sendfile does. The standard streams keep the
    // signal, as Go's do: `prog | head` ends prog as a shell expects.
    namespace detail {
        // A descriptor io owns from now on: true when its writes must hold
        // the signal back themselves
        SGCL_API bool no_sigpipe(int fd) noexcept;

#if !defined(F_SETNOSIGPIPE)
        SGCL_API ssize_t write_holding_sigpipe(int fd, const void* data, size_t n) noexcept;
#endif
    }

    namespace detail {
        // The data and the metadata of a descriptor on the medium: on macOS
        // F_FULLFSYNC, since its fsync leaves them in the drive's cache
        // (fsync(2), fcntl(2); Go's File.Sync does the same), fsync where
        // the file system has no F_FULLFSYNC (ENOTSUP, a network volume)
        SGCL_API int full_sync(int fd) noexcept;

        // full_sync made again while a signal interrupts it (EINTR), as
        // file::sync does
        SGCL_API int full_sync_retry(int fd) noexcept;

        // The data of a descriptor on the medium, and of its metadata only
        // what reading the data needs: fdatasync on Linux; on macOS, which
        // has no data-only call that empties the drive's cache, full_sync
        SGCL_API int data_sync(int fd) noexcept;

        // An ordering of the writes: those made before it reach the medium
        // before any made after it, with no wait for them to get there. On
        // macOS F_BARRIERFSYNC (fcntl(2): fsync, then a barrier the drive
        // keeps), full_sync where refused (F_FULLFSYNC is a barrier too);
        // Linux documents no barrier cheaper than fdatasync, which it is
        SGCL_API int barrier_sync(int fd) noexcept;

        // The blocks of the first `size` bytes reserved and the file at
        // least that long, as posix_fallocate makes it: an error number,
        // 0 when done. macOS has no posix_fallocate: F_PREALLOCATE of
        // what the file lacks (contiguous first, then anywhere, all or
        // nothing), then ftruncate to the size, as fcntl(2) asks (the
        // space is the file's only within its size)
        SGCL_API int preallocate(int fd, uint64_t size) noexcept;
    }

    namespace detail {
    class FileState;   // src/io/file_state.h (the library's alone)

    // its tables of methods, made by the library where the state is
    // complete (stream.h: make_reader_table; its dup for a child reached by
    // detail::StreamDescriptor, never fd(), asserted there)
    template<>
    SGCL_API const ReaderTable& reader_table<FileState>() noexcept;

    template<>
    SGCL_API const WriterTable& writer_table<FileState>() noexcept;

    template<>
    SGCL_API const RandomTable& random_table<FileState>() noexcept;
    }

    // A file as a handle: one tracked word to the state above, copied and
    // passed by value, the copies sharing one file (as io::reader and
    // net::connection do). A handle is a tracked word: on a stack, in a
    // task, in a managed object; in a global or a std container, a
    // root_ptr to it, as to any managed object. Made by open, create,
    // temp_file, pipe and from_fd; a default-constructed one holds no file
    // (`!f`): operator bool and == work on it, every other operation
    // throws std::logic_error at the call (DESIGN 780). As an
    // io::reader or io::writer it is the state that is bound, not the
    // handle: the stream lives as long as the reader does.
    class file final
    : public mixin::reader<file>
    , public mixin::seeker<file>
    , public mixin::writer<file> {
    public:
        using families = sgcl::families<family::closer, family::reader, family::reader_at, family::seeker, family::writer, family::writer_at>;

        using mixin::writer<file>::write;
        using mixin::writer<file>::async_write;

        file() noexcept = default;

        // `read(...)` on this thread, `co_await async_read(...)` in a task.
        // A file that waits in its calls (a terminal; a FIFO on macOS: open()
        // below) holds the calling thread, a task's call a thread of the
        // blocking pool, until data, the end of file or the other end's close
        // comes: close() does not end the call (but that of a non-blocking
        // FIFO from_fd took on macOS, within 100 ms, until it is given to a
        // child process (command), which puts it in blocking mode); the end
        // of the program does not wait for it (DESIGN 911), scheduler::stop()
        // and blocking_pool::stop() do; the pool's cap bounds how many such
        // calls wait before other blocking jobs queue
        SGCL_API expected<size_t, error> read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const;

        // `write(...)` on this thread, `co_await async_write(...)` in a task.
        // A file that waits in its calls holds the thread as read() says,
        // until there is room or the reader's close (EPIPE) comes
        SGCL_API expected<size_t, error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const;

        SGCL_API expected<uint64_t, error> seek(int64_t offset, seek_from from = seek_from::begin) const;

        // The size of the file (fstat), the position kept: the family's
        // stream_size (DESIGN 722, 732) and the class's own size(), the same
        SGCL_API expected<uint64_t, error> stream_size() const;

        SGCL_API expected<uint64_t, error> size() const;

        // Ends the file: no operation starts after it, the waits on the
        // reactor in progress end with errc::closed (a call waiting in the
        // system call, a terminal's or a FIFO's on macOS, goes on until its
        // other end answers, a non-blocking FIFO's from from_fd on macOS
        // ends within 100 ms until it is given to a child process (command),
        // which puts it in blocking mode: read()), and the descriptor is
        // given back to the kernel by whoever lets go of it last, this call
        // or the last operation in progress
        SGCL_API expected<void, error> close() const;

        SGCL_API bool is_closed() const;

        // pread and pwrite: the position given, the file's own untouched
        // `read_at(...)` on this thread, `co_await async_read_at(...)` in a task
        SGCL_API expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) const;

        SGCL_API async::task<expected<size_t, error>> async_read_at(const slice<byte>& buffer, uint64_t offset) const;

        // `write_at(...)` on this thread, `co_await async_write_at(...)` in a task
        SGCL_API expected<size_t, error> write_at(span<const byte> data, uint64_t offset) const;

        SGCL_API async::task<expected<size_t, error>> async_write_at(const slice<const byte>& data, uint64_t offset) const;

        // What was written, on the medium: sync the data and the metadata
        // (F_FULLFSYNC on macOS, fsync elsewhere), sync_data the data
        // (fdatasync on Linux, F_FULLFSYNC on macOS); barrier an ordering
        // only, with no wait (F_BARRIERFSYNC on macOS, fdatasync on
        // Linux); allocate the
        // blocks of the first `size` bytes, the file made at least that
        // long; ftruncate; fstat; fchmod. `sync()` on this thread,
        // `co_await async_sync()` in a task, on the blocking pool; the
        // others likewise
        SGCL_API expected<void, error> sync() const;

        SGCL_API async::task<expected<void, error>> async_sync() const;

        SGCL_API expected<void, error> sync_data() const;

        SGCL_API async::task<expected<void, error>> async_sync_data() const;

        SGCL_API expected<void, error> barrier() const;

        SGCL_API async::task<expected<void, error>> async_barrier() const;

        SGCL_API expected<void, error> allocate(uint64_t size) const;

        SGCL_API async::task<expected<void, error>> async_allocate(uint64_t size) const;

        SGCL_API expected<void, error> truncate(uint64_t size) const;

        SGCL_API async::task<expected<void, error>> async_truncate(uint64_t size) const;

        SGCL_API expected<file_info, error> stat() const;

        SGCL_API expected<void, error> chmod(permissions p) const;

        SGCL_API async::task<expected<void, error>> async_chmod(permissions p) const;

        // fchown: the owner and the group of the file, a uid or gid of -1
        // keeping that one. `chown(...)` on this thread, `co_await
        // async_chown(...)` in a task, on the blocking pool
        SGCL_API expected<void, error> chown(int uid, int gid) const;

        SGCL_API async::task<expected<void, error>> async_chown(int uid, int gid) const;

        // The descriptor, -1 when closed; the path it was opened with,
        // or the name given to from_fd
        SGCL_API int fd() const;

        SGCL_API const string& path() const;

        // Whether the async operations wait on the reactor (a
        // non-blocking descriptor) rather than run on the blocking pool
        SGCL_API bool is_nonblocking() const;

        // Whether this handle holds a file
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_state;
        }

        // The same file: the same state
        SGCL_INLINE_HOT friend bool operator==(const file& a, const file& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend struct detail::FileAccess;
        friend struct detail::HandleAccess;

        SGCL_INLINE_HOT explicit file(tracked_ptr<detail::FileState> state) noexcept
        : _state(std::move(state)) {
        }

        SGCL_API detail::FileState& _get() const;

        SGCL_INLINE_HOT const tracked_ptr<detail::FileState>& _stream_state() const noexcept {
            return _state;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT file(sgcl::detail::FromWord, const tracked_ptr<detail::FileState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::FileState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::FileState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::FileState> _state;
    };

    namespace detail {
        template<>
        inline constexpr bool IsStreamHandle<file> = true;

        // The providers' forms on an empty handle throw at the call (DESIGN 780)
        template<>
        struct EmptyHandle<file> {
            static constexpr const char* name = "io::file";
        };

        // The handle made over a state, and the state under a handle, for
        // the library's own code (exec, the standard streams, compress)
        struct FileAccess {
            SGCL_INLINE_HOT static file make(tracked_ptr<FileState> state) noexcept {
                return file(std::move(state));
            }

            SGCL_INLINE_HOT static const tracked_ptr<FileState>& state(const file& f) noexcept {
                return f._state;
            }

            // FileState::dup_for_child of the file's state; -1 and EBADF
            // for an empty handle
            SGCL_API static int dup_for_child(const file& f) noexcept;

            // Whether the file's descriptor has been let go of (closed, no
            // operation left on it); true for an empty handle
            SGCL_API static bool released(const file& f) noexcept;

            // FileState::with_fd of the file's state; false for an empty
            // handle too
            template<class F>
            SGCL_INLINE_HOT static bool with_fd(const file& f, F&& fn) noexcept(noexcept(fn(0))) {
                using Fn = std::remove_reference_t<F>;
                return with_fd_call(f, [](void* c, int fd) { (*static_cast<Fn*>(c))(fd); }, const_cast<void*>(static_cast<const void*>(std::addressof(fn))));
            }

            // with_fd's call into the library: fn(context, descriptor)
            SGCL_API static bool with_fd_call(const file& f, void (*call)(void*, int), void* context);

            // A file over a descriptor, for the library's own code (an
            // http response's file): FileState's constructor's arguments
            SGCL_API static file from_descriptor(int fd, const string& name, bool reactor, bool owns, bool hold_sigpipe) noexcept;
        };
    }

    namespace detail {
        // Whether the descriptor has O_NONBLOCK set
        SGCL_API bool is_nonblocking_fd(int fd) noexcept;

        SGCL_API bool set_nonblocking_fd(int fd) noexcept;

        // The state of a file over a standard descriptor, which it never
        // closes (os.h: io::stdin, io::stdout, io::stderr)
        SGCL_API tracked_ptr<FileState> std_stream(int fd, const string& name) noexcept;
    }

    // Opens a file: its handle, or the error (is_not_found(),
    // is_permission(), is_exists() with exclusive). A regular file and
    // a terminal are blocking (their async operations use the pool); a
    // device is made non-blocking and served by the reactor, and so is a
    // FIFO but on macOS, where it stays blocking as a terminal does
    // (macOS's kqueue misses a FIFO's end of file, its other end's close
    // and data in mid-stream: DESIGN 911), with the limits read() states.
    [[nodiscard]] SGCL_API expected<file, error> open(const string& path, open_flags flags = open_flags::read, permissions p = permissions(0666)) noexcept;

    // open(path, write | create | truncate, p)
    SGCL_API expected<file, error> create(const string& path, permissions p = permissions(0666)) noexcept;

    // `open(...)` on this thread, `co_await async_open(...)` in a task, on
    // the blocking pool: an open waits for the disk, and one of a FIFO for
    // the other end; create likewise
    SGCL_API async::task<expected<file, error>> async_open(const string& path, open_flags flags = open_flags::read, permissions p = permissions(0666)) noexcept;

    SGCL_API async::task<expected<file, error>> async_create(const string& path, permissions p = permissions(0666)) noexcept;

    // A file over a descriptor opened elsewhere (a pipe from exec, a
    // socket from net), which the file owns from now on. The
    // descriptor's flags are left as they are, but for SIGPIPE (a write
    // without a reader is EPIPE): one that is non-blocking already is
    // served by the reactor, any other by the pool; on macOS a
    // non-blocking FIFO (or pipe) by the pool, as open() serves a FIFO
    // there, its flag kept and its EAGAIN waited for in the call: a wait
    // of at most 100 ms between tries, after which a close() from another
    // thread ends it, until the file is given to a child process (command),
    // which puts it in blocking mode (DESIGN 922).
    SGCL_API file from_fd(int fd, const string& name = {}) noexcept;

    // The two ends of a pipe, by name: `ends.read`, `ends.write`, or
    // `auto [r, w] = io::pipe().value()`
    struct pipe_ends {
        file read;    // what is written to the other end is read here
        file write;
    };

    // An anonymous pipe: what is written to the write end is read from
    // the read end; both non-blocking, served by the reactor; a write
    // after the read end is closed is EPIPE, not SIGPIPE
    SGCL_API expected<pipe_ends, error> pipe() noexcept;

    // The whole file in one call: the size from fstat, one buffer of
    // that size, one read (and more, should the file have grown); text
    // as a string
    namespace detail {
    // The bytes of a file opened already, from its start, of the size
    // fstat gives (read_file, and read_text for a size it does not read
    // into a string at once): the open file, never the path again, which
    // may name another file by now, or a FIFO whose writer is gone
    SGCL_API expected<vector<byte>, error> _block_read_open_file(const file& f, const string& path);

    SGCL_API expected<vector<byte>, error> _block_read_file(const string& path);
    }

    namespace detail {
    // The text read straight into the string's object, of the size fstat
    // gives (a vector first and a string of it was two of each); a file of
    // size 0 (a FIFO, a file of /proc) is read the vector's way, which
    // reads on to its end, and one that grew since the stat is read on to
    // its end behind what was read: through the file opened, never the
    // path again
    SGCL_API expected<string, error> _block_read_text(const string& path);
    }

    namespace detail {
    SGCL_API async::task<expected<vector<byte>, error>> _co_read_file(string path) noexcept;
    }

    // `read_file(...)` on this thread, `co_await async_read_file(...)` in a task
    SGCL_API expected<vector<byte>, error> read_file(string_view path);

    SGCL_API async::task<expected<vector<byte>, error>> async_read_file(const string& path) noexcept;

    namespace detail {
    SGCL_API async::task<expected<string, error>> _co_read_text(string path) noexcept;
    }

    // `read_text(...)` on this thread, `co_await async_read_text(...)` in a task
    SGCL_API expected<string, error> read_text(string_view path);

    SGCL_API async::task<expected<string, error>> async_read_text(const string& path) noexcept;

    // The lines of a text file in one call, by buffered_reader's read_line:
    // each without its "\n" and a "\r" before it, the last one also without
    // an end, none after a final "\n". The file is read a block at a time,
    // never held whole: what stays is the lines. The error of the open or
    // of a read, the lines read before it dropped, as read_text does
    namespace detail {
    SGCL_API expected<vector<string>, error> _block_read_lines(const string& path);

    SGCL_API async::task<expected<vector<string>, error>> _co_read_lines(string path) noexcept;
    }

    // `read_lines(...)` on this thread, `co_await async_read_lines(...)` in a task
    SGCL_API expected<vector<string>, error> read_lines(string_view path);

    SGCL_API async::task<expected<vector<string>, error>> async_read_lines(const string& path) noexcept;

    // The whole file written in one call: created or truncated, the
    // bytes stored, closed (the close's error reported too); append_file
    // adds them at the end, creating the file when it is not there. The
    // async forms run on the pool, which is never given plain memory: the
    // bytes are a slice, which holds its owner; text is a string, a text
    // slice (its owner held as well) or, past a string's max_size(), a
    // managed block of the text's bytes the task holds.
    namespace detail {
    SGCL_API expected<void, error> _block_write_file(const string& path, span<const byte> data, permissions p);
    }

    namespace detail {
    SGCL_API expected<void, error> _block_write_file(const string& path, const string& text, permissions p);
    }

    // How write_file writes: the permissions of a file it makes, and
    // whether it replaces the file atomically (a temporary file in the same
    // directory, synced, renamed over the path, the directory synced: a
    // reader, and the file after a crash, is the old file or the new one,
    // never a part of either; Go's renameio, Qt's QSaveFile)
    struct write_options {
        permissions mode = permissions(0666);
        bool atomic = false;
    };

    namespace detail {
        SGCL_API string temp_name(std::string_view pattern);

        // The temporary of an atomic write: TempBeside (detail/beneath.h),
        // its name made to fit NAME_MAX however long the path's own name is
        // (audit io-slog 23), the rename and the sync on the directory's
        // descriptor opened once
        SGCL_API expected<void, error> _block_replace_file(const string& path, span<const byte> data, permissions p);
    }

    namespace detail {
        SGCL_API expected<void, error> _block_write_file(const string& path, span<const byte> data, const write_options& o);

        SGCL_API expected<void, error> _block_write_file(const string& path, const string& text, const write_options& o);

        SGCL_API async::task<expected<void, error>> _co_write_file(string path, slice<const byte> data, write_options o) noexcept;

        SGCL_API async::task<expected<void, error>> _co_write_file(string path, string text, write_options o) noexcept;
    }

    namespace detail {
    SGCL_API expected<void, error> _block_append_file(const string& path, span<const byte> data, permissions p);
    }

    namespace detail {
    SGCL_API expected<void, error> _block_append_file(const string& path, const string& text, permissions p);
    }

    namespace detail {
    SGCL_API async::task<expected<void, error>> _co_write_file(string path, slice<const byte> data, permissions p) noexcept;
    }

    namespace detail {
    SGCL_API async::task<expected<void, error>> _co_write_file(string path, string text, permissions p) noexcept;
    }

    // `io::write_file(...)` on this thread, `co_await io::async_write_file(...)` in a task
    SGCL_API expected<void, error> write_file(string_view path, string_view text, permissions p = permissions(0666));

    SGCL_API async::task<expected<void, error>> async_write_file(const string& path, const string& text, permissions p = permissions(0666)) noexcept;

    // `io::write_file(...)` on this thread, `co_await io::async_write_file(...)` in a task.
    // The bytes are read from where they lie and kept by nothing past the call (a
    // vector's, a slice's, a stack array's, a secret's: no copy is made); the async form
    // keeps them for the task's life, a slice with its owner (DESIGN 833)
    SGCL_API expected<void, error> write_file(string_view path, span<const byte> data, permissions p = permissions(0666));

    SGCL_API async::task<expected<void, error>> async_write_file(const string& path, const slice<const byte>& data, permissions p = permissions(0666)) noexcept;

    // The same with the options: the mode, and the file replaced
    // atomically (write_options::atomic)
    SGCL_API expected<void, error> write_file(string_view path, string_view text, const write_options& o);

    SGCL_API expected<void, error> write_file(string_view path, span<const byte> data, const write_options& o);

    SGCL_API async::task<expected<void, error>> async_write_file(const string& path, const string& text, write_options o) noexcept;

    SGCL_API async::task<expected<void, error>> async_write_file(const string& path, const slice<const byte>& data, write_options o) noexcept;

    namespace detail {
    SGCL_API async::task<expected<void, error>> _co_append_file(string path, slice<const byte> data, permissions p) noexcept;
    }

    namespace detail {
    SGCL_API async::task<expected<void, error>> _co_append_file(string path, string text, permissions p) noexcept;
    }

    // `io::append_file(...)` on this thread, `co_await io::async_append_file(...)` in a task
    SGCL_API expected<void, error> append_file(string_view path, string_view text, permissions p = permissions(0666));

    SGCL_API async::task<expected<void, error>> async_append_file(const string& path, const string& text, permissions p = permissions(0666)) noexcept;

    // `io::append_file(...)` on this thread, `co_await io::async_append_file(...)` in a task;
    // the bytes as write_file's
    SGCL_API expected<void, error> append_file(string_view path, span<const byte> data, permissions p = permissions(0666));

    SGCL_API async::task<expected<void, error>> async_append_file(const string& path, const slice<const byte>& data, permissions p = permissions(0666)) noexcept;

    // A literal, a character array, a std::string_view, a text slice, a std::string given to an async
    // form (an exact match, else a text slice's conversions to a string and to bytes tie): a text slice
    // held as it is (it holds its owner), any other text copied, which the task then holds: into a string
    // up to its max_size() (UINT32_MAX characters; a string is the task's one-word parameter, a slice
    // three), past it into a managed block of bytes, which has no limit. The synchronous forms read every
    // text as a string_view, beside the bytes' span (DESIGN 963)
    template<sgcl::detail::TextArgument T>
    SGCL_INLINE_HOT async::task<expected<void, error>> async_write_file(const string& path, const T& text, permissions p = permissions(0666)) {
        if constexpr (std::is_same_v<T, string_slice>) {
            return detail::_co_write_file(path, slice<const byte>(text), p);   // a slice holds its owner: no copy
        } else {
            const span<const byte> bytes = detail::text_span(text);
            return bytes.size() <= string::max_size() ? detail::_co_write_file(path, string(text), p)
                                                      : detail::_co_write_file(path, detail::copied_bytes(bytes), p);
        }
    }

    template<sgcl::detail::TextArgument T>
    SGCL_INLINE_HOT async::task<expected<void, error>> async_write_file(const string& path, const T& text, write_options o) {
        if constexpr (std::is_same_v<T, string_slice>) {
            return detail::_co_write_file(path, slice<const byte>(text), o);   // a slice holds its owner: no copy
        } else {
            const span<const byte> bytes = detail::text_span(text);
            return bytes.size() <= string::max_size() ? detail::_co_write_file(path, string(text), o)
                                                      : detail::_co_write_file(path, detail::copied_bytes(bytes), o);
        }
    }

    template<sgcl::detail::TextArgument T>
    SGCL_INLINE_HOT async::task<expected<void, error>> async_append_file(const string& path, const T& text, permissions p = permissions(0666)) {
        if constexpr (std::is_same_v<T, string_slice>) {
            return detail::_co_append_file(path, slice<const byte>(text), p);   // a slice holds its owner: no copy
        } else {
            const span<const byte> bytes = detail::text_span(text);
            return bytes.size() <= string::max_size() ? detail::_co_append_file(path, string(text), p)
                                                      : detail::_co_append_file(path, detail::copied_bytes(bytes), p);
        }
    }


    namespace detail {
        // The system's temporary directory: $TMPDIR, else /tmp
        SGCL_API string temp_root() noexcept;

        // The pattern with its last '*' (or its end) replaced by random
        // characters
        SGCL_API string temp_name(std::string_view pattern);
    }

    // A new file in dir (the system's temporary directory when empty)
    // with a name from the pattern, "*" in it replaced by a random
    // string ("upload-*.tmp"), opened for reading and writing, 0600;
    // make_temp_dir the same for a directory, 0700 (Go's os.MkdirTemp;
    // temp_dir() is the system's directory itself). The caller removes it.
    SGCL_API expected<file, error> temp_file(string_view dir = {}, string_view pattern = "*");

    SGCL_API expected<string, error> make_temp_dir(string_view dir = {}, string_view pattern = "*");

    // `temp_file(...)` on this thread, `co_await async_temp_file(...)` in a
    // task, on the blocking pool, as create; make_temp_dir likewise
    SGCL_API async::task<expected<file, error>> async_temp_file(const string& dir = {}, const string& pattern = "*") noexcept;

    SGCL_API async::task<expected<string, error>> async_make_temp_dir(const string& dir = {}, const string& pattern = "*") noexcept;
}
