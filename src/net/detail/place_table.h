//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the places a server keeps per
// peer or per user (ssh's max_connections_per_user and
// max_startups_per_address, DESIGN 1056; the mail servers'
// max_connections_per_address, DESIGN 1044)
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>

namespace sgcl::inline v1::net::detail {
    // A table of places by key (DESIGN 1056, round 1): a row per key
    // holding at least one place, with its count of places, dropped when
    // the count goes back to zero. Ordered, never hashed (the keys come
    // from the peers: RULES §5), a tree in plain memory: an entry or a
    // leave costs O(log rows) comparisons and one node made or freed,
    // whatever the order of the keys (a sorted vector moved O(rows)
    // rows an entry: review D1). Read and written under its owner's
    // lock alone
    template<class Key>
    struct PlaceTable {
        std::map<Key, uint32_t, std::less<>> rows;   // plain: a row lives while its places are held, freed with the last, never left to the sweep

        // A place of key's: false, nothing taken, when key holds cap
        // places already (a cap of zero: no limit)
        template<class Probe>
        bool enter(const Probe& key, size_t cap) {
            auto at = rows.lower_bound(key);
            if (at != rows.end() && !(key < at->first)) {
                if (cap && at->second >= cap) {
                    return false;
                }
                ++at->second;
                return true;
            }
            rows.emplace_hint(at, Key(key), 1u);
            return true;
        }

        // A place given back; the row dropped at zero
        template<class Probe>
        void leave(const Probe& key) noexcept {
            auto at = rows.find(key);
            if (at == rows.end()) {
                assert(false && "a place given back that was never taken");
                return;
            }
            if (--at->second == 0) {
                rows.erase(at);
            }
        }

        size_t size() const noexcept {
            return rows.size();
        }

        bool empty() const noexcept {
            return rows.empty();
        }
    };
}
