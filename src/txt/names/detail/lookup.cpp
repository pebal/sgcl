//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/names/detail/lookup.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/txt/names/detail/lookup.h>
#include <sgcl/txt/names/detail/registry.h>

#include <atomic>   // IWYU pragma: keep (needed by the build with assertions)
#include <cstdint>
#include <cstdio>   // IWYU pragma: keep (needed by the build with assertions)
#include <string_view>

namespace sgcl::inline v1::txt::detail::names {
    std::string_view language_name(const Table& t, uint64_t key, uint32_t language15) noexcept {
        if (key && t.tagged) {
            uint32_t i = find_key(t.tagged_keys, t.tagged, key);
            if (i < t.tagged) {
                return text(t, t.tagged_names[i]);
            }
        }
        if (!key) {
            uint32_t i = find_key(t.language_keys, t.languages, language15);
            if (i < t.languages) {
                return text(t, t.language_names[i]);
            }
        }
        return {};
    }

    std::string_view script_name(const Table& t, uint32_t script, bool alone) noexcept {
        if (alone) {
            uint32_t i = find_key(t.alone_keys, t.alones, script);
            if (i < t.alones) {
                return text(t, t.alone_names[i]);
            }
        }
        uint32_t i = find_key(t.script_keys, t.scripts, script);
        return i < t.scripts ? text(t, t.script_names[i]) : std::string_view();
    }
}

namespace sgcl::inline v1::txt::detail::names {
    void missing(uint64_t key, std::string_view tag) noexcept {
#ifndef NDEBUG
        static std::atomic<uint64_t> said[16] = {};
        for (auto& s : said) {
            uint64_t v = s.load(std::memory_order_relaxed);
            if (v == key + 1) {
                return;
            }
            if (v == 0 && s.compare_exchange_strong(v, key + 1)) {
                std::fprintf(stderr, "sgcl::txt: no display names for %.*s: include \"sgcl/txt/names/%.*s.h\"\n",
                             int(tag.size()), tag.data(), int(tag.size()), tag.data());
                return;
            }
        }
#else
        (void)key;
        (void)tag;
#endif
    }
}

namespace sgcl::inline v1::txt::detail::names {
    void follow(Chain& c, const Table* t) noexcept {
        while (t && c.n < 8) {
            c.tables[c.n++] = t;
            t = t->parent ? table_of(t->parent) : nullptr;
        }
    }

    std::string_view region_name(const Table& t, uint32_t region) noexcept {
        uint32_t i = find_key(t.region_keys, t.regions, region);
        return i < t.regions ? text(t, t.region_names[i]) : std::string_view();
    }

    std::string_view currency_name(const Table& t, uint32_t code, uint32_t form) noexcept {
        uint32_t i = find_key(t.currency_keys, t.currencies, code);
        return i < t.currencies ? text(t, t.currency_names[i * 7 + form]) : std::string_view();
    }

    std::string_view zone_name(const Table& t, uint32_t zone, uint32_t which) noexcept {
        uint32_t i = find_key(t.zone_keys, t.zones, zone);
        return i < t.zones ? text(t, t.zone_names[i * 7 + which]) : std::string_view();
    }

    std::string_view meta_name(const Table& t, uint32_t meta, uint32_t which) noexcept {
        uint32_t i = find_key(t.meta_keys, t.metas, meta);
        return i < t.metas ? text(t, t.meta_names[i * 6 + which]) : std::string_view();
    }
}
