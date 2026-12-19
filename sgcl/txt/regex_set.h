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
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/regex_program.h>
#include <sgcl/txt/detail/skip_table.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/matcher.h>
#include <sgcl/txt/regex.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

// Many patterns asked of a text in one pass, RE2's Set: which of them
// match it, anywhere. The patterns are compiled each as a regex is, then
// joined into one program whose alternatives are the patterns and whose
// matches say which pattern they end; the machine walks the text once with
// every pattern's threads alive at once and notes each pattern whose match
// it reaches, so the work is the length of the text times the length of
// all the programs, as for one regex, and never once a pattern.
namespace sgcl::inline v1::txt {
    namespace detail {
        // What the machine needs of each pattern: where its program starts
        // in the joined one, whether it may begin only at the text's start,
        // the run of bytes every match of it holds (a text without it has
        // no match of it), and the bytes a match of it may begin with
        struct SetPattern {
            uint32_t start = 0;
            bool anchored = false;
            string required;        // the run, in managed memory with the set (DESIGN 1378); none: the null string
            SkipTable required_skip;
            bool first_known = false;
            uint64_t first[4] = {};
        };

        // The joined program and the patterns it was made of
        struct RegexSetState;   // src/txt/regex_set_state.h (the library's alone)

        // The programs joined: each one's instructions moved past the ones
        // before it, its classes likewise, its match told which pattern it is
        SGCL_API void join_programs(RegexSetState& s, std::vector<Program>& parts) noexcept;
    }

    // Many patterns asked of a text at once (RE2's Set): matches(text) is
    // the indices of the patterns found anywhere in it, in one walk over
    // the text however many patterns there are. For a router over many
    // paths, the classes of the lines of a log, a filter of many words, the
    // rules of a lexer. What a set answers is which patterns, not where:
    // the regex of one of them finds it.
    //
    // A handle of one word to the compiled patterns, shared by copying;
    // nothing about it changes once it is made, so any number of threads ask
    // it at once.
    class regex_set
    : public mixin::matcher<regex_set> {
    public:
        using families = sgcl::families<family::matcher>;

        // The set of no patterns (DESIGN 1028): size() 0, it matches
        // nothing, as regex_set{} always was. A set moved from is the same
        // set
        SGCL_INLINE_HOT regex_set() noexcept
        : _state(_built({})) {
        }

        // From literals, which the compiler has already read:
        // regex_set routes{"^/users/\\d+$", "^/orders/"}
        regex_set(std::initializer_list<regex_literal> patterns) noexcept
        : _state(_built(patterns)) {
        }

        // From patterns the program only has where it runs: the set, or
        // the reason the first pattern that is not one is not, its message
        // naming the pattern's index and its offset the byte of it. The
        // patterns are kept (pattern(i)): a vector, a dynamic_array, a
        // slice or a class of the program's that declares
        // family::elements<string> (DESIGN 887, 1028), and beside it any
        // other contiguous strings (an array on the stack) as a span, and
        // a list written in the call. Every form copies the strings into the
        // set, a word each and no character, so the container may change
        // afterwards
        static expected<regex_set, regex_error> compile(const req::declares<sgcl::family::elements<string>> auto& patterns) noexcept {
            const slice<const string> all = patterns.as_slice();
            return _compile(span<const string>(all.data(), all.size()));
        }

        // An expected of such an object, passed whole
        // (compile(read_patterns())), is taken as its value: copied as the
        // container is; without a value, bad_expected_access<E> with the
        // error's message, as compile(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::elements<string>>
        static expected<regex_set, regex_error> compile(const expected<B, E>& patterns) {
            return compile(patterns.value());
        }

        SGCL_INLINE_HOT static expected<regex_set, regex_error> compile(span<const string> patterns) noexcept {
            return _compile(patterns);
        }

        SGCL_INLINE_HOT static expected<regex_set, regex_error> compile(std::initializer_list<string> patterns) noexcept {
            return _compile(span<const string>(patterns.begin(), patterns.size()));
        }

        // How many patterns there are, and each of them
        SGCL_API size_t size() const noexcept;

        SGCL_API const string& pattern(size_t i) const noexcept;

        // The indices of the patterns that match somewhere in the text,
        // ascending. The text is only read, a string_view (a string, a
        // piece of one, a std::string, a literal or a pointer up to its NUL)
        SGCL_API vector<size_t> matches(string_view text) const noexcept;

        // Whether any of the patterns is in the text: the walk stops at the
        // first match of any
        SGCL_API bool contains(string_view text) const noexcept;

        // The same compiled set: a copy of it, not another set of the same
        // patterns (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const regex_set& a, const regex_set& b) noexcept {
            return a._state == b._state;
        }

    private:
        SGCL_API static expected<regex_set, regex_error> _compile(span<const string> patterns) noexcept;

        SGCL_INLINE_HOT explicit regex_set(const tracked_ptr<const detail::RegexSetState>& state) noexcept
        : _state(state) {
        }

        SGCL_API void _run(string_view text, std::vector<uint64_t>& found, bool one) const noexcept;

        SGCL_API static tracked_ptr<const detail::RegexSetState> _built(std::initializer_list<detail::RegexPattern> patterns) noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT regex_set(sgcl::detail::FromWord, const tracked_ptr<const detail::RegexSetState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::RegexSetState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::RegexSetState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<const detail::RegexSetState> _state;
    };

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::regex_set) == 8);
    static_assert(alignof(sgcl::txt::regex_set) == 8);
}
#endif
// ABI layout end
