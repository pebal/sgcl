//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog::group: attributes in a group of their own; reached through every
// header that reached it before (detail/value.h includes this one at its end)
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/slog/detail/value.h>   // detail::Holder, detail::Category, slog::attr

#include <cstddef>
#include <cstring>
#include <tuple>

namespace sgcl::inline v1::slog {
    // Attributes in a group of their own (slog.Group): one argument of a
    // record or of with(), standing where a key would, with its name
    // inside: log.info("request", slog::group("req", "id", id, "path",
    // path)) writes `req.id=5 req.path=/a` as text, "req":{"id":5,...} as
    // JSON. A group of no attributes, or of empty groups only, is left out.
    // It keeps its arguments by reference, as the call does: it is made
    // in the call that logs it, never kept.
    template<class... A>
    class group {
    public:
        SGCL_INLINE_HOT group(const char* name, const A&... kv) noexcept
        : _name(name ? name : ""), _name_n(name ? std::strlen(name) : 0), _args(kv...) {
        }

    private:
        template<class T, detail::Category C>
        friend struct detail::Holder;
        friend class slog::attr;   // the list its record values carry (attr::_list_of)

        const char* _name;
        size_t _name_n;
        std::tuple<const A&...> _args;
    };

    template<class... A>
    group(const char*, const A&...) -> group<A...>;
}
