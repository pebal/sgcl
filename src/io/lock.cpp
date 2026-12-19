//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/lock.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/lock.h>
#include <sgcl/core/detail/park.h>
#include <src/io/simulated_disk_state.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <system_error>
#include <thread>
#include <utility>

namespace sgcl::inline v1::io {
    namespace detail {
        int lock_within(int fd, const lock_options& o, duration timeout) noexcept {
#if defined(F_OFD_SETLKWTIMEOUT)
            if (lock_is_range(o)) {
                if (o.offset > uint64_t(INT64_MAX) || o.length > uint64_t(INT64_MAX)) {
                    return EINVAL;
                }
                struct ::flocktimeout ft = {};
                ft.fl.l_type = o.mode == lock_mode::exclusive ? F_WRLCK : F_RDLCK;
                ft.fl.l_whence = SEEK_SET;
                ft.fl.l_start = off_t(o.offset);
                ft.fl.l_len = off_t(o.length);
                const auto ns = std::max<int64_t>(0, timeout.nanoseconds());
                ft.timeout.tv_sec = time_t(ns / 1000000000);
                ft.timeout.tv_nsec = long(ns % 1000000000);
                for (;;) {
                    int r;
                    sgcl::detail::parked([&] { r = ::fcntl(fd, F_OFD_SETLKWTIMEOUT, &ft); });   // waits for the holder: parked (DESIGN 598)
                    if (r == 0) {
                        break;
                    }
                    if (errno != EINTR) {
                        return errno == EAGAIN || errno == EACCES ? ETIMEDOUT : errno;
                    }
                }
                return 0;
            }
#endif
#if SGCL_SIMULATION
            using steady = sgcl::clock;   // the run's clock in a simulation build (tools/lint_sim.py)
#else
            using steady = std::chrono::steady_clock;
#endif
            const auto deadline = steady::now() + std::chrono::nanoseconds(timeout.nanoseconds());
            auto pause = std::chrono::milliseconds(1);
            for (;;) {
                int e = lock_once(fd, o, false);
                if (e != EWOULDBLOCK) {
                    return e;
                }
                auto now = steady::now();
                if (now >= deadline) {
                    return ETIMEDOUT;
                }
                sgcl::detail::parked([&] { std::this_thread::sleep_for(std::min<std::chrono::steady_clock::duration>(pause, deadline - now)); });
                pause = std::min(pause * 2, std::chrono::milliseconds(50));
            }
        }
    }

    namespace detail {
        // A lock of a simulated disk's file, as the blocking form asks: once,
        // or tries with a sleep between them (1 ms doubling to 50 ms) until
        // the timeout. A wait on a simulation's own thread could never end
        // (nothing else runs): the run fails (blocking_wait)
        static int sim_lock_blocking(SimFile& f, const lock_options& o) noexcept {
            const bool once = o.timeout && *o.timeout <= duration::zero();
            const auto deadline = o.timeout && !once ? clock::now() + *o.timeout : time_point::max();
            auto pause = std::chrono::milliseconds(1);
            for (;;) {
                int e = sim_lock(f, o, false);
                if (e != EWOULDBLOCK || once) {
                    return e;
                }
                if (clock::now() >= deadline) {
                    return ETIMEDOUT;
                }
#if SGCL_SIMULATION
                if (sim::detail::running() && sim::detail::on_world_thread()) {
                    sim::detail::blocking_wait("io::lock_file waits on the run's thread for a lock another file holds");
                }
#endif
                sgcl::detail::parked([&] { std::this_thread::sleep_for(pause); });
                pause = std::min(pause * 2, std::chrono::milliseconds(50));
            }
        }
    }

    expected<file_lock, error> lock_file(const file& f, const lock_options& options) {
        detail::check_empty(f);   // an empty file: logic_error at the call (DESIGN 780)
        int e = 0;   // the descriptor held while it is locked (and waited for): never a stranger's that took its number
        const bool open = detail::FileAccess::with_fd(f, [&](int fd) noexcept {
            if (!options.timeout) {
                e = detail::lock_once(fd, options, true);
            } else if (*options.timeout <= duration::zero()) {
                e = detail::lock_once(fd, options, false);
            } else {
                e = detail::lock_within(fd, options, *options.timeout);
            }
        });
        if (!open) {
            // a simulated disk's file (its descriptor closed from the start):
            // asked only here, on the closed branch, so a real file's lock
            // pays nothing for it
            if (auto sim = detail::sim_file_of(f)) [[unlikely]] {
                if (int s = detail::sim_lock_blocking(*sim, options)) {
                    return detail::fail(s == EBADF ? error(errc::closed, "lock", f.path()) : detail::lock_error(s, f));
                }
                return detail::FileLockAccess::make(f, options);
            }
            return detail::fail(error(errc::closed, "lock", f.path()));
        }
        if (e != 0) {
            return detail::fail(detail::lock_error(e, f));
        }
        return detail::FileLockAccess::make(f, options);
    }

    expected<file_lock, error> lock_file(const string& path, const lock_options& options) noexcept {
        auto f = detail::lock_file_at(path);
        if (!f) {
            return detail::fail(f);
        }
        return lock_file(*f, options);
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        int lock_once(int fd, const lock_options& o, bool wait) noexcept {
            if (!lock_is_range(o)) {
                int op = (o.mode == lock_mode::exclusive ? LOCK_EX : LOCK_SH) | (wait ? 0 : LOCK_NB);
                for (;;) {
                    int r;
                    if (wait) {
                        sgcl::detail::parked([&] { r = ::flock(fd, op); });   // waits for the holder: parked (DESIGN 598)
                    } else {
                        r = ::flock(fd, op);
                    }
                    if (r == 0) {
                        break;
                    }
                    if (errno != EINTR) {
                        return errno == EWOULDBLOCK ? EWOULDBLOCK : errno;
                    }
                }
                return 0;
            }
#if defined(F_OFD_SETLK)
            if (o.offset > uint64_t(INT64_MAX) || o.length > uint64_t(INT64_MAX)) {
                return EINVAL;
            }
            struct ::flock fl = {};
            fl.l_type = o.mode == lock_mode::exclusive ? F_WRLCK : F_RDLCK;
            fl.l_whence = SEEK_SET;
            fl.l_start = off_t(o.offset);
            fl.l_len = off_t(o.length);
            fl.l_pid = 0;   // an OFD lock asks for 0
            for (;;) {
                int r;
                if (wait) {
                    sgcl::detail::parked([&] { r = ::fcntl(fd, F_OFD_SETLKW, &fl); });   // waits for the holder: parked (DESIGN 598)
                } else {
                    r = ::fcntl(fd, F_OFD_SETLK, &fl);
                }
                if (r == 0) {
                    break;
                }
                if (errno != EINTR) {
                    return errno == EAGAIN || errno == EACCES ? EWOULDBLOCK : errno;
                }
            }
            return 0;
#else
            (void)fd;
            (void)wait;
            return ENOTSUP;
#endif
        }

        int unlock_once(int fd, bool range, uint64_t offset, uint64_t length) noexcept {
            if (!range) {
                while (::flock(fd, LOCK_UN) != 0) {
                    if (errno != EINTR) {
                        return errno;
                    }
                }
                return 0;
            }
#if defined(F_OFD_SETLK)
            struct ::flock fl = {};
            fl.l_type = F_UNLCK;
            fl.l_whence = SEEK_SET;
            fl.l_start = off_t(offset);
            fl.l_len = off_t(length);
            while (::fcntl(fd, F_OFD_SETLK, &fl) != 0) {
                if (errno != EINTR) {
                    return errno;
                }
            }
            return 0;
#else
            (void)fd;
            (void)offset;
            (void)length;
            return ENOTSUP;
#endif
        }
    }

    auto file_lock::unlock() noexcept -> expected<void, error> {
        if (!_held) {
            return {};
        }
        _held = false;
        int e = 0;   // the descriptor held while it is unlocked: never a stranger's that took its number (audit io-slog 19)
        if (!detail::FileAccess::with_fd(_file, [&](int fd) noexcept { e = detail::unlock_once(fd, _range, _offset, _length); })) {
            if (auto sim = detail::sim_file_of(_file)) [[unlikely]] {   // a simulated disk's file, on the closed branch alone
                if (detail::sim_closed(*sim)) {
                    return detail::fail(error(errc::closed, "unlock", _file.path()));
                }
                (void)detail::sim_unlock(*sim, _range, _offset, _length);
                return {};
            }
            return detail::fail(error(errc::closed, "unlock", _file.path()));
        }
        if (e != 0) {
            return detail::fail(error(error_code(e, std::system_category()), "unlock", _file.path()));
        }
        return {};
    }

    namespace detail {
        async::task<expected<file_lock, error>> co_lock_file(file f, lock_options o) noexcept {
            const bool limited = o.timeout.has_value();
            const auto deadline = limited ? clock::now() + *o.timeout : clock::time_point::max();
            duration pause = std::chrono::milliseconds(1);
            for (;;) {
                int e = 0;   // each try with the descriptor held (FileState::with_fd), none across the sleeps
                if (!FileAccess::with_fd(f, [&](int fd) noexcept { e = lock_once(fd, o, false); })) {
                    auto sim = sim_file_of(f);   // a simulated disk's file, on the closed branch alone
                    if (!sim) {
                        co_return detail::fail(error(errc::closed, "lock", f.path()));
                    }
                    e = sim_lock(*sim, o, false);
                    if (e == EBADF) {
                        co_return detail::fail(error(errc::closed, "lock", f.path()));
                    }
                }
                if (e == 0) {
                    co_return FileLockAccess::make(f, o);
                }
                if (e != EWOULDBLOCK) {
                    co_return detail::fail(lock_error(e, f));
                }
                if (limited && *o.timeout == duration::zero()) {
                    co_return detail::fail(lock_error(EWOULDBLOCK, f));
                }
                auto now = clock::now();
                if (limited && now >= deadline) {
                    co_return detail::fail(lock_error(ETIMEDOUT, f));
                }
                co_await async::sleep(limited ? std::min(pause, duration(deadline - now)) : pause);
                pause = std::min(pause * 2, duration(std::chrono::milliseconds(50)));
            }
        }

        async::task<expected<file_lock, error>> co_lock_path(string path, lock_options o) noexcept {
            auto f = co_await async_open(path, open_flags::read | open_flags::write | open_flags::create);
            if (!f) {
                co_return detail::fail(f);
            }
            co_return co_await co_lock_file(*f, o);
        }
    }
}

namespace sgcl::inline v1::io {
    file_lock::file_lock(file_lock&& other) noexcept
    : _file(other._file), _mode(other._mode), _offset(other._offset), _length(other._length), _range(other._range), _held(other._held) {
        other._held = false;
    }

    file_lock& file_lock::operator=(file_lock&& other) noexcept {
        if (this != &other) {
            (void)unlock();
            _file = other._file;
            _mode = other._mode;
            _offset = other._offset;
            _length = other._length;
            _range = other._range;
            _held = other._held;
            other._held = false;
        }
        return *this;
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        expected<file, error> lock_file_at(const string& path) noexcept {
            return open(path, open_flags::read | open_flags::write | open_flags::create);
        }
    }

    async::task<expected<file_lock, error>> async_lock_file(const file& f, lock_options options) {
        detail::check_empty(f);   // at the call, before the task is made
        return detail::co_lock_file(f, std::move(options));
    }

    async::task<expected<file_lock, error>> async_lock_file(const string& path, lock_options options) noexcept {
        return detail::co_lock_path(path, std::move(options));
    }
}
