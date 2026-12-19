//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/jsonrpc/methods.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>

#include <sgcl/net/jsonrpc/methods.h>
#include <mutex>

#include <cstddef>

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        struct RpcMethodsState {
            std::mutex lock;
            map<string, RpcMethod> table;
            size_t max_batch = 1000;          // requests of one batch; zero: no limit
            size_t batch_concurrency = 32;    // a batch's requests that wait, running at once
        };
    }
}
