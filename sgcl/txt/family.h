//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of txt (DESIGN 654, 734, 786, 791, MIXINS.md §2–§3): a class
// is a member by one line in its body, `using families =
// sgcl::families<txt::family::matcher>;`, and its contract met, checked
// where it is passed (req::declares<T, txt::family::x>). Membership is
// nominal: a type with the methods and no line is refused. Every family is
// static — a matcher is asked per text, a prepared text per pattern, a
// range walked per piece, a template rendered per value, and the members
// are the library's —, so a function takes the full class, `const
// req::declares<txt::family::x> auto&`; no interface value exists. Two
// families imply core's: every member of occurrences and of segments is a
// range of the library whose elements are slices of the text, a full
// sgcl::family::enumerable<string_slice>, so a function over any range
// of pieces of a text takes them too. The shared code is four providers,
// mixin::matcher<D>, mixin::prepared_text<D>, mixin::renderer<D> and
// mixin::renderer_set<D> (txt/mixin/); occurrences and segments have none.
//
// The contracts name the module's types and the core's containers by their
// declarations only (the forward declarations below): a contract is checked
// where the member's header, which defines what it returns, is in.
#pragma once

#include <sgcl/core/aliases.h>   // string_view
#include <sgcl/core/family.h>

#include <concepts>
#include <string>

namespace sgcl::inline v1 {
    template<class CharT, class Traits>
    class basic_string;

    template<class T, class E>
    class expected;

    template<class T>
    class slice;
}

namespace sgcl::inline v1::txt {
    class value;
    class stencil_error;
}

namespace sgcl::inline v1::txt::detail {
    using FamilyString = basic_string<char, std::char_traits<char>>;

    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)
    template<class T>
    concept MatcherContract = requires(const T& m, string_view s) {
        { m.contains(s) } -> std::same_as<bool>;
    };

    template<class T>
    concept PreparedTextContract = requires(const T& t, string_view p) {
        { t.contains(p) } -> std::same_as<bool>;
        { t.find(p) };
        { t.text() };
    };

    template<class T>
    concept OccurrencesContract = requires(const T& o) {
        { o.text() };
        { o.pattern() };
    };

    template<class T>
    concept SegmentsContract = requires(const T& s) {
        { s.text() } -> std::convertible_to<string_slice>;
    };

    template<class T>
    concept RendererContract = requires(const T& t, const FamilyString& s, const value& v) {
        { T::parse(s) } -> std::same_as<expected<T, stencil_error>>;
        { T::parses(s) } -> std::same_as<bool>;
        { t.render(v) } -> std::same_as<FamilyString>;
    };

    template<class T>
    concept RendererSetContract = requires(const T& t, string_view s, const value& v) {
        { t.render(s, v) } -> std::same_as<expected<FamilyString, stencil_error>>;
    };
}

// The tags, each with its contract over the full class: what a function
// over `const req::declares<txt::family::x> auto&` may call by name
namespace sgcl::inline v1::txt::family {
    // A pattern prepared once and asked of many texts: contains(text),
    // whether the pattern (of a set, any of its patterns) occurs in the text
    // (searcher, fold_searcher, normalized_searcher, multi_searcher, regex,
    // regex_set). mixin::matcher gives contains over the class's find
    struct matcher {
        template<class T>
        static constexpr bool contract = detail::MatcherContract<T>;
    };

    // A text prepared once and asked about many patterns: contains(pattern)
    // and find(pattern) of a text, text() (folded_text, normalized_text,
    // collated_text). mixin::prepared_text gives contains over the class's
    // find
    struct prepared_text {
        template<class T>
        static constexpr bool contract = detail::PreparedTextContract<T>;
    };

    // Every occurrence of a pattern in a text, a range of slices of the text
    // that never overlap, with text() and pattern() (fold_matches,
    // normalized_matches, collated_matches). Every member is a range of
    // pieces of the text: enumerable<string_slice> by implication
    struct occurrences {
        using implies = sgcl::families<sgcl::family::enumerable<string_slice>>;

        template<class T>
        static constexpr bool contract = detail::OccurrencesContract<T>;
    };

    // A text cut into the pieces a boundary rule gives, each a slice of the
    // text, in the order of the text, with text() (graphemes, word_breaks,
    // words, sentences, line_breaks). enumerable<string_slice> by
    // implication
    struct segments {
        using implies = sgcl::families<sgcl::family::enumerable<string_slice>>;

        template<class T>
        static constexpr bool contract = detail::SegmentsContract<T>;
    };

    // A template rendered with a value: T::parse(source) ->
    // expected<T, stencil_error>, T::parses(source) -> bool, render(value)
    // -> string (stencil, html_stencil). mixin::renderer gives parses over
    // the class's parse
    struct renderer {
        template<class T>
        static constexpr bool contract = detail::RendererContract<T>;
    };

    // Templates that call one another, rendered by name: render(name,
    // value) -> expected<string, stencil_error> (stencil_set,
    // html_stencil_set). mixin::renderer_set gives the render of a value of
    // the program through a view of its type
    struct renderer_set {
        template<class T>
        static constexpr bool contract = detail::RendererSetContract<T>;
    };
}
