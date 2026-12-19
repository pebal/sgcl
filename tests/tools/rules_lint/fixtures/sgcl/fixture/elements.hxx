// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: the forms of
// RULES 4 "Bytes and elements in" (DESIGN 887, 1030). V8, a `const C&` parameter of one of the library's contiguous
// containers or pieces that its function only reads (its form span<const T>); V9, one it keeps or that the lint
// cannot decide (its form the family beside the span); V10, a text parameter its function uses only as bytes
// (information). The bodies lie in src/elements.cxx, the unit that reads this header, and the findings stand at the
// declarations here; a few bodies are inline. Each line with an "expect:" comment says what the lint must find on it;
// a line without one must give nothing.
#pragma once
#include <sgcl/async/coroutine.h>
#include <sgcl/core/core.h>
#include <sgcl/core/inplace_vector.h>
#include <string>
#include <type_traits>
#include <vector>

namespace sgcl::fixture {
    struct element_node;
    struct element_tag {};

    // V8: only read
    int sum_of(const vector<int>& values);                         // expect: V8: a range-for and a sum
    size_t count_of(const dynamic_array<double>& values);          // expect: V8: its size
    bool starts_with_one(const array<int, 4>& values);             // expect: V8: an element compared
    int last_of(const inplace_vector<int, 8>& values);             // expect: V8: back(), an element
    size_t written(const slice<const byte>& data);                 // expect: V8: to a callee of the unit taking a span
    int max_of(const slice<int>& values);                          // expect: V8: a slice<T> read through const
    size_t names_size(const vector<string>& names);                // expect: V8: a span of strings is a span
    int sorted_first(const vector<int>& values);                   // expect: V8: a local copy, a std comparator lambda
    int indexed(const vector<int>& values);                        // expect: V8: a lambda called at once, by reference
    size_t room_plain(const vector<int>& values);                  // expect: V8: capacity() of plain elements, named
    int inline_sum(const vector<int>& values) {                    // expect: V8: an inline body
        int s = 0;
        for (int v : values) s += v;
        return s;
    }
    template<class T>
    T first_of(const vector<T>& values) {                          // expect: V8: a template, in its instantiation
        return values.front();
    }
    // V9: kept
    struct holder {
        explicit holder(const vector<int>& values) : kept(values) {}  // expect: V9: a member initializer
        void set(const vector<int>& values);                       // expect: V9: assigned to a member
        void add(const vector<int>& values);                       // expect: V9: inserted into a member
        vector<int> kept;
    };
    vector<int> copy_of(const vector<int>& values);                // expect: V9: returned
    slice<const byte> piece_of(const vector<byte>& data);         // expect: V9: its slice returned
    void later(const vector<int>& values);                         // expect: V9: captured by a function kept
    async::task<size_t> async_count(const vector<int>& values);    // expect: A2, V9: a coroutine's frame
    void passed_keeping(const vector<int>& values);                // expect: V9: to a callee of the unit that keeps
    void through_local(const vector<int>& values);                 // expect: V9: a local copy assigned to a member
    // V9: kept through forms of the review of 1031 (fix round 1), each a V8 "reads" of the first tool
    void into_pointer(const slice<const byte>& s, vector<slice<const byte>>* out);  // expect: V9: through a pointer
    void via_alias(const slice<const byte>& s);                    // expect: V9: into a member through a local pointer
    void swapped(const slice<const byte>& s);                      // expect: V9: std::swap into a member, undecided
    void exchanged(const slice<const byte>& s);                    // expect: V9: std::exchange into a member, undecided
    void bound(const slice<const byte>& s);                        // expect: V9: a structured binding, undecided
    void constructed(const slice<const byte>& s);                  // expect: V9: std::construct_at, undecided
    template<class T>
    struct bag {
        void put(const vector<T>& values) { kept = values; }       // expect: V9: a class template's member, kept
        vector<T> kept;
    };
    // kept in one instantiation (src/elements.cxx, int) and read in another (src/elements_user.cxx, double): kept
    void store_ints(const vector<int>& values);                     // expect: V9: assigned to a member
    template<class T>
    size_t maybe_keep(const vector<T>& values) {                   // expect: V9: one unit's instantiation keeps it
        if constexpr (std::is_same_v<T, int>) store_ints(values);
        return values.size();
    }
    // V9: undecided
    void elsewhere(const vector<int>& values);                     // expect: V9: a callee outside the unit
    void declared_only(const vector<int>& values);                 // expect: V9: no unit holds its body
    void handed_on(const vector<int>& values);                     // expect: V9: a lambda handed to a library call
    template<class T>
    size_t never(const vector<T>& values) {                        // expect: V9: a template no unit instantiates
        return values.size();
    }
    template<class T>
    struct pocket {
        template<class U>
        size_t count(const vector<U>& values) const {              // expect: V9: a member template no unit makes
            return values.size();
        }
    };
    template<class T>
    struct shelf {
        size_t get(const T& value) const;                          // expect: none: T, though a unit makes shelf<vector<int>>
    };
    struct shape {
        virtual size_t draw(const vector<int>& points);            // expect: V9: a virtual's overrides decide
        virtual ~shape() = default;
    };
    struct square : shape {
        size_t draw(const vector<int>& points) override;           // expect: none: an override, the base's form
    };
    // not findings
    void sink(vector<int> values);                                 // expect: none: by value, a sink
    void std_one(const std::vector<int>& values);                  // expect: S1: a std container is S1's
    size_t text_piece(const string_slice& text);                   // expect: none: a slice of characters is text
    size_t room_of(const vector<tracked_ptr<element_node>>& nodes);  // expect: none: tracked elements, capacity()
    size_t owner_of(const slice<const tracked_ptr<element_node>>& nodes);  // expect: none: tracked, owner()
    bool operator==(const holder& a, const vector<int>& b);        // expect: none: an operator
    namespace detail {
        size_t hidden(const vector<int>& values);                  // expect: none: detail
    }
    class Hidden {
    public:
        size_t size_of(const vector<int>& values);                 // expect: none: a detail class's
    };
    // V10: bytes carried in a text type
    size_t checksum(const string& data);                           // expect: S2, V5, V10: as_span(), read
    size_t digest(string_view data);                               // expect: V10: std::as_bytes to a callee
    void keep_bytes(string_view data);                             // expect: V10: its bytes kept in a member
    size_t piece_bytes(const string_slice& data);                  // expect: V10: a string_slice read as bytes
    size_t text_and_bytes(const string& data);                     // expect: S2, V5: compared as text too
    size_t to_outside(string_view data);                           // expect: none: a callee outside the unit
    size_t through_helper(string_view data);                       // expect: V10: a helper of the unit makes the bytes
    struct note {
        explicit note(span<const byte> bytes);
        explicit note(string_view text)                            // expect: V10: kept where the span body is read
        : note(std::as_bytes(std::span<const char>(text.data(), text.size()))) {}
    };
    void bytes_to_task(string_view text);                          // expect: V10: a coroutine of the unit keeps the span
    size_t bytes_swap(const string& text);                         // expect: S2, V5: std::swap stores the bytes: not V10
    void bytes_deep(string_view text);                             // expect: none: six calls deep, undecided: not V10
}

namespace sgcl::inline v1::mixin {
    // a provider: none (MIXINS 6)
    struct fixture_ops {
        size_t count(const vector<int>& values) const;             // expect: none: a provider
    };
}

namespace sgcl::inline v1 {
    // a container class's own member: none
    template<>
    class array<fixture::element_tag, 1> {
    public:
        bool same(const array& other) const;                       // expect: none: the container's own member
    };
}
