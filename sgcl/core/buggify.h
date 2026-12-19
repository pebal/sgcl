//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>   // source_location
#include <sgcl/core/detail/api.h>   // IWYU pragma: keep (needed by the simulation variant); SGCL_API
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/detail/settings.h>   // SGCL_SIMULATION

#include <atomic>   // IWYU pragma: keep (needed by the simulation variant)
#include <cstdint>
#include <type_traits>

namespace sgcl::inline v1 {
    // The points where a deterministic simulation (sgcl::sim, DESIGN 531,
    // 609) may make something go wrong on purpose, FoundationDB's BUGGIFY:
    // `if (buggify()) { ... }` around a failure the real system can
    // produce (a short read, a refused connect, a late timer), so that the
    // paths that handle it run in the simulation as often as the seeds
    // ask, not once a year in production. In the library without the
    // simulation (the one every program links) buggify() is a constant
    // false and the branch it guards is not compiled; in the library's
    // simulation variant (sgcl_sim, SGCL_SIMULATION=1) it is one relaxed
    // load while no simulation runs, and the world's seeded decision during
    // a run. The classes say what may go wrong: a run turns classes off as
    // a whole (sim::options::faults, swarm testing), a point names its own.
    enum class fault : uint32_t {
        none             = 0,
        short_io         = 1u << 0,    // a read or write moves fewer bytes than asked and than it could
        io_error         = 1u << 1,    // EIO from a device (read, write, sync)
        no_space         = 1u << 2,    // ENOSPC
        too_many_files   = 1u << 3,    // EMFILE from an open or an accept
        slow_io          = 1u << 4,    // a device operation takes much longer
        delayed_wake     = 1u << 5,    // a task made ready runs later (a busy worker)
        late_timer       = 1u << 6,    // a timer fires after its point (coalescing, load)
        pool_saturated   = 1u << 7,    // a blocking job waits for a free pool thread
        connection_reset = 1u << 8,    // ECONNRESET on a live connection
        connect_error    = 1u << 9,    // a connect refused or timed out though the listener is there
        timeout          = 1u << 10,   // a segment held back past the reader's deadline
        accept_error     = 1u << 11,   // ECONNABORTED or EMFILE from an accept
        dns_failure      = 1u << 12,   // SERVFAIL for a name that exists
        stale_connection = 1u << 13,   // a pooled connection closed by its peer as it is taken
        server_close     = 1u << 14,   // a server ends a keep-alive connection after a response
        flow_control     = 1u << 15,   // an HTTP/2 window update held back
        small_buffers    = 1u << 16,   // knobs at their smallest: buffers filled a few bytes at a time
        user             = 1u << 31,   // the program's own points
        all              = 0xFFFFFFFFu
    };

    // The classes together
    SGCL_INLINE_HOT constexpr fault operator|(fault a, fault b) noexcept {
        return static_cast<fault>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
    }

    // Whether the two share a class, as open_flags's & answers
    SGCL_INLINE_HOT constexpr bool operator&(fault a, fault b) noexcept {
        return (static_cast<uint32_t>(a) & static_cast<uint32_t>(b)) != 0;
    }

    // Every class but a's: `fault::all & ~fault::slow_io` is spelled `~fault::slow_io`
    SGCL_INLINE_HOT constexpr fault operator~(fault a) noexcept {
        return static_cast<fault>(~static_cast<uint32_t>(a));
    }

#if SGCL_SIMULATION
    namespace detail {
        // A run in progress (sim::run): the one load of a point outside it
        SGCL_API extern constinit std::atomic<bool> sim_running;

        // The world's decision at a point: the class on for the run and the
        // task's machine, the site live in this run, this hit drawn
        SGCL_API bool sim_buggify(fault f, const char* file, uint_least32_t line, uint_least32_t column) noexcept;

        // The same for a knob: decided once per site and run
        SGCL_API bool sim_buggify_knob(fault f, const char* file, uint_least32_t line, uint_least32_t column) noexcept;
    }

    // Whether the running simulation injects the fault here: false outside
    // a run, and in a library built without the simulation always
    SGCL_INLINE_HOT bool buggify(fault f = fault::user, source_location where = source_location::current()) noexcept {
        if (!detail::sim_running.load(std::memory_order_relaxed)) [[likely]] {
            return false;
        }
        return detail::sim_buggify(f, where.file_name(), where.line(), where.column());
    }

    // A knob: `normal`, or `simulated` (a buffer of 3 bytes, a pool of one)
    // when the running simulation chooses so; the choice holds for the
    // whole run at that site
    template<class T>
    SGCL_INLINE_HOT T buggify_value(fault f, T normal, T simulated, source_location where = source_location::current()) noexcept(std::is_nothrow_move_constructible_v<T>) {
        if (detail::sim_running.load(std::memory_order_relaxed) && detail::sim_buggify_knob(f, where.file_name(), where.line(), where.column())) {
            return simulated;
        }
        return normal;
    }
#else
    // Whether the running simulation injects the fault here: false outside
    // a run, and in a library built without the simulation always
    SGCL_INLINE_HOT constexpr bool buggify(fault = fault::user, source_location = source_location::current()) noexcept {
        return false;
    }

    // A knob: `normal`, or `simulated` when the running simulation chooses
    // so; without the simulation always `normal`
    template<class T>
    SGCL_INLINE_HOT constexpr T buggify_value(fault, T normal, T, source_location = source_location::current()) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return normal;
    }
#endif
}
