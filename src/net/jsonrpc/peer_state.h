//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/jsonrpc/peer.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/jsonrpc/methods.h>

#include <sgcl/net/jsonrpc/peer.h>
#include <src/net/detail/limits.h>
#include <atomic>
#include <map>
#include <mutex>
#include <vector>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        struct RpcPeerState {
            explicit RpcPeerState(size_t max_in_flight) noexcept
            : admission(max_in_flight) {
            }

            tracked_ptr<RpcLink> link;
            tracked_ptr<RpcMethodsState> methods;
            string cancel_method;
            function<void(const string&)> on_error;   // a method's exception told (DESIGN 1244)
            std::mutex lock;
            int64_t next_id = 0;
            map<int64_t, tracked_ptr<RpcPending>> pending;
            map<string, async::stop_source> running;   // the requests that came in, by their id's JSON: their cancellation
            optional<io::error> end;
            std::atomic<bool> closed = {false};
            async::promise<bool> ended;
            net::detail::Admission admission;          // the requests that came, served at once (max_in_flight): past it answered "Server busy"
            // plain: the program's own batches awaited, an id a call it made, each let go of when its batch ends (DESIGN 886)
            std::map<uint64_t, std::vector<int64_t>> batches;   // the calls of each batch awaited, by its number (rpc_batch_refused)
            uint64_t next_batch = 0;
        };
    }
}
