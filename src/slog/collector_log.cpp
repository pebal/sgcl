//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/collector_log.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/scheduler.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/diagnostics.h>
#include <sgcl/slog/collector_log.h>
#include <sgcl/core/box.h>
#include <sgcl/slog/detail/output.h>
#include <sgcl/slog/logger.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::slog {
    namespace detail {
        CollectorQueue& collector_queue() noexcept {
            static CollectorQueue* q = new CollectorQueue;
            return *q;
        }

        sgcl::atomic<logger>& collector_target() noexcept {
            static box<sgcl::atomic<logger>>* word = new box<sgcl::atomic<logger>>();
            return **word;
        }
    }
}

namespace sgcl::inline v1::slog {
    namespace detail {
        std::string_view trimmed(std::string_view s) noexcept {
            while (!s.empty() && s.front() == ' ') {
                s.remove_prefix(1);
            }
            while (!s.empty() && s.back() == ' ') {
                s.remove_suffix(1);
            }
            return s;
        }

        bool cycle_line(std::string_view line, CycleLine& c) noexcept {
            constexpr std::string_view Prefix = "[sgcl] ";
            if (line.substr(0, Prefix.size()) != Prefix) {
                return false;
            }
            line.remove_prefix(Prefix.size());
            if (line.substr(0, 11) != "mem allocs:") {
                return false;
            }
            int found = 0;
            while (!line.empty()) {
                const size_t comma = line.find(',');
                std::string_view part = line.substr(0, comma);
                line = comma == std::string_view::npos ? std::string_view() : line.substr(comma + 1);
                const size_t colon = part.find(':');
                if (colon == std::string_view::npos) {
                    return false;
                }
                const std::string_view key = trimmed(part.substr(0, colon));
                std::string_view value = trimmed(part.substr(colon + 1));
                const std::string text(value);
                const uint64_t u = std::strtoull(text.c_str(), nullptr, 10);
                if (key == "mem allocs") {
                    c.mem_allocs = u;
                } else if (key == "mem removed") {
                    c.mem_removed = u;
                } else if (key == "total mem") {
                    c.total_mem = u;
                } else if (key == "objects created") {
                    c.objects_created = u;
                } else if (key == "objects removed") {
                    c.objects_removed = u;
                } else if (key == "live objects") {
                    c.live_objects = u;
                } else if (key == "cycle") {
                    c.cycle = value;
                } else if (key == "helpers") {   // "on  used: 3"
                    c.helpers = value.substr(0, 2) == "on";
                    const size_t used = value.find("used:");
                    if (used != std::string_view::npos) {
                        c.helpers_used = std::strtoull(std::string(value.substr(used + 5)).c_str(), nullptr, 10);
                    }
                } else if (key == "time") {
                    c.time_ms = std::strtod(text.c_str(), nullptr);
                } else if (key == "total time") {
                    c.total_time_ms = std::strtod(text.c_str(), nullptr);
                } else {
                    return false;
                }
                ++found;
            }
            return found == 10;   // ten fields between the commas: the helpers' "used:" is inside theirs
        }

        void log_collector_line(const logger& log, const CollectorLine& l) {
            CycleLine c;
            if (l.level == 2 && cycle_line(l.text, c)) {
                log.info("collector", "verbosity", l.level, "mem_allocs", c.mem_allocs, "mem_removed", c.mem_removed, "total_mem", c.total_mem,
                         "objects_created", c.objects_created, "objects_removed", c.objects_removed, "live_objects", c.live_objects,
                         "cycle", c.cycle, "helpers", c.helpers, "helpers_used", c.helpers_used, "time_ms", c.time_ms, "total_time_ms", c.total_time_ms);
                return;
            }
            std::string_view text = l.text;
            if (text.substr(0, 7) == "[sgcl] ") {
                text.remove_prefix(7);
            }
            log.info("collector", "verbosity", l.level, "line", text);
        }

        void drain_collector() noexcept {
            thread_local bool draining = false;
            if (draining) {
                return;
            }
            draining = true;
            std::vector<CollectorLine> taken;
            uint64_t dropped = 0;
            {
                CollectorQueue& q = collector_queue();
                std::lock_guard<std::mutex> g(q.lock);
                taken.swap(q.lines);
                dropped = std::exchange(q.dropped, 0);
                collector_pending.store(false, std::memory_order_relaxed);
            }
            if (!taken.empty() || dropped) {
                try {
                    const logger log = collector_target().load(std::memory_order_acquire);
                    for (const auto& l : taken) {
                        log_collector_line(log, l);
                    }
                    if (dropped) {
                        log.warn("collector lines dropped", "count", dropped);
                    }
                } catch (...) {
                }
            }
            draining = false;
        }
    }

    void collector_log(const logger& log) noexcept {
        detail::collector_target().store(log, std::memory_order_release);
        detail::collector_drain.store(&detail::drain_collector, std::memory_order_release);
        static std::once_flag once;
        std::call_once(once, [] {
            (void)detail::collector_queue();
            async::detail::worker_idle_hook.store(&detail::worker_idle, std::memory_order_relaxed);
            // drained, then every batch written: a buffered target whose
            // batch hooks came after this call had its batches written
            // before this runs
            std::atexit([] {
                detail::drain_collector();
                detail::write_all_waiting();
            });
            std::at_quick_exit([] {
                detail::drain_collector();
                detail::write_all_waiting();
            });
        });
        sgcl::detail::diagnostic_sink.store(&detail::collector_sink, std::memory_order_release);
    }
}
