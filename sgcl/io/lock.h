//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>

#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>

namespace sgcl::inline v1::io {
    // Locks of files between processes, advisory as everywhere on POSIX: a
    // whole file by flock (the lock flock(1) and the Maildir programs take;
    // LockFileEx on Windows, written in detail/win_lock.h), a byte range by
    // an open-file-description lock (fcntl F_OFD_SETLK: Linux 3.15 and
    // later, macOS). Both belong to the open file, not to the process: two
    // opens of a file in one process exclude each other as two processes
    // do, and a close of another descriptor of the file drops nothing (the
    // classic fcntl locks of POSIX are the process's, dropped by any close,
    // and are not used). flock and fcntl locks are separate families, which
    // may or may not see each other by the system: a file is locked one way.
    // Go has none in its standard library (syscall.Flock by hand); Rust's
    // File::lock is the nearest.

    // Shared (any number of holders, readers) or exclusive (one, a writer)
    enum class lock_mode { shared, exclusive };

    // What a lock takes beyond the one-line form
    struct lock_options {
        lock_mode mode = lock_mode::exclusive;
        uint64_t offset = 0;          // a byte range from here, of `length` bytes; both 0: the whole file
        uint64_t length = 0;          // 0 with an offset: to the end of the file and past it
        optional<duration> timeout;   // none: wait as long as it takes; zero: try once; else at most this long
    };

    class file_lock;

    namespace detail {
        // Whether the options ask for a range rather than the whole file
        SGCL_INLINE_HOT bool lock_is_range(const lock_options& o) noexcept {
            return o.offset != 0 || o.length != 0;
        }

#if defined(F_OFD_SETLK)
        inline constexpr bool HaveOfdLocks = true;
#else
        inline constexpr bool HaveOfdLocks = false;
#endif

        // One attempt, or a wait in the kernel (`wait`): 0 or the errno
        SGCL_API int lock_once(int fd, const lock_options& o, bool wait) noexcept;

        // A wait of at most `timeout`: macOS's kernel waits for a range itself
        // (F_OFD_SETLKWTIMEOUT); otherwise attempts, a sleep between them,
        // 1 ms doubling to 50 ms, to the deadline. 0, ETIMEDOUT or the errno
        SGCL_API int lock_within(int fd, const lock_options& o, duration timeout) noexcept;

        // The lock given back: flock's LOCK_UN, or the range unlocked
        SGCL_API int unlock_once(int fd, bool range, uint64_t offset, uint64_t length) noexcept;

        struct FileLockAccess;
    }

    // A lock held on a file, given back by unlock() or, failing that, by the
    // destructor: a scoped guard, so that no return and no exception leaves
    // a file locked. Moved, not copied: one guard unlocks. It holds the file
    // (a handle), so that the descriptor, and the lock with it, stays open
    // for as long as the guard does.
    class file_lock {
    public:
        file_lock() noexcept = default;

        SGCL_API file_lock(file_lock&& other) noexcept;

        SGCL_API file_lock& operator=(file_lock&& other) noexcept;

        file_lock(const file_lock&) = delete;
        file_lock& operator=(const file_lock&) = delete;

        // Run by the sweep (a guard in an abandoned coroutine's frame), a
        // file that dies in the same sweep is left alone: its descriptor,
        // closed by its own destructor, gives the lock back, and an unlock
        // through a destroyed state could reach a number another file has
        // taken since (README of core, rule 5)
        SGCL_INLINE_HOT ~file_lock() {
            if (!sgcl::detail::dies_in_sweep(detail::FileAccess::state(_file).get())) {
                (void)unlock();
            }
        }

        // The lock given back now; once: a second, or one of a guard that
        // holds none, does nothing and succeeds. A file closed meanwhile
        // has given it back already (errc::closed)
        SGCL_API expected<void, error> unlock() noexcept;

        // What it holds: shared or exclusive, the range (both 0 for the
        // whole file), the file
        SGCL_INLINE_HOT lock_mode mode() const noexcept {
            return _mode;
        }

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT uint64_t length() const noexcept {
            return _length;
        }

        SGCL_INLINE_HOT const io::file& file() const noexcept {
            return _file;
        }

        // Whether it holds a lock (not one made by the default constructor,
        // moved from or unlocked)
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _held;
        }

    private:
        friend struct detail::FileLockAccess;

        SGCL_INLINE_HOT file_lock(const io::file& f, const lock_options& o) noexcept
        : _file(f), _mode(o.mode), _offset(o.offset), _length(o.length), _range(detail::lock_is_range(o)), _held(true) {
        }

        io::file _file;
        lock_mode _mode = lock_mode::exclusive;
        uint64_t _offset = 0;
        uint64_t _length = 0;
        bool _range = false;
        bool _held = false;
    };

    namespace detail {
        struct FileLockAccess {
            SGCL_INLINE_HOT static file_lock make(const file& f, const lock_options& o) noexcept {
                return file_lock(f, o);
            }
        };

        // The error of a lock not taken: the errno as it is (EWOULDBLOCK and
        // ETIMEDOUT are_timeout())
        SGCL_INLINE_HOT error lock_error(int e, const file& f) {
            return error(error_code(e, std::system_category()), "lock", f.path());
        }

        // The lock file at the path: opened for reading and writing,
        // created when missing
        SGCL_API expected<file, error> lock_file_at(const string& path) noexcept;

        SGCL_API async::task<expected<file_lock, error>> co_lock_file(file f, lock_options o) noexcept;

        SGCL_API async::task<expected<file_lock, error>> co_lock_path(string path, lock_options o) noexcept;
    }

    // The file locked as the options say: the whole file (flock) or a byte
    // range (an OFD lock), shared or exclusive, waiting as long as it takes,
    // or trying once (a zero timeout: EWOULDBLOCK when it is held), or
    // waiting at most the timeout (ETIMEDOUT). errc::closed for a closed
    // file; ENOTSUP for a range where the system has no OFD lock; EINVAL for
    // a range past INT64_MAX
    SGCL_API expected<file_lock, error> lock_file(const file& f, const lock_options& options = {});

    // The one-line form: the lock file at the path opened (created when
    // missing, 0666 less the umask) and locked; the guard holds it open
    SGCL_API expected<file_lock, error> lock_file(const string& path, const lock_options& options = {}) noexcept;

    // `lock_file(...)` on this thread, `co_await async_lock_file(...)` in a
    // task: the lock tried, and a sleep on the timers between the tries
    // (1 ms doubling to 50 ms), so that no thread is held for the length of
    // somebody else's lock; a timeout as the blocking form's
    SGCL_API async::task<expected<file_lock, error>> async_lock_file(const file& f, lock_options options = {});

    SGCL_API async::task<expected<file_lock, error>> async_lock_file(const string& path, lock_options options = {}) noexcept;
}
