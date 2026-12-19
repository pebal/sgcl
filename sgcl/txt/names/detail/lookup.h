//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/txt/names/detail/registry.h>

#include <cstdint>
#include <string_view>

// How a name is found among the registered tables: the locale's own table
// (its key normalized as the data's locales are), then the tables of its CLDR
// parents, each holding what differs from the next. A table that is not
// registered — its header not included — is skipped; when no table of the
// chain is, the names fall back on the codes, and a Debug build says once a
// locale which header would give them.
namespace sgcl::inline v1::txt::detail::names {
    // The tables of a locale's chain, the most specific first: at most eight
    struct Chain {
        const Table* tables[8];
        uint32_t n = 0;

        SGCL_INLINE_HOT bool empty() const noexcept {
            return n == 0;
        }
    };

    // the chain from a table by its parents (each header includes its
    // parent's, so a registered table's parents are registered too)
    SGCL_API void follow(Chain& c, const Table* t) noexcept;

    // The language of a table's names: a single-language name in a table
    // of the chain, the first that has it
    template<class F>
    inline std::string_view first_of(const Chain& c, F&& f) noexcept {
        for (uint32_t i = 0; i < c.n; ++i) {
            std::string_view v = f(*c.tables[i]);
            if (!v.empty()) {
                return v;
            }
        }
        return {};
    }

    SGCL_INLINE_HOT std::string_view text(const Table& t, uint32_t i) noexcept {
        return t.texts[i];
    }

    SGCL_API std::string_view language_name(const Table& t, uint64_t key, uint32_t language15) noexcept;

    SGCL_API std::string_view region_name(const Table& t, uint32_t region) noexcept;

    // a script's name inside a locale's name, or (alone) its name standing alone
    SGCL_API std::string_view script_name(const Table& t, uint32_t script, bool alone = false) noexcept;

    // a currency's name (form 0) or its name in a plural form (1 + the
    // category)
    SGCL_API std::string_view currency_name(const Table& t, uint32_t code, uint32_t form) noexcept;

    // a zone's name: 0 the exemplar city, 1-3 long generic standard
    // daylight, 4-6 short
    SGCL_API std::string_view zone_name(const Table& t, uint32_t zone, uint32_t which) noexcept;

    // a metazone's name: 0-2 long generic standard daylight, 3-5 short
    SGCL_API std::string_view meta_name(const Table& t, uint32_t meta, uint32_t which) noexcept;

    inline std::string_view format(const Table& t, uint32_t which) noexcept {
        return text(t, t.formats[which]);
    }

    // Once a locale, in a Debug build: the names asked for in a locale whose
    // header is not included fall back on the codes
    SGCL_API void missing(uint64_t key, std::string_view tag) noexcept;
}
