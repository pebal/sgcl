//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/file.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/detail/fork_lock.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <src/io/detail/c_text.h>
#include <sgcl/io/detail/bind.h>   // used_empty
#include <src/io/simulated_disk_state.h>

#include <random>
#include <src/io/file_state.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/core/detail/park.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io {
    auto file::read(span<byte> buffer) const -> expected<size_t, error> {
        return _get().read(buffer);
    }

    auto file::async_read(const slice<byte>& buffer) const -> async::task<expected<size_t, error>> {
        return _get().async_read(buffer);
    }

    auto file::write(span<const byte> data) const -> expected<size_t, error> {
        return _get().write(data);
    }

    auto file::async_write(const slice<const byte>& data) const -> async::task<expected<size_t, error>> {
        return _get().async_write(data);
    }

    auto file::seek(int64_t offset, seek_from from) const -> expected<uint64_t, error> {
        return _get().seek(offset, from);
    }

    auto file::close() const -> expected<void, error> {
        return _get().close();
    }

    bool file::is_closed() const {
        return _get().is_closed();
    }

    auto file::read_at(span<byte> buffer, uint64_t offset) const -> expected<size_t, error> {
        return _get().read_at(buffer, offset);
    }

    auto file::async_read_at(const slice<byte>& buffer, uint64_t offset) const -> async::task<expected<size_t, error>> {
        return _get().async_read_at(buffer, offset);
    }

    auto file::write_at(span<const byte> data, uint64_t offset) const -> expected<size_t, error> {
        return _get().write_at(data, offset);
    }

    auto file::async_write_at(const slice<const byte>& data, uint64_t offset) const -> async::task<expected<size_t, error>> {
        return _get().async_write_at(data, offset);
    }

    auto file::sync() const -> expected<void, error> {
        return _get().sync();
    }

    auto file::async_sync() const -> async::task<expected<void, error>> {
        return _get().async_sync();
    }

    auto file::sync_data() const -> expected<void, error> {
        return _get().sync_data();
    }

    auto file::async_sync_data() const -> async::task<expected<void, error>> {
        return _get().async_sync_data();
    }

    auto file::barrier() const -> expected<void, error> {
        return _get().barrier();
    }

    auto file::async_barrier() const -> async::task<expected<void, error>> {
        return _get().async_barrier();
    }

    auto file::allocate(uint64_t size) const -> expected<void, error> {
        return _get().allocate(size);
    }

    auto file::async_allocate(uint64_t size) const -> async::task<expected<void, error>> {
        return _get().async_allocate(size);
    }

    auto file::truncate(uint64_t size) const -> expected<void, error> {
        return _get().truncate(size);
    }

    auto file::async_truncate(uint64_t size) const -> async::task<expected<void, error>> {
        return _get().async_truncate(size);
    }

    auto file::stat() const -> expected<file_info, error> {
        return _get().stat();
    }

    auto file::stream_size() const -> expected<uint64_t, error> {
        return _get().stream_size();
    }

    auto file::size() const -> expected<uint64_t, error> {
        return _get().stream_size();
    }

    auto file::chmod(permissions p) const -> expected<void, error> {
        return _get().chmod(p);
    }

    auto file::async_chmod(permissions p) const -> async::task<expected<void, error>> {
        return _get().async_chmod(p);
    }

    auto file::chown(int uid, int gid) const -> expected<void, error> {
        return _get().chown(uid, gid);
    }

    auto file::async_chown(int uid, int gid) const -> async::task<expected<void, error>> {
        return _get().async_chown(uid, gid);
    }

    int file::fd() const {
        return _get().fd();
    }

    auto file::path() const -> const string& {
        return _get().path();
    }

    bool file::is_nonblocking() const {
        return _get().is_nonblocking();
    }

    auto file::_get() const -> detail::FileState& {
        if (!_state) [[unlikely]] {
            detail::used_empty("io::file");
        }
        return *_state;
    }

    namespace detail {
        int FileAccess::dup_for_child(const file& f) noexcept {
            if (!f._state) {
                errno = EBADF;
                return -1;
            }
            return f._state->dup_for_child();
        }

        bool FileAccess::released(const file& f) noexcept {
            return !f._state || f._state->released();
        }

        bool FileAccess::with_fd_call(const file& f, void (*call)(void*, int), void* context) {
            return f._state && f._state->with_fd(call, context);
        }

        // Whether a blocking call on the descriptor may wait on another
        // party (FileState's `waits`): anything but a regular file and a
        // directory; a descriptor fstat refuses counts as one that waits,
        // and a non-blocking one is no file (asked first: no fstat for it)
        static bool waits_in_call(int fd, bool nonblocking) noexcept {
            struct ::stat st;
            return nonblocking || ::fstat(fd, &st) != 0 || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode));
        }

        auto FileAccess::from_descriptor(int fd, const string& name, bool reactor, bool owns, bool hold_sigpipe) noexcept -> file {
            return file(make_tracked<FileState>(fd, name, reactor, owns, waits_in_call(fd, reactor), hold_sigpipe));
        }

        // How a descriptor opened elsewhere is served, its flags left as
        // they are (from_fd, the standard streams): one non-blocking already
        // by the reactor, any other in its calls and by the pool. On macOS
        // a non-blocking FIFO is not the reactor's: its kqueue misses a
        // FIFO's end of file, its other end's close and data in mid-stream
        // (DESIGN 911), so a wait there could last for good; it is served
        // as io::open's FIFO is, in its calls and by the pool, its flag
        // kept and its EAGAIN waited for in the call (FileState::_polling,
        // DESIGN 922). fstat tells a pipe(2) from a FIFO by nothing the
        // system documents, so a pipe made non-blocking elsewhere is served
        // so too (io::pipe's own ends stay the reactor's). One fstat more
        // for a non-blocking descriptor on macOS
        struct Served {
            bool reactor;
            bool polls;
        };

        static Served served_as_given(int fd) noexcept {
            const bool nonblocking = is_nonblocking_fd(fd);
#if defined(__APPLE__)
            struct ::stat st;
            if (nonblocking && ::fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode)) {
                return {false, true};
            }
#endif
            return {nonblocking, false};
        }

        tracked_ptr<FileState> std_stream(int fd, const string& name) noexcept {
            const Served s = served_as_given(fd);
            return tracked_ptr<FileState>(make_tracked<FileState>(fd, name, s.reactor, false, waits_in_call(fd, s.reactor || s.polls), false, s.polls));
        }
    }

    expected<file, error> open(const string& path, open_flags flags, permissions p) noexcept {
        if (detail::nul_inside(path.as_string_view())) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return detail::nul_refused("open", path.as_string_view());
        }
        if (auto sd = detail::sim_disk_here()) [[unlikely]] {
            return detail::sim_open(*sd, path, flags, p);
        }
        int f = O_CLOEXEC;
        bool r = flags & open_flags::read, w = flags & open_flags::write;
        f |= (r && w) ? O_RDWR : w ? O_WRONLY : O_RDONLY;
        if (flags & open_flags::create) f |= O_CREAT;
        if (flags & open_flags::truncate) f |= O_TRUNC;
        if (flags & open_flags::append) f |= O_APPEND;
        if (flags & open_flags::exclusive) f |= O_EXCL;
        if (flags & open_flags::sync) f |= O_SYNC;
        int fd;
        do {
            sgcl::detail::parked([&] { fd = ::open(path.c_str(), f, static_cast<mode_t>(p)); });   // a FIFO's open waits for its other end: parked (DESIGN 598)
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            return detail::fail(last_error("open", path));
        }
        struct ::stat st;
        bool reactor = false;
        bool hold_sigpipe = false;
        const bool stated = ::fstat(fd, &st) == 0;
        const bool waits = !stated || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode));   // as waits_in_call
        if (stated && waits && !::isatty(fd)) {
#if defined(__APPLE__)
            // a FIFO stays blocking, its calls parked in the call: macOS's
            // kqueue misses a FIFO's events (no EV_EOF on the reader's
            // EVFILT_READ when the last writer closes, none on the writer's
            // EVFILT_WRITE when the last reader does, and data arriving in
            // mid-stream often unreported; a pipe(2) has them all: macOS
            // 26.5.2, DESIGN 911), so a wait on the reactor for its
            // readiness waited for good, where the call itself returns the
            // data, the end of file or EPIPE
            if (!S_ISFIFO(st.st_mode)) {
                reactor = detail::set_nonblocking_fd(fd);
            }
#else
            reactor = detail::set_nonblocking_fd(fd);
#endif
            hold_sigpipe = detail::no_sigpipe(fd);   // a FIFO: EPIPE, not SIGPIPE, once its reader is gone
        }
        return detail::FileAccess::make(make_tracked<detail::FileState>(fd, path, reactor, true, waits, hold_sigpipe));
    }

    file from_fd(int fd, const string& name) noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::from_fd: a real descriptor in a simulation's run");
        }
#endif
        const bool hold_sigpipe = detail::no_sigpipe(fd);
        const detail::Served s = detail::served_as_given(fd);
        return detail::FileAccess::make(make_tracked<detail::FileState>(fd, name, s.reactor, true, detail::waits_in_call(fd, s.reactor || s.polls), hold_sigpipe, s.polls));
    }

    namespace detail {
        expected<void, error> _block_replace_file(const string& path, span<const byte> data, permissions p) {
            if (detail::nul_inside(path.as_string_view())) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
                return detail::nul_refused("write_file", path.as_string_view());
            }
            if (auto sd = sim_disk_here()) [[unlikely]] {
                return sim_replace_file(*sd, path, data, p);
            }
            const string dir = io::path::dir(path);
            TempBeside temp;
            const int fd = temp.open(path.as_string_view(), static_cast<mode_t>(static_cast<unsigned>(p) & 07777), true);
            if (fd < 0) {
                return fail(last_error("open", path));
            }
            const string temp_path = io::path::join(dir, string(temp.temp_name()));
            auto f = from_fd(fd, temp_path);
            auto undo = [&](error e) -> expected<void, error> {
                (void)f.close();
                temp.discard();
                return fail(std::move(e));
            };
            if (auto w = f.write(data); !w) {
                return undo(w.error());
            }
            if (full_sync_retry(fd) != 0) {
                return undo(last_error("sync", temp_path));
            }
            if (auto c = f.close(); !c) {
                temp.discard();
                return c;
            }
            if (!temp.commit()) {
                error e = last_error("rename", temp_path + " " + path);
                temp.discard();
                return fail(std::move(e));
            }
            // the rename on the disk: the directory synced as the file was
            // (full_sync: on macOS F_FULLFSYNC, which fcntl(2) defines for
            // any descriptor as fsync and then the drive's cache emptied;
            // a plain fsync left the rename in that cache, and after a
            // power cut the old name could be back: audit io-slog 13)
            if (full_sync_retry(temp.directory()) != 0) {
                return fail(last_error("sync", dir));
            }
            return {};
        }
    }
}

namespace sgcl::inline v1::io::detail {
    // its dup for a child reached by detail::StreamDescriptor (stream.h), never fd()
    static_assert(StreamDescriptor::has_dup_for_child<FileState>);

    template<>
    const ReaderTable& reader_table<FileState>() noexcept {
        return make_reader_table<FileState>();
    }

    template<>
    const WriterTable& writer_table<FileState>() noexcept {
        return make_writer_table<FileState>();
    }

    template<>
    const RandomTable& random_table<FileState>() noexcept {
        return make_random_table<FileState>();
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
#if (!defined(F_SETNOSIGPIPE))
        ssize_t write_holding_sigpipe(int fd, const void* data, size_t n) noexcept {
            sigset_t pipe_only;
            sigset_t old;
            sigemptyset(&pipe_only);
            sigaddset(&pipe_only, SIGPIPE);
            pthread_sigmask(SIG_BLOCK, &pipe_only, &old);
            const ssize_t k = ::write(fd, data, sgcl::detail::os::io_count(n));   // at most a call's most (DESIGN 840): the caller loops on the count
            const int e = errno;
            if (k < 0 && e == EPIPE) {
                const timespec zero = {0, 0};
                while (sigtimedwait(&pipe_only, nullptr, &zero) == SIGPIPE) {
                }
            }
            pthread_sigmask(SIG_SETMASK, &old, nullptr);
            errno = e;
            return k;
        }
#endif

        int preallocate(int fd, uint64_t size) noexcept {
            if (size > uint64_t(INT64_MAX)) {
                return EFBIG;
            }
            if (size == 0) {
                return 0;
            }
#if defined(__APPLE__)
            struct ::stat st;
            if (::fstat(fd, &st) != 0) {
                return errno;
            }
            if (static_cast<uint64_t>(st.st_size) >= size) {
                return 0;
            }
            if ((::fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY) {
                return EBADF;   // what ftruncate would say, before space is taken
            }
            fstore_t store = {F_ALLOCATECONTIG | F_ALLOCATEALL, F_PEOFPOSMODE, 0, static_cast<off_t>(size - static_cast<uint64_t>(st.st_size)), 0};
            if (::fcntl(fd, F_PREALLOCATE, &store) != 0) {
                store.fst_flags = F_ALLOCATEALL;
                if (::fcntl(fd, F_PREALLOCATE, &store) != 0) {
                    return errno;
                }
            }
            return ::ftruncate(fd, static_cast<off_t>(size)) == 0 ? 0 : errno;
#else
            int r;
            do {
                r = ::posix_fallocate(fd, 0, static_cast<off_t>(size));
            } while (r == EINTR);
            return r;
#endif
        }
    }

    expected<pipe_ends, error> pipe() noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::pipe: a real pipe in a simulation's run");
        }
#endif
        int fds[2];
        {
            // no child forked between the pipe and its flags (detail/fork_lock.h)
            std::shared_lock made(detail::fork_lock());
            if (::pipe(fds) != 0) {
                return detail::fail(last_error("pipe"));
            }
            for (int fd : fds) {
                ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            }
        }
        // the reactor's when made non-blocking (a pipe(2) has every event
        // on macOS too: DESIGN 911), not from_fd's question of a FIFO
        auto end = [](int fd) {
            const bool reactor = detail::set_nonblocking_fd(fd);
            const bool hold_sigpipe = detail::no_sigpipe(fd);
            return detail::FileAccess::make(make_tracked<detail::FileState>(fd, "pipe", reactor, true, detail::waits_in_call(fd, reactor), hold_sigpipe));
        };
        return pipe_ends{end(fds[0]), end(fds[1])};
    }

    namespace detail {
        expected<vector<byte>, error> _block_read_open_file(const file& f, const string& path) {
        // the size alone: stat() would make the file_info's name, a string
        // nobody reads here
        struct ::stat st;
        if (::fstat(f.fd(), &st) != 0) {
            auto sim = sim_file_of(f);   // a simulated disk's file has no descriptor (EBADF): its size from the disk
            if (!sim) {
                return detail::fail(last_error("stat", path));
            }
            auto info = sim_fstat(*sim);
            if (!info) {
                return detail::fail(info);
            }
            st.st_size = off_t(info->size);
        }
        vector<byte> out;
        out.resize(static_cast<size_t>(st.st_size));
        size_t got = 0;   // a file that shrank since the stat gives what it has: read, not read_full
        while (got < out.size()) {
            auto n = f.read(out.as_slice().subspan(got));
            if (!n) {
                return detail::fail(n);
            }
            if (*n == 0) {
                break;
            }
            got += *n;
        }
        out.resize(got);
        if (got == static_cast<size_t>(st.st_size)) {
            // one byte more, into the stack, tells whether the file grew
            // since the stat; only then is the rest read to its end
            byte probe;
            auto n = f.read(span<byte>(&probe, 1));
            if (!n) {
                return detail::fail(n);
            }
            if (*n) {
                out.push_back(probe);
                auto more = io::read_all(f);
                if (!more) {
                    return detail::fail(more);
                }
                out.insert(out.end(), more->begin(), more->end());
            }
        }
        return out;
    }

        // The text of the open file f: its size from fstat, read into a
        // string of that size; the caller closes f, whatever this answers
        static expected<string, error> _block_read_text_of(const file& f, const string& path) {
        struct ::stat st;
        if (::fstat(f.fd(), &st) != 0) {
            auto sim = sim_file_of(f);   // a simulated disk's file: its size from the disk
            if (!sim) {
                return detail::fail(last_error("stat", path));
            }
            auto info = sim_fstat(*sim);
            if (!info) {
                return detail::fail(info);
            }
            st.st_size = off_t(info->size);
        }
        const size_t size = static_cast<size_t>(st.st_size);
        if (size == 0 || size > string::max_size()) {
            auto r = _block_read_open_file(f, path);
            if (!r) {
                return detail::fail(r);
            }
            return detail::text_of(as_bytes(r->as_slice()));
        }
        auto room = sgcl::detail::StringAccess::unfilled<string>(size);
        size_t got = 0;   // a file that shrank since the stat gives what it has
        while (got < size) {
            auto n = f.read(span<byte>(reinterpret_cast<byte*>(room.chars) + got, size - got));
            if (!n) {
                return detail::fail(n);
            }
            if (*n == 0) {
                break;
            }
            got += *n;
        }
        if (got == size) {
            byte probe;
            auto n = f.read(span<byte>(&probe, 1));
            if (!n) {
                return detail::fail(n);
            }
            if (*n) {
                // it grew: the rest read to its end, the text made of the three
                auto rest = io::read_all(f);
                if (!rest) {
                    return detail::fail(rest);
                }
                return sgcl::detail::StringAccess::filled<string>(size + 1 + rest->size(), [&](char* chars) {
                    sgcl::detail::copy_bytes(chars, room.chars, size);
                    chars[size] = char(probe);
                    sgcl::detail::copy_bytes(chars + size + 1, rest->data(), rest->size());
                });
            }
        }
        return sgcl::detail::StringAccess::finish<string>(std::move(room), got);
    }

        // The file closed on every way out of its reading (a failed fstat, a
        // read's error, the end, a throw: a wait on the reactor whose start
        // is refused, text_of's length_error, closed before it goes on),
        // never left to the collector (RULES 3.13; DESIGN 1082 G, 1151): the
        // reading a function of its own, as read_text_files' read_to_room
        // (DESIGN 1070), since a file's close() answers its error and is no
        // destructor's work
        expected<string, error> _block_read_text(const string& path) {
        auto f = open(path);
        if (!f) {
            return detail::fail(f);
        }
        expected<string, error> r;
        try {
            r = _block_read_text_of(*f, path);
        } catch (...) {
            (void)f->close();
            throw;
        }
        (void)f->close();
        return r;
    }

        expected<vector<string>, error> _block_read_lines(const string& path) {
        auto f = open(path);
        if (!f) {
            return detail::fail(f);
        }
        buffered_reader in(*f);
        vector<string> lines;
        for (;;) {
            auto line = in.read_line();
            if (!line) {
                (void)f->close();
                return detail::fail(line);
            }
            if (!*line) {
                break;
            }
            lines.emplace_back(**line);
        }
        (void)f->close();
        return lines;
    }

        expected<void, error> _block_write_file(const string& path, span<const byte> data, permissions p) {
        auto f = create(path, p);
        if (!f) {
            return detail::fail(f);
        }
        auto w = f->write(data);
        auto c = f->close();
        if (!w) {
            return detail::fail(w);
        }
        return c;
    }

        expected<void, error> _block_write_file(const string& path, span<const byte> data, const write_options& o) {
            return o.atomic ? _block_replace_file(path, data, o.mode) : _block_write_file(path, data, o.mode);
        }

        async::task<expected<void, error>> _co_write_file(string path, slice<const byte> data, write_options o) noexcept {
            co_return co_await async::spawn_blocking(detail::on_disk([path, data, o] { return _block_write_file(path, data, o); }));
        }

        async::task<expected<void, error>> _co_write_file(string path, string text, write_options o) noexcept {
            co_return co_await async::spawn_blocking(detail::on_disk([path, text, o] { return _block_write_file(path, text, o); }));
        }

        expected<void, error> _block_append_file(const string& path, span<const byte> data, permissions p) {
        auto f = open(path, open_flags::write | open_flags::create | open_flags::append, p);
        if (!f) {
            return detail::fail(f);
        }
        auto w = f->write(data);
        auto c = f->close();
        if (!w) {
            return detail::fail(w);
        }
        return c;
    }

        async::task<expected<void, error>> _co_write_file(string path, slice<const byte> data, permissions p) noexcept {
        co_return co_await async::spawn_blocking(detail::on_disk([path, data, p] { return _block_write_file(path, data, p); }));
    }

        async::task<expected<void, error>> _co_write_file(string path, string text, permissions p) noexcept {
        co_return co_await async::spawn_blocking(detail::on_disk([path, text, p] { return _block_write_file(path, text, p); }));
    }

        async::task<expected<void, error>> _co_append_file(string path, slice<const byte> data, permissions p) noexcept {
        co_return co_await async::spawn_blocking(detail::on_disk([path, data, p] { return _block_append_file(path, data, p); }));
    }

        async::task<expected<void, error>> _co_append_file(string path, string text, permissions p) noexcept {
        co_return co_await async::spawn_blocking(detail::on_disk([path, text, p] { return _block_append_file(path, text, p); }));
    }

        string temp_name(std::string_view pattern) {
            static thread_local std::mt19937_64 rng{std::random_device{}()};
            static constexpr char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
            std::string r;
#if SGCL_SIMULATION
            uint64_t v = sim::detail::running() ? sim::detail::draw_next(sim::detail::KeyTemp) : rng();   // the run's draw: the same names every run
#else
            uint64_t v = rng();
#endif
            for (int i = 0; i < 10; ++i) {
                r += digits[v % 36];
                v /= 36;
            }
            std::string name(pattern);
            auto star = name.rfind('*');
            if (star == std::string::npos) {
                return string(name + r);
            }
            return string(name.replace(star, 1, r));
        }

        // A pattern is one name in the directory: a separator would take the
        // name out of it ("../x*") and a NUL would end it where the system
        // reads it, so either is refused before any name is made, as Go's
        // os.CreateTemp refuses a separator (DESIGN 1034)
        static bool temp_pattern_bad(std::string_view pattern) noexcept {
#if defined(_WIN32)
            return pattern.find_first_of(std::string_view("/\\\0", 3)) != std::string_view::npos;
#else
            return pattern.find_first_of(std::string_view("/\0", 2)) != std::string_view::npos;
#endif
        }
    }

    expected<file, error> temp_file(string_view dir, string_view pattern) {
        if (detail::temp_pattern_bad(pattern)) [[unlikely]] {
            return detail::fail(error(errc::invalid_path, "temp_file", string(pattern)));
        }
        const string tmp = dir.empty() ? detail::temp_root() : string();   // the directory given is joined as the view it is
        const std::string_view root = dir.empty() ? std::string_view(tmp) : std::string_view(dir);
        for (int attempt = 0; attempt < 10000; ++attempt) {
            auto p = io::path::join(root, detail::temp_name(pattern));
            auto f = open(p, open_flags::read | open_flags::write | open_flags::create | open_flags::exclusive, permissions(0600));
            if (f || !f.error().is_exists()) {
                return f;
            }
        }
        return detail::fail(error(std::make_error_code(std::errc::file_exists), "temp_file", string(pattern)));
    }

    expected<string, error> make_temp_dir(string_view dir, string_view pattern) {
        if (detail::temp_pattern_bad(pattern)) [[unlikely]] {
            return detail::fail(error(errc::invalid_path, "make_temp_dir", string(pattern)));
        }
        const string tmp = dir.empty() ? detail::temp_root() : string();   // the directory given is joined as the view it is
        const std::string_view root = dir.empty() ? std::string_view(tmp) : std::string_view(dir);
        for (int attempt = 0; attempt < 10000; ++attempt) {
            auto p = io::path::join(root, detail::temp_name(pattern));
            auto r = mkdir(p, permissions(0700));
            if (r) {
                return p;
            }
            if (!r.error().is_exists()) {
                return detail::fail(r);
            }
        }
        return detail::fail(error(std::make_error_code(std::errc::file_exists), "make_temp_dir", string(pattern)));
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        bool no_sigpipe(int fd) noexcept {
#if defined(F_SETNOSIGPIPE)
            (void)::fcntl(fd, F_SETNOSIGPIPE, 1);
            return false;
#else
            struct ::stat st;
            return ::fstat(fd, &st) == 0 && (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode));
#endif
        }

        // The calls of the syncs below, each waiting for the medium (tens
        // of milliseconds, more on a busy disk): the thread parked for
        // their time (DESIGN 598), once a call, never one park inside another
        static int full_sync_now(int fd) noexcept {
#if defined(__APPLE__)
            if (::fcntl(fd, F_FULLFSYNC) == 0) {
                return 0;
            }
#endif
            return ::fsync(fd);
        }

        template<class F>
        static int sync_parked(F call) noexcept {
            int r;
            sgcl::detail::parked([&] { r = call(); });
            return r;
        }

        int full_sync(int fd) noexcept {
            return sync_parked([fd] { return full_sync_now(fd); });
        }

        int full_sync_retry(int fd) noexcept {
            int r;
            do {
                r = full_sync(fd);
            } while (r != 0 && errno == EINTR);
            return r;
        }

        int data_sync(int fd) noexcept {
#if defined(__linux__)
            return sync_parked([fd] { return ::fdatasync(fd); });
#else
            return full_sync(fd);
#endif
        }

        int barrier_sync(int fd) noexcept {
            return sync_parked([fd] {
#if defined(__APPLE__)
#if defined(F_BARRIERFSYNC)
                if (::fcntl(fd, F_BARRIERFSYNC) == 0) {
                    return 0;
                }
#endif
                return full_sync_now(fd);
#elif defined(__linux__)
                return ::fdatasync(fd);
#else
                return ::fsync(fd);
#endif
            });
        }

        bool is_nonblocking_fd(int fd) noexcept {
            int f = ::fcntl(fd, F_GETFL);
            return f >= 0 && (f & O_NONBLOCK);
        }

        bool set_nonblocking_fd(int fd) noexcept {
            int f = ::fcntl(fd, F_GETFL);
            return f >= 0 && ::fcntl(fd, F_SETFL, f | O_NONBLOCK) == 0;
        }

        // The file closed on every way out, a throw of the read too (a wait
        // on the reactor whose start is refused: closed, then rethrown), as
        // _block_read_text's (RULES 3.13; DESIGN 1151)
        expected<vector<byte>, error> _block_read_file(const string& path) {
        auto f = open(path);
        if (!f) {
            return detail::fail(f);
        }
        expected<vector<byte>, error> r;
        try {
            r = _block_read_open_file(*f, path);
        } catch (...) {
            (void)f->close();
            throw;
        }
        (void)f->close();
        return r;
    }

        string temp_root() noexcept {
            if (sim_disks_present.load(std::memory_order_acquire) && sim_disk_lookup()) [[unlikely]] {
                return string("/tmp");   // a simulated disk's
            }
            const char* t = ::getenv("TMPDIR");
            if (t && *t) {
                return io::path::clean(string(t));
            }
            return string("/tmp");
        }
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        async::task<expected<vector<byte>, error>> _co_read_file(string path) noexcept {   // by value: a task is lazy, the caller's string may be gone before it runs
        co_return co_await async::spawn_blocking(detail::on_disk([path] { return _block_read_file(path); }));
    }

        async::task<expected<string, error>> _co_read_text(string path) noexcept {
        co_return co_await async::spawn_blocking(detail::on_disk([path] { return _block_read_text(path); }));
    }

        async::task<expected<vector<string>, error>> _co_read_lines(string path) noexcept {   // by value: a task is lazy
        co_return co_await async::spawn_blocking(detail::on_disk([path] { return _block_read_lines(path); }));
    }
    }
}

namespace sgcl::inline v1::io {
    expected<file, error> create(const string& path, permissions p) noexcept {
        return open(path, open_flags::write | open_flags::create | open_flags::truncate, p);
    }

    async::task<expected<file, error>> async_open(const string& path, open_flags flags, permissions p) noexcept {
        return detail::on_pool(detail::on_disk([path, flags, p] { return open(path, flags, p); }));
    }

    async::task<expected<file, error>> async_create(const string& path, permissions p) noexcept {
        return detail::on_pool(detail::on_disk([path, p] { return create(path, p); }));
    }

    expected<vector<byte>, error> read_file(string_view path) {
        return detail::_block_read_file(string(path));
    }

    async::task<expected<vector<byte>, error>> async_read_file(const string& path) noexcept {
        return detail::_co_read_file(path);
    }

    expected<string, error> read_text(string_view path) {
        return detail::_block_read_text(string(path));
    }

    async::task<expected<string, error>> async_read_text(const string& path) noexcept {
        return detail::_co_read_text(path);
    }

    expected<vector<string>, error> read_lines(string_view path) {
        return detail::_block_read_lines(string(path));
    }

    async::task<expected<vector<string>, error>> async_read_lines(const string& path) noexcept {
        return detail::_co_read_lines(path);
    }

    namespace detail {
        expected<void, error> _block_write_file(const string& path, const string& text, permissions p) {
        return _block_write_file(path, detail::bytes_of(text), p);
    }

        expected<void, error> _block_write_file(const string& path, const string& text, const write_options& o) {
            return _block_write_file(path, detail::bytes_of(text), o);
        }

        expected<void, error> _block_append_file(const string& path, const string& text, permissions p) {
        return _block_append_file(path, detail::bytes_of(text), p);
    }
    }

    expected<void, error> write_file(string_view path, string_view text, permissions p) {
        return detail::_block_write_file(string(path), detail::bytes_of(text), p);
    }

    async::task<expected<void, error>> async_write_file(const string& path, const string& text, permissions p) noexcept {
        return detail::_co_write_file(path, text, p);
    }

    expected<void, error> write_file(string_view path, span<const byte> data, permissions p) {
        return detail::_block_write_file(string(path), data, p);
    }

    async::task<expected<void, error>> async_write_file(const string& path, const slice<const byte>& data, permissions p) noexcept {
        return detail::_co_write_file(path, data, p);
    }

    expected<void, error> write_file(string_view path, string_view text, const write_options& o) {
        return detail::_block_write_file(string(path), detail::bytes_of(text), o);
    }

    expected<void, error> write_file(string_view path, span<const byte> data, const write_options& o) {
        return detail::_block_write_file(string(path), data, o);
    }

    async::task<expected<void, error>> async_write_file(const string& path, const string& text, write_options o) noexcept {
        return detail::_co_write_file(path, text, o);
    }

    async::task<expected<void, error>> async_write_file(const string& path, const slice<const byte>& data, write_options o) noexcept {
        return detail::_co_write_file(path, data, o);
    }

    expected<void, error> append_file(string_view path, string_view text, permissions p) {
        return detail::_block_append_file(string(path), detail::bytes_of(text), p);
    }

    async::task<expected<void, error>> async_append_file(const string& path, const string& text, permissions p) noexcept {
        return detail::_co_append_file(path, text, p);
    }

    expected<void, error> append_file(string_view path, span<const byte> data, permissions p) {
        return detail::_block_append_file(string(path), data, p);
    }

    async::task<expected<void, error>> async_append_file(const string& path, const slice<const byte>& data, permissions p) noexcept {
        return detail::_co_append_file(path, data, p);
    }

    async::task<expected<file, error>> async_temp_file(const string& dir, const string& pattern) noexcept {
        return detail::on_pool(detail::on_disk([dir, pattern] { return temp_file(dir, pattern); }));
    }

    async::task<expected<string, error>> async_make_temp_dir(const string& dir, const string& pattern) noexcept {
        return detail::on_pool(detail::on_disk([dir, pattern] { return make_temp_dir(dir, pattern); }));
    }
}
