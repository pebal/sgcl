//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the test hook of
// sgcl/net/http/load_shed.h

#include <sgcl/core/detail/api.h>
#include <sgcl/net/http/request.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::net::http::detail {
    // tests: the queue delay of a request in nanoseconds instead of the
    // measured one (and no probe); a result below 0 measures it
    SGCL_API extern constinit std::atomic<int64_t (*)(const request&)> load_shed_test_delay;
}
