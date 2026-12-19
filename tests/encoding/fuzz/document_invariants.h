//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The invariants of the family of documents (DESIGN 785, 857), held on
// every node of a value a harness parsed: json, toml, yaml, cbor, plist
// (msgpack's value is a cbor). For every node:
//   - as_x(f) == as_x().value_or(f) for two fallbacks (bool, int, uint,
//     double): the fallback exactly when no conversion exists;
//   - the questions are the kind: is_bool() a boolean alone, is_string() a
//     string alone (value_kind()), is_int(), is_uint() and is_double() a
//     number alone; is_int() and is_uint() imply is_double(); a question
//     answered true has its conversion, is_int() with as_double() ==
//     double(*as_int()), is_uint() the same of as_uint();
//   - a boolean converts to 1 or 0 and 1.0 or 0.0, its as_bool() its value;
//   - a value whose double exists converts to the boolean d != 0, and a
//     value with an integer has a double: an int64 or an uint64 i reads
//     with as_double() == double(i) whenever is_x() holds;
//   - as_string() of a string node is its characters, the same twice;
//   - a value of no kind the conversions read (null, an array, a map,
//     bytes, other) has no conversion at all.
// Walked by an explicit stack (a value of any depth), at most `budget` nodes
// (the input's size bounds them anyway).
#pragma once

#include <sgcl/core/vector.h>
#include <sgcl/encoding/family.h>

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sgcl_fuzz_documents {
    inline void hold(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    template<class D>
    void node_conversions(const D& n) {
        using sgcl::encoding::value_kind;
        const value_kind k = n.value_kind();
        const auto b = n.as_bool();
        const auto i = n.as_int();
        const auto u = n.as_uint();
        const auto d = n.as_double();
        // the fallback exactly when no conversion exists
        hold(n.as_bool(true) == b.value_or(true) && n.as_bool(false) == b.value_or(false));
        hold(n.as_int(1) == i.value_or(1) && n.as_int(2) == i.value_or(2));
        hold(n.as_uint(1) == u.value_or(1) && n.as_uint(2) == u.value_or(2));
        if (d && std::isnan(*d)) {
            hold(std::isnan(n.as_double(1)) && std::isnan(n.as_double(2)));
        } else {
            hold(n.as_double(1) == d.value_or(1) && n.as_double(2) == d.value_or(2));
        }
        // the questions are the kind
        hold(n.is_bool() == (k == value_kind::boolean));
        hold(n.is_string() == (k == value_kind::string));
        if (k != value_kind::number) {
            hold(!n.is_int() && !n.is_uint() && !n.is_double());
        }
        hold(!n.is_int() || n.is_double());
        hold(!n.is_uint() || n.is_double());
        if (n.is_int()) {
            hold(i && d && *d == double(*i));
        }
        if (n.is_uint()) {
            hold(u && d && *d == double(*u));
        }
        if (n.is_double()) {
            hold(d.has_value());
        }
        if (n.is_bool()) {
            hold(b && i && u && d && *i == int64_t(*b) && *u == uint64_t(*b) && *d == double(*b));
        }
        // a double decides the boolean; an integer has its double
        if (d) {
            hold(b && *b == (*d != 0));
        }
        if (i || u) {
            hold(d.has_value());
        }
        if (n.is_string()) {
            const sgcl::string s = n.as_string();
            hold(n.as_string() == s);
        }
        if (k != value_kind::boolean && k != value_kind::number && k != value_kind::string) {
            hold(!b && !i && !u && !d);
        }
    }

    // Every node of the value, its elements and its members' values
    template<class D>
    size_t document_conversions(const D& top, size_t budget) {
        sgcl::vector<D> stack;
        stack.push_back(top);
        size_t seen = 0;
        while (!stack.empty() && seen < budget) {
            D n = stack.back();
            stack.pop_back();
            ++seen;
            node_conversions(n);
            for (const auto& e : n.elements()) {
                stack.push_back(e);
            }
            if constexpr (requires { n.members(); }) {
                for (const auto& m : n.members()) {
                    stack.push_back(m.value);
                }
            }
        }
        return seen;
    }
}
