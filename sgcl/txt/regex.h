//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mixin/container_ops.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/empty.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/regex_program.h>
#include <sgcl/txt/detail/regex_vm.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/matcher.h>
#include <sgcl/core/family.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

// Patterns, in the style of RE2: everything a pattern can ask for here can
// be answered in one pass over the text, and nothing else is offered.
//
// The price of that is two features and the reason is worth stating once.
// A backreference — \1 for "whatever group one matched" — and a lookaround
// — (?=...) for "and this holds here too" — both need the engine to be
// able to go back and try again, and an engine that can go back can be
// made to go back exponentially often: (a+)+b over thirty a's and no b is
// a second of work in Perl, in Python and in std::regex, and over forty
// it is a fortnight. Every one of those is a denial of service waiting for
// a pattern or a text from outside the program. So the parser refuses them
// by name, with that sentence, rather than accepting them and hoping.
//
// What is left is the whole of what most patterns are written for, and it
// costs the length of the text times the length of the pattern, whatever
// the two are. The machine is Pike's (detail/regex_vm.h): every
// alternative alive at once, in the order a backtracking engine would have
// tried them, so the answers are the ones Perl and Python give —
// leftmost-first, greedy and lazy quantifiers meaning what they mean
// there — and only the time is different.
//
// The text is UTF-8 and the walk is over code points, not bytes: '.'
// takes one code point however many bytes it is written in, [а-я] is a
// range of Cyrillic letters and not of bytes, \w is a letter in any
// script, and a word boundary never falls inside a character.
//
// A pattern that is a literal is read where the program is compiled, as
// txt::format's is: regex re("(\\d+)"); is checked by the compiler and
// cannot fail at run time. A pattern that arrives while the program runs
// goes through compile(), which hands back either the regex or the reason
// it is not one.
namespace sgcl::inline v1::txt {
    namespace detail {
        // A compiled pattern: the program the machine runs and the text
        // it was made from, which the group names point into. It lives in
        // a managed object, so a regex is one word to copy and a match
        // keeps alive exactly what it needs to answer questions about
        // itself after the regex it came from is gone.
        struct RegexState;   // src/txt/regex_state.h (the library's alone)

        // Where the groups of a match begin and end, two positions to a
        // group. Up to four groups they are in the match itself and past
        // that in plain memory: positions are no pointers, so nothing
        // here is the collector's, and a match with groups — every one
        // that is found — no longer makes a managed buffer to carry them.
        //
        // Only the positions there are are written and copied: a match of
        // a pattern without groups — most of the ones a loop over all()
        // makes — carries the room and does nothing with it.
        class MatchSlots {
        public:
            SGCL_INLINE_HOT MatchSlots() noexcept {
            }

            SGCL_INLINE_HOT MatchSlots(const MatchSlots& other) noexcept {
                _copy(other);
            }

            SGCL_INLINE_HOT MatchSlots& operator=(const MatchSlots& other) noexcept {
                if (this != &other) {
                    _copy(other);
                }
                return *this;
            }

            SGCL_INLINE_HOT void assign(const size_t* from, size_t n) noexcept {
                _size = n;
                if (n <= Inline) {
                    sgcl::detail::copy_bytes(_inline, from, n * sizeof(size_t));
                } else {
                    _more.reset(new size_t[n]);
                    sgcl::detail::copy_bytes(_more.get(), from, n * sizeof(size_t));
                }
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                return _size;
            }

            SGCL_INLINE_HOT size_t operator[](size_t i) const noexcept {
                return _size <= Inline ? _inline[i] : _more[i];
            }

        private:
            static constexpr size_t Inline = 8;

            SGCL_INLINE_HOT void _copy(const MatchSlots& other) noexcept {
                if (other._size <= Inline) {
                    _size = other._size;
                    sgcl::detail::copy_bytes(_inline, other._inline, _size * sizeof(size_t));
                } else {
                    assign(other._more.get(), other._size);
                }
            }

            size_t _inline[Inline];    // the first _size of them, when there are no more than Inline
            size_t _size = 0;
            std::unique_ptr<size_t[]> _more;
        };

        // The positions a walk fills on the stack, the whole match's two
        // and the groups' that a match keeps inline; a pattern with more
        // groups takes them from plain memory
        inline constexpr size_t InlineCaps = 10;
    }

    // Why a pattern is not one: the sentence and where in the pattern it
    // went wrong. The sentence is the point — "a lookahead: this engine
    // matches in time linear in the length of the text" tells a reader
    // what to do, and an empty optional does not.
    class SGCL_TYPE_VISIBLE regex_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT regex_error(const string& message, size_t offset) noexcept
        : _message(message)
        , _offset(offset) {
        }

        // lint-rules-grep: ok the library composes _message from text_of(RegexFault) (literals), a pattern's index and
        // a byte offset alone (src/txt/regex.cpp, regex_set.cpp): no byte of the pattern reaches it
        SGCL_INLINE_HOT string message() const noexcept {
            return _message;
        }

        // The byte of the pattern
        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

    private:
        string _message;
        size_t _offset;
    };

    // What a match found: the whole of it and each group, as slices of the
    // text it was found in. A slice holds the object its characters live
    // in, so a match outlives the string it came from and a loop over the
    // matches of a temporary is safe — which a std::smatch over a
    // std::string_view is not.
    class match {
    public:
        match() noexcept = default;

        // The whole match
        SGCL_INLINE_HOT string_slice text() const noexcept {
            return _piece(_begin, _end);
        }

        SGCL_INLINE_HOT size_t begin_at() const noexcept {
            return _begin;
        }

        SGCL_INLINE_HOT size_t end_at() const noexcept {
            return _end;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _begin == _end;
        }

        // The number of groups the pattern has, the whole match not
        // counted: group(1) to group(group_count()) are the ones there are
        SGCL_INLINE_HOT size_t group_count() const noexcept {
            return _slots.size() / 2;
        }

        // Group n, or the whole match for 0. A group that took no part in
        // the match — the second branch of (a)|(b) — is nothing, which an
        // empty group is not: (a?) that matched nothing is an empty
        // slice, and that difference is why this is an optional.
        SGCL_API optional<string_slice> group(size_t n) const noexcept;

        // The group of a name: the name only read, a string_view (a
        // string, a std::string, a literal or a pointer up to its NUL)
        SGCL_INLINE_HOT optional<string_slice> group(string_view name) const noexcept {
            auto n = _index_of(name);
            return n ? group(*n) : nullopt;
        }

        // The same, with a group that took no part reading as empty, for
        // the caller who does not care about the difference
        SGCL_INLINE_HOT string_slice operator[](size_t n) const noexcept {
            auto g = group(n);
            return g ? *g : string_slice();
        }

        // The text the match was found in, whole
        SGCL_INLINE_HOT const string_slice& subject() const noexcept {
            return _subject;
        }

    private:
        friend class regex;
        friend class regex_matches;

        SGCL_API optional<size_t> _index_of(std::string_view name) const noexcept;

        // The bytes [from, to) of the subject, with its owner, an empty
        // piece too: its data() less subject().data() is where it stands
        // (a piece of a slice cut to nothing has no owner and no place,
        // DESIGN 1025; the match and its groups keep theirs, DESIGN 1068)
        SGCL_INLINE_HOT string_slice _piece(size_t from, size_t to) const noexcept {
            return string_slice(_subject.owner(), _subject.data() + from, to - from);
        }

        // The slots the machine filled, turned into a match. The state is
        // held only where the pattern has groups or names, so a pattern
        // with neither — which is most of what contains() and split() are
        // given — costs no reference count at all.
        SGCL_API static match _made(const tracked_ptr<const detail::RegexState>& state,
                           const string_slice& subject, const size_t* caps) noexcept;

        string_slice _subject;
        tracked_ptr<const detail::RegexState> _state;
        detail::MatchSlots _slots;
        size_t _begin = 0;
        size_t _end = 0;
    };

    class regex;

    // Every match of a pattern in a text, one after another and never
    // overlapping: a range of the library, as graphemes(s) and words(s)
    // are, decided as it is walked rather than gathered into a container
    // first. A match of no width — what (?:)|x or \b finds — moves the
    // search on by one code point, or the range would stand still.
    //
    // The iterator carries the pattern and the text itself rather than a
    // pointer back to the range, so it is safe on its own: a copy of it
    // outlives the range it came from, and the text it walks is held by
    // the slice it holds.
    class regex_matches
    : public sgcl::mixin::container_ops<regex_matches, match> {
    public:
        using value_type = match;
        using families = sgcl::families<sgcl::family::enumerable<value_type>>;
        using size_type = size_t;

        class iterator {
        public:
            using iterator_category = std::forward_iterator_tag;
            using value_type = match;
            using difference_type = ptrdiff_t;
            using reference = const match&;
            using pointer = const match*;

            iterator() noexcept = default;

            // A move is a copy, as it is of every handle of the library:
            // the iterator moved from stands where it stood and can still
            // be stepped. A copy stands at the same match with no machine
            // of its own; it makes one at its first step (DESIGN 666), so
            // copies walk on their own and a copy that is only compared
            // or read costs no allocation
            SGCL_INLINE_HOT iterator(const iterator& o) noexcept
            : _state(o._state)
            , _text(o._text)
            , _match(o._match)
            , _next(o._next)
            , _done(o._done) {
            }

            SGCL_INLINE_HOT iterator& operator=(const iterator& o) noexcept {
                if (this != &o) {
                    _state = o._state;
                    _machine.reset();
                    _text = o._text;
                    _match = o._match;
                    _next = o._next;
                    _done = o._done;
                }
                return *this;
            }

            SGCL_INLINE_HOT const match& operator*() const noexcept {
                return _match;
            }

            SGCL_INLINE_HOT const match* operator->() const noexcept {
                return &_match;
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                _step(_next);
                return *this;
            }

            SGCL_INLINE_HOT iterator operator++(int) noexcept {
                iterator t = *this;
                ++*this;
                return t;
            }

            SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a._done == b._done && (a._done || a._match.begin_at() == b._match.begin_at());
            }

        private:
            friend class regex_matches;

            SGCL_API iterator(tracked_ptr<const detail::RegexState> state, const string_slice& text) noexcept;

            SGCL_API void _step(size_t from) noexcept;

            tracked_ptr<const detail::RegexState> _state;
            std::unique_ptr<detail::Matcher> _machine;   // this iterator's, plain memory: it points into _state's program and _text's characters
            string_slice _text;
            match _match;
            size_t _next = 0;
            bool _done = true;
        };

        using const_iterator = iterator;

        regex_matches() noexcept = default;

        // A copy is the range again; a range moved from is the empty one,
        // as the one made with nothing
        regex_matches(const regex_matches&) = default;
        regex_matches& operator=(const regex_matches&) = default;

        SGCL_INLINE_HOT regex_matches(regex_matches&& other) noexcept
        : _state(other._state)
        , _text(other._text) {
            other._state = nullptr;
            other._text = string_slice();
        }

        SGCL_INLINE_HOT regex_matches& operator=(regex_matches&& other) noexcept {
            if (this != &other) {
                _state = other._state;
                _text = other._text;
                other._state = nullptr;
                other._text = string_slice();
            }
            return *this;
        }
        // The matches hold the text: the slice and its owner (a slice
        // always has one, DESIGN 825; text without one is copied into a
        // string by the caller). An empty regex is refused at the call,
        // std::invalid_argument (DESIGN 782 point 4, 1028)
        regex_matches(const regex& re, const string_slice& text);

        // A whole string: the matches hold it through a slice of all of
        // it, the same object, no copy (DESIGN 978); a literal, a
        // std::string or a string_view comes here as a string made once
        regex_matches(const regex& re, const string& text);

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(_state, _text);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return begin() == end();
        }

        // Walked and counted, not stored
        SGCL_API size_type count() const noexcept;

        SGCL_INLINE_HOT const string_slice& text() const noexcept {
            return _text;
        }

    private:
        friend class regex;

        tracked_ptr<const detail::RegexState> _state;
        string_slice _text;
    };

    namespace detail {
        // The pattern of a literal, read where the program is compiled.
        // Nothing the reading builds is kept — the machine is put
        // together again where the program runs, which costs a few
        // hundred nanoseconds once — but a pattern that cannot be one is
        // an error of the compiler, with the pattern in hand, rather than
        // an empty result at the customer's. This is what format.h does
        // with its own pattern, and for the same reason.
        class RegexPattern {
        public:
            template<class S>
            requires std::is_convertible_v<const S&, std::string_view>
            consteval RegexPattern(const S& text)
            : _text(text) {
                RegexTree tree;
                auto fault = RegexParser(_text).parse(tree);
                if (!fault) {
                    Program prog;
                    fault = RegexCompiler(tree, prog).compile();
                }
                // The compiler's message points at one of these three
                // lines and the sentence on it is the reason; where in
                // the pattern it went wrong is what regex::compile()
                // hands back where the program runs.
                if (asks_for_backtracking(fault.fault)) {
                    throw "sgcl::txt::regex: a backreference or a lookaround — this engine matches in time linear in the length of the text and can have neither";
                }
                if (fault.fault == RegexFault::too_large || fault.fault == RegexFault::too_deep
                    || fault.fault == RegexFault::too_many_groups
                    || fault.fault == RegexFault::repeat_too_large) {
                    throw "sgcl::txt::regex: the pattern is past one of the engine's limits";
                }
                if (fault) {
                    throw "sgcl::txt::regex: the pattern is malformed — regex::compile() gives the place and the reason";
                }
            }

            SGCL_INLINE_HOT constexpr std::string_view view() const noexcept {
                return _text;
            }

        private:
            std::string_view _text;
        };
    }

    // A compiled pattern: one word to copy and safe to share between
    // threads, since nothing in it changes after it is built and the
    // machine that runs it keeps its own scratch for one search.
    namespace detail {
        // A function a replacement is asked of: called with the match, it
        // gives the text to put in its place — a string, a slice, a
        // std::string, a literal, anything a string_view is made of
        template<class F>
        concept regex_replacer = std::invocable<F&, const match&>
            && (std::is_convertible_v<std::invoke_result_t<F&, const match&>, std::string_view>
                || std::is_convertible_v<std::invoke_result_t<F&, const match&>, string_slice>);
    }

    // A pattern written as a literal, read where the program is compiled
    // (regex's and regex_set's constructors from literals): a program
    // writes the literal and never names the type
    using regex_literal = detail::RegexPattern;

    class regex;

    namespace detail {
        // What a compile under a caller's ceilings cost, or would have
        // cost (RegexAccess::compile)
        struct RegexCost {
            // the program's memory in instructions' worth (units below),
            // counted off the pattern's tree before a word of the program
            // is written: also for a pattern refused
            size_t units = 0;
            // the steps taken: the classes sealed and the compiler's turns
            // and visits
            size_t steps = 0;
            // refused by the caller's ceilings (max_units or max_steps), not
            // by the engine's own (MaxRegexInsts, MaxRegexExpansion,
            // MaxRegexVisits), which refuse the pattern wherever it is
            bool over = false;
        };

        // A counted search (RegexAccess::contains): whether it matched, the
        // steps the machine took (Matcher::steps) and whether it stopped
        // past the caller's cap, unanswered
        struct RegexRun {
            uint64_t steps = 0;
            bool matched = false;
            bool cut = false;
        };

        // A pattern compiled under ceilings of the caller's: its memory in
        // instructions' worth (units below; the engine's own MaxRegexInsts
        // first), and the compiler's steps (turns of spelled-out
        // repetitions, nodes visited, B9); the regex, or the fault that
        // refused it (too_large past a ceiling) and where, and in `cost`
        // what it cost either way. For a budget shared by many patterns (a
        // JSONPath query's, fix-fuzz-five B8): a compile never grows or
        // works past what is left of it, and a program past it is refused
        // before any of it is written (its length counted off the tree,
        // detail::program_length; fix-jsonpath-repeat). The steps include
        // the sealing of the classes, a step a class and one an item
        // (fix-regex-class-memory)
        struct RegexAccess {
            SGCL_API static expected<regex, RegexFaultAt> compile(const string& pattern, size_t max_units, size_t max_steps,
                                                                    RegexCost& cost) noexcept;

            // The program's memory in instructions' worth (16 bytes): its
            // instructions and its classes, a class 48 bytes and its items
            // 16 each (Program::units). What a budget of programs counts:
            // a class instruction is 16 bytes, the class it reads is not
            SGCL_API static size_t units(const regex& re) noexcept;

            // The machine's work a code point, at most, in instructions'
            // worth: its instructions, and for each class instruction its
            // class's items, five times under the fold (Program::work). What
            // a budget of runs over texts counts; units() is the memory
            SGCL_API static size_t work(const regex& re) noexcept;

            // The length of the run of bytes every match contains (0 when
            // there is none). The search finds where a match may begin by
            // scanning for it outside the machine's steps (contains counts
            // none of it): a one-byte run is a memchr, a longer one compares
            // a candidate place byte by byte, up to the run's length a place
            // (the block filter to 64 bytes, the skip table past it). What a
            // budget of runs charges for those scans (DESIGN 955)
            SGCL_API static size_t required_size(const regex& re) noexcept;

            // regex::contains with the steps the run takes: each instruction
            // the machine stands on and each thread it steps at a position,
            // and above ASCII a class's items asked (Matcher::steps; at most
            // three times work() a position). What a budget of runs charges
            // for the work done, not the program's worst case on every code
            // point (DESIGN 955). Past `max_steps` the search stops (`cut`,
            // `matched` false), one position's work past it at most
            SGCL_API static RegexRun contains(const regex& re, string_view text, uint64_t max_steps) noexcept;
        };
    }

    class regex
    : public mixin::matcher<regex> {
    public:
        using families = sgcl::families<family::matcher>;

        // An empty regex (DESIGN 782, 1028): operator bool is false and ==
        // compares, every other operation throws std::logic_error ("sgcl::
        // txt::regex: an operation on an empty handle (default-constructed)").
        // A copy shares the compiled pattern; a move is a copy, so a regex
        // moved from is the same regex
        regex() noexcept = default;

        // From a literal, which the compiler has already read
        SGCL_INLINE_HOT regex(const regex_literal& pattern) noexcept
        : _state(_built(string(pattern.view().data(), pattern.view().size()))) {
        }

        // From a pattern the program only has where it runs: either the
        // regex or the reason it is not one. The pattern is kept as the
        // string it is (pattern());
        // any other text converts to one: a piece of a string or another
        // slice, a literal or another array of char (up to its first NUL
        // or its end), a pointer (up to its NUL, a null one the empty
        // pattern), a std::string
        SGCL_API static expected<regex, regex_error> compile(const string& pattern) noexcept;

        SGCL_API const string& pattern() const;

        // How many capturing groups the pattern has
        SGCL_API size_t group_count() const;

        // The number a name stands for, or nothing; the name only read
        SGCL_API optional<size_t> group_index(string_view name) const;

        // Whether the whole text is a match, its first byte to its last.
        // Not find() with the ends compared afterwards: the machine stops
        // at the match a backtracking engine would have preferred, which
        // may be the shorter one, and the question here is whether the
        // longer one exists at all. The text is only read, so it comes as
        // a string_view (a string, a piece of one, a std::string, a literal
        // or a pointer up to its NUL); so contains, count and replace. The
        // members whose answer holds pieces of the text (find, all, split,
        // replace with a function) take a slice and hold its owner
        SGCL_API bool full_match(string_view text) const;


        // Whether the pattern is anywhere in the text
        SGCL_API bool contains(string_view text) const;


        // The first match at or after `from`, leftmost and then by the
        // order the pattern puts its branches in. The match holds its
        // text, the slice given and its owner; nothing is copied. A string
        // is taken whole as a slice of itself, the same object (DESIGN
        // 978): a literal, a std::string or a string_view comes as a string
        // made once at the call, which the match then holds
        SGCL_API optional<match> find(const string_slice& text, size_t from = 0) const;

        SGCL_INLINE_HOT optional<match> find(const string& text, size_t from = 0) const {
            return find(text.as_slice(), from);
        }

        // Every match, one after another and never overlapping; the range
        // holds the text as find's match does (regex_matches)
        SGCL_INLINE_HOT regex_matches all(const string& text) const {
            detail::held(_state, "txt::regex");
            return regex_matches(*this, text);
        }

        SGCL_INLINE_HOT regex_matches all(const string_slice& text) const {
            detail::held(_state, "txt::regex");
            return regex_matches(*this, text);
        }

        // Counted where the text lies, nothing copied: the walk of all()
        // over the view, no match made
        SGCL_API size_t count(string_view text) const;

        // Every match replaced. In the replacement $1 is what group one
        // matched, ${name} what a named group matched, $0 the whole match
        // and $$ a dollar of its own; anything else stands for itself.
        // Both texts are only read (string_view); beside the form with a
        // function below, which holds the text, the second argument tells
        // the two apart, a text never being a function (DESIGN 672)
        SGCL_INLINE_HOT string replace(string_view text, string_view with) const {
            return _replace(text, with, npos);
        }

        // Only the first match
        SGCL_INLINE_HOT string replace_first(string_view text, string_view with) const {
            return _replace(text, with, 1);
        }

        // Every match replaced by what f gives for it (Go's
        // ReplaceAllStringFunc, given the whole match and its groups): the
        // text f returns is put in as it is, with no $ read in it. f is
        // called once a match, in order; what it throws passes through.
        // The matches f is given hold the text as find's match does: the
        // slice given and its owner, no copy
        template<class F>
        requires detail::regex_replacer<F>
        SGCL_INLINE_HOT string replace(const string_slice& text, F&& f) const {
            return _replace_with(text, f, npos);
        }

        // Only the first match, by what f gives for it
        template<class F>
        requires detail::regex_replacer<F>
        SGCL_INLINE_HOT string replace_first(const string_slice& text, F&& f) const {
            return _replace_with(text, f, 1);
        }

        // The pieces of the text between the matches, as slices of it. A
        // limit of n gives at most n pieces, the last of them the whole
        // rest of the text; zero is no limit. The pieces hold the text as
        // find's match does: the slice given and its owner, no copy
        SGCL_API vector<string_slice> split(const string& text, size_t limit = 0) const;

        SGCL_API vector<string_slice> split(const string_slice& text, size_t limit = 0) const;

        // How many instructions the pattern spelled out to, for whoever
        // wants to know what a {n,m} cost
        SGCL_API size_t program_size() const;

        // Whether the regex holds a pattern: false for an empty one
        // (default-constructed)
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_state);
        }

        // The same compiled pattern: a copy of it, not another regex of the
        // same text (DESIGN 1028, RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const regex& a, const regex& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend class regex_matches;
        friend struct detail::RegexAccess;

        SGCL_INLINE_HOT explicit regex(const tracked_ptr<const detail::RegexState>& state) noexcept
        : _state(state) {
        }

        SGCL_INLINE_HOT static std::string_view _view(const string_slice& s) noexcept {
            return std::string_view(s.data(), s.size());
        }

        SGCL_API size_t _ncap() const noexcept;

        // For a pattern already known to be one: the compiler read the
        // literal, so nothing here can fail
        SGCL_API static tracked_ptr<const detail::RegexState> _built(const string& pattern) noexcept;

        SGCL_API static expected<regex, regex_error> _compile(const string& pattern) noexcept;

        // Where a search from byte `at` starts: there, or past the code
        // point `at` stands inside. The walk is over code points and a
        // match never begins inside one; a byte that belongs to no whole
        // code point (a lone continuation byte, a cut sequence) is one of
        // its own, as the machine reads it, and stays where it is.
        SGCL_API static size_t _point_start(const string_slice& text, size_t at) noexcept;

        SGCL_INLINE_HOT static size_t _one_point(const string_slice& text, size_t at) noexcept {
            if (at >= text.size()) {
                return 1;
            }
            return utf8::decode(std::string_view(text.data(), text.size()), at).second;
        }

        // $1, ${12}, ${name}, $0 and $$ in a replacement. A group the
        // pattern does not have puts nothing in, as it does in Go: a
        // replacement is written by a person and a missing group is far
        // more often a typing mistake than a request for the text "$7".
        SGCL_API void _expand(std::string& out, std::string_view with, std::string_view text,
                     const size_t* caps, size_t ncap) const noexcept;

        // One digit onto a group number, held down so that it cannot wrap.
        // $9223372036854775808 used to reach 2*group + 1 == 1 and put the
        // whole match in, and ${9223372036854775809} put group one in, where
        // a number the pattern has no group for is meant to put nothing in.
        // Anything past the engine's own limit is already such a number, so
        // stopping there loses no group that could have existed.
        SGCL_INLINE_HOT static constexpr size_t _digit(size_t value, char c) noexcept {
            if (value > detail::MaxRegexGroups) {
                return value;
            }
            return value * 10 + size_t(c - '0');
        }

        SGCL_API size_t _group_of(std::string_view name) const noexcept;

        // The text built into a std::string and copied once into a
        // managed one. Two passes would tell the size beforehand, as
        // note 158 has the rest of the module do, but here the second
        // pass is the matching itself and that costs far more than the
        // copy it would save.
        SGCL_API string _replace(string_view text, string_view with, size_t limit) const;

        // The same walk as _replace, each match handed to f and what it
        // gives put in
        template<class F>
        string _replace_with(const string_slice& text, F& f, size_t limit) const {
            return _replace_erased(text, &f, [](void* p, const match& m, std::string& out) {
                decltype(auto) put = (*static_cast<F*>(p))(m);
                if constexpr (std::is_convertible_v<decltype(put), std::string_view>) {
                    out.append(std::string_view(put));
                } else {
                    string_slice piece = put;
                    out.append(piece.data(), piece.size());
                }
            }, limit);
        }

        // the walk of _replace_with in the library (the state is its alone,
        // DESIGN 571): f behind a pointer, put in by the template's own piece
        SGCL_API string _replace_erased(const string_slice& text, void* f, void (*piece)(void*, const match&, std::string&),
                                        size_t limit) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT regex(sgcl::detail::FromWord, const tracked_ptr<const detail::RegexState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::RegexState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::RegexState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<const detail::RegexState> _state;
    };

    SGCL_INLINE_HOT regex_matches::regex_matches(const regex& re, const string_slice& text)
    : _state(detail::kept(re._state, "txt::regex_matches", "regex"))
    , _text(text) {
    }

    SGCL_INLINE_HOT regex_matches::regex_matches(const regex& re, const string& text)
    : _state(detail::kept(re._state, "txt::regex_matches", "regex"))
    , _text(text.as_slice()) {
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::regex_error) == 16);
    static_assert(alignof(sgcl::txt::regex_error) == 8);
    static_assert(sizeof(sgcl::txt::match) == 128);
    static_assert(alignof(sgcl::txt::match) == 8);
    static_assert(sizeof(sgcl::txt::regex) == 8);
    static_assert(alignof(sgcl::txt::regex) == 8);
}
#endif
// ABI layout end
