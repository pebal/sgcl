//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <chrono>
#include <cstddef>
#include <cstdint>

// A private HTTP cache of a client's responses (RFC 9111): the client's
// member `cache` (client.h runs it). The entries by URL, each URL's variants
// by the request fields its Vary names; in memory, or in a directory a file
// an entry. The rules — what is stored, when it is fresh, how it is
// validated — are in detail/cache_control.h.
namespace sgcl::inline v1::net::http {
    namespace detail {
        // Whether a background revalidation of an entry runs, read and
        // written through std::atomic_ref by the client's sends. A copy of
        // an entry (a refreshed one) starts with none running and reads
        // nothing of the word it is copied from, which another send may be
        // exchanging meanwhile (DESIGN 1423)
        struct CacheRevalidating {
            bool on = false;
            CacheRevalidating() noexcept = default;
            CacheRevalidating(const CacheRevalidating&) noexcept {}
            CacheRevalidating& operator=(const CacheRevalidating&) noexcept { return *this; }
        };

        // The cache's clock at an entry's last use, for the least recently
        // used: written under the cache's lock by every send that finds the
        // entry and by its store. A copy of an entry (a refreshed one)
        // starts at zero, which its store sets under the lock before the
        // entry is published, and reads nothing of the word it is copied
        // from, which a send may be writing meanwhile (DESIGN 1423)
        struct CacheLastUse {
            uint64_t at = 0;
            CacheLastUse() noexcept = default;
            CacheLastUse(const CacheLastUse&) noexcept {}
            CacheLastUse& operator=(const CacheLastUse&) noexcept { return *this; }
        };

        // One stored response: its request's key and Vary values, its head,
        // its body (in memory, or in its file), the times the cache saw
        struct CacheEntry {
            string url;
            vector<pair<string, string>> vary;     // the request fields Vary names, lower-case names, as they were
            int status = 200;
            http::headers fields;
            vector<byte> body;                      // in memory; empty for a disk entry (read from `file`)
            string file;                            // a disk entry's files without their extension: <file>.head, <file>.body
            bool uncompressed = false;              // the body the client decoded (Content-Encoding gone)
            uint64_t size = 0;                      // the body's bytes
            int64_t request_time = 0;
            int64_t response_time = 0;
            CacheLastUse used;                      // the cache's clock of uses, for the least recently used
            CacheRevalidating revalidating;         // a background revalidation runs (stale-while-revalidate)
        };

        struct CacheAccess;

        struct CacheState;   // src/net/http/cache_state.h (the library's alone)
    }

    // A private cache of a client's responses (RFC 9111): the client's
    // member `cache`, which every GET (and HEAD) of the client goes through.
    // A fresh stored response is served with no request sent; a stale one
    // is asked again with its validators (If-None-Match, If-Modified-Since)
    // and a 304 serves it refreshed; stale-while-revalidate serves it at once
    // and revalidates in the background, stale-if-error serves it when the
    // server fails. A handle of one word: copies share the entries, and any
    // number of clients may share one cache
    class cache {
    public:
        struct options {
            uint64_t max_bytes = uint64_t(64) << 20;        // the bodies kept together; the least recently used dropped past it
            uint64_t max_entry_bytes = uint64_t(8) << 20;   // a larger body is not stored
            double heuristic = 0.1;                         // a response without explicit freshness: this fraction of the time since its Last-Modified...
            duration heuristic_max = std::chrono::hours(24);   // ...at most this long (RFC 9111 §4.2.2)
        };

        // In memory
        cache()
        : cache(options()) {
        }

        SGCL_API explicit cache(const options& o);

        // In a directory, made when it is missing: the entries a cache of the
        // directory kept before are taken (every program that opens it
        // shares nothing at run time: one cache of a directory at a time)
        static expected<cache, io::error> on_disk(const string& directory) {
            return on_disk(directory, options());
        }

        SGCL_API static expected<cache, io::error> on_disk(const string& directory, const options& o);

        // How many responses the cache holds, and their bodies' bytes
        SGCL_API size_t size() const;

        SGCL_API uint64_t bytes() const;

        // Every entry dropped
        SGCL_API void clear() const;

        // The entries of a URL dropped (every variant)
        SGCL_API void erase(string_view url) const;

    private:
        friend struct detail::CacheAccess;
        tracked_ptr<detail::CacheState> _s;
    };

    namespace detail {
        struct CacheAccess {
            SGCL_INLINE_HOT static const tracked_ptr<CacheState>& state(const cache& c) noexcept {
                return c._s;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::cache) == 8);
    static_assert(alignof(sgcl::net::http::cache) == 8);
    static_assert(sizeof(sgcl::net::http::cache::options) == 32);
    static_assert(alignof(sgcl::net::http::cache::options) == 8);
}
#endif
// ABI layout end
