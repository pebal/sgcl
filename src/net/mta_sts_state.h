//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/mta_sts.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/less.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::mta_sts {
    namespace detail {
        // A kept policy: when it expires, the order it was kept in
        struct StsCacheEntry {
            policy p;
            int64_t expires = 0;
            uint64_t kept = 0;
        };

        // The order of expiry: the soonest first, by domain where equal
        struct StsCacheExpiry {
            int64_t at = 0;
            string domain;

            bool operator<(const StsCacheExpiry& o) const noexcept {
                return at != o.at ? at < o.at : domain < o.domain;
            }
        };

        // The policies by domain (a tree, a lookup O(log n)) and the same
        // domains by expiry (the one to evict, the expired ones, at the
        // front): find, insert, erase and an eviction O(log n), every entry
        // in both or in neither, so that nothing holds an evicted policy
        // (RULES 5 "Keys from input": the domains are recipients', ordered,
        // never hashed by std)
        struct StsCacheState {
            SGCL_INLINE_HOT explicit StsCacheState(size_t c) noexcept
            : capacity(c) {
            }

            optional<policy> find(std::string_view domain, int64_t now) {
                std::lock_guard<std::mutex> g(_lock);
                auto it = _by_domain.find(domain);
                if (it == _by_domain.end()) {
                    return nullopt;
                }
                if (it->second.expires < now) {
                    _drop(it);
                    return nullopt;
                }
                return it->second.p;
            }

            void put(const policy& p, int64_t now) {
                std::lock_guard<std::mutex> g(_lock);
                if (capacity == 0) {
                    return;
                }
                if (auto it = _by_domain.find(p.domain.as_string_view()); it != _by_domain.end()) {
                    _drop(it);
                }
                _drop_expired(now);
                if (_by_domain.size() >= capacity) {
                    _drop(_by_domain.find(_by_expiry.begin()->domain.as_string_view()));   // the soonest to expire
                }
                const int64_t at = expires(p);
                _by_expiry.insert(StsCacheExpiry{at, p.domain});
                _by_domain.try_emplace(p.domain, StsCacheEntry{p, at, _next++});
            }

            void erase(std::string_view domain) noexcept {
                std::lock_guard<std::mutex> g(_lock);
                if (auto it = _by_domain.find(domain); it != _by_domain.end()) {
                    _drop(it);
                }
            }

            // The live policies, in the order they were kept
            vector<policy> all(int64_t now) {
                std::lock_guard<std::mutex> g(_lock);
                _drop_expired(now);
                std::vector<std::pair<uint64_t, const policy*>> order;   // plain: positions sorted, the policies copied once (RULES 3.11)
                order.reserve(_by_domain.size());
                for (const auto& [domain, e] : _by_domain) {
                    order.emplace_back(e.kept, &e.p);
                }
                std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) noexcept { return a.first < b.first; });
                vector<policy> out;
                out.reserve(order.size());
                for (const auto& [kept, p] : order) {
                    out.push_back(*p);
                }
                return out;
            }

            // The live policies: the expired ones dropped first
            size_t size(int64_t now) noexcept {
                std::lock_guard<std::mutex> g(_lock);
                _drop_expired(now);
                return _by_domain.size();
            }

            void clear() noexcept {
                std::lock_guard<std::mutex> g(_lock);
                _by_domain.clear();
                _by_expiry.clear();
            }

            const size_t capacity;

        private:
            using ByDomain = sorted_map<string, StsCacheEntry, sgcl::less<>>;

            // a policy never fetched is kept until it is replaced; a max_age
            // past the clock's range (a program's policy) never expires
            static int64_t expires(const policy& p) noexcept {
                if (!p.fetched) {
                    return INT64_MAX;
                }
                const int64_t at = p.fetched->unix_seconds();
                const int64_t age = p.max_age.milliseconds() / 1000;
                return age > 0 && at > INT64_MAX - age ? INT64_MAX : at + age;
            }

            void _drop(ByDomain::iterator it) noexcept {
                _by_expiry.erase(StsCacheExpiry{it->second.expires, it->first});
                _by_domain.erase(it);
            }

            void _drop_expired(int64_t now) noexcept {
                while (!_by_expiry.empty() && _by_expiry.begin()->at < now) {
                    _by_domain.erase(_by_expiry.begin()->domain);
                    _by_expiry.erase(_by_expiry.begin());
                }
            }

            mutable std::mutex _lock;
            ByDomain _by_domain;
            sorted_set<StsCacheExpiry> _by_expiry;
            uint64_t _next = 0;
        };
    }
}
