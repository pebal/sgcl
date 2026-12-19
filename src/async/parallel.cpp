//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/parallel.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/parallel.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/ticks.h>
#include <sgcl/core/tracked_ptr.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        unsigned parallel_lanes(const parallel_options& o) noexcept {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                return 1;   // one lane: the caller computes everything, as the contract allows
            }
#endif
            if (o.lanes) {
                return o.lanes;
            }
            try {
                return scheduler_instance().workers();
            } catch (const std::system_error&) {
                return 1;
            }
        }

        ParallelSpace parallel_space(uint64_t count, const parallel_options& o) noexcept {
            ParallelSpace s;
            s.count = count;
            if (count <= 1) {
                s.chunks = count;
                return s;
            }
            const unsigned lanes = parallel_lanes(o);
            uint64_t g = o.grain;
            if (g == 0) {
                g = std::max<uint64_t>(1, count / (uint64_t(lanes) * ParallelClaimsPerLane));
            }
            g = std::max(g, (count - 1) / ParallelMaxChunks + 1);
            s.grain = g;
            s.chunks = (count - 1) / g + 1;
            s.lanes = (unsigned)std::min<uint64_t>(lanes, s.chunks);
            return s;
        }

        void parallel_start(const tracked_ptr<ParallelState>& state, unsigned lanes) noexcept {
            for (unsigned lane = 1; lane < lanes; ++lane) {
                try {
                    go(parallel_lane(state, lane));
                } catch (const std::system_error&) {
                    return;
                }
            }
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        uint64_t ParallelState::claim(unsigned lane) noexcept {
            uint64_t done = 0;
            for (;;) {
                if (_stopped.load(std::memory_order_relaxed)) [[unlikely]] {
                    // a lane threw: the chunks nobody claimed yet are
                    // given up, by the one lane whose exchange gets them
                    auto left = _next.exchange(_chunks, std::memory_order_relaxed);
                    if (left < _chunks) {
                        done += _chunks - left;
                    }
                    return done;
                }
                auto c = _next.fetch_add(1, std::memory_order_relaxed);
                if (c >= _chunks) {
                    return done;
                }
                const uint64_t first = c * _grain;
                const uint64_t last = first + std::min(_grain, _count - first);
                try {
                    _run(_job, c, first, last, lane);
                } catch (...) {
                    _fail();
                }
                ++done;
            }
        }

        void ParallelState::wait(uint64_t done) noexcept {
            const uint64_t mine = done + 1;
            if (_pending.fetch_sub(mine, std::memory_order_seq_cst) == mine) {
                return;
            }
            const uint64_t until = spin_until();
            detail::Backoff<32> backoff;
            do {
                if (_pending.load(std::memory_order_acquire) == 0) {
                    return;
                }
                backoff();
            } while (cpu_ticks() < until);
            _sleeping.store(true, std::memory_order_seq_cst);
            for (auto v = _pending.load(std::memory_order_seq_cst); v != 0; v = _pending.load(std::memory_order_seq_cst)) {
                sgcl::detail::parked([&] { _pending.wait(v, std::memory_order_seq_cst); });
            }
        }

        void ParallelState::rethrow() {
            if (_error) {
                std::rethrow_exception(std::exchange(_error, nullptr));
            }
        }

        void ParallelState::_fail() noexcept {
            if (!_stopped.exchange(true, std::memory_order_acq_rel)) {
                _error = std::current_exception();
            }
        }

        task<> parallel_lane(tracked_ptr<ParallelState> state, unsigned lane) {
            state->lane(lane);
            co_return;
        }
    }
}
