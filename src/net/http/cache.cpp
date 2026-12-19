//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/cache.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>

#include <sgcl/net/http/cache.h>
#include <src/net/http/cache_state.h>
#include <mutex>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::http {
    cache::cache(const options& o)
    : _s(make_tracked<detail::CacheState>()) {
        _s->max_bytes = o.max_bytes;
        _s->max_entry_bytes = o.max_entry_bytes;
        _s->heuristic = o.heuristic;
        _s->heuristic_max = o.heuristic_max.nanoseconds() / 1000000000;
    }

    expected<cache, io::error> cache::on_disk(const string& directory, const options& o) {
        if (auto made = io::mkdir_all(directory); !made) {
            return unexpected(made.error());
        }
        cache c(o);
        c._s->directory = directory;
        c._s->load();
        return c;
    }

    size_t cache::size() const {
        std::lock_guard<std::mutex> g(_s->lock);
        size_t n = 0;
        for (auto& [url, l] : _s->entries) {
            n += l.size();
        }
        return n;
    }

    uint64_t cache::bytes() const {
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->bytes;
    }

    void cache::clear() const {
        std::lock_guard<std::mutex> g(_s->lock);
        for (auto& [url, l] : _s->entries) {
            for (auto& e : l) {
                detail::CacheState::drop_file(*e);
            }
        }
        _s->entries = map<string, vector<tracked_ptr<detail::CacheEntry>>>();
        _s->bytes = 0;
    }

    void cache::erase(string_view url) const {
        _s->erase_url(url);
    }
}
