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
#include <sgcl/core/mixin/container_ops.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/detail/case_tables.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/matcher.h>
#include <sgcl/txt/mixin/prepared_text.h>
#include <sgcl/txt/normalize.h>

#include <cstddef>
#include <iterator>
#include <string_view>
#include <utility>

// Finding a text inside a text. Three ways, for three questions. The
// bytes as they stand, which is what a parser wants and what `find` on a
// string already does — here with the pattern prepared once, for the
// loop that looks for the same thing in many texts. Blind to case, which
// is what a person searching wants. And blind to the way the text was
// written, which is what a search over names and file paths wants, since
// "é" typed in two code points must find "é" stored in one.
//
// The last two cannot work on the bytes, because folding and decomposing
// change them: both sides are mapped to code points first and searched
// there, the position of every one of them in the original text kept so
// that a match can be reported where the caller can use it. That mapping
// is the whole cost of such a search, and it is the text's, not the
// pattern's — so both sides can be prepared: a fold_searcher is a pattern
// mapped once, a folded_text is a text mapped once and asked many times,
// and fold_matches is every occurrence of one in the other with the text
// built a single time. find_fold, which prepares both on every call, is
// the short way to ask once and the wrong way to ask in a loop.
//
// A match of either of them takes whole characters of the text it is
// found in: it may not cut an expansion or a decomposition in two. "ss"
// finds a "ß", which is the whole of what folding makes of it, and "s"
// does not find half of one; "e" does not find the "e" that an "é" comes
// apart into. Without the rule a match could begin and end in the middle
// of a character, and what came back was a position with no text at it —
// nothing a caller can cut out or draw a box round.
//
// And it takes whole combining sequences: a letter with the marks that
// belong to it. "cafe" is not found in "café" however that text is
// written — neither with the acute as a code point of its own nor with
// the "é" as one — because the acute belongs to the letter the match
// would stop on. This is the same rule the collated search of collate.h
// keeps, asked here of the code points and there of the elements, and
// both of them ask normalize.h's opens_sequence so that they cannot
// drift apart: a search blind to the way a text is written may not
// answer two ways about two spellings of one text.
namespace sgcl::inline v1::txt {
    // A text as a search without regard to case, or to the way it was
    // written, sees it (folded_text::points, fold_matches::points): its
    // code points, folded or decomposed and put in canonical order, and
    // the byte of the original text each of them came from — one entry
    // more than the points, the size of the text, so that the end of a
    // match is a position too. Where one character's points end and the
    // next one's begin is where the position changes.
    struct mapped_text {
        vector<char32_t> points;
        vector<size_t> at;
    };

    // A pattern prepared once: Boyer–Moore–Horspool over the bytes
    // (detail/skip_table.h), which needs no more than a table of skips
    // and finds a pattern of m bytes in n bytes in about n/m steps on
    // ordinary text. The table and the walk are in the detail header
    // because regex.h's machine uses the same two over the bytes it is
    // already holding, to jump to the next place a match could begin;
    // one implementation means one place for a fault in it to be.
    namespace detail {
        // A searcher's pattern prepared (searcher::_s)
        struct SearcherState;   // src/txt/search_state.h (the library's alone)
    }

    class searcher
    : public mixin::matcher<searcher> {
    public:
        using families = sgcl::families<family::matcher>;

        // An empty searcher (DESIGN 782, 1028): operator bool is false and
        // == compares, every other operation throws std::logic_error
        // ("sgcl::txt::searcher: an operation on an empty handle
        // (default-constructed)")
        searcher() noexcept = default;

        SGCL_API explicit searcher(const string& pattern) noexcept;

        // A copy shares the prepared pattern, which never changes; a move
        // is a copy, so a searcher moved from finds as it did
        searcher(const searcher&) noexcept = default;
        searcher& operator=(const searcher&) noexcept = default;

        // The byte position of the first occurrence at or after `from`,
        // or npos. An empty pattern is found at once, as it is in a
        // std::string. The text is only read, so it comes as a
        // string_view (RULES 4 "Text in"), which every text converts to
        // without its owner: a string, a piece of one, a std::string, a
        // literal or a pointer (up to its NUL)
        SGCL_API size_t find(string_view text, size_t from = 0) const;

        SGCL_INLINE_HOT bool contains(string_view text) const {
            return find(text) != npos;
        }

        // The occurrences that do not overlap, counted left to right
        SGCL_INLINE_HOT size_t count(string_view text) const {
            return _count(text);
        }

        SGCL_API const string& pattern() const;

        // Whether the searcher holds a pattern: false for an empty one
        // (default-constructed)
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same prepared pattern: a copy of it, not another searcher of
        // the same text (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const searcher& a, const searcher& b) noexcept {
            return a._s == b._s;
        }

    private:
        SGCL_API size_t _count(std::string_view text) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT searcher(sgcl::detail::FromWord, const tracked_ptr<const detail::SearcherState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::SearcherState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::SearcherState>& _handle_word() const noexcept {
            return _s;
        }

        // the pattern and its table of skips, in the library (DESIGN 571:
        // detail::SearcherState, src/txt/search_state.h)
        tracked_ptr<const detail::SearcherState> _s;
    };

    namespace detail {
        // A text as a sequence of code points, with the byte position in
        // the original that each of them came from, so that a match found
        // in the mapped text can be reported where the caller can use it.
        // `at` holds one entry more than `points`, the size of the text,
        // so that the end of a match is a position too.
        //
        // The positions belong to the places in the mapped text and not to
        // the code points in them. Every mapping writes its points in the
        // order of the text, so the positions ascend as they are written,
        // and the canonical ordering of the decomposed map then moves the
        // points and leaves the positions where they stand. It moves only
        // marks, and never one across a letter (normalize.h's
        // canonical_order), so at every place where a match may begin or
        // end the point is still the one written there and its position
        // is its own; in between, a position is that of the mark written
        // in that place before the ordering moved it, and nothing asks
        // more of it than the bisection does.
        // Two things follow. Where one character's points end and the next
        // one's begin is where the position changes, so the rule against
        // cutting a character in two needs no word of its own. And the
        // positions ascend in every text, so the search can bisect them
        // wherever it starts.
        //
        // Two kinds, one layout. A text mapped for an object that keeps
        // it (a folded_text, the state of a match range) is a mapped_text,
        // in vectors of the library: that is the object's data, and
        // building it there measured a quarter faster than in fresh plain
        // memory over sixty-four kilobytes. A text mapped for one call (find,
        // contains, count, the pattern of a searcher) is scratch and is
        // in plain memory lent by the thread (detail/lent.h): as managed
        // buffers it was 262 KB of garbage for every search through ten
        // kilobytes, and in fresh plain memory the call a quarter slower.
        template<class Points, class At>
        struct BasicMappedText {
            Points points;
            At at;
        };

        using MappedScratch = BasicMappedText<CodePoints, ScratchVector<size_t>>;

        template<class F>
        SGCL_INLINE_HOT void lent_each(MappedScratch& t, F& f) noexcept {
            f(t.points);
            f(t.at);
        }

        template<class Text, class F>
        SGCL_ALWAYS_INLINE void mapped_into(Text& out, std::string_view text, F&& each) noexcept {
            out.points.reserve(text.size());
            out.at.reserve(text.size() + 1);
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                size_t before = out.points.size();
                each(out.points, text, i, i + n, c);
                for (size_t k = before; k < out.points.size(); ++k) {
                    out.at.push_back(i);
                }
                i += n;
            }
            out.at.push_back(text.size());
        }

        // The two mappings, each a per-code-point step and what has to be
        // done to the whole once it is built. They are types rather than
        // functions so that the classes below are one class over them, as
        // the ranges of segment.h are one class over the end of a segment.
        struct FoldMapping {
            template<class Points>
            SGCL_INLINE_HOT static void point(Points& out, char32_t c) noexcept {
                // Nothing below 0x80 has a folding of its own beyond the
                // ASCII lowercase, and the table of the full ones is a
                // bisection — where the decomposition of the normalizing
                // map beside it is one read of a set. Paid only where it
                // can answer, the mapping of an ASCII text costs a third
                // of what it did.
                if (c < 0x80) {
                    out.push_back(c | ((c - U'A' < 26) << 5));
                    return;
                }
                wide(out, c);
            }

            // The rest out of line: inline, its bisections made the step
            // of the mapping too large to be inlined into the loop over
            // the text, and every ASCII point paid the frame they need
            // (a prepared fold over 64 KB 296 -> 340 us, DESIGN 455)
            template<class Points>
            SGCL_NOINLINE static void wide(Points& out, char32_t c) noexcept {
                if (auto d = full_of(c, case_tables::FullFold)) {
                    append(out, d);
                } else {
                    out.push_back(unicode::to_lower(c));
                }
            }

            template<class Text>
            SGCL_INLINE_HOT static void whole(Text&) noexcept {
            }
        };

        struct NfdMapping {
            template<class Points>
            SGCL_INLINE_HOT static void point(Points& out, char32_t c) noexcept {
                decompose_into<false>(out, c);
            }

            // Canonical order, fixed over the whole text rather than per
            // code point, since the marks of two characters can stand in
            // one run. The points move and the positions stay, as the
            // text above says, and it is the same ordering normalize()
            // and the collator's window use.
            template<class Text>
            SGCL_INLINE_HOT static void whole(Text& out) noexcept {
                canonical_order(out.points);
            }
        };

        template<class Map, class Text>
        SGCL_ALWAYS_INLINE void map_text_into(Text& out, std::string_view text) noexcept {
            mapped_into(out, text, [](auto& points, std::string_view, size_t, size_t, char32_t c) noexcept {
                Map::point(points, c);
            });
            Map::whole(out);
        }

        template<class Map>
        SGCL_INLINE_HOT mapped_text map_text(std::string_view text) noexcept {
            mapped_text out;
            map_text_into<Map>(out, text);
            return out;
        }

        // The first place in the mapped text at or after the byte
        // position `from`. A bisection and not a walk, which is what keeps
        // a loop over the occurrences of a prepared text linear.
        //
        // The positions ascend in every text (mapped_text above), and
        // they did not always: they used to move with the marks, and a
        // text with one pair of marks out of order needed an index of its
        // own built beside them, or had its every search begin at the
        // front — over a hundred kilobytes 306 ms against 973 us.
        template<class Text>
        size_t point_at(const Text& t, size_t from) noexcept {
            size_t lo = 0, hi = t.points.size();
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (t.at[mid] < from) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return lo;
        }

        // Whether a match may begin, or end, in front of the i-th place of
        // the mapped text: a character of the text begins there, and so
        // does a combining sequence. The first place of a text is such a
        // place whatever stands in it, as the first code point read is in
        // collate.h's window — there is nothing in front of it to join or
        // to cut.
        //
        // What this asks of two neighbours is a question about a set: a
        // match that begins and ends at such places holds every point of
        // every character it touches, and nothing of any other. Within
        // those bounds the ordering may have moved marks about, but not
        // across either of them, since both stand in front of a letter.
        // So the bytes from the position of the one to the position of
        // the other are exactly the characters the match took, which is
        // what it reports, and what the collated search reports too.
        //
        // It is asked of the two ends of a match that has already been
        // found and not of every place scanned, so it costs two reads a
        // match and nothing on the walk.
        template<class Text>
        SGCL_INLINE_HOT bool whole_here(const Text& text, size_t i) noexcept {
            return i == 0 || (text.at[i] != text.at[i - 1] && opens_sequence(text.points[i]));
        }

        // The first match of a pattern at or after the code point `i`, by
        // the failure function of Knuth, Morris and Pratt (1977) over the
        // mapped code points: every place of the text is read once, so the
        // search is linear in the text and the pattern, where the scan
        // below compares up to the whole pattern at every place its first
        // code point stands (a^1000 b in a mebibyte of 'a': 350 ms). The
        // whole-character test is asked of each place the pattern ends at,
        // as below, and the first place passing it is the answer the scan
        // gives (src/txt/search.cpp)
        SGCL_API size_t match_linear(const char32_t* points, const size_t* at, size_t n, const char32_t* pattern,
                                     size_t m, size_t i) noexcept;

        // The scan below compares at most ShortPattern code points a place
        // for a short pattern, which is linear. A longer one is scanned
        // the same way while the code points it compares past the first of
        // each place stay within ScanRoom a place it has passed and
        // ScanFloor patterns: ordinary text, where a place rarely matches
        // more than a few, is read at the scan's speed (the failure
        // function's loop measured 4.8 times slower over 64 KB; DESIGN
        // 1013). Past that room the rest goes to match_linear from the next
        // place, every place before it asked already, so the whole search
        // stays linear: the scan's own work is at most the places, ScanRoom
        // times them and ScanFloor + 1 patterns
        inline constexpr size_t ShortPattern = 8;
        inline constexpr size_t ScanRoom = 2;
        inline constexpr size_t ScanFloor = 4;

        // The pattern's code points inside the text's, from the code
        // point `i` on, and the index where the match begins, or npos
        template<class Text, class Pattern>
        size_t match_from(const Text& text, const Pattern& pattern, size_t i) noexcept {
            if (pattern.empty() || pattern.size() > text.points.size()) {
                return pattern.empty() && i <= text.points.size() ? i : npos;
            }
            // A scan filtered by the pattern's first code point, and not
            // the skips of the searcher above: Boyer–Moore–Horspool wants
            // a table over the alphabet, and the alphabet here is the
            // whole of Unicode. It would also be answering the wrong
            // question — over sixty-four kilobytes the mapping of the
            // text costs 346 microseconds against 71 for finding every
            // one of its 878 occurrences, so the scan is a sixth of the
            // work and skipping could take back no more than part of it.
            char32_t head = pattern.front();
            size_t m = pattern.size();
            size_t last = text.points.size() - m;
            const char32_t* p = text.points.data();
            // the scan's room past the first code points (none counted for
            // a short pattern)
            const size_t from = i;
            size_t compared = 0;
            const bool counted = m > ShortPattern;
            for (; i <= last; ++i) {
                if (p[i] != head) {
                    continue;
                }
                size_t k = 1;
                while (k < m && p[i + k] == pattern[k]) {
                    ++k;
                }
                // A match may not cut a character in two, and it may not
                // begin or end inside a combining sequence. Two rules
                // because the two things they forbid are different, and
                // both ends are asked both of them.
                //
                // The first is about what one character of the text
                // became: "ss" finds a "ß", which is the whole of what
                // it folds to, and "s" does not find half of one; "e"
                // does not find the "e" that an "é" comes apart into.
                //
                // The second is about the marks that belong to a
                // letter, and is normalize.h's opens_sequence, which
                // collate.h's search asks as well. Without it "cafe"
                // was found in a "café" written as a base and an acute
                // — where the acute is a character of its own and the
                // first rule has nothing to say — and not in a "café"
                // written as one code point, which is the same text.
                // The two answers were the one thing a search blind to
                // the way a text is written may never do.
                //
                // Where either fails the search goes on from the next
                // position rather than giving up, which is the mistake
                // this is easiest to make.
                if (k == m && whole_here(text, i) && (i + m >= text.points.size() || whole_here(text, i + m))) {
                    return i;
                }
                if (counted && (compared += k) > ScanRoom * (i - from) + ScanFloor * m) {
                    return match_linear(p, text.at.data(), text.points.size(), pattern.data(), m, i + 1);
                }
                continue;
            }
            return npos;
        }

    }

    // Where a search without regard to case, or to the way a text was
    // written, found its pattern: the bytes of the original text the
    // match covers, which need not be as many as the pattern has
    // ("STRASSE" covers the seven bytes of "straße")
    struct occurrence {
        size_t pos = 0;
        size_t size = 0;

        friend bool operator==(const occurrence&, const occurrence&) noexcept = default;
    };

    namespace detail {
        // The first match at or after the byte `from`, with the bytes it
        // covers. An empty pattern is found where it is looked for, as it
        // is in a std::string and in the searcher above, and nowhere past
        // the end of the text. A mapping with no end at all is the one a
        // prepared text was moved out of, which answers as the empty text
        template<class Text, class Pattern>
        SGCL_INLINE_HOT optional<occurrence> find_occurrence(const Text& text, const Pattern& pattern, size_t from) noexcept {
            if (pattern.empty()) {
                if (from <= (text.at.empty() ? 0 : text.at.back())) {
                    return occurrence{from, 0};
                }
                return nullopt;
            }
            size_t i = match_from(text, pattern, point_at(text, from));
            if (i == npos) {
                return nullopt;
            }
            return occurrence{text.at[i], text.at[i + pattern.size()] - text.at[i]};
        }

        // A pattern mapped once. It keeps the pattern as it was given,
        // as searcher does, so that it can say what it looks for; find,
        // contains and count map the text on every call (a text asked
        // more than once is a folded_text or a normalized_text).
        template<class Map>
        class MappedSearcher
        : public mixin::matcher<MappedSearcher<Map>> {
        public:
            using families = sgcl::families<family::matcher>;

            SGCL_INLINE_HOT explicit MappedSearcher(const string& pattern) noexcept
            : _pattern(pattern)
            , _points(_mapped_pattern(pattern)) {
            }

            // A copy is the pattern again; a searcher moved from is the
            // searcher of the empty pattern, its pattern() empty too, and
            // not a pattern that says one thing and finds another
            MappedSearcher(const MappedSearcher&) = default;
            MappedSearcher& operator=(const MappedSearcher&) = default;

            SGCL_INLINE_HOT MappedSearcher(MappedSearcher&& other) noexcept
            : _pattern(other._pattern)
            , _points(std::move(other._points)) {
                other._reset();
            }

            SGCL_INLINE_HOT MappedSearcher& operator=(MappedSearcher&& other) noexcept {
                if (this != &other) {
                    _pattern = other._pattern;
                    _points = std::move(other._points);
                    other._reset();
                }
                return *this;
            }

            SGCL_INLINE_HOT const string& pattern() const noexcept {
                return _pattern;
            }

            // The code points searched for, which is not the length of
            // the pattern in characters: "ß" folds to two
            SGCL_INLINE_HOT size_t size() const noexcept {
                return _points.size();
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return _points.empty();
            }

            SGCL_INLINE_HOT const vector<char32_t>& points() const noexcept {
                return _points;
            }

            // The first occurrence in the text at or after the byte `from`.
            // The text is only read, a string_view (a string, a piece of
            // one, a std::string, a literal or a pointer up to its NUL),
            // where it lies; so contains and count
            SGCL_INLINE_HOT optional<occurrence> find(string_view text, size_t from = 0) const noexcept {
                Lent<MappedScratch> mapped;
                map_text_into<Map>(*mapped, text);
                return find_occurrence(*mapped, _points, from);
            }

            // contains(text): mixin::matcher's, find from the start

            // The occurrences that do not overlap, counted left to right
            size_t count(string_view text) const noexcept {
                if (_points.empty()) {
                    return 0;
                }
                Lent<MappedScratch> lent_mapped;
                auto& mapped = *lent_mapped;
                map_text_into<Map>(mapped, text);
                size_t n = 0;
                for (size_t i = match_from(mapped, _points, 0); i != npos; i = match_from(mapped, _points, i + _points.size())) {
                    ++n;
                }
                return n;
            }

        private:
            SGCL_INLINE_HOT void _reset() noexcept {
                _pattern = string();
                _points = vector<char32_t>();
            }

            // The pattern mapped in scratch and kept at its size: the
            // positions of its code points are of no use to a pattern
            SGCL_INLINE_HOT static vector<char32_t> _mapped_pattern(const string& pattern) noexcept {
                Lent<MappedScratch> mapped;
                map_text_into<Map>(*mapped, pattern.as_string_view());
                return vector<char32_t>(mapped->points.begin(), mapped->points.end());
            }

            string _pattern;
            vector<char32_t> _points;
        };

        // A text mapped once and asked many times. The mapping is the
        // whole cost of this kind of search — over a text of sixty-four
        // kilobytes it is some three hundred microseconds and a search
        // through it some twenty — so a caller with more than one
        // question builds this and keeps it.
        template<class Map>
        class MappedSearch
        : public mixin::prepared_text<MappedSearch<Map>> {
        public:
            using families = sgcl::families<family::prepared_text>;

            using searcher_type = MappedSearcher<Map>;

            // An empty text: asked, it answers as one built from ""
            SGCL_INLINE_HOT MappedSearch() noexcept
            : MappedSearch(string_slice()) {
            }

            // A copy is the text again; a text moved from is the empty
            // text, as the one above
            MappedSearch(const MappedSearch&) = default;
            MappedSearch& operator=(const MappedSearch&) = default;

            SGCL_INLINE_HOT MappedSearch(MappedSearch&& other) noexcept
            : _text(other._text)
            , _mapped(std::move(other._mapped)) {
                other._reset();
            }

            SGCL_INLINE_HOT MappedSearch& operator=(MappedSearch&& other) noexcept {
                if (this != &other) {
                    _text = other._text;
                    _mapped = std::move(other._mapped);
                    other._reset();
                }
                return *this;
            }

            // The text held as the matches' slices hold it: the slice
            // given and its owner (a string, a piece of one), no copy; text
            // without an owner is copied into a string by the caller
            // (DESIGN 825)
            SGCL_INLINE_HOT explicit MappedSearch(const string_slice& text) noexcept
            : _text(text)
            , _mapped(map_text<Map>(_text.as_string_view())) {
            }

            // The first occurrence at or after the byte position `from`,
            // as the searcher's own find answers it: where it begins and
            // the bytes it covers, in the text as it was given and not in
            // the mapped copy of it — or nothing
            SGCL_INLINE_HOT optional<occurrence> find(const searcher_type& pattern, size_t from = 0) const noexcept {
                return find_occurrence(_mapped, pattern.points(), from);
            }

            // The same of a text, only read: mapped as a searcher would map
            // it, into memory the thread lends, and not kept
            SGCL_INLINE_HOT optional<occurrence> find(string_view pattern, size_t from = 0) const noexcept {
                Lent<MappedScratch> mapped;
                map_text_into<Map>(*mapped, pattern);
                return find_occurrence(_mapped, mapped->points, from);
            }

            // contains(pattern), of a searcher_type or a text: from
            // mixin::prepared_text, find from the start

            // The occurrences that do not overlap, counted left to right
            size_t count(const searcher_type& pattern) const noexcept {
                return _count(pattern.points());
            }

            size_t count(string_view pattern) const noexcept {
                Lent<MappedScratch> mapped;
                map_text_into<Map>(*mapped, pattern);
                return _count(mapped->points);
            }

            // The text this was built from, which the matches are slices of
            SGCL_INLINE_HOT const string_slice& text() const noexcept {
                return _text;
            }

            // How many code points it mapped to
            SGCL_INLINE_HOT size_t size() const noexcept {
                return _mapped.points.size();
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return _mapped.points.empty();
            }

            SGCL_INLINE_HOT const mapped_text& points() const noexcept {
                return _mapped;
            }

        private:
            template<class Points>
            size_t _count(const Points& points) const noexcept {
                if (points.empty()) {
                    return 0;
                }
                size_t n = 0;
                for (size_t i = match_from(_mapped, points, 0); i != npos; i = match_from(_mapped, points, i + points.size())) {
                    ++n;
                }
                return n;
            }

            SGCL_INLINE_HOT void _reset() noexcept {
                _text = string_slice();
                _mapped = map_text<Map>(std::string_view());
            }

            string_slice _text;
            mapped_text _mapped;
        };

        // Every occurrence, the text mapped once for all of them. A range
        // in the manner of segment.h: constructed from the text and the
        // pattern, deciding as it walks, the element a slice of the
        // original text — the bytes the match covers, which need not be
        // as many as the pattern has, "STRASSE" matching all seven of
        // them in "straße".
        //
        // What it has and the ranges of segment.h have not is a mapped
        // text, which is too large to copy into every iterator and must
        // outlive the range where an iterator is taken from a temporary:
        // one tracked object holds it, the text and the pattern, and the
        // iterator holds a pointer to that rather than to the range. So a
        // loop over a temporary is safe here as it is there, and so is an
        // iterator that outlives the range it came from.
        //
        // The occurrences do not overlap, as searcher::count counts them:
        // the next is looked for past the end of the last.
        template<class Map>
        class MatchRange
        : public sgcl::mixin::container_ops<MatchRange<Map>, string_slice> {
        public:
            using searcher_type = MappedSearcher<Map>;
            using value_type = string_slice;
            using families = sgcl::families<family::occurrences>;
            using size_type = size_t;

        private:
            struct state {
                SGCL_INLINE_HOT state(const string_slice& t, searcher_type p) noexcept
                : text(t)
                , pattern(std::move(p))
                , mapped(map_text<Map>(t.as_string_view())) {
                }

                // The text as it was given, a slice with its owner, so
                // that the elements are pieces of the caller's object
                // (DESIGN 978, 1013): a piece of a string kept as that
                // piece of that string, no copy. The owner is a tracked
                // word of this managed object and keeps the characters;
                // the slice's two addresses lie inside them
                string_slice text;
                searcher_type pattern;
                mapped_text mapped;

                // An empty pattern matches nowhere here, as
                // searcher::count counts none of it: a range of every
                // position is not what anyone asking this question
                // wants, and it would not end
                SGCL_INLINE_HOT size_t next(size_t i) const noexcept {
                    return pattern.empty() ? npos : match_from(mapped, pattern.points(), i);
                }
            };

        public:
            class iterator {
            public:
                using iterator_category = std::forward_iterator_tag;
                using value_type = string_slice;
                using difference_type = ptrdiff_t;
                using reference = string_slice;
                using pointer = void;

                iterator() noexcept = default;

                SGCL_INLINE_HOT string_slice operator*() const noexcept {
                    // rules-lint: ok E5: a dereferenceable iterator's position and size come from its own walk of the text
                    return _state->text.subslice(pos(), size());
                }

                SGCL_INLINE_HOT iterator& operator++() noexcept {
                    _at = _state->next(_at + _state->pattern.size());
                    return *this;
                }

                SGCL_INLINE_HOT iterator operator++(int) noexcept {
                    iterator t = *this;
                    ++*this;
                    return t;
                }

                SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                    return a._at == b._at;
                }

                // The byte position of the match in the text, and its size
                SGCL_INLINE_HOT size_t pos() const noexcept {
                    return _state->mapped.at[_at];
                }

                // A match takes whole characters, so the one past it
                // begins after it
                SGCL_INLINE_HOT size_t size() const noexcept {
                    return _state->mapped.at[_at + _state->pattern.size()] - pos();
                }

            private:
                friend class MatchRange;

                SGCL_INLINE_HOT iterator(tracked_ptr<const state> s, size_t at) noexcept
                : _state(std::move(s))
                , _at(at) {
                }

                tracked_ptr<const state> _state;
                size_t _at = npos;
            };

            using const_iterator = iterator;

            // An empty text and an empty pattern, held as the other
            // constructors hold theirs: the range has no occurrence, and
            // its text and its pattern are there to be asked
            SGCL_INLINE_HOT MatchRange() noexcept
            : MatchRange(string(), string()) {
            }

            // The matches are pieces of the text: a slice is held as it is,
            // with its owner, and the elements are slices of that owner
            // (the positions this answers with are the slice's own), no
            // copy (DESIGN 978)
            SGCL_INLINE_HOT MatchRange(const string_slice& text, const string& pattern) noexcept
            : MatchRange(text, searcher_type(pattern)) {
            }

            SGCL_INLINE_HOT MatchRange(const string_slice& text, searcher_type pattern) noexcept
            : _state(make_tracked<state>(text, std::move(pattern))) {
            }

            // A whole string, held through a slice of all of it: the same
            // object, no copy; a literal or another array of char (up to
            // its first NUL or its end), a pointer (up to its NUL, a null
            // one the empty text), a std::string, a string_view as
            // string(view): a string made once at the call, which the
            // range holds
            SGCL_INLINE_HOT MatchRange(const string& text, const string& pattern) noexcept
            : MatchRange(text.as_slice(), searcher_type(pattern)) {
            }

            SGCL_INLINE_HOT MatchRange(const string& text, searcher_type pattern) noexcept
            : MatchRange(text.as_slice(), std::move(pattern)) {
            }

            // A copy shares the walk's state; a range moved from is the
            // empty one, as the one made with nothing
            MatchRange(const MatchRange&) = default;
            MatchRange& operator=(const MatchRange&) = default;

            SGCL_INLINE_HOT MatchRange(MatchRange&& other) noexcept
            : _state(other._state) {
                other._reset();
            }

            SGCL_INLINE_HOT MatchRange& operator=(MatchRange&& other) noexcept {
                if (this != &other) {
                    _state = other._state;
                    other._reset();
                }
                return *this;
            }

            SGCL_INLINE_HOT iterator begin() const noexcept {
                return iterator(_state, _state ? _state->next(0) : npos);
            }

            SGCL_INLINE_HOT iterator end() const noexcept {
                return iterator(_state, npos);
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return !_state || _state->next(0) == npos;
            }

            // Walked and counted, not stored
            size_type count() const noexcept {
                if (!_state) {
                    return 0;
                }
                size_t n = 0;
                for (size_t i = _state->next(0); i != npos;
                     i = _state->next(i + _state->pattern.size())) {
                    ++n;
                }
                return n;
            }

            SGCL_INLINE_HOT string_slice text() const noexcept {
                return _state->text;
            }

            SGCL_INLINE_HOT const searcher_type& pattern() const noexcept {
                return _state->pattern;
            }

            SGCL_INLINE_HOT const mapped_text& points() const noexcept {
                return _state->mapped;
            }

        private:
            SGCL_INLINE_HOT void _reset() noexcept {
                _state = make_tracked<state>(string_slice(), searcher_type(string()));
            }

            tracked_ptr<state> _state;
        };
    }

    // fold_searcher: a pattern folded once, for the loop that asks the
    // same question of many texts
    using fold_searcher = detail::MappedSearcher<detail::FoldMapping>;

    // normalized_searcher: a pattern decomposed and put in canonical
    // order once, likewise
    using normalized_searcher = detail::MappedSearcher<detail::NfdMapping>;

    // folded_text: a text folded once and asked many times — find,
    // contains and count over it cost only the search
    using folded_text = detail::MappedSearch<detail::FoldMapping>;

    // normalized_text: a text decomposed once, likewise
    using normalized_text = detail::MappedSearch<detail::NfdMapping>;

    // fold_matches: every occurrence of the pattern in the text without
    // regard to case, the text folded a single time for all of them.
    // Each element is the slice of the original text the match covers:
    //
    //   for (auto m : fold_matches(text, pattern)) { ... }
    //
    // The occurrences do not overlap. Where the position rather than the
    // bytes is wanted, the iterator answers pos() and size().
    using fold_matches = detail::MatchRange<detail::FoldMapping>;

    // normalized_matches: the same without regard to the way either side
    // was written
    using normalized_matches = detail::MatchRange<detail::NfdMapping>;

    // The first occurrence of the pattern without regard to case: the
    // bytes of the text it covers (in the text, not in any folded copy
    // of it), or nothing. Both sides are folded ([case]), so "STRASSE"
    // finds "straße", whose bytes are fewer.
    //
    // This folds the text on every call, so a loop over the occurrences
    // of one pattern is quadratic: fold_matches, or a folded_text kept,
    // is the way to ask more than once. Either side is only read, a
    // string_view, where it lies; so the three below.
    SGCL_INLINE_HOT optional<occurrence> find_fold(string_view text, string_view pattern, size_t from = 0) noexcept {
        detail::Lent<detail::MappedScratch> t;
        detail::Lent<detail::MappedScratch> p;
        detail::map_text_into<detail::FoldMapping>(*t, text);
        detail::map_text_into<detail::FoldMapping>(*p, pattern);
        return detail::find_occurrence(*t, p->points, from);
    }

    SGCL_INLINE_HOT bool contains_fold(string_view text, string_view pattern) noexcept {
        return find_fold(text, pattern).has_value();
    }

    // The first occurrence without regard to the way either side was
    // written: both are decomposed and put in canonical order first, so
    // an "é" of one code point finds an "é" of two. The position is in
    // the original text, and its size there. normalized_matches is the
    // way to ask for all of them, for the same reason.
    SGCL_INLINE_HOT optional<occurrence> find_normalized(string_view text, string_view pattern, size_t from = 0) noexcept {
        detail::Lent<detail::MappedScratch> t;
        detail::Lent<detail::MappedScratch> p;
        detail::map_text_into<detail::NfdMapping>(*t, text);
        detail::map_text_into<detail::NfdMapping>(*p, pattern);
        return detail::find_occurrence(*t, p->points, from);
    }

    SGCL_INLINE_HOT bool contains_normalized(string_view text, string_view pattern) noexcept {
        return find_normalized(text, pattern).has_value();
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::mapped_text) == 48);
    static_assert(alignof(sgcl::txt::mapped_text) == 8);
    static_assert(sizeof(sgcl::txt::searcher) == 8);
    static_assert(alignof(sgcl::txt::searcher) == 8);
    static_assert(sizeof(sgcl::txt::occurrence) == 16);
    static_assert(alignof(sgcl::txt::occurrence) == 8);
}
#endif
// ABI layout end
