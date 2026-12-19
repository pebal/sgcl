//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

#include <utility>

namespace sgcl::inline v1::net::mixin {
    // The provider of the fields of a message (net::family::field_map:
    // http::headers, grpc::metadata, query_params; MIXINS.md §6): names to
    // their values, several to a name, in the order they came. D's get,
    // get_all, contains, set, add, erase, size, begin and end are its own:
    // what a value is, which names it takes and how a refusal is told differ
    // by protocol (a header's "" for none, metadata's nullopt; a query's
    // limit, an expected). What it carries is empty().
    template<class D>
    class field_map {
    public:
        field_map() = default;

        // Whether there are no fields
        SGCL_INLINE_HOT bool empty() const noexcept(noexcept(std::declval<const D&>().size())) {
            return self().size() == 0;
        }

    protected:
        field_map(const field_map&) = default;
        field_map& operator=(const field_map&) = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
