//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

#include <concepts>

namespace sgcl::inline v1::txt::mixin {
    // prepared_text<D>: the provider of a text prepared once — folded (folded_text),
    // decomposed (normalized_text) or weighed by a collator (collated_text)
    // — and asked about many patterns, each as a text or as the member's
    // searcher_type, a pattern prepared the same way (family::prepared_text). D's find(pattern,
    // from) and count(pattern), its text(), size() and empty() are its own:
    // what a match is and how the walk goes differ (an occurrence over code
    // points, a collator::match over elements). What it carries is
    // contains, whose body is the same in all of them: find from the start,
    // found or not. In the form of MIXINS.md §6: D is the final class,
    // reached by self(); a public default constructor, a protected copy
    template<class D>
    class prepared_text {
    public:
        // The one check, where the class is complete (MIXINS §6): the find
        // of a text that contains is made of, and the text() of the contract
        constexpr prepared_text() noexcept {
            static_assert(requires(const D& d, string_view p) { bool(d.find(p).has_value()); },
                          "sgcl::txt::mixin::prepared_text: the class gives no find(pattern) answering an optional, which "
                          "contains(pattern) is made of (the contract of family::prepared_text)");
            static_assert(requires(const D& d) { d.text(); },
                          "sgcl::txt::mixin::prepared_text: the class gives no text() (the contract of family::prepared_text)");
        }

        // Whether the pattern occurs in the text, prepared the way the text
        // was. A template over the class (E, D and nothing else) so that
        // the parameter names D's searcher_type only in a call, where D is
        // complete
        template<class E = D>
        requires std::same_as<E, D>
        SGCL_INLINE_HOT bool contains(const typename E::searcher_type& pattern) const noexcept {
            return self().find(pattern).has_value();
        }

        // The same of a text, prepared on the call (D's find of a text),
        // only read
        SGCL_INLINE_HOT bool contains(string_view pattern) const noexcept {
            return self().find(pattern).has_value();
        }

    protected:
        prepared_text(const prepared_text&) noexcept = default;
        prepared_text& operator=(const prepared_text&) noexcept = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
