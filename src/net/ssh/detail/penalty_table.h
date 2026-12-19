//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): ssh::server's penalty per
// address after failed logins (DESIGN 1485; OpenSSH's PerSourcePenalties)
#include <sgcl/net/ip.h>
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <utility>

namespace sgcl::inline v1::net::ssh::detail {
    // The penalties of one serve(), by address (masked to its prefix by the
    // caller): a row holds when the address's penalty ends and whether it is
    // enforced. A penalty d makes until = min(max(now, until) + d, now +
    // max); a row is enforced from the moment its remaining penalty reaches
    // the threshold until `until` passes. Rows whose penalty passed are
    // removed as a penalty is added (each once, from the front of the order
    // by `until`) and as a refused address is looked up; past `cap` rows the
    // row whose penalty ends first is dropped (sshd's overflow:permissive).
    // Ordered, never hashed (the keys are the peers': RULES 5): a lookup,
    // an update or a removal costs O(log rows) comparisons, whatever the
    // order of the keys. Times are nanoseconds of the library's clock,
    // given by the caller; read and written under its owner's lock alone.
    // counted: both trees in counted plain memory (RULES 3.6 e: a holder the
    // collector destroys, growing and shrinking while it lives); bounded by
    // cap rows, emptied at the serve()'s end (end()), after which add()
    // takes no row: a connection still running then adds nothing. Less and
    // Alloc are the test's, to count the comparisons and the bytes a row
    // exactly
    template<class Less = std::less<>, template<class> class Alloc = sgcl::detail::CountedAllocator>
    struct PenaltyTable {
        struct Row {
            int64_t until = 0;
            bool enforcing = false;
        };

        using Order = std::pair<int64_t, ip_address>;

        std::map<ip_address, Row, Less, Alloc<std::pair<const ip_address, Row>>> rows;
        std::set<Order, Less, Alloc<Order>> order;   // the rows by until, then address
        int64_t threshold = 0;   // ns
        int64_t max = 0;         // ns
        size_t cap = 0;
        bool ended = false;   // the serve() ended: no row is added again

        // Whether a connection from the address is refused now
        bool refused(const ip_address& key, int64_t now) {
            auto at = rows.find(key);
            if (at == rows.end()) {
                return false;
            }
            if (at->second.until <= now) {
                order.erase(Order(at->second.until, at->first));
                rows.erase(at);
                return false;
            }
            return at->second.enforcing;
        }

        // A penalty of d nanoseconds for the address
        void add(const ip_address& key, int64_t d, int64_t now) {
            if (ended || d <= 0 || cap == 0) {
                return;
            }
            while (!order.empty() && order.begin()->first <= now) {
                rows.erase(order.begin()->second);
                order.erase(order.begin());
            }
            auto at = rows.find(key);
            int64_t left = 0;
            if (at != rows.end()) {
                left = at->second.until - now;   // > 0: the rows that passed were removed above
                order.erase(Order(at->second.until, at->first));
            } else {
                if (rows.size() >= cap) {
                    rows.erase(order.begin()->second);
                    order.erase(order.begin());
                }
                at = rows.emplace(key, Row{}).first;
            }
            left = d > max - left ? max : left + d;   // saturated at max (left <= max, d > 0)
            at->second.until = left > INT64_MAX - now ? INT64_MAX : now + left;
            at->second.enforcing = at->second.enforcing || left >= threshold;
            order.emplace(at->second.until, at->first);
        }

        size_t size() const noexcept {
            return rows.size();
        }

        void clear() noexcept {
            rows.clear();
            order.clear();
        }

        // The serve()'s end: the rows freed, none added again
        void end() noexcept {
            clear();
            ended = true;
        }
    };
}
