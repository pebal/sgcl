//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>   // string_view

#include <concepts>
#include <utility>

namespace sgcl::inline v1::txt::mixin {
    // matcher<D>: the provider of a pattern prepared once and asked of
    // many texts (family::matcher): contains(text), whether
    // the pattern occurs in the text (of a set, whether any of its patterns
    // does). searcher (the bytes, Boyer-Moore-Horspool), fold_searcher and
    // normalized_searcher (blind to case, to the way the text was written),
    // multi_searcher (many literals, Aho-Corasick), regex and regex_set
    // carry it. What else each answers is its own: find gives a byte
    // position (searcher), an occurrence (fold_searcher,
    // normalized_searcher), a literal_match (multi_searcher) or a match with
    // its groups (regex), and a regex_set has no find, only matches(text);
    // pattern() is the one pattern, pattern(i) one of a set's. Every member
    // takes the text it is asked about in one form, a string_view: it only
    // reads it, and an answer that holds pieces of it (regex::find,
    // regex::all) takes the pair of RULES 4 "Text in": const string& and
    // const string_slice&, the string form forwarding over the whole string
    // (DESIGN 662, 672, 978). What the provider carries is the one body that is the same
    // in several: contains as find from the start, found or not, for the
    // members whose find answers with an optional (multi_searcher,
    // fold_searcher, normalized_searcher). searcher (its find a position),
    // regex and regex_set (theirs in the library, without a match made)
    // declare their own, which hide this one. In the form of MIXINS.md §6:
    // D is the final class, reached by self(); a public default
    // constructor, a protected copy
    template<class D>
    class matcher {
        // Whether the class's find cannot throw (false where it has none).
        // No compound requirement in the provider: clang's AST dumper
        // crashes on an unsatisfied one (tools/header_budget.py's inline
        // rule reads the dump), so the checks are simple requirements
        template<class E>
        static constexpr bool FindNothrow = [] {
            if constexpr (requires(const E& e, string_view t) { e.find(t); }) {
                return noexcept(std::declval<const E&>().find(string_view()));
            } else {
                return false;
            }
        }();

    public:
        // The one check, where the class is complete (MIXINS §6): a class
        // that keeps this contains gives the find it is made of; one that
        // declares a contains of its own (searcher, regex, regex_set) hides
        // this one and needs no find
        constexpr matcher() noexcept {
            static_assert(!requires(const D& d, string_view s) { d.template contains<D>(s); }
                              || requires(const D& d, string_view s) { bool(d.find(s).has_value()); },
                          "sgcl::txt::mixin::matcher: the class gives no find(text) answering an optional, which "
                          "contains(text) is made of, and no contains(text) of its own (the contract of family::matcher)");
        }

        // Whether the pattern, or one of the patterns, occurs in the text:
        // any text, as a string_view takes it, read where it lies. Not
        // marked hot: a one-line call of the member's own find, inlined by
        // the compiler as it stands. A template over the class (E, D and
        // nothing else) so that the check above can ask whether a class's
        // own contains hides it; noexcept where the class's find is (an
        // empty handle's find throws, DESIGN 782), asked by a requirement so
        // that a class without find meets the check above, not this line
        template<class E = D>
        requires std::same_as<E, D>
        bool contains(string_view text) const noexcept(FindNothrow<E>) {
            return self().find(text).has_value();
        }

    protected:
        matcher(const matcher&) noexcept = default;
        matcher& operator=(const matcher&) noexcept = default;

    private:
        const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
