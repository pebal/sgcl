//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's settings: every one in detail/settings.h, which the
// library's headers include, and here the collector's sleep times, the
// only ones that need <chrono>.

#include <chrono>

namespace sgcl::inline v1::config {
    [[maybe_unused]] static constexpr auto   long_sleep_time = std::chrono::seconds(30);
    [[maybe_unused]] static constexpr auto   short_sleep_time = std::chrono::seconds(3);
    // The sleep between cycles while the committed memory is above
    // heap_pressure_percent of the commit limit (settings.h)
    [[maybe_unused]] static constexpr auto   pressure_sleep_time = std::chrono::milliseconds(100);
}
