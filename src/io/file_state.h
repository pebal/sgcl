//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/io/file.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/descriptor.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <src/io/pool.h>
#include <src/async/waiting_call.h>
#include <sgcl/core/detail/park.h>
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)
#include <src/io/simulated_disk_state.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io {
    namespace detail {
    // The longest wait of a call for a non-blocking descriptor's readiness
    // off the reactor (FileState::_polling, DESIGN 922): the bound of what
    // a missed event or a close() costs it, ten wakes a second of a call
    // that waits on a silent other end
    inline constexpr int PolledWaitMs = 100;

    // Up to `ms` for the readiness of `fd` in `dir` (Descriptor::Read or
    // Write): select(2) on macOS, poll(2) elsewhere; called inside the
    // caller's park, makes and holds nothing managed (src/io/detail/
    // wait_ready.cpp). What it answers is not looked at: the call is made
    // again after it
    void wait_ready(int fd, int dir, int ms) noexcept;

    class FileState final {
    public:
        // `hold_sigpipe`: what no_sigpipe answered, for a descriptor io owns;
        // `waits`: not a regular file nor a directory (a terminal, a pipe,
        // a socket, a device), whose blocking calls may wait on another
        // party for as long as it likes
        // `polls`: a non-blocking descriptor served off the reactor (on
        // macOS a FIFO given non-blocking: from_fd, DESIGN 922), whose
        // EAGAIN its call waits for (_polling)
        SGCL_INLINE_HOT FileState(int fd, const string& name, bool reactor, bool owns, bool waits, bool hold_sigpipe = false, bool polls = false) noexcept
        : _d(fd, owns), _path(std::move(name)), _reactor(reactor), _waits(waits), _polls(polls) {
#if defined(F_SETNOSIGPIPE)
            (void)hold_sigpipe;
#else
            _hold_sigpipe = hold_sigpipe;
#endif
        }

        // A file of a simulated disk (io/simulated_disk.h): its descriptor
        // closed from the start, so that every operation takes its closed
        // branch, which routes to the disk; the real files' path is the
        // one it was
        SGCL_INLINE_HOT FileState(const tracked_ptr<SimFile>& sim, const string& name) noexcept
        : _d(-1, false), _path(name), _reactor(false), _waits(false), _polls(false), _sim(sim) {
#if !defined(F_SETNOSIGPIPE)
            _hold_sigpipe = false;
#endif
            (void)_d.close();
        }

        // The simulated disk's file, null for a real one
        SGCL_INLINE_HOT const tracked_ptr<SimFile>& sim() const noexcept {
            return _sim;
        }

        expected<size_t, error> read(span<byte> buffer) {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_read(*_sim, buffer);
                }
                return detail::fail(error(errc::closed, "read", _name()));
            }
            if (buffer.empty()) {
                return 0;
            }
            for (;;) {
                _d.prepare(detail::Descriptor::Read);
                const bool reactor = _reactor.load(std::memory_order_relaxed);   // before the call: an EAGAIN of the mode dup_for_child changed meanwhile told from one of a blocking descriptor (a socket's SO_RCVTIMEO), which stays an error
                ssize_t n;
                if (reactor || !_waits) {
                    n = ::read(_d.fd(), buffer.data(), sgcl::detail::os::io_count(buffer.size()));   // up to n: a short count returned (DESIGN 840); never waits (EAGAIN, then the descriptor's wait, parked), or a file's cached read: a park cost 2-3 % of a 4 KB read (DESIGN 598)
                } else {
                    bool closed = false;
                    sgcl::detail::parked([&] { n = async::detail::waiting_call([&] { return _polling(detail::Descriptor::Read, closed, [&] { return ::read(_d.fd(), buffer.data(), sgcl::detail::os::io_count(buffer.size())); }); }); });   // a blocking terminal, pipe or socket waits in the call for its other end: parked (DESIGN 598), and left to the end of the program on the pool (DESIGN 911)
                    if (closed) {
                        return detail::fail(error(errc::closed, "read", _name()));
                    }
                }
                if (n >= 0) {
                    return static_cast<size_t>(n);
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN && reactor) {
                    if (_reactor.load(std::memory_order_relaxed)) {
                        if (auto e = _waited(_d.wait(detail::Descriptor::Read), "read")) {
                            return detail::fail(*e);
                        }
                    }   // else blocking since the call (dup_for_child): the call made again
                    continue;
                }
                return detail::fail(last_error("read", _name()));
            }
        }

        async::task<expected<size_t, error>> async_read(slice<byte> buffer) noexcept {
            if (!_reactor.load(std::memory_order_relaxed)) {
                co_return co_await detail::read_via_pool(buffer, [self = tracked_ptr<FileState>(this)](span<byte> b) { return self->read(b); });
            }
            detail::Operation op(_d);
            if (!op) {
                co_return detail::fail(error(errc::closed, "read", _name()));
            }
            if (buffer.empty()) {
                co_return 0;
            }
            for (;;) {
                _d.prepare(detail::Descriptor::Read);
                ssize_t n = ::read(_d.fd(), buffer.data(), sgcl::detail::os::io_count(buffer.size()));   // up to n: a short count returned
                if (n >= 0) {
                    co_return static_cast<size_t>(n);
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN) {
                    auto r = co_await _d.async_wait(detail::Descriptor::Read);
                    if (auto e = _waited(r, "read")) {
                        co_return detail::fail(*e);
                    }
                    continue;
                }
                co_return detail::fail(last_error("read", _name()));
            }
        }

        expected<size_t, error> write(span<const byte> data) {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return _sim_write_all(data, nullptr);
                }
                return detail::fail(error(errc::closed, "write", _name()));
            }
            size_t written = 0;
            while (written < data.size()) {
                _d.prepare(detail::Descriptor::Write);
                const bool reactor = _reactor.load(std::memory_order_relaxed);   // before the call: an EAGAIN of the mode dup_for_child changed meanwhile told from one of a blocking descriptor (a socket's SO_RCVTIMEO), which stays an error
                ssize_t n;
                if (reactor || !_waits) {
                    n = _write(data.data() + written, data.size() - written);
                } else {
                    bool closed = false;
                    sgcl::detail::parked([&] { n = async::detail::waiting_call([&] { return _polling(detail::Descriptor::Write, closed, [&] { return _write(data.data() + written, data.size() - written); }); }); });   // as read: a blocking terminal, pipe or socket waits in the call
                    if (closed) {
                        return detail::fail(error(errc::closed, "write", _name()));
                    }
                }
                if (n >= 0) {
                    written += static_cast<size_t>(n);
                    continue;
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN && reactor) {
                    if (_reactor.load(std::memory_order_relaxed)) {
                        if (auto e = _waited(_d.wait(detail::Descriptor::Write), "write")) {
                            return detail::fail(*e);
                        }
                    }   // else blocking since the call (dup_for_child): the call made again
                    continue;
                }
                return detail::fail(last_error("write", _name()));
            }
            return written;
        }

        async::task<expected<size_t, error>> async_write(slice<const byte> data) noexcept {
            if (!_reactor.load(std::memory_order_relaxed)) {
                co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this), data] { return self->write(data); });
            }
            detail::Operation op(_d);
            if (!op) {
                co_return detail::fail(error(errc::closed, "write", _name()));
            }
            size_t written = 0;
            while (written < data.size()) {
                _d.prepare(detail::Descriptor::Write);
                ssize_t n = _write(data.data() + written, data.size() - written);
                if (n >= 0) {
                    written += static_cast<size_t>(n);
                    continue;
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN) {
                    auto r = co_await _d.async_wait(detail::Descriptor::Write);
                    if (auto e = _waited(r, "write")) {
                        co_return detail::fail(*e);
                    }
                    continue;
                }
                co_return detail::fail(last_error("write", _name()));
            }
            co_return written;
        }

        expected<uint64_t, error> seek(int64_t offset, seek_from from = seek_from::begin) noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_seek(*_sim, offset, from);
                }
                return detail::fail(error(errc::closed, "seek", _name()));
            }
            int whence = from == seek_from::begin ? SEEK_SET : from == seek_from::current ? SEEK_CUR : SEEK_END;
            off_t r = ::lseek(_d.fd(), static_cast<off_t>(offset), whence);
            if (r < 0) {
                return detail::fail(last_error("seek", _name()));
            }
            return static_cast<uint64_t>(r);
        }

        // Ends the file: no operation starts after it, the waits in
        // progress end with errc::closed, and the descriptor is given back
        // to the kernel by whoever lets go of it last, this call or the
        // last operation in progress, so that none of them lands on the
        // number the kernel gives to the next file opened
        SGCL_INLINE_HOT expected<void, error> close() noexcept {
            if (_sim) [[unlikely]] {
                return sim_close(*_sim);
            }
            if (int e = _d.close()) {
                errno = e;
                return detail::fail(last_error("close", _name()));
            }
            return {};
        }

        SGCL_INLINE_HOT bool is_closed() const noexcept {
            if (_d.closing() && _sim) [[unlikely]] {
                return sim_closed(*_sim);
            }
            return _d.closing();
        }

        // Whether the descriptor has been let go of: closed, and no
        // operation that began before the close still runs
        SGCL_INLINE_HOT bool released() const noexcept {
            return _d.released();
        }

        // `read_at(...)` on this thread, `co_await async_read_at(...)` in a task
        SGCL_INLINE_HOT expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) noexcept {
            return _block_read_at(buffer, offset);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read_at(const slice<byte>& buffer, uint64_t offset) noexcept {
            return _co_read_at(buffer, offset);
        }

        // `write_at(...)` on this thread, `co_await async_write_at(...)` in a task
        SGCL_INLINE_HOT expected<size_t, error> write_at(span<const byte> data, uint64_t offset) noexcept {
            return _block_write_at(data, offset);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write_at(const slice<const byte>& data, uint64_t offset) noexcept {
            return _co_write_at(data, offset);
        }

        // full_sync; data_sync; preallocate; ftruncate; fstat; fchmod
        SGCL_INLINE_HOT expected<void, error> sync() noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_sync(*_sim, 0);
                }
                return detail::fail(error(errc::closed, "sync", _name()));
            }
            int r;
            do {
                r = detail::full_sync(_d.fd());
            } while (r != 0 && errno == EINTR);
            if (r != 0) {
                return detail::fail(last_error("sync", _name()));
            }
            return {};
        }

        SGCL_INLINE_HOT expected<void, error> sync_data() noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_sync(*_sim, 1);
                }
                return detail::fail(error(errc::closed, "sync_data", _name()));
            }
            int r;
            do {
                r = detail::data_sync(_d.fd());
            } while (r != 0 && errno == EINTR);
            if (r != 0) {
                return detail::fail(last_error("sync_data", _name()));
            }
            return {};
        }

        SGCL_INLINE_HOT expected<void, error> barrier() noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_sync(*_sim, 2);
                }
                return detail::fail(error(errc::closed, "barrier", _name()));
            }
            int r;
            do {
                r = detail::barrier_sync(_d.fd());
            } while (r != 0 && errno == EINTR);
            if (r != 0) {
                return detail::fail(last_error("barrier", _name()));
            }
            return {};
        }

        SGCL_INLINE_HOT expected<void, error> allocate(uint64_t size) noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_allocate(*_sim, size);
                }
                return detail::fail(error(errc::closed, "allocate", _name()));
            }
            if (const int e = detail::preallocate(_d.fd(), size); e != 0) {
                return detail::fail(error(error_code(e, std::system_category()), "allocate", _name()));
            }
            return {};
        }

        SGCL_INLINE_HOT expected<void, error> truncate(uint64_t size) noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_truncate(*_sim, size);
                }
                return detail::fail(error(errc::closed, "truncate", _name()));
            }
            if (::ftruncate(_d.fd(), static_cast<off_t>(size)) != 0) {
                return detail::fail(last_error("truncate", _name()));
            }
            return {};
        }

        // `sync()` on this thread, `co_await async_sync()` in a task, on the
        // blocking pool (an fsync waits for the disk); truncate likewise
        async::task<expected<void, error>> async_sync() noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this)] { return self->sync(); });
        }

        async::task<expected<void, error>> async_sync_data() noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this)] { return self->sync_data(); });
        }

        async::task<expected<void, error>> async_barrier() noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this)] { return self->barrier(); });
        }

        async::task<expected<void, error>> async_allocate(uint64_t size) noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this), size] { return self->allocate(size); });
        }

        async::task<expected<void, error>> async_truncate(uint64_t size) noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this), size] { return self->truncate(size); });
        }

        SGCL_INLINE_HOT expected<file_info, error> stat() const noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_fstat(*_sim);
                }
                return detail::fail(error(errc::closed, "stat", _name()));
            }
            struct ::stat st;
            if (::fstat(_d.fd(), &st) != 0) {
                return detail::fail(last_error("stat", _name()));
            }
            return detail::info_of(st, _name());
        }

        // The size, the position kept: the family's stream_size (fstat)
        SGCL_INLINE_HOT expected<uint64_t, error> stream_size() const noexcept {
            auto s = stat();
            if (!s) {
                return detail::fail(s);
            }
            return s->size;
        }

        SGCL_INLINE_HOT expected<void, error> chmod(permissions p) noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_fchmod(*_sim, p);
                }
                return detail::fail(error(errc::closed, "chmod", _name()));
            }
            if (::fchmod(_d.fd(), static_cast<mode_t>(p)) != 0) {
                return detail::fail(last_error("chmod", _name()));
            }
            return {};
        }

        // `chmod(p)` on this thread, `co_await async_chmod(p)` in a task, on
        // the blocking pool as async_sync
        async::task<expected<void, error>> async_chmod(permissions p) noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this), p] { return self->chmod(p); });
        }

        // fchown: the owner and the group, -1 keeping one
        SGCL_INLINE_HOT expected<void, error> chown(int uid, int gid) noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_fchown(*_sim, uid, gid);
                }
                return detail::fail(error(errc::closed, "chown", _name()));
            }
            if (::fchown(_d.fd(), static_cast<uid_t>(uid), static_cast<gid_t>(gid)) != 0) {
                return detail::fail(last_error("chown", _name()));
            }
            return {};
        }

        async::task<expected<void, error>> async_chown(int uid, int gid) noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this), uid, gid] { return self->chown(uid, gid); });
        }

        // The descriptor, -1 when closed; the path it was opened with,
        // or the name given to from_fd
        SGCL_INLINE_HOT int fd() const noexcept {
            return _d.closing() ? -1 : _d.fd();
        }

        // f(descriptor) called while the descriptor is held, as every
        // operation of the file holds it (detail/descriptor.h): a close
        // meanwhile cannot give the number to another file before f
        // returns (lock, map, a serial port's ioctls: audit io-slog 19,
        // io-rest 5). False, and f not called, once the file is closed
        bool with_fd(void (*call)(void*, int), void* context) const {
            detail::Operation op(_d);
            if (!op) {
                return false;
            }
            call(context, _d.fd());
            return true;
        }

        // A descriptor of its own for a child process (io::command): a
        // dup above 2 (no stream of the child is ever made from one of
        // 0..2 that another stream's step has written over: audit io-slog
        // 5), close-on-exec, made while the descriptor is held; -1 and
        // errno (EBADF once closed). An open file in non-blocking mode (an
        // io::pipe end, a FIFO, a socket, a serial port, a pty's master)
        // is put in blocking mode first, as Go's File.Fd() puts it: the
        // mode is the open file's, which the child shares, and a child's
        // read or write would fail with EAGAIN (audit io-slog 7). This file
        // is served by the blocking pool from then on, as one opened
        // blocking is, whether the child is started or not; an operation
        // of its own in progress on the reactor at that moment may hold its
        // thread until it completes. The mode changed before the flag: a
        // synchronous read or write meanwhile that still sees the flag
        // waits on readiness, one whose EAGAIN came just before the change
        // and that finds the flag cleared makes its call again, never takes
        // the EAGAIN for an error
        int dup_for_child() noexcept {
            int own = -1;
            int failed = EBADF;
            {
                detail::Operation op(_d);
                if (op) {
                    own = ::fcntl(_d.fd(), F_DUPFD_CLOEXEC, 3);
                    if (own < 0) {
                        failed = errno;
                    } else if (const int status = ::fcntl(own, F_GETFL); status >= 0 && (status & O_NONBLOCK)) {
                        if (::fcntl(own, F_SETFL, status & ~O_NONBLOCK) == 0) {
                            _reactor.store(false, std::memory_order_relaxed);
                        }
                    }
                }
            }
            if (own < 0) {
                errno = failed;   // the hold's end may close the descriptor and set errno
            }
            return own;
        }

        SGCL_INLINE_HOT const string& path() const noexcept {
            return _path;
        }

        // Whether the async operations wait on the reactor (a
        // non-blocking descriptor) rather than run on the blocking pool
        SGCL_INLINE_HOT bool is_nonblocking() const noexcept {
            return _reactor.load(std::memory_order_relaxed);
        }

    private:
        SGCL_INLINE_HOT const string& _name() const noexcept {
            return _path;
        }

        // One write(2) of the first n bytes, at most os::MaxIoCount of them
        // (macOS refuses more with EINVAL): its callers loop on the count
        SGCL_INLINE_HOT ssize_t _write(const byte* data, size_t n) noexcept {
            n = sgcl::detail::os::io_count(n);
#if !defined(F_SETNOSIGPIPE)
            if (_hold_sigpipe) {
                return detail::write_holding_sigpipe(_d.fd(), data, n);
            }
#endif
            return ::write(_d.fd(), data, n);
        }

        // The call of a read or write that waits in the call (not the
        // reactor's): as it is for a blocking descriptor; for one that is
        // non-blocking (_polls) its EAGAIN waited for here, in the caller's
        // park, by detail::wait_ready (select(2) on macOS, which tells a
        // FIFO's every event where kqueue and poll(2) miss its end of file
        // and its other end's close: DESIGN 922) for at most
        // PolledWaitMs, the call made again after every wait whatever the
        // wait said, so that an event a wait missed costs that bound at
        // most; a close() of the file meanwhile is seen there too: -1 and
        // `closed`. One branch on a member before the call
        template<class Call>
        SGCL_INLINE_HOT ssize_t _polling(int dir, bool& closed, Call call) noexcept {
            for (;;) {
                const ssize_t n = call();
                if (n >= 0 || !_polls || errno != EAGAIN) {
                    return n;
                }
                if (_d.closing()) {
                    closed = true;
                    return -1;
                }
                detail::wait_ready(_d.fd(), dir, PolledWaitMs);
            }
        }

        // The error of a wait that did not end in readiness: the file
        // closed under it, or the reactor stopped (scheduler::stop)
        SGCL_INLINE_HOT optional<error> _waited(detail::WaitResult r, const char* op) const noexcept {
            if (r == detail::WaitResult::ready) {
                return nullopt;
            }
            if (r == detail::WaitResult::closed) {
                return error(errc::closed, op, _name());
            }
            if (r == detail::WaitResult::failed) {
                return error(_d.wait_failure(), op, _name());
            }
            return error(error_code(ECANCELED, std::system_category()), op, _name());
        }

        mutable detail::Descriptor _d;   // the number, held by every operation (detail/descriptor.h)
        string _path;
        std::atomic<bool> _reactor;   // false from the moment a child takes the descriptor (dup_for_child)
        const bool _waits;            // a blocking read or write parks (DESIGN 598): not a regular file's
        const bool _polls;            // non-blocking, served off the reactor: an EAGAIN waited for in the call (_polling)
#if !defined(F_SETNOSIGPIPE)
        bool _hold_sigpipe;   // a pipe or a socket: the write holds SIGPIPE back
#endif
        tracked_ptr<SimFile> _sim;   // a file of a simulated disk, null for a real one (the closed branches route to it)

        // A simulated file's write as a real one's loop has it: a short
        // write (the disk's full, a simulation's partial write) written on,
        // the error of the call that fails returned
        expected<size_t, error> _sim_write_all(span<const byte> data, const uint64_t* at) {
            size_t written = 0;
            while (written < data.size()) {
                uint64_t where = at ? *at + written : 0;
                auto n = sim_write(*_sim, data.subspan(written), at ? &where : nullptr);
                if (!n) {
                    return n;   // as the real loop: the error of the call that failed
                }
                if (*n == 0) {
                    break;
                }
                written += *n;
            }
            return written;
        }

        // the two halves of the operations above: a thread's and a task's
        expected<size_t, error> _block_read_at(span<byte> buffer, uint64_t offset) noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return sim_read(*_sim, buffer, &offset);
                }
                return detail::fail(error(errc::closed, "read_at", _name()));
            }
            for (;;) {
                ssize_t n = ::pread(_d.fd(), buffer.data(), sgcl::detail::os::io_count(buffer.size()), static_cast<off_t>(offset));   // up to n: a short count returned; a file's (a pipe's is ESPIPE): not parked, as read
                if (n >= 0) {
                    return static_cast<size_t>(n);
                }
                if (errno != EINTR) {
                    return detail::fail(last_error("read_at", _name()));
                }
            }
        }

        expected<size_t, error> _block_write_at(span<const byte> data, uint64_t offset) noexcept {
            detail::Operation op(_d);
            if (!op) {
                if (_sim) {
                    return _sim_write_all(data, &offset);
                }
                return detail::fail(error(errc::closed, "write_at", _name()));
            }
            size_t written = 0;
            while (written < data.size()) {
                ssize_t n = ::pwrite(_d.fd(), data.data() + written, sgcl::detail::os::io_count(data.size() - written), static_cast<off_t>(offset + written));   // a file's: not parked, as write
                if (n >= 0) {
                    written += static_cast<size_t>(n);
                } else if (errno != EINTR) {
                    return detail::fail(last_error("write_at", _name()));
                }
            }
            return written;
        }

        async::task<expected<size_t, error>> _co_read_at(slice<byte> buffer, uint64_t offset) noexcept {
            co_return co_await detail::read_via_pool(buffer, [self = tracked_ptr<FileState>(this), offset](span<byte> b) { return self->_block_read_at(b, offset); });
        }

        async::task<expected<size_t, error>> _co_write_at(slice<const byte> data, uint64_t offset) noexcept {
            co_return co_await async::spawn_blocking([self = tracked_ptr<FileState>(this), data, offset] { return self->_block_write_at(data, offset); });
        }
    };
    }
}
