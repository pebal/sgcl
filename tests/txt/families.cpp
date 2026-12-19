//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt: the families of the module (DESIGN 654, 734, 791; MIXINS.md §9):
// every member lists its family by its line and meets the contract
// (txt/family.h), a type outside the family does not, a look-alike of the
// program's with the methods and no line is refused and so is a liar with
// the line and not the contract; the ranges of pieces (occurrences,
// segments) are core's enumerable<string_slice> by implication; every
// operation of every family is called through the form a function takes,
// `const req::declares<F> auto&` (the class named where a static is called:
// a renderer's parse), on every member and on a minimal class of the test's
// own with the line and the contract alone, the four with a provider
// deriving it — the guard that nothing asks more of a member than its
// contract; the members keep their size and their manners; and the methods
// the providers carry give what the members' own bodies gave: contains of a
// prepared text is find from the start, found or not; parses of a template
// is parse, kept or not; the render of a program's value through a view is
// the render of the value made of it.
#include <tests/core/sorted_questions.h>
#include <tests/types.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/txt/bidi.h>
#include <sgcl/txt/collate.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/fuzzy.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/multi_search.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/regex_set.h>
#include <sgcl/txt/search.h>
#include <sgcl/txt/segment.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/stencil_set.h>

#include <string>
#include <type_traits>
#include <utility>

namespace {
    using pieces = vector<string_slice>;

    // ------------------------------------------------------------ the program's classes
    // A minimal class per family: the line and the contract, the provider
    // where the family has one; a look-alike: the methods without the line;
    // a liar: the line without the whole contract

    // A matcher over its own find (mixin::matcher gives contains)
    struct MinMatcher
    : public txt::mixin::matcher<MinMatcher> {
        using families = sgcl::families<txt::family::matcher>;

        string pattern;

        optional<size_t> find(string_view text) const noexcept {
            size_t at = text.find(string_view(pattern));
            return at == string_view::npos ? optional<size_t>() : optional<size_t>(at);
        }
    };

    struct LookAlikeMatcher {
        const string& pattern() const noexcept;
        size_t find(const string& text, size_t from = 0) const noexcept;
        bool contains(string_view text) const noexcept;
        size_t count(const string& text) const noexcept;
    };

    struct LiarMatcher {   // no contains
        using families = sgcl::families<txt::family::matcher>;

        optional<size_t> find(string_view text) const noexcept;
    };

    // A prepared text over its own find (mixin::prepared_text gives contains)
    struct MinPrepared
    : public txt::mixin::prepared_text<MinPrepared> {
        using families = sgcl::families<txt::family::prepared_text>;

        string held;

        optional<size_t> find(string_view pattern) const noexcept {
            size_t at = held.as_string_view().find(pattern);
            return at == string_view::npos ? optional<size_t>() : optional<size_t>(at);
        }

        string_slice text() const noexcept {
            return held.as_slice();
        }
    };

    struct LookAlikeText {
        using searcher_type = txt::fold_searcher;
        optional<txt::occurrence> find(const string& pattern, size_t from = 0) const noexcept;
        bool contains(const string& pattern) const noexcept;
        size_t count(const string& pattern) const noexcept;
        string_slice text() const noexcept;
    };

    struct LiarText {   // no find
        using families = sgcl::families<txt::family::prepared_text>;

        bool contains(const string& pattern) const noexcept;
        string_slice text() const noexcept;
    };

    // Every occurrence of a pattern, found ahead: a range of the pieces
    struct MinOccurrences {
        using families = sgcl::families<txt::family::occurrences>;
        using value_type = string_slice;

        string held;
        string sought;
        pieces found;

        MinOccurrences(const string& text, const string& pattern)
        : held(text)
        , sought(pattern) {
            string_view all = held.as_string_view();
            for (size_t at = all.find(sought.as_string_view()); !sought.empty() && at != string_view::npos; at = all.find(sought.as_string_view(), at + sought.size())) {
                found.push_back(held.as_slice(at, sought.size()));
            }
        }

        string_slice text() const noexcept {
            return held.as_slice();
        }

        const string& pattern() const noexcept {
            return sought;
        }

        auto begin() const noexcept {
            return found.begin();
        }

        auto end() const noexcept {
            return found.end();
        }
    };

    struct LookAlikeOccurrences {
        using value_type = string_slice;

        string_slice text() const noexcept;
        const string& pattern() const noexcept;
        const string_slice* begin() const noexcept;
        const string_slice* end() const noexcept;
    };

    struct LiarOccurrences {   // no pattern
        using families = sgcl::families<txt::family::occurrences>;
        using value_type = string_slice;

        string_slice text() const noexcept;
        const string_slice* begin() const noexcept;
        const string_slice* end() const noexcept;
    };

    // A text cut at its spaces, the spaces kept with the piece before them
    struct MinSegments {
        using families = sgcl::families<txt::family::segments>;
        using value_type = string_slice;

        string held;
        pieces cut;

        explicit MinSegments(const string& text)
        : held(text) {
            size_t from = 0;
            string_view all = held.as_string_view();
            for (size_t i = 0; i < all.size(); ++i) {
                if (all[i] == ' ' || i + 1 == all.size()) {
                    cut.push_back(held.as_slice(from, i + 1 - from));
                    from = i + 1;
                }
            }
        }

        string_slice text() const noexcept {
            return held.as_slice();
        }

        auto begin() const noexcept {
            return cut.begin();
        }

        auto end() const noexcept {
            return cut.end();
        }
    };

    struct LookAlikeSegments {
        using value_type = string_slice;

        string_slice text() const noexcept;
        const string_slice* begin() const noexcept;
        const string_slice* end() const noexcept;
    };

    struct LiarSegments {   // text() no slice
        using families = sgcl::families<txt::family::segments>;
        using value_type = string_slice;

        size_t text() const noexcept;
        const string_slice* begin() const noexcept;
        const string_slice* end() const noexcept;
    };

    // A template over a stencil of its own (mixin::renderer gives parses)
    struct MinRenderer
    : public txt::mixin::renderer<MinRenderer> {
        using families = sgcl::families<txt::family::renderer>;

        txt::stencil held;

        static expected<MinRenderer, txt::stencil_error> parse(const string& source) {
            auto parsed = txt::stencil::parse(source);
            if (!parsed) {
                return unexpected(parsed.error());
            }
            MinRenderer out;
            out.held = *parsed;
            return out;
        }

        string render(const txt::value& data) const {
            return held.render(data);
        }
    };

    struct LookAlikeTemplate {
        static expected<LookAlikeTemplate, txt::stencil_error> parse(const string& source) noexcept;
        static bool parses(const string& source) noexcept;
        string render(const txt::value& data) const;
        const string& source() const noexcept;
    };

    struct LiarTemplate {   // no parses: the provider not derived, none of its own
        using families = sgcl::families<txt::family::renderer>;

        static expected<LiarTemplate, txt::stencil_error> parse(const string& source) noexcept;
        string render(const txt::value& data) const;
    };

    // Templates by name over a set of its own (mixin::renderer_set gives the
    // render of a program's value through a view)
    struct MinRendererSet
    : public txt::mixin::renderer_set<MinRendererSet> {
        using families = sgcl::families<txt::family::renderer_set>;

        txt::stencil_set held;

        expected<string, txt::stencil_error> render(string_view name, const txt::value& data, const txt::stencil_options& options = {}) const {
            return held.render(name, data, options);
        }

        using renderer_set::render;
    };

    struct LookAlikeSet {
        expected<string, txt::stencil_error> render(const string& name, const txt::value& data) const;
    };

    struct LiarSet {   // render gives a string, no error
        using families = sgcl::families<txt::family::renderer_set>;

        string render(const string& name, const txt::value& data) const;
    };

    struct article {
        string title;
        int64_t views = 0;

        void describe(field_list& f) {
            f.add("title", title);
            f.add("views", views);
        }
    };

    // ------------------------------------------------------------ every operation of every family, through the form a function takes
    // matcher: asked of a text
    bool asked(const sgcl::req::declares<txt::family::matcher> auto& m, string_view text) {
        return m.contains(text);
    }

    // prepared_text: asked about a pattern; contains is find, found or not;
    // the text it holds
    struct Prepared {
        bool contains = false;
        bool found = false;
        size_t size = 0;
    };

    Prepared prepared(const sgcl::req::declares<txt::family::prepared_text> auto& t, const string& pattern) {
        return {t.contains(pattern), static_cast<bool>(t.find(pattern)), string_slice(t.text()).size()};
    }

    // occurrences: the pieces walked (the implied enumerable), each the
    // pattern's length or the text's own, inside the text
    struct Walked {
        size_t count = 0;
        size_t text = 0;
        size_t pattern = 0;
        bool inside = true;
    };

    Walked occurring(const sgcl::req::declares<txt::family::occurrences> auto& o) {
        Walked out;
        string_slice text = o.text();
        out.text = text.size();
        out.pattern = o.pattern().size();
        for (string_slice piece : o) {
            ++out.count;
            out.inside = out.inside && piece.data() >= text.data() && piece.data() + piece.size() <= text.data() + text.size();
        }
        return out;
    }

    // segments: the pieces walked cover the text, in its order
    struct Cut {
        size_t count = 0;
        bool covers = true;
    };

    Cut segmented(const sgcl::req::declares<txt::family::segments> auto& s) {
        Cut out;
        string_slice text = s.text();
        const char* at = text.data();
        for (string_slice piece : s) {
            ++out.count;
            out.covers = out.covers && piece.data() == at;
            at = piece.data() + piece.size();
        }
        out.covers = out.covers && at == text.data() + text.size();
        return out;
    }

    // renderer: the class's parse and parses (statics: the class named),
    // then render of a value
    template<class T>
        requires sgcl::req::declares<T, txt::family::renderer>
    string rendered(const string& source, const txt::value& data) {
        auto parsed = T::parse(source);
        if (!parsed || !T::parses(source)) {
            return string("refused");
        }
        return parsed->render(data);
    }

    // renderer_set: a template rendered by name
    expected<string, txt::stencil_error> by_name(const sgcl::req::declares<txt::family::renderer_set> auto& set, const string& name, const txt::value& data) {
        return set.render(name, data);
    }

    // Whether the call compiles: a requires-expression over template
    // parameters, which answers false rather than failing to compile
    template<class T, class P>
    concept ContainsOf = requires(const T& t, const P& p) { t.contains(p); };

    template<class S, class D, class V>
    concept RendersThrough = requires(const S& s, const D& d, const V& v) { s.render(string("a"), d, v); };

    txt::stencil_files files(std::initializer_list<std::pair<const char*, const char*>> list) {
        txt::stencil_files out;
        for (const auto& [name, source] : list) {
            out.insert_or_assign(string(name), string(source));
        }
        return out;
    }
}

// ---------------------------------------------------------------- membership, both ways
// The patterns prepared once: matcher
static_assert(req::declares<txt::searcher, txt::family::matcher>);
static_assert(req::declares<txt::fold_searcher, txt::family::matcher>);
static_assert(req::declares<txt::normalized_searcher, txt::family::matcher>);
static_assert(req::declares<txt::multi_searcher, txt::family::matcher>);
static_assert(req::declares<txt::regex, txt::family::matcher>);
static_assert(req::declares<txt::regex_set, txt::family::matcher>);
static_assert(req::declares<const txt::regex&, txt::family::matcher>);   // as a parameter sees it
static_assert(req::declares<MinMatcher, txt::family::matcher>);
// a collated_searcher searches nothing itself (collated_text asks it), a
// fuzzy_pattern scores rather than finds, a replacer replaces; a prepared
// text is asked about patterns, not of texts
static_assert(!req::declares<txt::collated_searcher, txt::family::matcher>);
static_assert(!req::declares<txt::fuzzy_pattern, txt::family::matcher>);
static_assert(!req::declares<txt::replacer, txt::family::matcher>);
static_assert(!req::declares<txt::folded_text, txt::family::matcher>);
static_assert(!req::declares<txt::collated_text, txt::family::matcher>);
static_assert(!req::declares<string, txt::family::matcher>);
static_assert(!req::declares<std::string, txt::family::matcher>);
static_assert(!req::declares<LookAlikeMatcher, txt::family::matcher>);   // nominal: the methods are not the family
static_assert(!req::declares<LiarMatcher, txt::family::matcher>);        // the line without the contract
// contains of the members whose find answers with an optional is the
// provider's (DESIGN 662), a reader of a string_view (DESIGN 672); searcher,
// regex and regex_set answer it themselves. The provider's is a template
// over the class, noexcept where the class's find is (DESIGN 1028)
static_assert(std::is_same_v<decltype(&txt::multi_searcher::contains<txt::multi_searcher>), bool (txt::mixin::matcher<txt::multi_searcher>::*)(string_view) const noexcept>);
static_assert(std::is_same_v<decltype(&txt::fold_searcher::contains<txt::fold_searcher>), bool (txt::mixin::matcher<txt::fold_searcher>::*)(string_view) const noexcept>);
static_assert(std::is_same_v<decltype(&txt::normalized_searcher::contains<txt::normalized_searcher>), bool (txt::mixin::matcher<txt::normalized_searcher>::*)(string_view) const noexcept>);
static_assert(std::is_same_v<decltype(&txt::searcher::contains), bool (txt::searcher::*)(string_view) const>);

// The texts prepared once: prepared_text
static_assert(req::declares<txt::folded_text, txt::family::prepared_text>);
static_assert(req::declares<txt::normalized_text, txt::family::prepared_text>);
static_assert(req::declares<txt::collated_text, txt::family::prepared_text>);
static_assert(req::declares<MinPrepared, txt::family::prepared_text>);
static_assert(!req::declares<txt::fold_searcher, txt::family::prepared_text>);
static_assert(!req::declares<txt::fold_matches, txt::family::prepared_text>);
static_assert(!req::declares<string, txt::family::prepared_text>);
static_assert(!req::declares<LookAlikeText, txt::family::prepared_text>);
static_assert(!req::declares<LiarText, txt::family::prepared_text>);

// Every occurrence: occurrences, and core's enumerable of pieces by
// implication
static_assert(req::declares<txt::fold_matches, txt::family::occurrences>);
static_assert(req::declares<txt::normalized_matches, txt::family::occurrences>);
static_assert(req::declares<txt::collated_matches, txt::family::occurrences>);
static_assert(req::declares<MinOccurrences, txt::family::occurrences>);
// a regex's matches are matches with their groups, not slices
static_assert(!req::declares<txt::regex_matches, txt::family::occurrences>);
static_assert(!req::declares<txt::words, txt::family::occurrences>);
static_assert(!req::declares<pieces, txt::family::occurrences>);
static_assert(!req::declares<LookAlikeOccurrences, txt::family::occurrences>);
static_assert(!req::declares<LiarOccurrences, txt::family::occurrences>);
static_assert(req::declares<txt::fold_matches, family::enumerable<string_slice>>);
static_assert(req::declares<txt::normalized_matches, family::enumerable<string_slice>>);
static_assert(req::declares<txt::collated_matches, family::enumerable<string_slice>>);
static_assert(req::declares<MinOccurrences, family::enumerable<string_slice>>);   // a program's member too
static_assert(req::declares<txt::collated_matches, family::enumerable<>>);
static_assert(!req::declares<txt::fold_matches, family::enumerable<char>>);
static_assert(!req::declares<LookAlikeOccurrences, family::enumerable<string_slice>>);   // lists nothing, implies nothing

// A text cut into pieces: segments, and the same implication
static_assert(req::declares<txt::graphemes, txt::family::segments>);
static_assert(req::declares<txt::word_breaks, txt::family::segments>);
static_assert(req::declares<txt::words, txt::family::segments>);
static_assert(req::declares<txt::sentences, txt::family::segments>);
static_assert(req::declares<txt::line_breaks, txt::family::segments>);
static_assert(req::declares<MinSegments, txt::family::segments>);
// bidi_runs come in the order they are drawn, each with a level
static_assert(!req::declares<txt::bidi_runs, txt::family::segments>);
static_assert(!req::declares<txt::fold_matches, txt::family::segments>);
static_assert(!req::declares<runes, txt::family::segments>);
static_assert(!req::declares<pieces, txt::family::segments>);
static_assert(!req::declares<LookAlikeSegments, txt::family::segments>);
static_assert(!req::declares<LiarSegments, txt::family::segments>);
static_assert(req::declares<txt::graphemes, family::enumerable<string_slice>>);
static_assert(req::declares<txt::word_breaks, family::enumerable<string_slice>>);
static_assert(req::declares<txt::words, family::enumerable<string_slice>>);
static_assert(req::declares<txt::sentences, family::enumerable<string_slice>>);
static_assert(req::declares<txt::line_breaks, family::enumerable<string_slice>>);
static_assert(req::declares<MinSegments, family::enumerable<string_slice>>);
static_assert(req::declares<txt::bidi_runs, family::enumerable<>>);   // a range of its own, outside segments

// The templates: renderer, renderer_set
static_assert(req::declares<txt::stencil, txt::family::renderer>);
static_assert(req::declares<txt::html_stencil, txt::family::renderer>);
static_assert(req::declares<MinRenderer, txt::family::renderer>);
static_assert(!req::declares<txt::stencil_set, txt::family::renderer>);
static_assert(!req::declares<txt::message_format, txt::family::renderer>);
static_assert(!req::declares<LookAlikeTemplate, txt::family::renderer>);
static_assert(!req::declares<LiarTemplate, txt::family::renderer>);
static_assert(req::declares<txt::stencil_set, txt::family::renderer_set>);
static_assert(req::declares<txt::html_stencil_set, txt::family::renderer_set>);
static_assert(req::declares<MinRendererSet, txt::family::renderer_set>);
static_assert(!req::declares<txt::stencil, txt::family::renderer_set>);
static_assert(!req::declares<txt::stencil_files, txt::family::renderer_set>);
static_assert(!req::declares<LookAlikeSet, txt::family::renderer_set>);
static_assert(!req::declares<LiarSet, txt::family::renderer_set>);

// a member of one family is no member of another by its methods
static_assert(!req::declares<txt::stencil, txt::family::matcher>);
static_assert(!req::declares<txt::regex, txt::family::occurrences>);

// ---------------------------------------------------------------- the providers in the form of MIXINS §6
// Empty; a public default constructor, a protected copy: never taken or
// copied from outside
static_assert(std::is_empty_v<txt::mixin::matcher<txt::multi_searcher>> && std::is_empty_v<txt::mixin::prepared_text<txt::folded_text>>);
static_assert(std::is_empty_v<txt::mixin::renderer<txt::stencil>> && std::is_empty_v<txt::mixin::renderer_set<txt::stencil_set>>);
static_assert(std::is_nothrow_default_constructible_v<txt::mixin::matcher<txt::multi_searcher>>);
static_assert(std::is_nothrow_default_constructible_v<txt::mixin::prepared_text<txt::folded_text>>);
static_assert(std::is_nothrow_default_constructible_v<txt::mixin::renderer<txt::stencil>>);
static_assert(std::is_nothrow_default_constructible_v<txt::mixin::renderer_set<txt::stencil_set>>);
static_assert(!std::is_copy_constructible_v<txt::mixin::matcher<txt::regex>> && !std::is_copy_assignable_v<txt::mixin::matcher<MinMatcher>>);
static_assert(!std::is_copy_constructible_v<txt::mixin::prepared_text<txt::collated_text>> && !std::is_copy_assignable_v<txt::mixin::prepared_text<MinPrepared>>);
static_assert(!std::is_copy_constructible_v<txt::mixin::renderer<txt::html_stencil>> && !std::is_copy_assignable_v<txt::mixin::renderer<MinRenderer>>);
static_assert(!std::is_copy_constructible_v<txt::mixin::renderer_set<txt::html_stencil_set>> && !std::is_copy_assignable_v<txt::mixin::renderer_set<MinRendererSet>>);
// a program's class deriving one copies as a whole
static_assert(std::is_copy_constructible_v<MinMatcher> && std::is_copy_assignable_v<MinPrepared>);
static_assert(std::is_copy_constructible_v<MinRenderer> && std::is_copy_assignable_v<MinRendererSet>);

// ---------------------------------------------------------------- the members as they were
// The sizes the members had (one word a handle; no base costs anything),
// and their manners
static_assert(sizeof(txt::searcher) == sizeof(void*));
static_assert(sizeof(txt::multi_searcher) == sizeof(void*));
static_assert(sizeof(txt::regex) == sizeof(void*));
static_assert(sizeof(txt::regex_set) == sizeof(void*));
static_assert(sizeof(txt::fold_searcher) == sizeof(string) + sizeof(vector<char32_t>));
static_assert(sizeof(txt::normalized_searcher) == sizeof(txt::fold_searcher));
static_assert(sizeof(txt::folded_text) == sizeof(string_slice) + sizeof(txt::mapped_text));
static_assert(sizeof(txt::normalized_text) == sizeof(txt::folded_text));
static_assert(sizeof(txt::fold_matches) == sizeof(void*));
static_assert(sizeof(txt::normalized_matches) == sizeof(void*));
static_assert(sizeof(txt::collated_matches) == sizeof(void*));
static_assert(sizeof(txt::collated_text) == 104);
static_assert(sizeof(txt::graphemes) == sizeof(string_slice));
static_assert(sizeof(txt::words) == sizeof(string_slice));
static_assert(sizeof(txt::line_breaks) == sizeof(string_slice));
static_assert(sizeof(txt::stencil) == sizeof(void*));
static_assert(sizeof(txt::html_stencil) == sizeof(void*));
static_assert(sizeof(txt::stencil_set) == sizeof(void*));
static_assert(sizeof(txt::html_stencil_set) == sizeof(void*));
static_assert(std::is_nothrow_move_constructible_v<txt::searcher> && std::is_nothrow_copy_constructible_v<txt::searcher>);
static_assert(std::is_nothrow_move_constructible_v<txt::regex> && std::is_nothrow_move_assignable_v<txt::regex>);
static_assert(std::is_nothrow_copy_constructible_v<txt::regex_set> && std::is_nothrow_copy_assignable_v<txt::multi_searcher>);
static_assert(std::is_nothrow_move_constructible_v<txt::fold_searcher> && std::is_nothrow_move_assignable_v<txt::fold_searcher>);
static_assert(!std::is_nothrow_copy_constructible_v<txt::fold_searcher> && !std::is_default_constructible_v<txt::fold_searcher>);
static_assert(std::is_nothrow_move_constructible_v<txt::folded_text> && std::is_nothrow_move_assignable_v<txt::folded_text>);
static_assert(std::is_nothrow_default_constructible_v<txt::folded_text> && !std::is_nothrow_copy_constructible_v<txt::folded_text>);
static_assert(std::is_nothrow_move_constructible_v<txt::collated_text> && std::is_nothrow_default_constructible_v<txt::collated_text>);
static_assert(std::is_nothrow_copy_constructible_v<txt::collated_text> && std::is_nothrow_copy_assignable_v<txt::collated_text>);
static_assert(std::is_nothrow_default_constructible_v<txt::fold_matches> && std::is_nothrow_copy_constructible_v<txt::fold_matches>);
static_assert(std::is_nothrow_default_constructible_v<txt::collated_matches> && std::is_nothrow_move_assignable_v<txt::collated_matches>);
static_assert(std::is_nothrow_default_constructible_v<txt::graphemes> && std::is_nothrow_copy_assignable_v<txt::graphemes>);
static_assert(std::is_nothrow_default_constructible_v<txt::line_breaks> && std::is_nothrow_move_assignable_v<txt::line_breaks>);
static_assert(std::is_nothrow_copy_constructible_v<txt::stencil> && std::is_nothrow_copy_constructible_v<txt::stencil_set>);
static_assert(std::is_nothrow_default_constructible_v<txt::html_stencil> && std::is_nothrow_copy_assignable_v<txt::html_stencil_set>);
static_assert(std::is_standard_layout_v<txt::searcher> && std::is_standard_layout_v<txt::collated_matches>);
static_assert(std::is_standard_layout_v<txt::graphemes> && std::is_standard_layout_v<txt::stencil>);

// The providers' forms: contains of a prepared text takes the pattern as a text
// or as its own kind of searcher, never another kind (a pattern folded is no
// pattern decomposed); parses is the class's static, of a source; the render
// of a program's value through a view is there beside the render of a value,
// and does not take a value
static_assert(requires(const txt::folded_text& t, const txt::fold_searcher& p) {
    { t.contains(p) } -> std::same_as<bool>;
    { t.contains(string("x")) } -> std::same_as<bool>;
    { t.contains("x") } -> std::same_as<bool>;
});
static_assert(ContainsOf<txt::folded_text, txt::fold_searcher>);
static_assert(!ContainsOf<txt::folded_text, txt::normalized_searcher>);
static_assert(requires(const txt::collated_text& t, const txt::collated_searcher& p) {
    { t.contains(p) } -> std::same_as<bool>;
    { t.contains(string("x")) } -> std::same_as<bool>;
});
static_assert(ContainsOf<txt::collated_text, txt::collated_searcher>);
static_assert(!ContainsOf<txt::collated_text, txt::fold_searcher>);
static_assert(noexcept(std::declval<const txt::normalized_text&>().contains(std::declval<const txt::normalized_searcher&>())));
static_assert(noexcept(std::declval<const txt::collated_text&>().contains(std::declval<const string&>())));
static_assert(noexcept(txt::stencil::parses(std::declval<const string&>())));
static_assert(noexcept(txt::html_stencil::parses(std::declval<const string&>())));
static_assert(requires(const txt::stencil_set& s, const txt::html_stencil_set& h, const article& a, const mapper_view<article>& v) {
    { s.render(string("a"), a) } -> std::same_as<expected<string, txt::stencil_error>>;
    { s.render(string("a"), a, v, txt::stencil_options{}) } -> std::same_as<expected<string, txt::stencil_error>>;
    { h.render(string("a"), a) } -> std::same_as<expected<string, txt::stencil_error>>;
    { h.render(string("a"), a, v) } -> std::same_as<expected<string, txt::stencil_error>>;
    { s.render(string("a"), txt::value()) } -> std::same_as<expected<string, txt::stencil_error>>;
    { h.render(string("a"), txt::value(), txt::html_render_options{}) } -> std::same_as<expected<string, txt::stencil_error>>;
});
// a value goes to the set's own render, which takes no view
static_assert(RendersThrough<txt::stencil_set, article, mapper_view<article>>);
static_assert(RendersThrough<txt::html_stencil_set, article, mapper_view<article>>);
static_assert(!RendersThrough<txt::stencil_set, txt::value, mapper_view<article>>);
static_assert(!RendersThrough<txt::html_stencil_set, txt::value, mapper_view<txt::value>>);

// contains, carried by mixin::prepared_text, answers what the members' own
// bodies did: find from the start, found or not. The values are UAX #15's and
// the case folding's (CaseFolding.txt: U+00DF folds to "ss") and UTS #10's
// (at primary strength the accents and the case weigh nothing)
TEST(TxtFamilies_Tests, ContainsOfAPreparedTextIsFindFromTheStart) {
    const string text("Die Stra\xc3\x9f" "e, caf\xc3\xa9 und Cafe\xcc\x81");   // "Die Straße, café und Café", the last é decomposed
    const txt::folded_text folded(text);
    const txt::normalized_text normalized(text);
    const txt::collated_text collated(txt::collator(txt::locale(string("de")), txt::strength::primary), text);
    const char* patterns[] = {"STRASSE", "strasse", "ss", "s", "caf\xc3\xa9", "Cafe\xcc\x81", "cafe", "", "nowhere", "e, "};
    for (const char* p : patterns) {
        string pattern(p);
        EXPECT_EQ(folded.contains(pattern), folded.find(pattern).has_value()) << p;
        EXPECT_EQ(folded.contains(txt::fold_searcher(pattern)), folded.find(txt::fold_searcher(pattern)).has_value()) << p;
        EXPECT_EQ(normalized.contains(pattern), normalized.find(pattern).has_value()) << p;
        EXPECT_EQ(normalized.contains(txt::normalized_searcher(pattern)), normalized.find(txt::normalized_searcher(pattern)).has_value()) << p;
        EXPECT_EQ(collated.contains(pattern), collated.find(pattern).has_value()) << p;
        EXPECT_EQ(collated.contains(collated.searcher(pattern)), collated.find(collated.searcher(pattern)).has_value()) << p;
    }
    EXPECT_TRUE(folded.contains(string("STRASSE")));
    EXPECT_FALSE(folded.contains(string("s\xc3\x9f" "x")));
    EXPECT_TRUE(normalized.contains(string("Caf\xc3\xa9")));   // the composed é finds the decomposed one
    EXPECT_FALSE(normalized.contains(string("Cafe")));           // and "Cafe" does not end inside it
    EXPECT_TRUE(collated.contains(string("CAFE")));
    EXPECT_TRUE(collated.contains(collated.searcher(string("strasse"))));
    // a literal and a std::string go to the text form, as they went before
    EXPECT_TRUE(folded.contains("STRASSE"));
    EXPECT_TRUE(collated.contains(std::string("cafe")));
}

TEST(TxtFamilies_Tests, ContainsOfAPreparedTextAtItsEdges) {
    // default-constructed, moved from, empty text, empty pattern: what find
    // from the start answers, whatever that is
    const txt::folded_text empty_folded;
    txt::normalized_text moved_from(string("abc"));
    txt::normalized_text taker(std::move(moved_from));
    const txt::collated_text empty_collated;
    txt::collated_text collated_moved_from(txt::collator(), string("abc"));
    txt::collated_text collated_taker(std::move(collated_moved_from));
    for (const char* p : {"", "a", "abc"}) {
        string pattern(p);
        EXPECT_EQ(empty_folded.contains(pattern), empty_folded.find(pattern).has_value()) << p;
        EXPECT_EQ(moved_from.contains(pattern), moved_from.find(pattern).has_value()) << p;
        EXPECT_EQ(empty_collated.contains(pattern), empty_collated.find(pattern).has_value()) << p;
        EXPECT_EQ(collated_moved_from.contains(pattern), collated_moved_from.find(pattern).has_value()) << p;
    }
    // an empty pattern is found where it is looked for, at 0 of an empty
    // text (search.h); a text moved from is the empty text
    EXPECT_TRUE(empty_folded.contains(string()));
    EXPECT_FALSE(empty_folded.contains(string("a")));
    EXPECT_FALSE(moved_from.contains(string("a")));
    EXPECT_TRUE(taker.contains(string("abc")));
    EXPECT_FALSE(collated_moved_from.contains(string("a")));
    EXPECT_TRUE(collated_taker.contains(string("abc")));
    // a pattern moved from is the empty pattern
    txt::fold_searcher p(string("abc"));
    txt::fold_searcher q(std::move(p));
    const txt::folded_text abc(string("xabcx"));
    EXPECT_EQ(abc.contains(p), abc.find(p).has_value());
    EXPECT_TRUE(abc.contains(q));
}

// parses, carried by mixin::renderer, is the class's parse kept or not
TEST(TxtFamilies_Tests, ParsesIsParseKeptOrNot) {
    const char* sources[] = {"", "plain", "{{ .x }}", "{{ if .a }}x{{ end }}", "{{ if .a }}x", "{{ .x", "{{ }}",
                             "<p>{{ .x }}</p>", "<a href=\"{{ .u }}\">", "<a href=\"{{ .u }}", "<script>{{ .j }}</script>"};
    for (const char* s : sources) {
        string source(s);
        EXPECT_EQ(txt::stencil::parses(source), txt::stencil::parse(source).has_value()) << s;
        EXPECT_EQ(txt::html_stencil::parses(source), txt::html_stencil::parse(source).has_value()) << s;
    }
    EXPECT_TRUE(txt::stencil::parses(string()));
    EXPECT_FALSE(txt::stencil::parses(string("{{ if .a }}x")));
    // an attribute left open around a field is a stencil and no page
    EXPECT_TRUE(txt::stencil::parses(string("<a href=\"{{ .u }}")));
    EXPECT_FALSE(txt::html_stencil::parses(string("<a href=\"{{ .u }}")));
    // through an object, as through the class
    const txt::stencil t;
    EXPECT_TRUE(t.parses(string("{{ . }}")));
}

// render of a program's value, carried by mixin::renderer_set, is the
// render of the value made of it
TEST(TxtFamilies_Tests, TheRenderOfAProgramsValueIsTheRenderOfItsValue) {
    article a;
    a.title = "<Sets>";
    a.views = 7;
    txt::value as_value = txt::object{{"title", "<Sets>"}, {"views", 7}};
    auto set = txt::stencil_set::parse(files({{"a", "{{ .title }} ({{ .views }})"}}));
    auto html = txt::html_stencil_set::parse(files({{"a", "<b>{{ .title }}</b> {{ .views }}"}}));
    ASSERT_TRUE(set.has_value());
    ASSERT_TRUE(html.has_value());
    EXPECT_EQ(set->render(string("a"), a).value(), set->render(string("a"), as_value).value());
    EXPECT_EQ(set->render(string("a"), a).value(), "<Sets> (7)");
    EXPECT_EQ(html->render(string("a"), a).value(), html->render(string("a"), as_value).value());
    EXPECT_EQ(html->render(string("a"), a).value(), "<b>&lt;Sets&gt;</b> 7");
    // a view of the program's, and the options' limits
    auto renamed = mapper_view<article>({{"title", &article::title}});
    EXPECT_EQ(set->render(string("a"), a, renamed).value(), "<Sets> ()");
    EXPECT_FALSE(set->render(string("a"), a, mapper_view<article>(), txt::stencil_options{.max_output = 3}).has_value());
    EXPECT_FALSE(html->render(string("a"), a, mapper_view<article>(), txt::stencil_options{.max_output = 3}).has_value());
    // a name the set does not hold, and the empty set
    EXPECT_FALSE(set->render(string("b"), a).has_value());
    EXPECT_FALSE(txt::stencil_set().render(string("a"), a).has_value());
    EXPECT_FALSE(txt::html_stencil_set().render(string("a"), a).has_value());
    // a set moved from is the same set (a handle)
    txt::stencil_set copy = *set;
    txt::stencil_set taker(std::move(copy));
    EXPECT_EQ(copy.render(string("a"), a).value(), "<Sets> (7)");
    EXPECT_EQ(taker.render(string("a"), a).value(), "<Sets> (7)");
}

// ---------------------------------------------------------------- the handles among the members, in the atomic protocol
static_assert(sgcl::req::handle<txt::searcher> && sgcl::req::handle<txt::multi_searcher>);
static_assert(sgcl::req::handle<txt::regex> && sgcl::req::handle<txt::regex_set>);
static_assert(sgcl::req::handle<txt::stencil> && sgcl::req::handle<txt::html_stencil>);
static_assert(sgcl::req::handle<txt::stencil_set> && sgcl::req::handle<txt::html_stencil_set>);
// one word over a shared walk, a value's move (the range moved from is the
// empty one): outside the protocol; the values of more than a word too
static_assert(!sgcl::req::handle<txt::collated_matches> && !sgcl::req::handle<txt::fold_matches>);
static_assert(!sgcl::req::handle<txt::fold_searcher> && !sgcl::req::handle<txt::folded_text>);

// ---------------------------------------------------------------- every operation, run
// The values: the pattern's occurrences counted by hand in the text; the
// pieces' boundaries are UAX #29's and UAX #14's for plain ASCII words (a
// word with the spaces after it, a sentence with its spaces, a line break
// opportunity after a space)
TEST(TxtFamilies_Tests, EveryOperationOnTheMinimalClasses) {
    MinMatcher m;
    m.pattern = "fox";
    EXPECT_TRUE(asked(m, "the quick fox"));
    EXPECT_FALSE(asked(m, "the quick dog"));
    EXPECT_FALSE(asked(m, ""));

    MinPrepared t;
    t.held = "the quick fox";
    Prepared p = prepared(t, string("quick"));
    EXPECT_TRUE(p.contains && p.found);
    EXPECT_EQ(p.size, 13u);
    p = prepared(t, string("slow"));
    EXPECT_FALSE(p.contains || p.found);

    MinOccurrences o(string("a fox, a fox, a dog"), string("fox"));
    Walked w = occurring(o);
    EXPECT_EQ(w.count, 2u);
    EXPECT_EQ(w.text, 19u);
    EXPECT_EQ(w.pattern, 3u);
    EXPECT_TRUE(w.inside);

    MinSegments s(string("one two three"));
    Cut c = segmented(s);
    EXPECT_EQ(c.count, 3u);
    EXPECT_TRUE(c.covers);

    txt::value data = txt::object{{"x", "y"}};
    EXPECT_EQ(rendered<MinRenderer>(string("<{{ .x }}>"), data), "<y>");
    EXPECT_EQ(rendered<MinRenderer>(string("{{ .x"), data), "refused");
    EXPECT_TRUE(MinRenderer::parses(string("{{ .x }}")));   // the provider's, over the class's parse
    EXPECT_FALSE(MinRenderer::parses(string("{{ if .a }}")));

    MinRendererSet set;
    auto parsed = txt::stencil_set::parse(files({{"a", "{{ .x }}!"}}));
    ASSERT_TRUE(parsed.has_value());
    set.held = *parsed;
    auto r = by_name(set, string("a"), data);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(*r, "y!");
    EXPECT_FALSE(by_name(set, string("b"), data).has_value());
    article a;
    a.title = "t";
    EXPECT_EQ(set.render(string("a"), a).value(), "!");   // the provider's render of a program's value: no x in it
}

TEST(TxtFamilies_Tests, EveryOperationOnTheMembers) {
    // matcher: the six, each asked of a text that holds its pattern and one that does not
    const txt::searcher bytes(string("fox"));
    const txt::fold_searcher folded(string("FOX"));
    const txt::normalized_searcher normalized(string("caf\xc3\xa9"));   // "café", composed
    const txt::multi_searcher many{string("dog"), string("fox")};
    const txt::regex re("f[aeiou]x");
    const txt::regex_set res{"^cat", "f.x"};
    EXPECT_TRUE(asked(bytes, "the quick fox"));
    EXPECT_FALSE(asked(bytes, "the quick FOX"));
    EXPECT_TRUE(asked(folded, "the quick fox"));
    EXPECT_FALSE(asked(folded, "the quick ox"));
    EXPECT_TRUE(asked(normalized, "un cafe\xcc\x81"));               // the decomposed é found
    EXPECT_FALSE(asked(normalized, "un cafe"));
    EXPECT_TRUE(asked(many, "a lazy dog"));
    EXPECT_FALSE(asked(many, "a lazy cat"));
    EXPECT_TRUE(asked(re, "the quick fox"));
    EXPECT_FALSE(asked(re, "the quick fx"));
    EXPECT_TRUE(asked(res, "the quick fox"));
    EXPECT_FALSE(asked(res, "the dog"));

    // prepared_text: the three, a pattern found and one not
    const string text("Die Stra\xc3\x9f" "e, caf\xc3\xa9");   // "Die Straße, café"
    const txt::folded_text ft(text);
    const txt::normalized_text nt(text);
    const txt::collated_text ct(txt::collator(txt::locale(string("de")), txt::strength::primary), text);
    for (Prepared p : {prepared(ft, string("STRASSE")), prepared(nt, string("cafe\xcc\x81")), prepared(ct, string("CAFE"))}) {
        EXPECT_TRUE(p.contains && p.found);
        EXPECT_EQ(p.size, text.size());
    }
    for (Prepared p : {prepared(ft, string("strand")), prepared(nt, string("cafe")), prepared(ct, string("tee"))}) {
        EXPECT_FALSE(p.contains || p.found);
    }

    // occurrences: the three, two occurrences in a text of 19 bytes
    const string twice("a fox, a FOX, a dog");
    Walked fw = occurring(txt::fold_matches(twice, txt::fold_searcher(string("fox"))));
    EXPECT_EQ(fw.count, 2u);
    EXPECT_EQ(fw.text, 19u);
    EXPECT_TRUE(fw.inside);
    Walked nw = occurring(txt::normalized_matches(string("caf\xc3\xa9 cafe\xcc\x81"), txt::normalized_searcher(string("caf\xc3\xa9"))));
    EXPECT_EQ(nw.count, 2u);
    EXPECT_TRUE(nw.inside);
    const txt::collator primary(txt::locale(string("en")), txt::strength::primary);
    Walked cw = occurring(txt::collated_matches(primary, twice, string("fox")));
    EXPECT_EQ(cw.count, 2u);
    EXPECT_EQ(cw.text, 19u);
    EXPECT_TRUE(cw.inside);

    // segments: the five over "one two. Three": 3 words of 6 word breaks
    // (one, space, two, period, space, Three: 6 pieces), 2 sentences, 3
    // line break opportunities, 14 graphemes
    const string cut("one two. Three");   // a capital after the period: a sentence ends there (UAX #29 SB8 keeps one before a lower case letter)
    Cut g = segmented(txt::graphemes(cut));
    Cut wb = segmented(txt::word_breaks(cut));
    Cut ws = segmented(txt::words(cut));
    Cut ss = segmented(txt::sentences(cut));
    Cut lb = segmented(txt::line_breaks(cut));
    EXPECT_EQ(g.count, 14u);
    EXPECT_EQ(wb.count, 6u);
    EXPECT_EQ(ws.count, 3u);
    EXPECT_EQ(ss.count, 2u);
    EXPECT_EQ(lb.count, 3u);
    EXPECT_TRUE(g.covers && wb.covers && ss.covers && lb.covers);
    EXPECT_FALSE(ws.covers);   // words skips the spaces and the period between them

    // renderer: the two, one source each way
    txt::value data = txt::object{{"x", "<y>"}};
    EXPECT_EQ(rendered<txt::stencil>(string("[{{ .x }}]"), data), "[<y>]");
    EXPECT_EQ(rendered<txt::html_stencil>(string("<b>{{ .x }}</b>"), data), "<b>&lt;y&gt;</b>");
    EXPECT_EQ(rendered<txt::stencil>(string("{{ .x"), data), "refused");
    EXPECT_EQ(rendered<txt::html_stencil>(string("<a href=\"{{ .x }}"), data), "refused");

    // renderer_set: the two, by name
    auto set = txt::stencil_set::parse(files({{"a", "[{{ .x }}]"}}));
    auto html = txt::html_stencil_set::parse(files({{"a", "<b>{{ .x }}</b>"}}));
    ASSERT_TRUE(set.has_value());
    ASSERT_TRUE(html.has_value());
    EXPECT_EQ(by_name(*set, string("a"), data).value(), "[<y>]");
    EXPECT_EQ(by_name(*html, string("a"), data).value(), "<b>&lt;y&gt;</b>");
    EXPECT_FALSE(by_name(*set, string("b"), data).has_value());
    EXPECT_FALSE(by_name(*html, string("b"), data).has_value());
}

// The handles that joined the protocol (DESIGN 791): an atomic of one
// loads, stores and exchanges by identity, the word's own atomics
TEST(TxtFamilies_Tests, AHandleOfTheAtomicProtocol) {
    const txt::regex fox("f.x");
    const txt::regex dog("d.g");
    sgcl::atomic<txt::regex> slot(fox);
    EXPECT_TRUE(slot.load().contains("a fox"));
    slot.store(dog);
    EXPECT_TRUE(slot.load().contains("a dog"));
    EXPECT_FALSE(slot.load().contains("a fox"));
    txt::regex expected = fox;                     // not what is there: no exchange, expected loaded
    EXPECT_FALSE(slot.compare_exchange_strong(expected, fox));
    EXPECT_TRUE(expected.contains("a dog"));
    EXPECT_TRUE(slot.compare_exchange_strong(expected, fox));
    EXPECT_TRUE(slot.load().contains("a fox"));

    // an html_stencil's word is its stencil's
    auto bold = txt::html_stencil::parse(string("<b>{{ . }}</b>"));
    auto em = txt::html_stencil::parse(string("<em>{{ . }}</em>"));
    ASSERT_TRUE(bold.has_value());
    ASSERT_TRUE(em.has_value());
    txt::html_stencil held = *bold;
    sgcl::atomic_ref<txt::html_stencil> ref(held);
    EXPECT_EQ(ref.exchange(*em).render(txt::value("<x>")), "<b>&lt;x&gt;</b>");
    EXPECT_EQ(held.render(txt::value("<x>")), "<em>&lt;x&gt;</em>");
    sgcl::atomic<txt::stencil_set> sets(txt::stencil_set{});
    EXPECT_FALSE(sets.load().render(string("a"), txt::value()).has_value());
}

// The sorted-range questions of mixin::container_ops (DESIGN 1463) stay on
// txt's ranges: none names a hasher. A range of pieces of text takes all
// twelve forms (a string_slice compares); bidi_runs and regex_matches, whose
// elements have no <, the six with a comparator, as before. Asserted at run
// time, as tests/core/families_containers.cpp asserts the hash containers'
TEST(TxtFamilies_Tests, TheSortedRangeQuestionsStayOnTheRanges) {
    namespace sq = sgcl_test::sorted_questions;
    EXPECT_EQ((sq::forms<txt::collated_matches>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::fold_matches>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::normalized_matches>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::graphemes>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::word_breaks>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::words>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::sentences>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::line_breaks>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<txt::bidi_runs>()), unsigned(sq::EveryBy));
    EXPECT_EQ((sq::forms<txt::regex_matches>()), unsigned(sq::EveryBy));
}
