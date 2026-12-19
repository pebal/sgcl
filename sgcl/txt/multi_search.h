//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/matcher.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <type_traits>
#include <utility>

// Many literal texts looked for in one pass: Aho and Corasick's automaton
// ("Efficient string matching: an aid to bibliographic search", CACM 18(6),
// 1975), built as a table of the next state for every state and every class
// of byte, so that a step is one load. Written from the paper.
//
// The automaton finds every occurrence of every pattern as it ends; what a
// search wants is the leftmost one and, of those that start there, the
// first listed (Go's strings.Replacer, a regex's alternation) or the
// longest. The first occurrence that ends tells where to stop looking: one
// that starts earlier must end within the longest pattern's length of that
// start, so the walk goes that far, keeps the best start, and the next
// search begins where the chosen occurrence ends. The extra walk is at most
// the longest pattern a match, nothing when the patterns are single bytes.
namespace sgcl::inline v1::txt {
    // One occurrence: which pattern (its index in the list), and where in the
    // text, [begin, end)
    struct literal_match {
        size_t pattern = 0;
        size_t begin = 0;
        size_t end = 0;

        friend constexpr bool operator==(const literal_match&, const literal_match&) noexcept = default;
    };

    namespace detail {
        // The automaton: states numbered from 0 (the root), the next state
        // of state s on a byte of class c at s * classes + c; a state's
        // output is the first-listed pattern that ends there (or none), its
        // link the nearest state down its chain of failures that has one
        struct MultiSearchData;   // src/txt/multi_search_state.h (the library's alone)

        inline constexpr uint32_t NoOutput = 0xFFFFFFFFu;

        SGCL_API tracked_ptr<const MultiSearchData> build_multi_search(span<const string> patterns, bool longest) noexcept;
    }

    // Many literal texts looked for at once, Aho–Corasick: the leftmost
    // occurrence of any of them in one pass over the text however many
    // there are, and of those starting there the first listed — what a
    // regex's alternation of them would give, and Go's strings.Replacer —
    // or, with `longest`, the longest. The patterns are bytes: UTF-8 found
    // in UTF-8 always starts on a character. For escaping, the words of a
    // filter, the variables of a template, the keywords of a lexer.
    //
    // A handle of one word to the automaton, shared by copying; nothing
    // about it changes once it is built, and any number of threads search
    // with one at once.
    class multi_searcher
    : public mixin::matcher<multi_searcher> {
    public:
        using families = sgcl::families<family::matcher>;

        // The searcher of no patterns (DESIGN 1028): size() 0, it finds
        // nothing, as multi_searcher{} always was. A searcher moved from is
        // the same one
        SGCL_INLINE_HOT multi_searcher() noexcept
        : _data(detail::build_multi_search(span<const string>(), false)) {
        }

        // The patterns in order of preference; `longest`: of those
        // starting at one place the longest wins, not the first listed.
        // The patterns are kept (pattern(i)): a vector, a dynamic_array, a
        // slice or a class of the program's that declares
        // family::elements<string> (DESIGN 887, 1028), and beside it any
        // other contiguous strings (an array on the stack) as a span, and
        // a list written in the call. Every form copies the strings into the
        // searcher, a word each and no character, so the container may
        // change afterwards
        explicit multi_searcher(const req::declares<sgcl::family::elements<string>> auto& patterns, bool longest = false) noexcept
        : _data(_built(patterns.as_slice(), longest)) {
        }

        // An expected of such an object, passed whole
        // (multi_searcher(read_words())), is taken as its value: copied as the
        // container is; without a value, bad_expected_access<E> with the
        // error's message, as multi_searcher(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::elements<string>>
        explicit multi_searcher(const expected<B, E>& patterns, bool longest = false)
        : multi_searcher(patterns.value(), longest) {
        }

        SGCL_INLINE_HOT explicit multi_searcher(span<const string> patterns, bool longest = false) noexcept
        : _data(detail::build_multi_search(patterns, longest)) {
        }

        SGCL_INLINE_HOT multi_searcher(std::initializer_list<string> patterns, bool longest = false) noexcept
        : _data(detail::build_multi_search(span<const string>(patterns.begin(), patterns.size()), longest)) {
        }

        SGCL_API size_t size() const noexcept;

        SGCL_API const string& pattern(size_t i) const noexcept;

        // The leftmost occurrence at or after `from`, or nothing. The text
        // is only read, a string_view (a string, a piece of one, a
        // std::string, a literal or a pointer up to its NUL), where it
        // lies; so every member below that takes one
        SGCL_API optional<literal_match> find(string_view text, size_t from = 0) const noexcept;

        // Every occurrence, left to right and never overlapping: each search
        // starts where the occurrence before it ends; after one of no bytes
        // (an empty pattern), a longer one may still start at the same
        // place, and the empty one is next counted a code point on
        SGCL_API vector<literal_match> all(string_view text) const noexcept;

        // The number of those occurrences
        SGCL_API size_t count(string_view text) const noexcept;

        // contains(text), whether any pattern occurs: mixin::matcher's,
        // find from the start

        // Every occurrence replaced by the text of its pattern's index in
        // `with` (a pattern with no text there by nothing), the rest as it
        // was. The replacements are only read: any contiguous strings (a
        // vector, a slice, a dynamic_array, an array on the stack), as a
        // span, or a list written in the call
        SGCL_API string replace(string_view text, span<const string> with) const;

        SGCL_INLINE_HOT string replace(string_view text, std::initializer_list<string> with) const {
            return replace(text, span<const string>(with.begin(), with.size()));
        }

        // The same automaton: a copy of it, not another searcher of the same
        // patterns (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const multi_searcher& a, const multi_searcher& b) noexcept {
            return a._data == b._data;
        }

    private:
        friend class replacer;

        // a member's elements, read where they lie and copied by the build
        SGCL_INLINE_HOT static tracked_ptr<const detail::MultiSearchData> _built(const slice<const string>& all, bool longest) noexcept {
            return detail::build_multi_search(span<const string>(all.data(), all.size()), longest);
        }

        template<class F>
        void _each(string_view text, F&& f) const noexcept(noexcept(f(std::declval<const literal_match&>()))) {
            _each_erased(text, &f, [](void* p, const literal_match& m) {
                (*static_cast<std::remove_reference_t<F>*>(p))(m);
            });
        }

        // the walk of _each in the library (the state is its alone, DESIGN
        // 571): f behind a pointer
        SGCL_API void _each_erased(string_view text, void* f, void (*each)(void*, const literal_match&)) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT multi_searcher(sgcl::detail::FromWord, const tracked_ptr<const detail::MultiSearchData>& w) noexcept
        : _data(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::MultiSearchData>& _handle_word() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::MultiSearchData>& _handle_word() const noexcept {
            return _data;
        }

        tracked_ptr<const detail::MultiSearchData> _data;
    };

    // Pairs of a text and its replacement, applied in one pass: Go's
    // strings.NewReplacer. The text is searched left to right; at each
    // place the first pair listed whose text is there wins, the rest of the
    // text is copied, and what was put in is never searched again — so
    // replacer{{"a", "b"}, {"b", "a"}} swaps the two. An empty text matches
    // at every place; where it wins (listed before the texts that start
    // there) its replacement goes in and a text starting there is still
    // replaced after it, as in Go — at each code point here, each byte in Go.
    //
    // A handle of one word, as a multi_searcher is.
    class replacer {
    public:
        SGCL_INLINE_HOT explicit replacer(const vector<pair<string, string>>& pairs) noexcept
        : _search(_olds(pairs))
        , _with(_news(pairs)) {
        }

        SGCL_INLINE_HOT replacer(std::initializer_list<pair<string, string>> pairs) noexcept
        : replacer(vector<pair<string, string>>(pairs)) {
        }

        // The text with every replacement made
        SGCL_INLINE_HOT string replace(string_view text) const {
            return _search.replace(text, _with);
        }

        // The number of pairs, and each
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _with.size();
        }

    private:
        SGCL_API static vector<string> _olds(const vector<pair<string, string>>& pairs) noexcept;

        SGCL_API static vector<string> _news(const vector<pair<string, string>>& pairs) noexcept;

        multi_searcher _search;
        vector<string> _with;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::literal_match) == 24);
    static_assert(alignof(sgcl::txt::literal_match) == 8);
    static_assert(sizeof(sgcl::txt::multi_searcher) == 8);
    static_assert(alignof(sgcl::txt::multi_searcher) == 8);
    static_assert(sizeof(sgcl::txt::replacer) == 32);
    static_assert(alignof(sgcl::txt::replacer) == 8);
}
#endif
// ABI layout end
