//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/middleware.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/slog/logger.h>

#include <sgcl/net/http/middleware.h>
#include <cstdio>
#include <mutex>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct CorsState {
            vector<string> origins;            // as given, compared exactly
            bool any = false;                  // "*" among them
            function<bool(const string&)> allow_origin;
            vector<string> methods;
            string methods_joined;
            vector<string> headers;            // lower case
            string headers_joined;
            string exposed_joined;
            bool credentials = false;
            string max_age;                    // seconds, "" for none

            SGCL_INLINE_HOT bool allowed(std::string_view origin) const {
                if (allow_origin) {
                    return allow_origin(string(origin));
                }
                for (auto& o : origins) {
                    if (o.as_string_view() == origin) {
                        return true;
                    }
                }
                return any && origin != "null";   // "*" is every origin but the opaque one, which must be named
            }

            SGCL_INLINE_HOT bool method_allowed(std::string_view m) const noexcept {
                if (m == "GET" || m == "HEAD" || m == "POST") {
                    return true;   // CORS-safelisted methods (Fetch §2.2.1)
                }
                for (auto& x : methods) {
                    if (x.as_string_view() == m) {
                        return true;
                    }
                }
                return false;
            }
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct RecoveryState {
            optional<slog::logger> log;
            function<void(const request&, response_writer&, const string&)> answer;
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct RateLimitState {
            double per_second = 0;
            size_t burst = 1;
            string header;
            function<string(const request&)> key;
            int64_t idle_ns = 0;
            size_t max_keys = 100000;
            std::mutex lock;
            map<string, tracked_ptr<RateBucket>> buckets;
            tracked_ptr<RateBucket> oldest;
            tracked_ptr<RateBucket> newest;

            // The key of a request: the program's, the field's value, or the
            // remote address without its port: an IPv4-mapped one as its
            // IPv4 address, an IPv6 one by its /64 (the prefix one client
            // holds at least, so that its addresses are one bucket and never
            // push the other clients' out of the table; DESIGN 1248)
            string key_of(const request& r) const {
                if (key) {
                    return key(r);
                }
                if (!header.empty()) {
                    return r.header(header);
                }
                const net::ip_address a = r.remote_endpoint().address().unmap();
                if (!a.is_v6()) {
                    return a.to_string();
                }
                array<uint8_t, 16> prefix = a.bytes();
                for (size_t i = 8; i < 16; ++i) {
                    prefix[i] = 0;
                }
                return net::ip_address::v6(prefix).to_string();
            }

            // The key's bucket, made at its first request; before a bucket is
            // made, the buckets idle past idle_ns dropped from the old end,
            // and the least recently used while the keys are at max_keys
            tracked_ptr<RateBucket> bucket(const string& k, int64_t now) {
                std::lock_guard<std::mutex> g(lock);
                auto it = buckets.find(k);
                if (it != buckets.end()) {
                    tracked_ptr<RateBucket> b = it->second;
                    b->used_ns = now;
                    _unlink(b);
                    _link_newest(b);
                    return b;
                }
                while (oldest && (now - oldest->used_ns > idle_ns || buckets.size() >= max_keys)) {
                    tracked_ptr<RateBucket> gone = oldest;
                    _unlink(gone);
                    buckets.erase(gone->key);
                }
                tracked_ptr b = make_tracked<RateBucket>(per_second, burst);
                b->used_ns = now;
                b->key = k;
                buckets[k] = b;
                _link_newest(b);
                return b;
            }

        private:
            void _unlink(const tracked_ptr<RateBucket>& b) noexcept {
                if (b->older) {
                    b->older->newer = b->newer;
                } else {
                    oldest = b->newer;
                }
                if (b->newer) {
                    b->newer->older = b->older;
                } else {
                    newest = b->older;
                }
                b->older = tracked_ptr<RateBucket>();
                b->newer = tracked_ptr<RateBucket>();
            }

            void _link_newest(const tracked_ptr<RateBucket>& b) noexcept {
                b->older = newest;
                if (newest) {
                    newest->newer = b;
                } else {
                    oldest = b;
                }
                newest = b;
            }
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct RequestLogState {
            slog::logger log;

            SGCL_INLINE_HOT explicit RequestLogState(const slog::logger& l) noexcept
            : log(l) {
            }
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct SecurityHeadersState {
            vector<pair<string, string>> always;   // set on every response
            string hsts;                           // Strict-Transport-Security, over TLS only; empty: none
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct TimeoutState {
            duration limit;
            string message;
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct RealIpState {
            net::ip_set trusted;   // plain: the program's trusted networks, its configuration (net::ip_set, a value the program keeps in any memory) (DESIGN 886)
            bool forwarded = false;
            bool x_forwarded_for = true;
            string header;
        };
    }
}
