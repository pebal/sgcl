//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>   // span
#include <sgcl/core/string.h>
#include <sgcl/txt/locale.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>

// A list as a locale writes it (LDML Part 2, list patterns): "Ala, Ola i
// Ela", "red, green, or blue", "3 h, 5 min". The header is list_format.h
// because txt::list is the list of values of a stencil.
namespace sgcl::inline v1::txt {
    enum class list_type : uint8_t {
        conjunction,   // a, b, and c
        disjunction,   // a, b, or c
        unit,          // 3 h, 5 min: the parts of one measure
    };

    namespace detail::cldr {
        // Spanish writes "e" for "y" before the sound i, and "u" for "o"
        // before the sound o; Hebrew a hyphen after "ו" before a word that
        // is not written in Hebrew. ICU does the same.
        SGCL_API bool spanish_i(std::string_view s) noexcept;

        SGCL_API bool spanish_o(std::string_view s) noexcept;

        SGCL_API bool hebrew_start(std::string_view s) noexcept;

        struct ListSink {
            char* at;
            char* end;
            size_t size = 0;

            SGCL_API void put(std::string_view s) noexcept;
        };

        // The pattern with its connector in the form the item after it
        // takes (the Spanish and Hebrew forms), in `fixed` when changed
        SGCL_API std::string_view list_connector(std::string_view pattern, std::string_view second_start, uint16_t language_kind,
                                               char (&fixed)[64]) noexcept;

        // A piece of a pattern without its {1}: {0} as the first item
        SGCL_API void list_put(ListSink& out, std::string_view text, std::string_view first) noexcept;

        // A pattern of two places, {0} and {1}, written around the first
        // item and what follows; what follows is one item, written by more
        template<class More>
        void list_pattern(ListSink& out, std::string_view pattern, std::string_view first, More&& more,
                          std::string_view second_start, uint16_t language_kind) {
            char fixed[64];
            pattern = list_connector(pattern, second_start, language_kind, fixed);
            const size_t one = pattern.find("{1}");
            if (one == std::string_view::npos) {
                list_put(out, pattern, first);
                return;
            }
            list_put(out, pattern.substr(0, one), first);
            more();
            list_put(out, pattern.substr(one + 3), first);
        }

        SGCL_API void write_list(ListSink& out, span<const string> items, uint16_t locale, list_type t,
                               width w, uint16_t language_kind);

        SGCL_API uint16_t list_language_kind(const locale& l) noexcept;
    }

    // The items joined as the locale joins them: "Ala, Ola i Ela" in
    // Polish; an empty text for no items, the item itself for one
    SGCL_API string format_list(span<const string> items, const locale& l = {},
                              list_type t = list_type::conjunction, width w = width::wide);

    // The same for a list written in the call: format_list({"a", "b"}, l)
    SGCL_API string format_list(std::initializer_list<string> items, const locale& l = {},
                              list_type t = list_type::conjunction, width w = width::wide);
}
