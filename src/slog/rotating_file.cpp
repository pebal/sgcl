//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/rotating_file.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/rotating_file.h>
#include <sgcl/time/datetime.h>
#include <src/slog/rotating_file_state.h>
#include <sgcl/async/select.h>   // async::select (the hang-up signal or the stop)
#include <sgcl/async/blocking.h>
#include <sgcl/async/signal.h>
#include <sgcl/async/select.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::slog {
    namespace detail {
        bool rotated_rest(std::string_view rest) noexcept {
            static constexpr std::string_view Shape = "0000-00-00T00-00-00.000";
            if (rest.size() < Shape.size()) {
                return false;
            }
            for (size_t i = 0; i < Shape.size(); ++i) {
                const char c = rest[i];
                if (Shape[i] == '0' ? (c < '0' || c > '9') : c != Shape[i]) {
                    return false;
                }
            }
            rest.remove_prefix(Shape.size());
            if (rest.empty()) {
                return true;
            }
            if (rest.size() < 2 || rest[0] != '-') {
                return false;
            }
            for (char c : rest.substr(1)) {
                if (c < '0' || c > '9') {
                    return false;
                }
            }
            return true;
        }

        bool sync_path(const string& path) noexcept {
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                return false;
            }
            const int r = io::detail::full_sync_retry(fd);
            ::close(fd);
            return r == 0;
        }

        // The channel of SIGHUP, or the error of the signals' pipe or
        // thread that cannot be made (async::signals' std::system_error,
        // thrown before any handler is installed or any channel
        // registered): the open that asked for the watch fails with it,
        // since SIGHUP's default disposition ends the process (DESIGN 1139)
        expected<async::channel<int>, io::error> sighup_channel(const string& path) noexcept {
            try {
                return async::signals({SIGHUP});
            } catch (const std::system_error& e) {
                return unexpected(io::error(e.code(), "signals", path));
            }
        }

        // The registration of the watch's channel dropped: the last one of
        // SIGHUP gives the signal back the disposition it had before the
        // first (async::signals), so no handler the program no longer asks
        // for is left installed (DESIGN 1139)
        void forget_sighup(const async::channel<int>& hup) noexcept {
            async::detail::signals_instance().forget(async::detail::ChannelAccess::state(hup).get());
        }

        // Ends at the stop (close) or, for a file let go of without close,
        // at the first SIGHUP after its state is gone; either way its
        // registration forgotten first
        async::task<> rotating_watch(weak_ptr<RotatingState> file, async::channel<int> hup, async::stop_token stop) {
            for (;;) {
                if (co_await async::select(hup.on_receive([](optional<int>) {}), stop.on_stop([] {})) == 1) {
                    forget_sighup(hup);
                    co_return;
                }
                auto s = file.lock();
                if (!s) {
                    forget_sighup(hup);
                    co_return;
                }
                (void)s->reopen();
            }
        }
    }

    expected<rotating_file, io::error> rotating_file::open(const string& path, const rotation& r) noexcept {
        tracked_ptr<detail::RotatingState> s = make_tracked<detail::RotatingState>();
        s->path = path;
        s->r = r;
        // the extension: from the last dot of the file's name, unless
        // that dot starts the name (logs/.app has none: its rotated
        // files are logs/.app-<time>, which the retention finds; audit
        // io-slog 15)
        std::string_view whole(path.data(), path.size());
        const size_t slash = whole.rfind('/');
        const size_t name = slash == std::string_view::npos ? 0 : slash + 1;
        const size_t dot = whole.rfind('.');
        const size_t cut = dot != std::string_view::npos && dot > name ? dot : whole.size();
        s->ext = string(whole.substr(cut));
        s->stem = string(whole.substr(0, cut));
        auto f = detail::RotatingState::open_file(path);
        if (!f) {
            return unexpected(f.error());
        }
        s->current.store(*f);
        auto info = io::stat(path);
        s->size.store(info ? info->size : 0, std::memory_order_relaxed);
        s->next.store(s->next_time(time::now().unix_nano()), std::memory_order_relaxed);
        if (r.reopen_on_sighup) {
            auto hup = detail::sighup_channel(path);   // the handler in place before open returns: a SIGHUP after it is the watch's
            if (!hup) {
                (void)s->current.load().close();   // the file it opened let go of: nothing of the open stays (RULES 3.13)
                return unexpected(hup.error());
            }
            s->sighup = *hup;   // close() forgets it at once (DESIGN 1139)
            async::detail::QuietWakes quiet;   // noexcept: where the workers cannot start, the watch is queued for their next start (DESIGN 1130)
            async::go(detail::rotating_watch(weak_ptr<detail::RotatingState>(s), *hup, s->watch.token()));
        }
        return rotating_file(std::move(s));
    }

    namespace {
        // A write on the blocking pool: the handle and the data held by the
        // job (the slice holds its owner: the job may outlive a frame let go
        // of)
        async::task<expected<size_t, io::error>> write_on_pool(rotating_file self, slice<const byte> data) noexcept {
            co_return co_await async::spawn_blocking([self, data]() { return self.write(data); });
        }
    }

    auto rotating_file::async_write(const slice<const byte>& data) const noexcept -> async::task<expected<size_t, io::error>> {
        return write_on_pool(*this, data);
    }

    namespace detail {
        expected<size_t, io::error> RotatingState::write(span<const byte> data) {
            return RotatingMake::make(tracked_ptr<RotatingState>(this)).write(data);
        }

        expected<void, io::error> RotatingState::close() {
            return RotatingMake::make(tracked_ptr<RotatingState>(this)).close();
        }
    }

    auto rotating_file::write(span<const byte> data) const -> expected<size_t, io::error> {
        detail::RotatingState& s = *_s;
        for (int attempt = 0;; ++attempt) {
            if (s.closed.load(std::memory_order_acquire)) [[unlikely]] {
                return unexpected(io::error(io::errc::closed, "write", s.path));
            }
            io::file f = s.current.load();
            uint64_t size = s.size.load(std::memory_order_relaxed);
            bool past = s.r.max_size != 0 && size != 0 && size + data.size() > s.r.max_size;
            if (!past && s.r.at) {
                past = time::now().unix_nano() >= s.next.load(std::memory_order_relaxed);
            }
            if (past) [[unlikely]] {
                if (auto e = s.rotate(f, false); !e) {
                    s.rotation_failed(e.error());   // the record still written, to the file it had
                } else {
                    f = s.current.load();
                }
            }
            auto r = f.write(data);
            if (!r && r.error().is_closed() && attempt < 64 && !s.closed.load(std::memory_order_acquire)) [[unlikely]] {
                continue;   // a rotation closed the descriptor taken before its swap: made again on the new file
            }
            if (r) {
                s.size.fetch_add(*r, std::memory_order_relaxed);
            }
            return r;
        }
    }

    auto rotating_file::rotate() const -> expected<void, io::error> {
        if (_s->closed.load(std::memory_order_acquire)) {
            return unexpected(io::error(io::errc::closed, "rotate", _s->path));
        }
        return _s->rotate(_s->current.load(), true);
    }

    auto rotating_file::reopen() const -> expected<void, io::error> {
        return _s->reopen();
    }

    auto rotating_file::close() const noexcept -> expected<void, io::error> {
        if (_s->closed.exchange(true, std::memory_order_acq_rel)) {
            return {};
        }
        if (_s->sighup) {
            detail::forget_sighup(*_s->sighup);   // the registration dropped before close returns, not when the watch next runs (DESIGN 1139)
        }
        {
            // The stop wakes the watch, and a wake that must start the
            // workers and cannot would throw (async's rule 5) with the file
            // still open: quiet, the watch is queued for the workers' next
            // start and close goes on to the file (DESIGN 1139)
            async::detail::QuietWakes quiet;
            _s->watch.request_stop();
        }
        return _s->current.load().close();
    }

    auto rotating_file::path() const noexcept -> string {
        return _s->path;
    }

    uint64_t rotating_file::size() const noexcept {
        return _s->size.load(std::memory_order_relaxed);
    }

    namespace detail {
        auto RotatingAccess::current(const rotating_file& f) noexcept -> io::file {
            return f._s->current.load();
        }
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<slog::detail::RotatingState>() noexcept {
        return make_writer_table<slog::detail::RotatingState>();
    }
}
