// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: std types in
// a public signature (RULES 4, Types), code S1, with the exceptions by rule (the protocol types of the language and
// the standard, the in_place tags, std::initializer_list, to_shared: DESIGN 71, 639); a piece of a string returned
// as a string (Text out), S3; a const string& parameter (Text in), S2 (information). Each line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include "aliases.h"
#include <compare>
#include <coroutine>
#include <functional>
#include <string>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

// aliases outside namespace sgcl are read through too
using global_fn = std::function<void()>;
namespace other {
    using fn = std::function<void()>;
}

namespace sgcl::fixture {
    void on_global(global_fn f);                         // expect: S1
    void on_other(other::fn f);                          // expect: S1

    namespace detail {
        template<class T>
        struct Iter {
            T* p;
        };
    }

    // a container whose member templates take and return its iterator, read in the template as written; the unit
    // instantiates it (src/api.cxx), and nothing of the instantiation is read
    template<class K, class V>
    class box_map {
    public:
        using iterator = detail::Iter<pair<const K, V>>;
        template<class M>
        iterator hint(iterator at, const K&, M&&) { return at; }                     // expect: none
        template<class M>
        pair<iterator, bool> put(const K&, M&&) { return {iterator{nullptr}, true}; }  // expect: none
        optional<V> find(const K&) const { return {}; }                               // expect: none
    };
    void read(std::string_view text);                    // expect: S1
    std::pair<int, int> bounds();                        // expect: S1
    pair<int, int> bounds_aliased();                     // expect: none: the sgcl alias
    optional<int> maybe();                               // expect: none: the sgcl alias
    std::strong_ordering compare(int a, int b);          // expect: none: a comparison category
    void resume(std::coroutine_handle<> h);              // expect: none: the coroutine protocol
    bool ready(std::suspend_always s);                   // expect: none: the coroutine protocol
    int load(std::memory_order order);                   // expect: none
    void make(std::in_place_t tag);                      // expect: none
    bool at_end(std::default_sentinel_t end);            // expect: none
    void fill(std::initializer_list<int> values);        // expect: none
    size_t size_of(std::byte b);                         // expect: none
    void keep(const string& text);                       // expect: S2
    size_t length(std::string::size_type n);             // expect: S1: a member type of a std type

    // an alias declared outside sgcl/core/aliases.h is read through to what it names
    using handler = std::function<void(int)>;
    using std::string_view;
    void on(handler h);                                  // expect: S1
    void read_view(string_view text);                    // expect: S1

    // an alias of a module's aliases.h (sgcl/fixture/aliases.h) is the type's public name; an alias template
    // declared elsewhere is read through (DESIGN 1015)
    template<class T>
    using cplx = std::complex<T>;
    complex<double> spectrum();                          // expect: none: the alias of the module's aliases.h
    cplx<double> spectrum_read_through();                // expect: S1

    struct options {
        std::vector<int> ports;  // expect: S1
        int depth = 0;
        handler on_port;  // expect: S1
    };

    class text_view {
    public:
        string substr(size_t pos) const;          // expect: S3
        string_slice trim() const;                // expect: none: a slice of the same owner
        std::shared_ptr<int> to_shared() const;   // expect: none: the interop of DESIGN 71 // std-shared: rules_lint's S1 exception for to_shared

    private:
        std::string_view _hidden;  // expect: V1: not public, so no S1; a field, so a view kept
    };

    namespace detail {
        void inner(std::string_view text);  // expect: none: detail
    }
}
