//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/net/http/headers.h>

#include <algorithm>
#include <cstdint>
#include <string_view>

// What a private cache reads of a message (RFC 9111): the directives of
// Cache-Control (§5.2) of a request and of a response, the age (§4.2.3),
// the freshness lifetime (§4.2.1, the heuristic of §4.2.2), whether a
// response may be stored (§3) and whether a stored one may be served (§4.2,
// §4.2.4, RFC 5861). Pure functions of the fields and the times, in
// seconds; cache.h keeps the entries.
namespace sgcl::inline v1::net::http::detail {
    // The directives of a Cache-Control field (a request's or a response's),
    // the delta-seconds of each that has one, -1 for none
    struct CacheControl {
        bool no_store = false;
        bool no_cache = false;            // response: no-cache without fields names; request: no-cache
        bool no_transform = false;
        bool must_revalidate = false;
        bool proxy_revalidate = false;
        bool is_public = false;
        bool is_private = false;
        bool only_if_cached = false;
        bool immutable = false;
        int64_t max_age = -1;
        int64_t s_maxage = -1;
        int64_t max_stale = -1;           // request: max-stale; a max-stale without a value is any staleness (INT64_MAX)
        int64_t min_fresh = -1;
        int64_t stale_while_revalidate = -1;
        int64_t stale_if_error = -1;
    };

    // delta-seconds (RFC 9111 §1.2.2): 1*DIGIT, saturating at 2^31 (the RFC's
    // "greatest positive integer"); -1 for anything else
    SGCL_API int64_t delta_seconds(std::string_view v) noexcept;

    // The directives of one Cache-Control value into cc, names without case;
    // a directive given twice keeps its first value (§4.2.1: a cache "SHOULD
    // use the first")
    SGCL_API void cache_control_value(std::string_view list, CacheControl& cc) noexcept;

    // Every Cache-Control field of the message, its directives in their order
    SGCL_API CacheControl cache_control(const http::headers& h) noexcept;

    // The statuses a cache may store and reuse by a heuristic (RFC 9110
    // §15.1: heuristically cacheable)
    SGCL_INLINE_HOT constexpr bool heuristically_cacheable(int status) noexcept {
        switch (status) {
            case 200: case 203: case 204: case 300: case 301: case 308: case 404: case 405: case 410: case 414: case 501:
                return true;
            default:
                return false;
        }
    }

    // The times of a stored response, in unix seconds, as the cache saw them
    // (§4.2.3): the request sent, the response received; the response's Date
    // (the response time when it has none or one that does not parse), Age
    struct CacheTimes {
        int64_t request_time = 0;
        int64_t response_time = 0;
        int64_t date = 0;
        int64_t age = 0;
    };

    SGCL_API CacheTimes cache_times(const http::headers& response, int64_t request_time, int64_t response_time) noexcept;

    // current_age of §4.2.3
    SGCL_INLINE_HOT int64_t current_age(const CacheTimes& t, int64_t now) noexcept {
        const int64_t apparent_age = std::max<int64_t>(0, t.response_time - t.date);
        const int64_t response_delay = t.response_time - t.request_time;
        const int64_t corrected_age_value = t.age + response_delay;
        const int64_t corrected_initial_age = std::max(apparent_age, corrected_age_value);
        const int64_t resident_time = now - t.response_time;
        return corrected_initial_age + resident_time;
    }

    // The freshness lifetime of §4.2.1 for a private cache: max-age (s-maxage
    // is a shared cache's), else Expires - Date (an Expires that does not
    // parse is in the past), else the heuristic of §4.2.2 — a fraction of
    // the time since Last-Modified, at most heuristic_max — for a status
    // heuristically cacheable; 0 otherwise
    SGCL_API int64_t freshness_lifetime(const http::headers& response, const CacheControl& cc, int status, const CacheTimes& t, double heuristic,
                                      int64_t heuristic_max) noexcept;

    // Whether a response may be stored by a private cache (§3): to a GET; a
    // status it understands that is heuristically cacheable or has explicit
    // freshness (max-age, Expires, public); no no-store on either side; a
    // request with Authorization (a field, or `authorized`: the request's
    // own secret, DESIGN 1033) only when public or must-revalidate says
    // so (§3.5); Vary: * never matches, so it is not stored
    SGCL_API bool storable(std::string_view method, int status, const http::headers& request, const CacheControl& req_cc, const http::headers& response,
                         const CacheControl& res_cc, bool authorized = false) noexcept;

    // How a stored response may be used for a request now (§4.2, §4.2.4,
    // RFC 5861)
    enum class CacheUse : uint8_t {
        fresh,                 // served as it is
        stale_revalidating,    // served, and revalidated in the background (stale-while-revalidate)
        validate,              // asked again with its validators; served stale only on an error (stale-if-error)
    };

    struct CacheVerdict {
        CacheUse use = CacheUse::validate;
        bool stale_on_error = false;   // a failed revalidation may serve it (stale-if-error, within its window)
        int64_t age = 0;
    };

    SGCL_API CacheVerdict cache_verdict(const CacheControl& req_cc, const CacheControl& res_cc, int64_t lifetime, int64_t age) noexcept;
}
