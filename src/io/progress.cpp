//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/progress.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/io/progress.h>
#include <sgcl/io/terminal.h>
#include <src/io/progress_state.h>
#include <src/io/detail/columns.h>
#include <sgcl/core/detail/park.h>
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>

namespace sgcl::inline v1::io {
    namespace detail {
        std::string progress_count(double v, bool bytes) noexcept {
            char b[32];
            if (!bytes) {
                std::snprintf(b, sizeof b, "%.0f", v);
                return b;
            }
            static constexpr const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
            int u = 0;
            while (v >= 1024 && u < 5) {
                v /= 1024;
                ++u;
            }
            if (u == 0) {
                std::snprintf(b, sizeof b, "%.0f B", v);
            } else {
                std::snprintf(b, sizeof b, "%.1f %s", v, units[u]);
            }
            return b;
        }

        std::string progress_time(double seconds) noexcept {
            const long s = seconds < 0 ? 0 : seconds > 359999 ? 359999 : long(seconds + 0.5);
            char b[32];
            if (s >= 3600) {
                std::snprintf(b, sizeof b, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
            } else {
                std::snprintf(b, sizeof b, "%ld:%02ld", s / 60, s % 60);
            }
            return b;
        }

        std::string progress_line(std::string_view label, uint64_t done, uint64_t total, double elapsed, bool bytes,
                                         int columns) noexcept {
            const double rate = elapsed > 0 ? double(done) / elapsed : 0;
            std::string tail;
            if (total) {
                const uint64_t shown = done > total ? total : done;
                char percent[8];
                std::snprintf(percent, sizeof percent, "%3d%%", int(double(shown) * 100 / double(total)));
                tail += percent;
                tail += "  " + progress_count(double(done), bytes) + "/" + progress_count(double(total), bytes);
            } else {
                tail += progress_count(double(done), bytes);
            }
            if (elapsed > 0) {
                tail += "  " + progress_count(rate, bytes) + "/s";
            }
            if (total && done < total && rate > 0) {
                tail += "  " + progress_time(double(total - done) / rate);
            }
            std::string line = sgcl::detail::escape_controls(label);
            if (!line.empty()) {
                line += ' ';
            }
            const int used = text_columns(line);
            const int room = columns - used - int(tail.size()) - 5;   // the brackets, two spaces and the last column, where a terminal would wrap
            if (total && room >= 10) {
                const int width = room > 50 ? 50 : room;
                const uint64_t shown = done > total ? total : done;
                const int full = int(double(shown) * width / double(total));
                line += '[';
                line.append(size_t(full), '=');
                if (full < width) {
                    line += '>';
                    line.append(size_t(width - full - 1), ' ');
                }
                line += "]  ";
            }
            line += tail;
            if (columns > 0) {
                cut_to_columns(line, columns - 1);
            }
            return line;
        }
    }

    progress::progress(uint64_t total, const progress_options& options) noexcept
    : _state(make_tracked<detail::ProgressState>()) {
        _state->total.store(total, std::memory_order_relaxed);
        _state->options = options;
        _state->terminal = ::isatty(options.fd) == 1;
        if (options.columns > 0) {
            _state->columns = options.columns;
        } else if (auto size = get_terminal_size(options.fd)) {
            _state->columns = size->columns;
        }
    }

    void progress::add(uint64_t n) noexcept {
        _state->done.fetch_add(n, std::memory_order_relaxed);
        _maybe_draw();
    }

    void progress::set(uint64_t done) noexcept {
        _state->done.store(done, std::memory_order_relaxed);
        _maybe_draw();
    }

    void progress::set_total(uint64_t total) noexcept {
        _state->total.store(total, std::memory_order_relaxed);
        _maybe_draw();
    }

    uint64_t progress::done() const noexcept {
        return _state->done.load(std::memory_order_relaxed);
    }

    uint64_t progress::total() const noexcept {
        return _state->total.load(std::memory_order_relaxed);
    }

    auto progress::line(int columns) const noexcept -> string {
        auto& s = *_state;
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
        return string(detail::progress_line(s.options.label.as_string_view(), done(), total(), elapsed, s.options.bytes,
                                            columns > 0 ? columns : s.columns));
    }

    void progress::finish() noexcept {
        auto& s = *_state;
        if (s.finished.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        if (s.terminal) {
            std::lock_guard lock(s.drawing);
            _draw("\n");
        }
    }

    void progress::_maybe_draw() noexcept {
        auto& s = *_state;
        if (!s.terminal || s.finished.load(std::memory_order_relaxed)) {
            return;
        }
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t last = s.last_draw.load(std::memory_order_relaxed);
        if (now - last < s.options.interval.nanoseconds() || !s.last_draw.compare_exchange_strong(last, now, std::memory_order_relaxed)) {
            return;
        }
        std::unique_lock lock(s.drawing, std::try_to_lock);
        if (lock && !s.finished.load(std::memory_order_relaxed)) {
            _draw("");
        }
    }

    void progress::_draw(const char* after) noexcept {
        string text = line();
        std::string out = "\r" + std::string(text.as_string_view()) + "\x1b[K" + after;
        const char* p = out.data();
        size_t left = out.size();
        while (left) {
            ssize_t n;
            sgcl::detail::parked([&] { n = ::write(_state->options.fd, p, sgcl::detail::os::io_count(left)); });   // a terminal (stopped, its output held) or a full pipe waits: parked (DESIGN 598)
            if (n <= 0) {
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                return;
            }
            p += n;
            left -= size_t(n);
        }
    }
}
