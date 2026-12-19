//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <tests/types.h>

#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace slog_test {
    // The time of every record held at one instant: a manual clock
    // installed, its wall time put at `ns`
    struct FixedTime {
        explicit FixedTime(int64_t ns) {
            clock.install();
            sgcl::detail::manual_clock_wall_origin.store(ns, std::memory_order_relaxed);
        }

        async::manual_clock clock;
    };

    // A writer that takes `limit` bytes and then fails, as a connection or
    // a disk does half-way through a write: the write that would pass the
    // limit keeps the bytes up to it and returns an error. That error
    // carries no count, as the library's own streams report a failed write
    // (net's connections, io's files and descriptors: count() 0 however
    // many bytes the system took; docs/sgcl/io/error/count.md), or, with
    // `counted`, the count of the bytes it kept (io::family::writer's
    // contract: "the error, which carries how many bytes went before it",
    // where the stream knows). After it, every write fails with nothing
    // taken, or, with `goes_on`, is taken whole: a stream that failed once
    // and then took writes again (a disk that had room again, a connection
    // whose write deadline the program moved on)
    struct CutSink {
    public:
        using families = sgcl::families<io::family::writer>;

        CutSink(size_t limit, bool goes_on, bool counted = false) noexcept
        : limit(limit), goes_on(goes_on), counted(counted) {
        }

        size_t limit;
        bool goes_on;
        bool counted;
        bool failed = false;
        size_t writes_after = 0;   // the writes made after the first failure
        std::string taken;         // plain: a test's; what the stream holds

        expected<size_t, io::error> write(span<const byte> d) {
            const char* p = reinterpret_cast<const char*>(d.data());
            if (failed) {
                ++writes_after;
                if (!goes_on) {
                    return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), string("write")));
                }
                taken.append(p, d.size());
                return d.size();
            }
            if (taken.size() + d.size() > limit) {
                const size_t k = limit - taken.size();
                taken.append(p, k);
                failed = true;
                return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), string("write"), string(), counted ? k : 0));
            }
            taken.append(p, d.size());
            return d.size();
        }
    };

    inline std::string text_of(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // What f writes through a text logger and a JSON logger in UTC, from
    // any level
    template<class F>
    std::pair<std::string, std::string> both(F&& f) {
        io::buffer out;
        f(slog::logger(slog::options{.out = out, .level = slog::level(-100), .utc = true}));
        std::string text = text_of(out);
        out.clear();
        f(slog::logger(slog::options{.out = out, .level = slog::level(-100), .json = true, .utc = true}));
        return {text, text_of(out)};
    }
}
