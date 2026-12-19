//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/collate.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/req.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/collate.h>
#include <sgcl/txt/detail/collate_tables.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/locale.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::txt {
    namespace detail {
        // The longest pattern, in elements, that a search by collation
        // tries at each element in turn (CollatorState::_find_as); a longer
        // one goes by the failure function. CollatorState::ShortWanted (8)
        // in the library; a test or a harness sets 0 (every pattern by the
        // table) or SIZE_MAX (every one tried in turn) to hold the two
        // equal (defined in collate.cpp)
        SGCL_API extern constinit std::atomic<size_t> short_wanted;

        struct CollatorState {
            using elements = collator::elements;
            using places = collator::places;
            using match = collator::match;

            // Three walks: Plain (nothing asked), the options alone, and the
            // options with a language that writes the fourth level's mark,
            // moves a script, weighs by context or orders the ideographs
            // (Rich; detail::band_case)
            int compare(std::string_view a, std::string_view b) const noexcept {
                return _plain ? _compare<true>(a, b) : _rich ? _compare<false, true>(a, b) : _compare<false, false>(a, b);
            }

            vector<byte> key(std::string_view text) const noexcept {
                return _plain ? _key<true>(text) : _rich ? _key<false, true>(text) : _key<false, false>(text);
            }

            // Every member takes part, and the two that are worked out
            // rather than given follow from the ones that are
            bool operator==(const CollatorState& o) const noexcept {
                return _tailoring == o._tailoring && _locale == o._locale && _strength == o._strength && _how == o._how
                    && _type == o._type && _plain == o._plain && _rich == o._rich;
            }

            SGCL_INLINE_HOT bool _at_least(strength level) const noexcept {
                return _strength >= level;
            }

            template<bool Plain, bool Rich = !Plain>
            SGCL_INLINE_HOT vector<byte> _key(std::string_view text) const noexcept {
                elements weights;
                detail::collation_elements<Plain, Rich>(weights, text, _tailoring, _how);
                vector<byte> out(_key_size<Plain, Rich>(weights));
                _write_key<Plain, Rich>(weights, out.data());
                return out;
            }

            template<bool Plain, bool Rich = !Plain>
            SGCL_INLINE_HOT size_t _key(std::string_view text, span<byte> buffer) const noexcept {
                elements weights;
                detail::collation_elements<Plain, Rich>(weights, text, _tailoring, _how);
                size_t size = _key_size<Plain, Rich>(weights);
                if (size <= buffer.size()) {
                    _write_key<Plain, Rich>(weights, buffer.data());
                }
                return size;
            }

            // Negative when a comes first. The first level is walked through
            // both texts side by side and the walk stops at the first
            // difference; what has been read is kept, because the levels
            // below need it when the first says nothing.
            template<bool Plain, bool Rich = !Plain>
            int _compare(std::string_view a, std::string_view b) const noexcept {
                if (a == b) {
                    return 0;
                }
                detail::ElementStream<false, Plain, Rich> x(a, _tailoring, _how);
                detail::ElementStream<false, Plain, Rich> y(b, _tailoring, _how);
                elements read_x, read_y;
                detail::Element e;
                for (;;) {
                    uint32_t px = 0, py = 0;
                    while (!px && x.next(e)) {
                        read_x.push_back(e);
                        px = detail::primary_of<Plain>(e);
                    }
                    while (!py && y.next(e)) {
                        read_y.push_back(e);
                        py = detail::primary_of<Plain>(e);
                    }
                    if (!px || !py) {
                        if (px != py) {
                            return px ? 1 : -1;
                        }
                        break;
                    }
                    if (px != py) {
                        return px < py ? -1 : 1;
                    }
                }
                if (_strength == strength::primary && !_how.case_level) {
                    return 0;
                }
                // the rest of both texts, which the first level did not need
                while (x.next(e)) {
                    read_x.push_back(e);
                }
                while (y.next(e)) {
                    read_y.push_back(e);
                }
                return _below_first<Plain, Rich>(read_x, read_y);
            }

            // The levels below the first, in the order they are compared,
            // which is also the order a key writes them in
            template<bool Plain, bool Rich = !Plain>
            int _below_first(const elements& x, const elements& y) const noexcept {
                if (_at_least(strength::secondary)) {
                    auto weight = [](const detail::Element& e) {
                        return uint32_t(detail::secondary_of<Plain>(e));
                    };
                    // the accents of Canadian French are read from the end
                    // of the word, which is the one level ever walked
                    // backwards
                    int d = !Plain && _how.backwards ? _walk_back(x, y, weight) : _walk(x, y, weight);
                    if (d) {
                        return d;
                    }
                }
                if constexpr (!Plain) {
                    if (_how.case_level) {
                        int d = _walk(x, y, [](const detail::Element& e) {
                            return uint32_t(detail::case_of<Rich>(e));
                        });
                        if (d) {
                            return d;
                        }
                    }
                }
                if (_at_least(strength::tertiary)) {
                    int d = _walk(x, y, [](const detail::Element& e) {
                        return uint32_t(detail::tertiary_of<Plain, Rich>(e));
                    });
                    if (d) {
                        return d;
                    }
                }
                if constexpr (!Plain) {
                    if ((_how.shifted || (Rich && _how.quaternary)) && _at_least(strength::quaternary)) {
                        return _walk(x, y, [](const detail::Element& e) {
                            return detail::quaternary_of<Rich>(e);
                        });
                    }
                }
                return 0;
            }

            // One level of the two element sequences, the weights of zero
            // passed over: they are what the level does not see
            template<class Weight>
            static int _walk(const elements& x, const elements& y, Weight weight) noexcept {
                size_t i = 0, j = 0;
                for (;;) {
                    while (i < x.size() && !weight(x[i])) {
                        ++i;
                    }
                    while (j < y.size() && !weight(y[j])) {
                        ++j;
                    }
                    if (i == x.size() || j == y.size()) {
                        return i == x.size() && j == y.size() ? 0 : (i == x.size() ? -1 : 1);
                    }
                    if (weight(x[i]) != weight(y[j])) {
                        return weight(x[i]) < weight(y[j]) ? -1 : 1;
                    }
                    ++i;
                    ++j;
                }
            }

            template<class Weight>
            static int _walk_back(const elements& x, const elements& y, Weight weight) noexcept {
                size_t i = x.size(), j = y.size();
                for (;;) {
                    while (i && !weight(x[i - 1])) {
                        --i;
                    }
                    while (j && !weight(y[j - 1])) {
                        --j;
                    }
                    if (!i || !j) {
                        return !i && !j ? 0 : (!i ? -1 : 1);
                    }
                    --i;
                    --j;
                    if (weight(x[i]) != weight(y[j])) {
                        return weight(x[i]) < weight(y[j]) ? -1 : 1;
                    }
                }
            }

            // What a key of these weights takes: four bytes a letter, two an
            // accent, one a case, two for the third level, four for what was
            // shifted aside, and two for each boundary between levels. The
            // weights of zero are the ones a level passes over, and they are
            // not counted here for the same reason they are not written.
            // This is one loop and the writing below is another, and the two
            // are held together by a test that asks for the key of a
            // thousand texts under every setting and sees that what was
            // written is what was measured.
            template<bool Plain, bool Rich = !Plain>
            size_t _key_size(const elements& w) const noexcept {
                size_t primary = 0, secondary = 0, cases = 0, tertiary = 0, quaternary = 0;
                for (size_t i = 0; i < w.size(); ++i) {
                    primary += detail::primary_of<Plain>(w[i]) ? 1 : 0;
                    secondary += detail::secondary_of<Plain>(w[i]) ? 1 : 0;
                    tertiary += detail::tertiary_of<Plain, Rich>(w[i]) ? 1 : 0;
                    if constexpr (!Plain) {
                        cases += detail::case_of<Rich>(w[i]) ? 1 : 0;
                        quaternary += detail::quaternary_of<Rich>(w[i]) ? 1 : 0;
                    }
                }
                size_t size = primary * 4;
                if (_at_least(strength::secondary)) {
                    size += 2 + secondary * 2;
                }
                if (!Plain && _how.case_level) {
                    size += 2 + cases;
                }
                if (_at_least(strength::tertiary)) {
                    size += 2 + tertiary * 2;
                }
                if (!Plain && (_how.shifted || (Rich && _how.quaternary)) && _at_least(strength::quaternary)) {
                    size += 2 + quaternary * 4;
                }
                return size;
            }

            // The weight is asked for twice rather than kept in a local
            // between the test and the writing, which reads worse and
            // measures better: a key of a five-letter word costs 14.3 ns
            // written this way and 18.5 with a local, the same instructions
            // in a worse order. It is the shape the header had before the
            // settings came in, and it is kept for that reason.
            template<bool Plain, bool Rich = !Plain>
            void _write_key(const elements& w, byte* out) const noexcept {
                auto put = [&out](uint32_t x, int bytes) {
                    while (bytes--) {
                        *out++ = byte((x >> (8 * bytes)) & 0xFF);
                    }
                };
                for (size_t i = 0; i < w.size(); ++i) {
                    if (detail::primary_of<Plain>(w[i])) {
                        put(detail::primary_of<Plain>(w[i]), 4);
                    }
                }
                if constexpr (Plain) {
                    if (!_at_least(strength::secondary)) {
                        return;
                    }
                } else if (!_at_least(strength::secondary)) {
                    // there is no level of accents at primary strength, but
                    // there may still be one of case below it: a search
                    // that wants the letters and the case and nothing else
                    // asks for exactly that
                    _below_secondary<Plain, Rich>(w, put);
                    return;
                }
                put(0, 2);
                if constexpr (!Plain) {
                    // the accents of Canadian French are written from the
                    // end of the word, which is the one level ever written
                    // backwards
                    if (_how.backwards) {
                        for (size_t i = w.size(); i--;) {
                            if (detail::secondary_of<Plain>(w[i])) {
                                put(detail::secondary_of<Plain>(w[i]), 2);
                            }
                        }
                        _below_secondary<Plain, Rich>(w, put);
                        return;
                    }
                }
                for (size_t i = 0; i < w.size(); ++i) {
                    if (detail::secondary_of<Plain>(w[i])) {
                        put(detail::secondary_of<Plain>(w[i]), 2);
                    }
                }
                _below_secondary<Plain, Rich>(w, put);
            }

            // the case, the third level and what was shifted aside: what a
            // key holds below the accents, and the part of it that does not
            // depend on which way the accents were written
            template<bool Plain, bool Rich, class Put>
            void _below_secondary(const elements& w, Put put) const noexcept {
                if constexpr (!Plain) {
                    if (_how.case_level) {
                        put(0, 2);
                        for (size_t i = 0; i < w.size(); ++i) {
                            if (detail::case_of<Rich>(w[i])) {
                                put(detail::case_of<Rich>(w[i]), 1);
                            }
                        }
                    }
                }
                if (!_at_least(strength::tertiary)) {
                    return;
                }
                put(0, 2);
                for (size_t i = 0; i < w.size(); ++i) {
                    if (detail::tertiary_of<Plain, Rich>(w[i])) {
                        put(detail::tertiary_of<Plain, Rich>(w[i]), 2);
                    }
                }
                if constexpr (!Plain) {
                    if ((_how.shifted || (Rich && _how.quaternary)) && _at_least(strength::quaternary)) {
                        put(0, 2);
                        for (size_t i = 0; i < w.size(); ++i) {
                            if (detail::quaternary_of<Rich>(w[i])) {
                                put(detail::quaternary_of<Rich>(w[i]), 4);
                            }
                        }
                    }
                }
            }

            //----------------------------------------------------------------
            // what a search asks of an element
            //----------------------------------------------------------------
            // Whether any level this collator looks at sees the element at
            // all. An accent is nothing to a primary search, and so is a
            // hyphen where the punctuation is shifted: both are passed over
            // on either side, which is what makes "resume" find "résumé".
            // The search's walks take Rich as compare and key do: the text,
            // the pattern and the match of a collator without a language's
            // extras (_rich false) ask nothing about them (DESIGN 813: c1-g15
            // left the search on the full walk, the reorder test per element,
            // the context's two stores per code point, the masks of the
            // fourth level's mark; ABAB, load 9-13: bench_collate search build
            // 64 625.8 -> 585.3 us, prepared 64 995.7 -> 862.3, oneshot 32
            // 302 -> 277 ms)
            SGCL_INLINE_HOT bool _counts(const detail::Element& e) const noexcept {
                return _rich ? _counts_as<true>(e) : _counts_as<false>(e);
            }

            // per element of a search's text: inline, as _same
            template<bool Rich>
            SGCL_INLINE_HOT bool _counts_as(const detail::Element& e) const noexcept {
                if (detail::primary_of<false>(e)) {
                    return true;
                }
                if (_at_least(strength::secondary) && detail::secondary_of<false>(e)) {
                    return true;
                }
                if (_how.case_level && detail::case_of<Rich>(e)) {
                    return true;
                }
                if (_at_least(strength::tertiary) && detail::tertiary_of<false, Rich>(e)) {
                    return true;
                }
                return (_how.shifted || (Rich && _how.quaternary)) && _at_least(strength::quaternary)
                    && detail::quaternary_of<Rich>(e);
            }

            // per element of a search's text: inline (the fourth level's
            // test of c1-g15 left it a call)
            template<bool Rich>
            SGCL_INLINE_HOT bool _same(const detail::Element& a, const detail::Element& b) const noexcept {
                if (detail::primary_of<false>(a) != detail::primary_of<false>(b)) {
                    return false;
                }
                if (_at_least(strength::secondary)
                    && detail::secondary_of<false>(a) != detail::secondary_of<false>(b)) {
                    return false;
                }
                if (_how.case_level && detail::case_of<Rich>(a) != detail::case_of<Rich>(b)) {
                    return false;
                }
                if (_at_least(strength::tertiary)
                    && detail::tertiary_of<false, Rich>(a) != detail::tertiary_of<false, Rich>(b)) {
                    return false;
                }
                return !((_how.shifted || (Rich && _how.quaternary)) && _at_least(strength::quaternary))
                    || detail::quaternary_of<Rich>(a) == detail::quaternary_of<Rich>(b);
            }

            // The text as its elements, each with the bytes it came from,
            // into a vector of the library or a plain one, the sequences
            // of LongSize bytes and more into `longs`. The room is the
            // text's bytes, an element a byte; past it, what the part read
            // so far says the whole text needs and an eighth (close-txt
            // T12: doubling from it took U+FDFA, 6 elements a byte, through
            // n, 2n, 4n and 8n, 15 elements allocated a byte)
            template<class Out, class Longs>
            void _places_into(Out& out, Longs& longs, std::string_view text) const noexcept {
                if (_rich) {
                    _places_as<true>(out, longs, text);
                } else {
                    _places_as<false>(out, longs, text);
                }
            }

            template<bool Rich, class Out, class Longs>
            void _places_as(Out& out, Longs& longs, std::string_view text) const noexcept {
                out.reserve(text.size());
                detail::ElementStream<true, false, Rich> stream(text, _tailoring, _how);
                detail::Element e;
                while (stream.next(e)) {
                    uint8_t flags = uint8_t((stream.heads_sequence() ? detail::HeadsSequence : 0)
                                            | (stream.first_of_letter() ? detail::FirstOfLetter : 0)
                                            | (stream.last_of_letter() ? detail::LastOfLetter : 0));
                    if (out.size() == out.capacity()) [[unlikely]] {
                        const size_t done = stream.upto(), n = out.size();
                        size_t want = done ? size_t(double(n) * double(text.size()) / double(done) * 1.125) + 16 : 2 * n + 16;
                        out.reserve(want > n + n / 8 + 16 ? want : n + n / 8 + 16);
                    }
                    detail::Placed p = detail::Placed::of(e, stream.from(), stream.upto(), flags);
                    if (p.size() == detail::Placed::LongSize
                        && (longs.empty() || longs[longs.size() - 1].from != stream.from())) [[unlikely]] {
                        longs.push_back(detail::LongUnit{stream.from(), stream.upto()});
                    }
                    out.push_back(p);
                }
            }

            SGCL_INLINE_HOT detail::PlacedText _places(std::string_view text) const noexcept {
                vector<detail::Placed> out;
                vector<detail::LongUnit> longs;
                _places_into(out, longs, text);
                if (out.capacity() > 2 * out.size()) {
                    out.shrink_to_fit();   // the room read ahead, kept as long as the text
                }
                return detail::PlacedText(std::move(out), std::move(longs));
            }

            // and the pattern as the elements a search looks at, the ones it
            // passes over left out
            void _wanted(std::string_view pattern, elements& out) const noexcept {
                if (_rich) {
                    _wanted_as<true>(pattern, out);
                } else {
                    _wanted_as<false>(pattern, out);
                }
            }

            template<bool Rich>
            void _wanted_as(std::string_view pattern, elements& out) const noexcept {
                detail::ElementStream<false, false, Rich> stream(pattern, _tailoring, _how);
                detail::Element e;
                while (stream.next(e)) {
                    if (_counts_as<Rich>(e)) {
                        out.push_back(e);
                    }
                }
            }

            // The pattern against the text from the i-th element on, with
            // both boundaries asked for
            optional<match> _match(const detail::PlacedText& text, size_t i, const elements& wanted,
                                   size_t* ended = nullptr) const noexcept {
                return _rich ? _match_as<true>(text, i, wanted, ended) : _match_as<false>(text, i, wanted, ended);
            }

            // The first match whose first element is the i-th or a later
            // one: the index of that element, `ended` the element past the
            // match, or npos. A pattern of up to ShortWanted elements is
            // tried at each element in turn (at most that many compared a
            // place: linear, and faster on ordinary text than the table
            // below). A longer one by the failure function of Knuth,
            // Morris and Pratt (1977) over the elements this collator looks
            // at, the others passed over as _match_as passes them: _same
            // is an equivalence (equal weights at every level compared),
            // so the borders of the pattern under it are those of its
            // classes, and every element of the text is read once where
            // the walk per element read up to the whole pattern at each
            // (a^1000 b in a mebibyte of 'a': collator::find 3 083 ms).
            // Each place the pattern is found at is asked _match_as's two
            // questions of its ends, in the order of the places, so the
            // answer is the walk's (DESIGN 1013)
            static constexpr size_t ShortWanted = 8;

            size_t _find(const detail::PlacedText& text, size_t i, const elements& wanted, size_t& ended) const noexcept {
                return _rich ? _find_as<true>(text, i, wanted, ended) : _find_as<false>(text, i, wanted, ended);
            }

            template<bool Rich>
            size_t _find_as(const detail::PlacedText& text, size_t i, const elements& wanted, size_t& ended) const noexcept {
                const size_t m = wanted.size(), n = text.size();
                if (m == 0) {
                    return npos;
                }
                if (m <= short_wanted.load(std::memory_order_relaxed)) {
                    for (; i < n; ++i) {
                        ended = i + 1;
                        if (_match_as<Rich>(text, i, wanted, &ended)) {
                            return i;
                        }
                    }
                    return npos;
                }
                detail::Lent<detail::ScratchVector<size_t>> lent_border, lent_ring;
                auto& border = *lent_border;
                border.resize(m);
                border[0] = 0;
                for (size_t q = 1, b = 0; q < m; ++q) {
                    while (b > 0 && !_same<Rich>(wanted[q], wanted[b])) {
                        b = border[b - 1];
                    }
                    if (_same<Rich>(wanted[q], wanted[b])) {
                        ++b;
                    }
                    border[q] = b;
                }
                // the places of the last m elements looked at: where an
                // occurrence ending at the newest began
                auto& ring = *lent_ring;
                ring.resize(m);
                size_t seen = 0, q = 0;
                for (size_t j = i; j < n; ++j) {
                    const auto& e = text[j].element;
                    if (!_counts_as<Rich>(e)) {
                        continue;
                    }
                    ring[seen % m] = j;
                    ++seen;
                    while (q > 0 && !_same<Rich>(e, wanted[q])) {
                        q = border[q - 1];
                    }
                    if (_same<Rich>(e, wanted[q])) {
                        ++q;
                    }
                    if (q == m) {
                        const size_t start = ring[(seen - m) % m];
                        if (_opens_match<Rich>(text, start) && _closed_match<Rich>(text, start, j, &ended)) {
                            return start;
                        }
                        q = border[m - 1];
                    }
                }
                return npos;
            }

            // Whether a match may begin at the i-th element: one this
            // collator looks at, the first of its letter and of its
            // combining sequence
            template<bool Rich>
            SGCL_INLINE_HOT bool _opens_match(const detail::PlacedText& text, size_t i) const noexcept {
                auto& first = text[i];
                return _counts_as<Rich>(first.element) && (first.flags() & detail::HeadsSequence)
                    && (first.flags() & detail::FirstOfLetter);
            }

            template<bool Rich>
            optional<match> _match_as(const detail::PlacedText& text, size_t i, const elements& wanted,
                                      size_t* ended) const noexcept {
                if (!_opens_match<Rich>(text, i)) {
                    return nullopt;
                }
                size_t k = 0, j = i, last = i;
                while (j < text.size() && k < wanted.size()) {
                    if (!_counts_as<Rich>(text[j].element)) {
                        ++j;
                        continue;
                    }
                    if (!_same<Rich>(text[j].element, wanted[k])) {
                        return nullopt;
                    }
                    last = j;
                    ++j;
                    ++k;
                }
                if (k < wanted.size()) {
                    return nullopt;
                }
                return _closed_match<Rich>(text, i, last, ended);
            }

            // The match from the i-th element whose last element looked at
            // is the `last`-th, where its letter and its sequence end
            // there or after elements this collator does not look at;
            // else none
            template<bool Rich>
            optional<match> _closed_match(const detail::PlacedText& text, size_t i, size_t last,
                                          size_t* ended) const noexcept {
                auto& first = text[i];
                // The letter the match ends on has to end there, and so has
                // the combining sequence it belongs to. What is left of
                // either may only be what this collator does not look at —
                // the acute of a "résumé" found by a primary search for
                // "resume", which is part of the letter and so part of the
                // match. Anything else would be a match that cuts a letter
                // in half (an "a" inside an "æ" that a language weighs as
                // two, which is not an occurrence of "a") or one that stops
                // in front of a mark belonging to the letter it stops on.
                //
                // The two tests are not one test. A letter written as one
                // code point brings its marks with it out of the table, so
                // they are elements of the same letter and only the first
                // catches them; a letter written as a base and a mark
                // weighs them as two letters of one sequence, and only the
                // second does. Without both, "cafe" was found in a "café"
                // written in two code points and not in one written in one,
                // which are the same text.
                while (!(text[last].flags() & detail::LastOfLetter)
                       || (last + 1 < text.size()
                           && !(text[last + 1].flags() & detail::HeadsSequence))) {
                    if (++last >= text.size() || _counts_as<Rich>(text[last].element)) {
                        return nullopt;
                    }
                }
                if (ended) {
                    *ended = last + 1;
                }
                return match{first.from(), text.to(last) - first.from()};
            }

            const detail::Tailoring* _tailoring = nullptr;
            locale _locale;
            strength _strength = strength::tertiary;
            collation_type _type = collation_type::standard;
            detail::Shape _how;
            bool _plain = true;
            bool _rich = false;           // the language may do what Rich reads (compare above)
        };
    }
}
