//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/clock.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/clock.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1 {
    namespace detail {
        constinit std::atomic<bool> manual_clock_installed = {false};

        constinit std::atomic<time_point::rep> manual_clock_now = {0};

        constinit std::atomic<time_point::rep> manual_clock_origin = {0};

        constinit std::atomic<int64_t> manual_clock_wall_origin = {0};
    }
}
