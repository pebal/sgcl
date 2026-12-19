//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/diagnostics.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/core/detail/os.h>
#include <sgcl/slog/logger.h>
#include <sgcl/slog/detail/output.h>
#include <sgcl/core/atomic.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

// The collector's own lines (SGCL_LOG_PRINT_LEVEL, core/config.h) as
// records of a logger instead of lines on std::cout (DESIGN 283, Q7).
// Nothing changes until collector_log is called: the lines stay on
// std::cout byte for byte, and a program that includes slog without the
// call (a benchmark that parses them) sees them there as before.
//
// A line comes from the collector's thread or from a thread's
// registration, where nothing managed may be touched. The sink copies it
// into a queue of plain memory and flags it; a thread that may log takes
// the queue: a worker on its way to sleep, the next record of any logger,
// flush(), the exit. The level of the macro that asked for the line is the
// attribute `verbosity` (1 to 3); the line of a cycle (level 2) is its
// numbers as attributes, every other line its text.
namespace sgcl::inline v1::slog {
    namespace detail {
        struct CollectorLine {
            int level;
            std::string text;
        };

        struct CollectorQueue {
            static constexpr size_t Most = 4096;   // lines kept while no thread takes them; past it counted and dropped

            std::mutex lock;
            std::vector<CollectorLine> lines;
            uint64_t dropped = 0;
        };

        // Made once and never destroyed: a line may come while the
        // program's statics go
        SGCL_API CollectorQueue& collector_queue() noexcept;

        // The logger the lines go to, made once and never destroyed, as
        // the default logger's word is
        SGCL_API sgcl::atomic<logger>& collector_target() noexcept;

        SGCL_INLINE_HOT void collector_sink(int level, const char* text, size_t n) noexcept {
            {
                CollectorQueue& q = collector_queue();
                std::lock_guard<std::mutex> g(q.lock);
                if (q.lines.size() >= CollectorQueue::Most) {
                    ++q.dropped;
                } else {
                    q.lines.push_back(CollectorLine{level, std::string(text, n)});
                }
            }
            collector_pending.store(true, std::memory_order_release);
        }

        // The numbers of a cycle's line ("[sgcl] mem allocs:  12,    mem
        // removed: ..."): false when the line is not one
        struct CycleLine {
            uint64_t mem_allocs = 0, mem_removed = 0, total_mem = 0;
            uint64_t objects_created = 0, objects_removed = 0, live_objects = 0;
            std::string_view cycle;
            bool helpers = false;
            uint64_t helpers_used = 0;
            double time_ms = 0, total_time_ms = 0;
        };

        SGCL_API std::string_view trimmed(std::string_view s) noexcept;

        SGCL_API bool cycle_line(std::string_view line, CycleLine& c) noexcept;

        SGCL_API void log_collector_line(const logger& log, const CollectorLine& l);

        // The waiting lines logged, on a thread that may log; not again
        // from inside itself (a record of its own that finds lines waiting)
        SGCL_API void drain_collector() noexcept;
    }

    // The collector's lines (SGCL_LOG_PRINT_LEVEL above 0) as records of
    // log from now on, at info, `msg=collector`: a line of a cycle as its
    // numbers, any other as its text. Without the macro the collector says
    // nothing and neither does this. Called again: to that logger instead
    SGCL_API void collector_log(const logger& log) noexcept;

    // Through the default logger
    SGCL_INLINE_HOT void collector_log() noexcept {
        collector_log(default_logger());
    }
}
