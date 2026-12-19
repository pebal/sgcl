//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the test hook of
// sgcl/net/http/uploads.h

#include <sgcl/core/detail/api.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::net::http::detail {
    // tests: the syncs of appended bytes that succeeded (one per
    // acknowledged append that wrote any)
    SGCL_API extern constinit std::atomic<uint64_t> upload_syncs;
}
