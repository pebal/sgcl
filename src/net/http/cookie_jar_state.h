//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/cookie_jar.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <sgcl/net/http/cookie_jar.h>
#include <mutex>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct JarState {
            std::mutex lock;
            map<string, vector<JarEntry>> buckets;
            size_t count = 0;
            uint64_t next_sequence = 0;
            size_t max_cookies = 3000;
            size_t max_cookies_per_domain = 180;
        };
    }
}
