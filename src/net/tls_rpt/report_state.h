//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/tls_rpt/report.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>

#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/map.h>
#include <cstdint>
#include <mutex>

#include <cstddef>

namespace sgcl::inline v1::net::tls_rpt {
    namespace detail {
        // The index of a recorder's policies and failures (DESIGN 1006): a
        // session's policy and its failure found in O(1) on average, not by a
        // scan of every policy and every failure (keys from the remote side:
        // the domain, the exchanger's names). An entry is found by the keyed
        // hash of its key (KeyedHash: which keys share a bucket is not known
        // outside the process); entries of one hash are chained through
        // `next`, each compared whole as the scan compared it
        inline constexpr uint32_t NoEntry = UINT32_MAX;

        struct RecorderState {
            std::mutex lock;
            int64_t start = 0;            // Unix seconds
            uint64_t sessions = 0;
            size_t max_entries = 0;       // the policies and failures a period keeps (options::max_entries; 0: no bound)
            size_t max_bytes = 0;         // the bytes they may hold (options::max_bytes; 0: no bound)
            size_t entries = 0;           // the policies and failures kept
            size_t bytes = 0;             // what they hold, counted at each insert (report.cpp: policy_bytes, failure_bytes)
            uint64_t dropped = 0;         // the sessions dropped past either bound this period
            vector<report::policy> policies;
            // the first policy of a hash, and the next of the same hash for each policy
            map<uint64_t, uint32_t, sgcl::detail::KeyedHash> policy_heads;
            vector<uint32_t> policy_next;
            // the failures: (policy, failure) of each, the first of a hash, the next of the same hash
            vector<pair<uint32_t, uint32_t>> failure_at;
            map<uint64_t, uint32_t, sgcl::detail::KeyedHash> failure_heads;
            vector<uint32_t> failure_next;

            // Every count and index dropped (take, clear)
            void reset() noexcept {
                entries = 0;
                bytes = 0;
                dropped = 0;
                policies = vector<report::policy>();
                policy_heads = map<uint64_t, uint32_t, sgcl::detail::KeyedHash>();
                policy_next = vector<uint32_t>();
                failure_at = vector<pair<uint32_t, uint32_t>>();
                failure_heads = map<uint64_t, uint32_t, sgcl::detail::KeyedHash>();
                failure_next = vector<uint32_t>();
            }
        };
    }
}
