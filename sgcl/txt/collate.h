//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mixin/container_ops.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/collate_tables.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/tables.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/mixin/prepared_text.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/properties.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <type_traits>
#include <utility>

// Putting text in the order a reader expects, which is not the order the
// code points fall in. "Zebra" would come before "ada", "résumé" would
// land far from "resume", and a Polish list would put "łoś" after
// "zebra". The algorithm of UTS #10 gives every character weights at
// three levels — the letter, the accent, the case — and compares them a
// level at a time, so that a difference of letters settles it before an
// accent is looked at.
//
// The root order is the DUCET, which puts every letter of every alphabet
// somewhere. A language then moves a handful of them: Polish wants ą
// beside a, Danish wants å after z, Hungarian wants cs to be one letter
// between c and d. Those differences are what a locale asks for here.
//
// A search by collation (section 8 of the algorithm) counts as equal
// whatever the collator counts as equal, so at primary strength
// "resume" finds "résumé". Weighing the text is the whole cost of it —
// more so than folding or decomposing one, since every letter goes
// through the tables — and that cost is the text's, not the pattern's.
// So both sides can be prepared, and the shapes are the ones search.h
// has for its two searches: a collated_searcher is a pattern weighed
// once, a collated_text is a text weighed once and asked many times,
// and collated_matches is every occurrence of one in the other with the
// text weighed a single time. collator::find, which weighs both on
// every call, is the short way to ask once and the wrong way to ask in
// a loop.
namespace sgcl::inline v1::txt {
    // How much of a difference counts. At primary strength "resume",
    // "résumé" and "RESUME" are one word, which is what a search wants;
    // at tertiary they are three, which is what a sorted list wants.
    // The fourth level holds the punctuation that was shifted aside and
    // nothing else, so it is worth asking for only together with
    // punctuation::shifted, and then only to keep "re-sume" and "resume"
    // apart rather than merely together.
    enum class strength : uint8_t {
        primary,
        secondary,
        tertiary,
        quaternary,
    };

    // What becomes of punctuation, spaces and symbols — of what the
    // algorithm calls the variable elements. Counted, a hyphen is a
    // character like any other and "re-sume" is as far from "resume" as
    // "rezume" is. Shifted, it weighs nothing at the first three levels
    // and only at the fourth, so that a search for "resume" finds
    // "re-sume": look as though the hyphen were not there. CLDR calls
    // this `alternate` and Thai asks for it.
    enum class punctuation : uint8_t {
        counted,
        shifted,
    };

    // Which case comes first where the letters and the accents are the
    // same. The root puts the small letter first; Danish, Maltese and
    // Church Slavonic ask for the capital, and so do the lists a lawyer
    // reads. CLDR's `caseFirst`; `lower_first` is what the root does
    // anyway and is here so that a caller can say so over a language
    // that asks for the other.
    enum class case_order : uint8_t {
        natural,
        upper_first,
        lower_first,
    };

    // A collation of its own a language offers beside its default one,
    // CLDR's `co` (-u-co- in a tag). `standard` is every language's
    // default; the four others are Chinese — by the reading in pinyin
    // (the default of zh), by the number of strokes (the default of
    // zh-Hant: Taiwan, Hong Kong, Macau), by zhuyin — and the order of
    // radicals and strokes, which Japanese and Korean offer too. Their
    // tables are optional headers, sgcl/txt/collation/.
    enum class collation_type : uint8_t {
        standard,
        pinyin,
        stroke,
        zhuyin,
        unihan,
    };

    namespace detail {
        // The options as the elements are made and read: the questions
        // asked of every element, settled once when the collator is
        // built. `plain` is the answer to all of them at once, and it is
        // what the common collator is.
        struct Shape {
            bool numeric = false;
            bool shifted = false;
            bool case_level = false;
            bool upper_first = false;
            bool backwards = false;
            // whether the case of a letter is read at all: it is where
            // it is a level of its own and where the capitals come
            // first, and nowhere else
            bool cased = false;
            // [reorder]: the language's table of high bytes, or nullptr
            const uint8_t* reorder = nullptr;
            // the language marks third weights at the fourth level
            // (Japanese: katakana after hiragana), which that level reads
            bool quaternary = false;

            constexpr bool operator==(const Shape&) const noexcept = default;
        };

        // The weights the algorithm calls variable, in the space the
        // comparison works in: from the first space to the last
        // punctuation mark (CLDR's root). U+FFFE weighs below them and is
        // not one.
        inline constexpr uint32_t VariableFloor = uint32_t(VariableBottom) << PrimaryShift;
        inline constexpr uint32_t VariableLimit = uint32_t(VariableTop) << PrimaryShift;

        SGCL_INLINE_HOT constexpr bool is_variable(uint32_t primary) noexcept {
            return primary - VariableFloor <= VariableLimit - VariableFloor;
        }

        // [reorder]: a script moved is a run of whole high bytes of the
        // first weight (the generator numbers the root so), so the order a
        // language asks for is one byte table. The second element of an
        // ideograph weighed by arithmetic — weights at the first level
        // alone, 0x8000 and above — is the rest of a code point and not a
        // weight of a script: it stays where it is, and is compared only
        // after an equal first element anyway. A number of the numeric
        // order (weights at the first level alone too, below 0x8000) moves
        // with the digits.
        SGCL_INLINE_HOT uint32_t reordered(uint32_t primary, const Element& e, const uint8_t* table) noexcept {
            if ((e.secondary | e.tertiary) == 0 && primary >= 0x80000000u) {
                return primary;
            }
            return (uint32_t(table[primary >> 24]) << 24) | (primary & 0xFFFFFF);
        }

        // A shifted element is marked in its third weight by a value
        // no weight of any table reaches — the root's largest is 0x1E
        // shifted up, a tailored one falls between two of the root's,
        // and where the case is read as well the top two bits are the
        // case and the weight is two bits shorter still. The mark says
        // that the element weighs nothing at the first three levels and
        // that what its first weight holds is the fourth level's weight
        // — the weight it had before it was shifted, or zero for what
        // follows a variable element and is ignorable itself.
        inline constexpr uint16_t ShiftedMark = 0xFFFF;

        // The top bit of a third weight, which no third weight reaches (the
        // root's largest is 0x1E shifted up, 0x7800): a mark of the fourth
        // level a language put there (QFLAG of the generator)
        inline constexpr uint16_t QuaternaryFlag = 0x8000;

        SGCL_INLINE_HOT bool is_shifted(const Element& e) noexcept {
            return e.tertiary == ShiftedMark;
        }

        // Everything that is not shifted weighs the same at the fourth
        // level, which is above any weight a variable element can carry
        inline constexpr uint32_t QuaternaryHigh = 0xFFFFFFFF;

        // The case of a letter, where a collator was asked about it.
        //
        // The root writes it into the third weight — the capitals in a
        // band above the small letters of the same kind — and an element
        // of the root takes its case from there, each element its own
        // (band_case: ǅ is a capital and a small letter, as in ICU). But
        // a language that moves a letter gives it a weight of its own
        // between two of the root's, and there the band says nothing:
        // Danish "Œ" and Maltese "Għ" come out of their rules with
        // weights that are in no band at all, and a collator that sorts
        // the capitals first has to see them for what they are. So the
        // case of a language's letter is read from the code points it is
        // written with, as ICU reads it, and carried in the two bits
        // above the weight where the weight is read at all. A letter
        // written with both cases — Danish sorts "Aa" as a letter — is
        // neither, and sorts between them, which is what ICU does with it.
        inline constexpr int CaseShift = 13;
        inline constexpr uint8_t CaseLower = 1;      // and everything with no case
        inline constexpr uint8_t CaseMixed = 2;      // a titlecase letter, or "Aa"
        inline constexpr uint8_t CaseUpper = 3;

        // The case of a letter, over the code points it is written with
        SGCL_API uint8_t case_rank(const char32_t* points, size_t size) noexcept;

        // Kana have no case of their own, and CLDR gives them one from the
        // third weight of the root (UTS #10, the table of tertiary
        // weights): the small kana (0x0D small hiragana, 0x0F small
        // katakana, 0x10 their narrow forms) are the small letters, the
        // normal ones (0x0E hiragana, 0x11 katakana, 0x12 narrow) the
        // capitals, so that case_level tells ぁ from あ and upper_first
        // puts あ before ぁ, as ICU does. Read from the letter's first
        // element with a weight at the first level, where it is the
        // root's own (a multiple of the room left between weights)
        SGCL_API uint8_t kana_case(uint8_t rank, const Element* elements, size_t count) noexcept;

        // The case of an element of the root, from the band of its third
        // weight (UTS #10, the table of tertiary weights): the capitals,
        // wide, compatibility, font, circled and square ones (0x08 to
        // 0x0C, 0x1D), and the normal kana (0x0E, 0x11, 0x12), which CLDR
        // counts as capitals (kana_case); everything else small. ICU
        // gives every element of the root its case this way, so a letter
        // that expands has as many cases as elements: ǅ is a capital and
        // a small letter there, not one titlecase letter, and Ⓐ and Ⅰ are
        // capitals though no Lu.
        //
        // Rich (here and below) says that the collator's language may have
        // written QuaternaryFlag, moved a script or ordered the ideographs
        // its own way; a collator whose language does none of that (the
        // root, every option, most languages) reads without the masks and
        // the questions, which is the code it ran before those came in
        // (perf-txt 2026-10-18, bench_collate: backwards key 88 -> 79 ns,
        // case compare 134 -> 119, shifted compare 149 -> 136; 15.10 80, 118
        // and 137)
        template<bool Rich = true>
        SGCL_INLINE_HOT uint8_t band_case(uint16_t tertiary) noexcept {
            if constexpr (Rich) {
                tertiary &= uint16_t(~QuaternaryFlag);
            }
            if (tertiary & ((1u << TertiaryShift) - 1)) {
                return CaseLower;             // not a band (a weight made between two)
            }
            switch (tertiary >> TertiaryShift) {
            case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C:
            case 0x0E: case 0x11: case 0x12: case 0x1D:
                return CaseUpper;
            default:
                return CaseLower;
            }
        }

        // The weight as the levels below the accents read it: the case
        // over the third weight, and the capitals first where they were
        // asked for. An element the third level passes over keeps its
        // zero, since it has no case either.
        template<bool Rich = true>
        SGCL_INLINE_HOT uint16_t with_case(uint16_t tertiary, uint8_t rank, bool upper_first) noexcept {
            if (!tertiary) {
                return 0;
            }
            uint8_t where = upper_first ? uint8_t(CaseUpper + CaseLower - rank) : rank;
            if constexpr (Rich) {
                return uint16_t((tertiary & QuaternaryFlag) | (uint16_t(where) << CaseShift)
                                | ((tertiary & ~QuaternaryFlag) >> 2));
            } else {
                return uint16_t((uint16_t(where) << CaseShift) | (tertiary >> 2));
            }
        }

        // How the weights of an element are read. A collator that was
        // asked for none of the settings that touch them reads them as
        // they stand, and it says so once, in a template argument: the
        // questions below are then not asked at all rather than asked
        // and answered no, and the comparison and the key are the code
        // they were before any of this was here. Everything is correct
        // with Plain false; Plain true is only the promise that there is
        // nothing to do.
        template<bool Plain>
        SGCL_INLINE_HOT uint32_t primary_of(const Element& e) noexcept {
            if constexpr (Plain) {
                return e.primary;
            } else {
                return is_shifted(e) ? 0 : e.primary;
            }
        }

        template<bool Plain>
        SGCL_INLINE_HOT uint16_t secondary_of(const Element& e) noexcept {
            if constexpr (Plain) {
                return e.secondary;
            } else {
                return is_shifted(e) ? 0 : e.secondary;
            }
        }

        // The third weight as the options want it read, which is as it
        // stands: where the case was asked for, the stream has already
        // put it over the weight, so both the case level and the third
        // level read the one field.
        template<bool Plain, bool Rich = !Plain>
        SGCL_INLINE_HOT uint16_t tertiary_of(const Element& e) noexcept {
            if constexpr (Plain) {
                return e.tertiary;
            } else if constexpr (Rich) {
                return is_shifted(e) ? 0 : uint16_t(e.tertiary & ~QuaternaryFlag);
            } else {
                return is_shifted(e) ? 0 : e.tertiary;
            }
        }

        // A level of its own for the case alone, between the accents
        // and the third level: the two bits the stream wrote, and zero
        // for an element that has no case. Only a letter has one. An
        // accent has none — it is the same mark over a capital and over
        // a small letter — and the level would otherwise say that
        // "côte" differs from "cote" in its case, which is what the
        // accents are for and not what this level is. So an element the
        // first level passes over is passed over here as well, which is
        // what ICU makes of it too.
        template<bool Rich = true>
        SGCL_INLINE_HOT uint8_t case_of(const Element& e) noexcept {
            if constexpr (Rich) {
                return is_shifted(e) || !e.primary ? 0 : uint8_t((e.tertiary >> CaseShift) & 3);
            } else {
                return is_shifted(e) || !e.primary ? 0 : uint8_t(e.tertiary >> CaseShift);
            }
        }

        // Everything not shifted weighs above everything shifted at the
        // fourth level, and a third weight a language marked at that level
        // (Japanese katakana after the hiragana) one more
        template<bool Rich = true>
        SGCL_INLINE_HOT uint32_t quaternary_of(const Element& e) noexcept {
            if (is_shifted(e)) {
                return e.primary;             // what it weighed before it was shifted
            }
            if (!(e.primary || e.secondary || e.tertiary)) {
                return 0;
            }
            if constexpr (Rich) {
                return e.tertiary & QuaternaryFlag ? QuaternaryHigh : QuaternaryHigh - 1;
            } else {
                return QuaternaryHigh - 1;
            }
        }

        // The scratch buffers of a comparison, a key and a window: the
        // core's SmallVector (core/detail/small_vector.h; one pointer, so
        // data() is one load and push_back one compare), sized so that the
        // text these are asked about stays in the inline part. Nothing they
        // hold is a pointer: code points and collation elements keep
        // nothing alive. The copy takes only what was written (the reason:
        // a range kept a prepared searcher inside a managed object, and the
        // compiler's own copy carried two kilobytes of indeterminate bytes
        // the collector read as words). Measured against the split buffer
        // it replaced (DESIGN 307): a comparison of two words and a key the
        // same, long texts 7-18 % faster; `backwards` 6 % dearer, from the
        // inliner's choices around the walk, not the container.
        using sgcl::detail::SmallVector;

        // The code points of a text in NFD, one combining sequence at a
        // time. The algorithm is defined on the decomposed form, but a
        // text does not have to be decomposed whole to be compared: two
        // words that differ in their first letter are settled before the
        // second is looked at. Nearly every sequence is one code point
        // and nearly all text is already decomposed, so the common path
        // decodes into the window and touches no table.
        // The code points of one combining sequence and the lookahead a
        // contraction needs: UAX #15 promises at most 30 non-starters in
        // stream-safe text and a tailored contraction is at most six
        // points, so the window holds any sequence whole
        inline constexpr size_t WindowPoints = 64;

        // Where a combining sequence begins and ends is normalize.h's
        // joins_sequence and opens_sequence, above both searches so that
        // they cannot answer it differently. It matters twice here. The
        // canonical order is settled one sequence at a time, and a
        // sequence has to be complete before it is read: "0FB2 1D165
        // 0F81" decomposes to four code points of which two come out of
        // the 0F81, and they sort in front of the mark that was written
        // before them. And a match may neither begin nor end inside one.

        // Where a text's code points came from, kept only where
        // somebody asks: a comparison and a key never do, and the array
        // and the work of filling it are not there for them
        struct NoPlaces {
            SGCL_INLINE_HOT constexpr void erase_front(size_t) const noexcept {
            }
        };

        template<bool Track>
        class NfdWindow {
        public:
            SGCL_INLINE_HOT explicit NfdWindow(std::string_view text) noexcept
            : _text(text) {
            }

            // At least n code points are ready, or the text has ended
            bool ensure(size_t n) noexcept {
                while (_points.size() - _at < n && _more) {
                    _fill();
                }
                return _points.size() - _at >= n;
            }

            SGCL_INLINE_HOT char32_t operator[](size_t i) const noexcept {
                return _points[_at + i];
            }

            SGCL_INLINE_HOT bool taken(size_t i) const noexcept {
                return _taken[_at + i] != 0;
            }

            SGCL_INLINE_HOT void take(size_t i) noexcept {
                _taken[_at + i] = 1;
            }

            // Where in the original bytes the combining sequence that
            // holds the i-th code point begins, and where it ends. A
            // search answers with positions in the text it was given,
            // and it is these two that it answers with: a match runs
            // from the start of a sequence to the end of one, so that it
            // never begins or ends inside a letter's marks.
            SGCL_INLINE_HOT size_t from(size_t i) const noexcept requires (Track) {
                return _where[_at + i] & ~SequenceHead;
            }

            SGCL_INLINE_HOT bool heads_sequence(size_t i) const noexcept requires (Track) {
                return (_where[_at + i] & SequenceHead) != 0;
            }

            // The positions ascend, so the first point of the next
            // sequence is found by bisection past the one after i: a walk
            // to it was the length of the sequence for each of its points,
            // k²/2 over "a" and 300 000 marks (the audit of 2026-10-09,
            // txt-unicode 2)
            size_t upto(size_t i) noexcept requires (Track) {
                const uint64_t begin = _where[_at + i] & ~SequenceHead;
                size_t lo = _at + i + 1;
                size_t hi = _where.size();
                if (lo < hi && (_where[lo] & ~SequenceHead) != begin) [[likely]] {
                    return size_t(_where[lo] & ~SequenceHead);    // the next sequence begins where this one ends
                }
                while (lo < hi) {
                    size_t mid = lo + (hi - lo) / 2;
                    if ((_where[mid] & ~SequenceHead) == begin) {
                        lo = mid + 1;
                    } else {
                        hi = mid;
                    }
                }
                return lo < _where.size() ? size_t(_where[lo] & ~SequenceHead)
                                          : _read;              // nothing further has been read: it ends there
            }

            // The first point at or after i that is a starter or a mark of
            // the class w or higher, or the number of points the text has
            // when it ends first. The marks of a sequence ascend by class
            // (canonical order), so this is where a mark of class w that
            // the ones before do not block can stand (S2.1). Remembered
            // for the last classes asked: in a run of marks that each
            // begin a contraction (U+0F71 has three) every one asks the
            // same, and a walk for each was the length of the run for
            // each of its points (the audit of 2026-10-09, txt-unicode 2).
            size_t reach(size_t i, uint8_t w) noexcept {
                const size_t base = _dropped + _at;
                auto& memo = _reached[w & 3];
                if (memo.cls == w && base + i >= memo.from && base + i <= memo.to) {
                    return memo.to - base;
                }
                size_t j = i;
                while (ensure(j + 1)) {
                    uint8_t cc = ccc_fn(_points[_at + j]);
                    if (cc == 0 || cc >= w) {
                        break;
                    }
                    ++j;
                }
                memo.cls = w;
                memo.from = base + i;
                memo.to = base + j;
                return j;
            }

            // The first point at or after i that no contraction has taken,
            // or the number of points the text has. "a", n U+0F71 and n
            // U+0F72 has each U+0F71 take the next U+0F72, and each would
            // otherwise pass every one taken before it. A taken point
            // holds how far on the next one not known to be taken is
            // (every point between is taken), and every point a walk
            // passes is pointed at where it ended, so a stretch is passed
            // in a step or a few however many questions there are about
            // it and in whatever order: with one stretch remembered, two
            // asked in turns ("a", n U+0F71, n U+0F72 and a U+0F74) put
            // each other out and the walks were quadratic again (the
            // review of 2026-10-10). What is taken stays taken, and the
            // distances are relative, so dropping the front of the window
            // leaves them right.
            size_t untaken(size_t i) noexcept {
                size_t j = i;
                while (ensure(j + 1) && _taken[_at + j]) {
                    j += _taken[_at + j];
                }
                for (size_t k = i; k < j;) {
                    size_t next = k + _taken[_at + k];
                    size_t distance = j - k;
                    _taken[_at + k] = uint32_t(distance < 0xFFFFFFFFu ? distance : 0xFFFFFFFFu);
                    k = next;
                }
                return j;
            }

            // Whether everything filled has been consumed, and where the
            // reading has got to in the bytes: what the stream needs to
            // walk a plain letter without filling anything at all
            SGCL_INLINE_HOT bool spent() const noexcept {
                return _points.size() == _at;
            }

            SGCL_INLINE_HOT std::string_view text() const noexcept {
                return _text;
            }

            SGCL_INLINE_HOT size_t byte() const noexcept {
                return _read;
            }

            SGCL_INLINE_HOT void skip_bytes(size_t n) noexcept {
                _read += n;
            }

            // Every code point the stream weighs passes here, so this is
            // the one comparison; the window is moved down out of line,
            // once the points consumed reach _drop_at (half the window).
            // With the three erase_fronts inline (move_bytes, DESIGN 393)
            // skip was no longer inlined at all, and a Polish compare
            // read 4% slower.
            SGCL_INLINE_HOT void skip(size_t n) noexcept {
                _at += n;
                if (_at >= _drop_at) [[unlikely]] {
                    _drop_consumed();
                }
            }

        private:
            // The consumed points dropped once they are at least half of
            // the window. A combining sequence is filled whole, and one of
            // 500 000 marks moved down by its rest every 32 points was
            // 4·10¹⁰ bytes moved for one key (the audit of 2026-10-09,
            // txt-unicode 2); dropped at half, each point is moved at most
            // once for each time it is skipped over, and a window of
            // honest text, a few points past the 32 consumed, is moved
            // down as before.
            SGCL_NOINLINE void _drop_consumed() noexcept {
                if (_at * 2 < _points.size()) {
                    _drop_at = _points.size() / 2;
                    return;
                }
                _points.erase_front(_at);
                _taken.erase_front(_at);
                _where.erase_front(_at);
                _dropped += _at;
                _at = 0;
                _drop_at = WindowPoints / 2;
            }

            // The top bit of a recorded position, which no position
            // reaches: this code point is the first of its sequence
            static constexpr uint64_t SequenceHead = uint64_t(1) << 63;

            // one combining sequence: a code point and the marks that
            // belong with it, taken apart and put in canonical order
            void _fill() noexcept {
                if (_read >= _text.size()) {
                    _more = false;
                    return;
                }
                size_t first = _points.size();
                size_t begin = _read;
                auto [c, n] = utf8::decode(_text, _read);
                _read += n;
                decompose_into<false>(_points, c);
                while (_read < _text.size()) {
                    auto [mark, width] = utf8::decode(_text, _read);
                    if (ccc_fn(mark) == 0 && !joins_sequence(mark)) {
                        break;
                    }
                    _read += width;
                    decompose_into<false>(_points, mark);
                }
                canonical_order(_points, first);
                while (_taken.size() < _points.size()) {
                    if constexpr (Track) {
                        _where.push_back(uint64_t(begin)
                                         | (_where.size() == first ? SequenceHead : 0));
                    }
                    _taken.push_back(0);
                }
                (void)begin;
            }

            std::string_view _text;
            size_t _read = 0;                                  // into the bytes
            size_t _at = 0;                                    // into the code points
            size_t _drop_at = WindowPoints / 2;                // _at at which the consumed are dropped
            size_t _dropped = 0;                               // the points dropped before _points[0]
            bool _more = true;
            // what reach() found, by the class asked (its two low bits);
            // a class of 0 is never asked, so it marks an empty entry
            struct reached {
                uint8_t cls = 0;
                size_t from = 0;
                size_t to = 0;
            };
            reached _reached[4];
            SmallVector<char32_t, WindowPoints> _points;
            // 0 for a point no contraction has taken; for a taken one, how
            // far on the next point that may not be is (untaken())
            SmallVector<uint32_t, WindowPoints> _taken;
            // the bytes each point came from, where anybody asks
            [[no_unique_address]]
            std::conditional_t<Track, SmallVector<uint64_t, WindowPoints>, NoPlaces> _where;
        };

        // The most elements one entry of any table can stand for. It is
        // the size of the buffer _batch fills through a sink that does
        // not test its bound, so it is not a guess: the generator holds
        // the three tables that stand for a letter to it (MAX_ELEMENTS
        // in tools/unicode_tables.py) and will not write a header the
        // number is too small for. Today the widest run is the 18 of
        // U+FDFA, a contraction is at most three and the widest tailored
        // expansion is 22, so there is room for two. Raise the two
        // together or not at all.
        inline constexpr size_t MaxElements = 24;
        inline constexpr size_t MaxRulePoints = 8;   // the code points of a language's rule: six at most (the generator's tables)

        // The elements of a text held while it is compared or keyed. A
        // letter is one or two of them, so this is a sentence: two of
        // these are live during a comparison, four kilobytes of stack,
        // and past them the buffer costs a third more a letter.
        inline constexpr size_t TextElements = 256;

        struct ElementSink {
            Element* at;
            uint8_t count = 0;

            SGCL_INLINE_HOT void push_back(const Element& e) noexcept {
                at[count++] = e;
            }
        };

        // Whether any contraction of the root begins with this code
        // point, and where its run of them starts. Both tables are
        // sorted, so neither is walked.
        constexpr size_t first_contraction(char32_t c) noexcept {
            size_t lo = 0, hi = std::size(collate_tables::Contractions);
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (collate_tables::Contractions[mid].first < c) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return lo;
        }

        SGCL_INLINE_HOT constexpr bool starts_contraction(char32_t c) noexcept {
            return in_set(c, collate_tables::ContractionStarter);
        }

        // A code point that stands for itself: it does not come apart,
        // no contraction begins with it, and it is not a mark that could
        // be put in another order. In ASCII only L and l begin a
        // contraction (the Catalan L·L) and nothing there decomposes or
        // combines, so the whole question is one comparison.
        SGCL_INLINE_HOT bool self_contained(char32_t c) noexcept {
            if (c < 0x80) {
                return (c | 0x20) != U'l';
            }
            // That it comes apart does not matter to the root order:
            // every code point with a canonical decomposition has an
            // entry of its own in the table (the generator asserts it)
            // and, where no mark follows, the two roads give the same
            // weights — which is the only use those entries have, since
            // the text is otherwise decomposed before it is looked up. A
            // Hangul syllable is the exception: it comes apart by
            // arithmetic and has no entry of its own.
            return !is_hangul_syllable(c)
                && !joins_sequence(c)
                && ccc_fn(c) == 0
                && !starts_contraction(c);
        }

        // Whether what follows would join the letter before it — a mark,
        // or one of the three code points whose decomposition begins with
        // one. This is the condition of UAX #15's FCD: where no mark
        // follows, a letter cannot be reordered and needs no decomposing,
        // whatever form the text arrived in.
        SGCL_INLINE_HOT bool mark_ahead(std::string_view text, size_t at) noexcept {
            if (at >= text.size() || uint8_t(text[at]) < 0x80) {
                return false;                     // ASCII is never a mark
            }
            char32_t c = utf8::decode(text, at).first;
            return ccc_fn(c) != 0 || joins_sequence(c);
        }

        // 10.1.3: the ideographs and everything unassigned weigh by
        // arithmetic rather than by a table, which is why a file that
        // covers the whole of Unicode has forty thousand entries and not
        // a million. Three bases, in the order they sort: the ideographs
        // of the two blocks that come first, the ideographs of the
        // extensions, and everything else.
        SGCL_API void implicit_weights(ElementSink& out, char32_t c) noexcept;

        // The weights of one code point, from the ranges where they run
        // with it, from the index where they do not, and by arithmetic
        // where there is no table at all
        SGCL_API void weights_of(ElementSink& out, char32_t c) noexcept;

        // A contraction of two or three code points, or nothing. S2.1.1
        // to S2.1.3 let the second one stand further off, with combining
        // marks of a lower class between, so "a" plus a cedilla plus an
        // acute finds the contraction of "a" and the acute.
        struct ContractionMatch {
            const Contraction* entry = nullptr;
            size_t used_second = 0;
            size_t used_third = 0;

            SGCL_INLINE_HOT size_t points() const noexcept {
                return entry ? (entry->third ? 3 : 2) : 0;
            }
        };

        // Where `want` stands past the point `after`: right after it, or
        // further off past marks of a lower class (S2.1.1 to S2.1.3). The
        // marks of a sequence ascend by class, so further off it can only
        // be the first mark of its class (one of the same class before it
        // blocks it, and it blocks every later one), which reach() finds
        // without walking the marks again for every point that asks. A
        // mark an earlier contraction has taken is no longer in the text
        // (S2.1.3): it neither stands next nor blocks, and is not taken
        // twice — a run of U+0F71 before one U+0F72 made a contraction of
        // every U+0F71 with the same U+0F72. Zero when it is not there.
        template<bool Track>
        SGCL_INLINE_HOT size_t unblocked_after(NfdWindow<Track>& points, size_t after, char32_t want) noexcept {
            size_t i = points.untaken(after + 1);
            if (!points.ensure(i + 1)) {
                return 0;
            }
            if (points[i] == want) {
                return i;
            }
            uint8_t next = ccc_fn(points[i]);
            uint8_t w = ccc_fn(want);
            if (next == 0 || w == 0 || next >= w) {
                return 0;          // a starter, or a mark that blocks it
            }
            i = points.untaken(points.reach(i + 1, w));
            return points.ensure(i + 1) && points[i] == want ? i : 0;
        }

        template<bool Track>
        inline ContractionMatch match_contraction(NfdWindow<Track>& points) noexcept {
            ContractionMatch best;
            if (!starts_contraction(points[0])) {
                return best;
            }
            for (size_t row = first_contraction(points[0]);
                 row < std::size(collate_tables::Contractions)
                 && collate_tables::Contractions[row].first == points[0]; ++row) {
                auto& c = collate_tables::Contractions[row];
                // the second code point, itself or past marks of a lower class
                size_t second = unblocked_after(points, 0, c.second);
                if (!second) {
                    continue;
                }
                size_t third = 0;
                if (c.third) {
                    third = unblocked_after(points, second, c.third);
                    if (!third) {
                        continue;
                    }
                }
                // S2.1: the longest match standing together first, then
                // the marks further off taken in the order of the text.
                // So the row whose second point stands first wins (one
                // standing next to the first point is the contiguous
                // match), and of rows with the same second the one with
                // a third, the nearer third first. Picking the row whose
                // last point stood furthest weighed U+0F71 U+0F72 U+0F74
                // as U+0F71+U+0F74 and U+0F72 alone, where ICU, as the
                // standard, gives U+0F71+U+0F72 and U+0F74 alone (the
                // review of 2026-10-10).
                if (!best.entry || second < best.used_second
                    || (second == best.used_second && third
                        && (!best.used_third || third < best.used_third))) {
                    best = {&c, second, third};
                }
            }
            return best;
        }

        //----------------------------------------------------------------
        // the tailorings: where a language parts from the root order
        //----------------------------------------------------------------
        // The tailorings the optional headers of sgcl/txt/collation/
        // register when they are included (Chinese, Japanese, Korean; the
        // pattern of the display names, DESIGN 494): an inline variable
        // whose initialization pushes a node onto the library's lock-free
        // list, once a program. Nothing managed, no call of the program's.
        struct CollationNode {
            const Tailoring* tailoring;
            CollationNode* next;
        };

        SGCL_API void register_collation(CollationNode* node) noexcept;

        struct CollationRegistration {
            CollationNode node;

            SGCL_INLINE_HOT explicit CollationRegistration(const Tailoring* tailoring) noexcept
            : node{tailoring, nullptr} {
                register_collation(&node);
            }

            CollationRegistration(const CollationRegistration&) = delete;
            CollationRegistration& operator=(const CollationRegistration&) = delete;
        };

        // The order a locale reads, of the collation type asked (0 the
        // standard one), by CLDR's fallback: the locale with its script and
        // region filled in by the likely subtags, then without the script
        // where it is the language's usual one (fr-CA), then without the
        // region (sr-Latn, zh-Hant), then the language alone — not where
        // the script is one the language is not usually written in: pa-Arab
        // is not pa, and sr-Latn is not sr (CLDR's parent of both is root)
        SGCL_API const Tailoring* tailoring_of(locale where, uint8_t type = 0) noexcept;

        // The value of -u-co- in a tag, where it names a type this module
        // has; a keyword of the BCP 47 `co` key it does not (phonebk, trad)
        // is none, and the language's default stands
        SGCL_API optional<collation_type> collation_keyword(std::string_view tag) noexcept;

        // The rows of a tailoring are sorted by the code points they
        // stand for, so the ones beginning with a given code point are a
        // run and a search finds where it starts
        template<class Row, class First>
        constexpr size_t first_row(const Row* rows, size_t lo, size_t hi, char32_t c, First first) noexcept {
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (first(rows[mid]) < c) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return lo;
        }

        // What the language makes of the code points from here on: how
        // many of them it takes, and where the elements it gives them
        // are. The longest match wins, so Hungarian's "dzs" beats its
        // "dz" — and the root's own contractions are longest-matched
        // against this one rather than passed over, since a tailoring
        // changes the root table and does not replace it.
        struct TailoredMatch {
            size_t size = 0;
            const TailoredSequence* sequence = nullptr;
            const TailoredExpansion* expansion = nullptr;
            const TailoredPoint* point = nullptr;
        };

        // Where the code points of a rule that stand apart were found
        // (in the window, which holds a whole combining sequence: a byte
        // wrapped past 255 marks and took the wrong one, the audit of
        // 2026-10-09, txt-unicode 13)
        struct RuleApartFound {
            uint8_t count = 0;
            size_t at[MaxRulePoints];
        };

        // The code points of a language's rule at the window's start: the
        // first ones as they stand together, and the ones after them, if
        // they do not, further off past marks that do not block them (UCA
        // S2.1.1 to S2.1.3, as the root's match_contraction has it): a
        // combining mark of a lower class between is no obstacle, one of
        // the same or a higher class, or a starter, is. Sv's rule for ô
        // meets O U+0334 U+0302, which is how Ô followed by U+0334 is
        // decomposed and put in canonical order.
        template<bool Track>
        SGCL_NOINLINE bool rule_apart(NfdWindow<Track>& points, const char32_t* rule, size_t size, size_t k, RuleApartFound& f) noexcept;

        // Apart false: only where the code points stand together, saying
        // in `maybe` whether a mark stands where the rule goes on, so that
        // the search past the marks is made (Apart true) only then — the
        // window never handed to a call on the common path, which kept
        // its words in registers there (Polish compare 188 → 211 ns with
        // the call inline, measured)
        template<bool Apart, bool Track>
        inline bool rule_at(NfdWindow<Track>& points, const char32_t* rule, size_t size, bool& maybe) noexcept {
            if (!points.ensure(size)) {        // as many code points as the rule, together or apart
                return false;
            }
            for (size_t k = 1; k < size; ++k) {
                // a point a contraction has taken is no longer in the text
                // (S2.1.3), and asked only where it is the one the rule
                // wants: one load where the rule matches so far, none on
                // the common path
                if (points[k] != rule[k] || points.taken(k)) {
                    // what stands where the rule goes on is a letter: no
                    // mark to look past (below U+0300 everything is a
                    // starter), which is how nearly every text answers
                    if (points[k] < 0x0300) {
                        return false;
                    }
                    if constexpr (!Apart) {
                        maybe = true;
                        return false;
                    } else {
                        RuleApartFound f;
                        return rule_apart(points, rule, size, k, f);
                    }
                }
            }
            return true;
        }

        // The rest of a rule one by one, each the first mark past the ones
        // before that nothing blocks; a mark already taken, by an earlier
        // match or by this one, is no longer in the text
        template<bool Track>
        SGCL_NOINLINE bool rule_apart(NfdWindow<Track>& points, const char32_t* rule, size_t size, size_t k, RuleApartFound& f) noexcept {
            size_t start = k;
            size_t found = 0;
            for (; k < size; ++k) {
                char32_t want = rule[k];
                uint8_t w = ccc_fn(want);
                if (w == 0) {
                    return false;          // a starter never stands apart: it ends the sequence
                }
                // The marks ascend by class: the ones of a lower class do
                // not block it, and the first that is not taken of its
                // class or higher is it or blocks it. reach() passes the
                // lower ones without walking them for every point that
                // asks (the audit of 2026-10-09, txt-unicode 2); a taken
                // mark is no longer in the text and is passed over.
                bool hit = false;
                for (size_t i = points.untaken(points.reach(start, w)); points.ensure(i + 1);
                     i = points.untaken(i + 1)) {
                    bool used = false;
                    for (size_t j = 0; j < found; ++j) {
                        used |= f.at[j] == i;
                    }
                    if (used) {
                        continue;
                    }
                    if (points[i] == want) {
                        f.at[found++] = i;
                        hit = true;
                    }
                    break;
                }
                if (!hit) {
                    return false;
                }
            }
            f.count = uint8_t(found);
            return true;
        }

        template<bool Apart, bool Track>
        inline TailoredMatch tailored(NfdWindow<Track>& points, const Tailoring& language, bool& maybe) noexcept {
            TailoredMatch best;
            char32_t c = points[0];
            // A language moves a handful of letters, and the three
            // searches below are made for every character of every text
            // to find that out. The mask settles most of them here: a
            // bit that is clear says no entry of this language begins
            // with a code point of that residue.
            if (!((language.starters >> (c & 63)) & 1)) {
                return best;
            }

            const char32_t* pool = language.pool;
            const TailoredSequence* sequences = language.sequences;
            size_t last = language.sequences_size;
            for (size_t i = first_row(sequences, 0, last, c,
                                      [pool](const TailoredSequence& r) { return pool[r.at]; });
                 i < last && pool[sequences[i].at] == c; ++i) {
                auto& row = sequences[i];
                if (row.size > best.size && rule_at<Apart>(points, pool + row.at, row.size, maybe)) {
                    best = {row.size, &row, nullptr, nullptr};
                }
            }
            const TailoredExpansion* expansions = language.expansions;
            last = language.expansions_size;
            for (size_t i = first_row(expansions, 0, last, c,
                                      [pool](const TailoredExpansion& r) { return pool[r.points_at]; });
                 i < last && pool[expansions[i].points_at] == c; ++i) {
                auto& row = expansions[i];
                if (row.points_size > best.size && rule_at<Apart>(points, pool + row.points_at, row.points_size, maybe)) {
                    best = {row.points_size, nullptr, &row, nullptr};
                }
            }
            if (best.size) {
                return best;
            }

            // and one code point on its own
            last = language.points_size;
            size_t point = first_row(language.points, 0, last, c,
                                     [](const TailoredPoint& r) { return r.cp; });
            if (point < last && language.points[point].cp == c) {
                return {1, nullptr, nullptr, language.points + point};
            }
            return {};
        }

        SGCL_API void put_tailored(ElementSink& out, const TailoredMatch& m, const Tailoring& language) noexcept;

        // Whether a stretch of text holds a mark, which could have been
        // written out of canonical order and would then have to be put
        // right before it is weighed. Where there is none, the bytes say
        // what the decomposed form would say.
        SGCL_API bool marks_inside(std::string_view text, size_t at, size_t bytes) noexcept;

        // What a language makes of one code point, asked of the bytes
        // rather than of the window. Only the single code points are
        // read here: a rule over several of them is matched against the
        // decomposed form, where the marks are in canonical order and a
        // mark may stand further off than it is written (S2.1.1), and
        // neither is true of the bytes. Where a rule of several could
        // begin, this says so and the window takes over.
        // per code point of a tailored language: inline (regression analysis 2026-10-14, M2)
        SGCL_INLINE_HOT const TailoredPoint* tailored_one(char32_t c, const Tailoring& language) noexcept {
            const char32_t* pool = language.pool;
            size_t last = language.sequences_size;
            size_t row = first_row(language.sequences, 0, last, c,
                                   [pool](const TailoredSequence& r) { return pool[r.at]; });
            if (row < last && pool[language.sequences[row].at] == c) {
                return nullptr;
            }
            last = language.expansions_size;
            row = first_row(language.expansions, 0, last, c,
                            [pool](const TailoredExpansion& r) { return pool[r.points_at]; });
            if (row < last && pool[language.expansions[row].points_at] == c) {
                return nullptr;
            }
            last = language.points_size;
            row = first_row(language.points, 0, last, c,
                            [](const TailoredPoint& r) { return r.cp; });
            return row < last && language.points[row].cp == c ? language.points + row : nullptr;
        }

        // The value of an ideograph in a language's order of them, 0 where
        // the order does not hold it
        SGCL_INLINE_HOT uint32_t han_value(const HanOrder& h, char32_t c) noexcept {
            uint32_t off = uint32_t(c - h.first);
            if (off >= uint32_t(h.limit - h.first)) {
                return 0;
            }
            uint32_t block = h.index[off >> 6];
            uint32_t v = h.values[(block << 6) | (off & 63)];
            if (h.high && ((h.high[block] >> (off & 63)) & 1)) {
                v += 0x10000;
            }
            return v;
        }

        // What the order gives an ideograph: one element in the band of
        // the ideographs for a rank (Chinese), or the syllable of its
        // reading with the last second weight the hanja's (Korean:
        // &가<<伽<<佳), the syllable taken apart into its jamo by
        // arithmetic as the root weighs it (hanja_weights, the library's).
        // False where the order does not hold it.
        SGCL_API void hanja_weights(ElementSink& out, const HanOrder& h, uint32_t value) noexcept;

        SGCL_INLINE_HOT bool han_weights(ElementSink& out, const HanOrder& h, char32_t c) noexcept {
            uint32_t v = han_value(h, c);
            if (!v) {
                return false;
            }
            if (!h.hanja) {
                out.push_back({(uint32_t(HanBand) << PrimaryShift) + v, uint16_t(DefaultSecondary << SecondaryShift),
                               uint16_t(DefaultTertiary << TertiaryShift)});
                return true;
            }
            hanja_weights(out, h, v);
            return true;
        }

        // A run of decimal digits weighs as the number it spells, so that
        // "plik9" comes before "plik10". The number may be longer than
        // any integer holds — a file name is not obliged to be
        // reasonable — so it is never made into one: the leading zeros
        // come off, and what is compared is first how many digits are
        // left and then the digits themselves. Both are written as
        // weights in the space just below the digit zero, where no weight
        // of the root or of a language falls: CLDR puts the weights of a
        // number at the start of the digits' group (UTS #35, Numeric
        // Ordering), above everything before the digits and below every
        // digit read as a character — "a12" before "a⓪", and "8" before
        // "↉", whose 0⁄3 is no run of decimal digits and weighs as the
        // digit zero does. Nothing else moves.
        //
        // The elements of a number, in the order they are compared: one
        // that says how many elements the count of digits takes, that
        // many holding the count, and then the digits four to an
        // element. Two numbers of different length differ in the first
        // of those, two of the same length in the digits.
        inline constexpr uint32_t NumericBase = uint32_t(DigitZero - 1) << PrimaryShift;
        inline constexpr uint32_t NumericChunk = 60000;   // the count of digits, a piece at a time
        inline constexpr uint32_t NumericPack = 10000;    // four digits in one element

        // The elements of a text, one at a time and no further than they
        // are asked for. This is what makes a comparison cheap: two words
        // that differ in their first letter cost one letter each.
        // Track says whether anybody wants to know where in the bytes
        // an element came from — a search does, a comparison does not —
        // and Plain that nothing was asked for that changes what an
        // element weighs. Under Plain the stream is the one that was
        // here before any setting was: no question is asked of any
        // element on its way out.
        template<bool Track = false, bool Plain = false, bool Rich = !Plain>
        class ElementStream {
        public:
            SGCL_INLINE_HOT ElementStream(std::string_view text, const Tailoring* language,
                           const Shape& how = {}) noexcept
            : _points(text)
            , _language(language)
            , _how(how) {
                if constexpr (Rich) {
                    _back[0] = _back[1] = 0;
                }
            }

            bool next(Element& e) noexcept {
                while (_read == _count) {
                    if (!_fill()) {
                        return false;
                    }
                }
                e = _pending[_read++];
                if constexpr (!Plain) {
                    if (_how.shifted) {
                        _shift(e);
                    }
                    if constexpr (Rich) {
                        if (_how.reorder && e.primary && e.tertiary != ShiftedMark) {
                            e.primary = reordered(e.primary, e, _how.reorder);
                        }
                    }
                }
                return true;
            }

            // Where the element last handed over came from, in the bytes
            // of the text as it was given: the combining sequence it
            // belongs to, whether that sequence begins there, and
            // whether the element is the first or the last of what one
            // letter weighs. A search needs all four — it answers with
            // positions in the original text, and a match may neither
            // begin nor end inside a letter.
            SGCL_INLINE_HOT size_t from() const noexcept {
                return _from;
            }

            SGCL_INLINE_HOT size_t upto() const noexcept {
                return _to;
            }

            SGCL_INLINE_HOT bool heads_sequence() const noexcept {
                return _head;
            }

            SGCL_INLINE_HOT bool first_of_letter() const noexcept {
                return _read == 1;
            }

            SGCL_INLINE_HOT bool last_of_letter() const noexcept {
                return _read == _count;
            }

        private:
            // S2.3 of the algorithm, where the punctuation is shifted:
            // a variable element weighs nothing at the first three
            // levels and its old first weight at the fourth, and what
            // follows it and is ignorable of itself weighs nothing at
            // any level at all — which is how "re-sume" and "resume"
            // come to be one word.
            SGCL_INLINE_HOT void _shift(Element& e) noexcept {
                if (e.primary) {
                    if (is_variable(e.primary)) {
                        e.secondary = 0;
                        e.tertiary = ShiftedMark;      // the first weight stays: the fourth level reads it
                        _after_variable = true;
                    } else {
                        _after_variable = false;
                    }
                } else if (_after_variable || (!e.secondary && !e.tertiary)) {
                    e = {0, 0, ShiftedMark};
                }
            }

            // The digits from here on, and the number they spell. Only
            // the decimal digits of any script count — the value of a
            // superscript or of a Roman numeral is not written with
            // digits and is nobody's file name.
            SGCL_INLINE_HOT static int _digit(char32_t c) noexcept {
                return c < 0x80 ? (c >= U'0' && c <= U'9' ? int(c - U'0') : -1)
                                : numeric_value_fn(c);
            }

            // The digits of the number being weighed are not gathered
            // anywhere: they are read again, in order, as the elements
            // that hold them are written, from the bytes of the text or
            // from the window the run was found in. That is what lets a
            // number be of any length at all — a file name is not
            // obliged to be reasonable — without a buffer that has to
            // grow, and it costs one walk over the digits.
            SGCL_INLINE_HOT int _next_digit() noexcept {
                if (_run_points) {
                    return _digit(_points[_run_at++]);
                }
                auto [c, n] = utf8::decode(_points.text(), _run_at);
                _run_at += n;
                return _digit(c);
            }

            // As many of the number's elements as fit in one batch; what
            // is left waits for the next call, a number of a hundred
            // digits taking more elements than a batch holds.
            void _number(ElementSink& out) noexcept {
                size_t n = _count_digits;
                size_t chunks = 1;
                for (size_t left = n; left >= NumericChunk; left /= NumericChunk) {
                    ++chunks;
                }
                size_t total = 1 + chunks + (n + 3) / 4;
                while (_wrote < total && out.count < MaxElements) {
                    size_t i = _wrote++;
                    uint32_t weight;
                    if (i == 0) {
                        weight = 1 + uint32_t(chunks);
                    } else if (i <= chunks) {
                        size_t value = n;
                        for (size_t k = chunks - i; k; --k) {
                            value /= NumericChunk;
                        }
                        weight = 1 + uint32_t(value % NumericChunk);
                    } else {
                        uint32_t pack = 0;
                        for (size_t k = 0; k < 4; ++k) {
                            pack = pack * 10 + (_left ? uint32_t(_next_digit()) : 0);
                            _left -= _left ? 1 : 0;
                        }
                        weight = 1 + pack;
                    }
                    out.push_back({NumericBase + weight, 0, 0});
                }
                _writing = _wrote < total;
                if (!_writing) {
                    _wrote = 0;
                    if (_run_points) {
                        _points.skip(_run_size);   // the digits were left where they stood
                    }
                }
            }

            // A run of digits where the text stands, taken from the
            // bytes where nothing has been decomposed and from the
            // window where something has. The leading zeros are not part
            // of the number: "007" and "7" are one number, and what is
            // counted and written is what is left after them.
            bool _digit_run(ElementSink& out) noexcept {
                if (_points.spent()) {
                    auto text = _points.text();
                    size_t at = _points.byte();
                    if (at >= text.size() || _digit(utf8::decode(text, at).first) < 0) {
                        return false;
                    }
                    size_t end = at, first = at, digits = 0;
                    while (end < text.size()) {
                        auto [c, n] = utf8::decode(text, end);
                        int value = _digit(c);
                        if (value < 0) {
                            break;
                        }
                        end += n;
                        if (!digits && !value) {
                            first = end;               // another zero in front of the number
                        } else {
                            ++digits;
                        }
                    }
                    _points.skip_bytes(end - at);
                    if constexpr (Track) {
                        _from = at;
                        _to = end;
                        _head = true;
                    }
                    _run_points = false;
                    _run_at = first;
                    _run_size = end - first;
                    _count_digits = digits;
                } else {
                    if (_points.taken(0) || _digit(_points[0]) < 0) {
                        return false;
                    }
                    size_t k = 0, first = 0, digits = 0;
                    while (_points.ensure(k + 1) && !_points.taken(k)) {
                        int value = _digit(_points[k]);
                        if (value < 0) {
                            break;
                        }
                        ++k;
                        if (!digits && !value) {
                            first = k;
                        } else {
                            ++digits;
                        }
                    }
                    if constexpr (Track) {
                        _from = _points.from(0);
                        _head = _points.heads_sequence(0);
                        _to = _points.upto(k - 1);
                    }
                    _run_points = true;
                    _run_at = first;
                    _run_size = k;                     // skipped once the number is written out
                    _count_digits = digits;
                }
                _wrote = 0;
                _left = _count_digits;
                if constexpr (Rich) {
                    _back[0] = _back[1] = 0;          // a number is no letter a context follows
                }
                _number(out);
                return true;
            }

            // The elements of one letter, with the case of that letter
            // written over them where a collator was asked about it.
            // Which code points the letter was written with is what
            // _batch leaves behind: the case is theirs and not their
            // weights'.
            bool _fill() noexcept {
                if (!_batch()) {
                    return false;
                }
                if constexpr (!Plain) {
                    if (_how.cased) {
                        if (_rooted) {
                            // the root's own elements: each its own case,
                            // from the band its third weight is in, as
                            // ICU has it (ǅ is a capital D and a small ž)
                            for (uint8_t i = 0; i < _count; ++i) {
                                _pending[i].tertiary = with_case<Rich>(_pending[i].tertiary,
                                                                       band_case<Rich>(_pending[i].tertiary), _how.upper_first);
                            }
                        } else {
                            uint8_t rank = kana_case(case_rank(_letter, _letters), _pending, _count);
                            for (uint8_t i = 0; i < _count; ++i) {
                                _pending[i].tertiary =
                                    with_case<Rich>(_pending[i].tertiary, rank, _how.upper_first);
                            }
                        }
                    }
                }
                return true;
            }

            bool _batch() noexcept {
                _read = 0;
                if constexpr (!Plain) {
                    _letters = 0;
                    _rooted = true;
                }
                ElementSink out{_pending};

                // a number longer than one batch of elements holds, the
                // rest of which is written here
                if constexpr (!Plain) {
                    if (_writing) {
                        _number(out);
                        _count = out.count;
                        return true;
                    }
                    if (_how.numeric && _digit_run(out)) {
                        _count = out.count;
                        return true;
                    }
                }

                // The letter that stands for itself, with nothing after
                // it that could join it: its weights come straight out of
                // the tables and the window is not touched — nothing is
                // decomposed, no marks are gathered, no canonical order
                // is settled. Most text is a run of such letters.
                if (_points.spent()) {
                    auto text = _points.text();
                    size_t at = _points.byte();
                    if (at < text.size()) {
                        auto [c, n] = utf8::decode(text, at);
                        // and the language has nothing to say about it,
                        // which its mask answers in a shift. The rules
                        // are written on the decomposed form, so the
                        // generator closes each language canonically:
                        // the composed letters are keys of their own and
                        // a composed ż meets the rule that moves it.
                        if (self_contained(c) && !mark_ahead(text, at + n)) {
                            // an ideograph a language orders its own way
                            // (no rule of its tables begins with one: the
                            // generator asserts it)
                            if constexpr (Rich) {
                                if (c >= 0x2E80 && _language && _language->han
                                    && han_weights(out, *_language->han, c)) {
                                    _note(c);
                                    _language_took();
                                    _bytes(at, n);
                                    _count = out.count;
                                    return true;
                                }
                            }
                            if (!_language || !((_language->starters >> (c & 63)) & 1)) {
                                // a composed letter that extends one the
                                // language moves (ǻ over å) is left to the
                                // window, which decomposes it; a mask of
                                // its own, asked past ASCII alone
                                if (_language && c >= 0x80 && ((_language->extending >> (c & 63)) & 1)) {
                                    goto window;
                                }
                                _weights(out, c);
                                _note(c);
                                _bytes(at, n);
                                _count = out.count;
                                return true;
                            }
                            // a letter the language weighs by the one
                            // before it is the window's (Japanese ヽ is a
                            // rule of its own and one of a context too)
                            if constexpr (Rich) {
                                if (_language->contexts) {
                                    goto window;
                                }
                            }
                            // the language may have a rule here, and
                            // one over a single code point is read the
                            // same way; anything longer belongs to the
                            // window
                            if (auto one = tailored_one(c, *_language)) {
                                out.push_back({one->primary, one->secondary, one->tertiary});
                                _note(c);
                                _language_took();
                                _bytes(at, n);
                                _count = out.count;
                                return true;
                            }
                        }
                    }
                }

            window:
                // what a contraction has already taken is passed over
                while (_points.ensure(1) && _points.taken(0)) {
                    _points.skip(1);
                }
                if (!_points.ensure(1)) {
                    _count = 0;
                    return false;
                }
                // nothing is read ahead here: a contraction asks for the
                // code points it needs as it matches them, and a letter
                // that begins none asks for nothing
                // a letter the language weighs by the one before it
                // (Japanese: the length mark as the vowel it lengthens)
                if constexpr (Rich) {
                    if (_language && _language->contexts
                        && ((_language->starters >> (_points[0] & 63)) & 1)) {
                        if (_in_context(out)) {
                            return true;
                        }
                    }
                }
                TailoredMatch theirs;
                if (_language) {
                    bool apart = false;
                    theirs = tailored<false>(_points, *_language, apart);
                    if (apart) [[unlikely]] {
                        theirs = _tailored_apart();
                    }
                }
                auto root = match_contraction(_points);
                if constexpr (Track) {
                    _from = _points.from(0);
                    _head = _points.heads_sequence(0);
                }
                // the root's contraction is two or three code points, and
                // it stands only where the language has not claimed as
                // many of them itself
                if (theirs.size && theirs.size >= (root.entry ? root.points() : 1)) {
                    put_tailored(out, theirs, *_language);
                    _language_took();
                    // the code points that stand together from the first,
                    // none of them taken; the rest of the rule was found
                    // further off (S2.1)
                    size_t together = 1;
                    if (theirs.size > 1) {
                        uint16_t at = theirs.sequence ? theirs.sequence->at : theirs.expansion->points_at;
                        while (together < theirs.size
                               && _points[together] == _language->pool[at + together]
                               && !_points.taken(together)) {
                            ++together;
                        }
                    }
                    _took(together);
                    size_t end = together - 1;
                    if (together < theirs.size) [[unlikely]] {
                        end = _take_apart(theirs, together, end);
                    }
                    _count = out.count;
                    if constexpr (Track) {
                        _to = _points.upto(end);
                    }
                    _points.skip(together);
                    return true;
                }
                if (root.entry) {
                    for (size_t k = 0; k < root.entry->size; ++k) {
                        out.push_back(element_of(collate_tables::ContractionPool[root.entry->at + k]));
                    }
                    _note(_points[0]);
                    _note(_points[root.used_second]);
                    _points.take(root.used_second);
                    if (root.used_third) {
                        _note(_points[root.used_third]);
                        _points.take(root.used_third);
                    }
                    _count = out.count;
                    if constexpr (Track) {
                        _to = _points.upto(root.used_third ? root.used_third : root.used_second);
                    }
                    _points.skip(1);
                    return true;
                }
                _weights(out, _points[0]);
                _note(_points[0]);
                _count = out.count;
                if constexpr (Track) {
                    _to = _points.upto(0);
                }
                _points.skip(1);
                return true;
            }

            // The code points a letter was written with, kept for the
            // case that is read from them. A stream that was not asked
            // about the case keeps nothing: every one of these would
            // otherwise be a store that a comparison never makes.
            SGCL_INLINE_HOT void _note(char32_t c) noexcept {
                if constexpr (!Plain) {
                    if (_letters < std::size(_letter)) {
                        _letter[_letters++] = c;
                    }
                    if constexpr (Rich) {
                        _back[0] = _back[1];
                        _back[1] = c;
                    }
                }
            }

            // The weights of one code point: the language's order of the
            // ideographs where it has one (Chinese ranks, Korean hanja),
            // else the root's. Below U+2E80 there is no ideograph, which
            // is the one comparison every other letter pays.
            SGCL_INLINE_HOT void _weights(ElementSink& out, char32_t c) noexcept {
                if constexpr (Rich) {
                    if (c >= 0x2E80 && _language && _language->han && han_weights(out, *_language->han, c)) {
                        _language_took();
                        return;
                    }
                }
                weights_of(out, c);
            }

            // The rows of the language's contexts for the letter at the
            // window's start, the longer letter and the longer prefix
            // first; the prefix is what was weighed just before
            SGCL_NOINLINE bool _in_context(ElementSink& out) noexcept {
                const TailoredContext* rows = _language->contexts;
                size_t n = _language->contexts_size;
                char32_t c = _points[0];
                size_t i = first_row(rows, 0, n, c, [](const TailoredContext& r) { return r.points[0]; });
                for (; i < n && rows[i].points[0] == c; ++i) {
                    auto& row = rows[i];
                    if (row.size_points == 2 && !(_points.ensure(2) && !_points.taken(1) && _points[1] == row.points[1])) {
                        continue;
                    }
                    bool before = row.before_size == 1 ? _back[1] == row.before[0]
                                                       : _back[0] == row.before[0] && _back[1] == row.before[1];
                    if (!before) {
                        continue;
                    }
                    for (size_t k = 0; k < row.size; ++k) {
                        out.push_back(_language->elements[row.at + k]);
                    }
                    if constexpr (Track) {
                        _from = _points.from(0);
                        _head = _points.heads_sequence(0);
                        _to = _points.upto(row.size_points - 1);
                    }
                    _took(row.size_points);
                    _language_took();
                    _count = out.count;
                    _points.skip(row.size_points);
                    return true;
                }
                return false;
            }

            // The language's rules asked again, past the marks (S2.1)
            SGCL_NOINLINE TailoredMatch _tailored_apart() noexcept {
                bool unused = false;
                return tailored<true>(_points, *_language, unused);
            }

            // The code points of a language's rule that stood further off
            // (S2.1), looked for again and taken; where the last of them is
            SGCL_NOINLINE size_t _take_apart(const TailoredMatch& theirs, size_t together, size_t end) noexcept {
                RuleApartFound f;
                rule_apart(_points, _language->pool + (theirs.sequence ? theirs.sequence->at : theirs.expansion->points_at),
                           theirs.size, together, f);
                for (size_t k = 0; k < f.count; ++k) {
                    _note(_points[f.at[k]]);
                    _points.take(f.at[k]);
                    end = std::max<size_t>(end, f.at[k]);
                }
                return end;
            }

            // The letter just weighed is the language's: its weights are
            // in no band of the root, and its case is read from its code
            // points
            SGCL_INLINE_HOT void _language_took() noexcept {
                if constexpr (!Plain) {
                    _rooted = false;
                }
            }

            void _took(size_t n) noexcept {
                for (size_t i = 0; i < n; ++i) {
                    _note(_points[i]);
                }
            }

            // where the letter just weighed stands in the bytes, for the
            // one path that reads them as they are written
            SGCL_INLINE_HOT void _bytes(size_t at, size_t n) noexcept {
                _points.skip_bytes(n);
                if constexpr (Track) {
                    _from = at;
                    _to = at + n;
                    _head = true;
                }
            }

            NfdWindow<Track> _points;
            const Tailoring* _language;
            Shape _how;
            Element _pending[MaxElements];
            uint8_t _count = 0;
            uint8_t _read = 0;
            bool _after_variable = false;
            bool _writing = false;                    // a number is half written
            // and what it is. None of these is set until a run of
            // digits is found, and none of them is read until one has
            // been: _writing is what says so, and a stream that is
            // asked for no numeric order never touches them. Zeroing
            // them costs a store apiece on every text compared.
            bool _run_points;                         // its digits stand in the window, not in the bytes
            size_t _wrote;                            // how many of its elements are out
            size_t _run_at;                           // the next digit of it to be read
            size_t _run_size;                         // how far the run of digits reaches
            size_t _count_digits;                     // how many of them are the number
            size_t _left;                             // and how many are still to be written
            // where the batch came from, which only a stream that is
            // asked to keep track of it ever writes or reads
            size_t _from, _to;
            bool _head;
            // and the code points the letter last weighed was written
            // with, which is where its case is read from
            char32_t _letter[8];
            uint8_t _letters = 0;
            bool _rooted = true;                      // the letter's elements are the root's
            // the last two code points weighed, for a language's contexts:
            // kept (and read) by a Rich stream alone
            char32_t _back[2];
        };

        // The whole text at once, for a caller that needs every element:
        // the sort key does, a comparison does not
        template<bool Plain, bool Rich = !Plain>
        inline void collation_elements(SmallVector<Element, TextElements>& out, std::string_view text,
                                       const Tailoring* language, const Shape& how) noexcept {
            ElementStream<false, Plain, Rich> stream(text, language, how);
            Element e;
            while (stream.next(e)) {
                out.push_back(e);
            }
        }

        // An element of a text with the bytes it came from: what a
        // search walks, since it answers with positions in the text it
        // was given and not in any form of its own
        //
        // 16 bytes: the element, the start of its combining sequence (40
        // bits: a text past 4 GB wrapped 32-bit positions and gave wrong
        // match positions, the audit of 2026-10-09, txt-unicode 22), its
        // flags and the sequence's size (21 bits). A sequence of 2 MiB
        // and more (a run of digits weighed as a number, marks without
        // end) keeps its end in the text's table of long ones (LongUnit).
        // A start and an end of 40 bits each beside every element were 20
        // bytes, the same offsets copied into each of the 18 elements of
        // U+FDFA (close-txt T12).
        struct Placed {
            Element element;
            uint32_t from_low;
            uint32_t rest;   // from's high byte, then the flags (3 bits), then the size (21 bits)

            static constexpr uint32_t LongSize = (uint32_t(1) << 21) - 1;   // the size is the table's

            SGCL_INLINE_HOT static Placed of(const Element& e, size_t from, size_t to, uint8_t flags) noexcept {
                const size_t size = to - from;
                const uint32_t s = size < LongSize ? uint32_t(size) : LongSize;
                return {e, uint32_t(from), uint32_t(uint64_t(from) >> 32 & 0xFF) | uint32_t(flags & 7) << 8 | s << 11};
            }

            SGCL_INLINE_HOT size_t from() const noexcept {
                return size_t(uint64_t(rest & 0xFF) << 32 | from_low);
            }

            SGCL_INLINE_HOT uint8_t flags() const noexcept {
                return uint8_t(rest >> 8 & 7);
            }

            // the sequence's size, LongSize when the table has it
            SGCL_INLINE_HOT uint32_t size() const noexcept {
                return rest >> 11;
            }
        };
        static_assert(sizeof(Placed) == 16, "an element of a search is 16 bytes");

        // A combining sequence of LongSize bytes or more: its start and end
        struct LongUnit {
            uint64_t from, to;
        };

        // The elements of a weighed text, read through a pointer and a
        // count. A collated_text that is kept owns them, in a vector of
        // the library: they are its data, and building them there
        // measured faster than in fresh plain memory. One that
        // collator::find weighs for the call alone borrows them from
        // scratch the thread lends (detail/lent.h): as a managed buffer
        // they were 327 KB of garbage for one find through ten
        // kilobytes. The pointer beside the vector that owns its target
        // is a word the collector's diagnostic knows (DESIGN 229); a
        // borrowed one points into plain memory and is nothing to it.
        class PlacedText {
        public:
            PlacedText() noexcept = default;

            SGCL_INLINE_HOT PlacedText(vector<Placed> own, vector<LongUnit> longs) noexcept
            : _own(std::move(own))
            , _long_own(std::move(longs))
            , _data(_own.data())
            , _long(_long_own.data())
            , _size(_own.size())
            , _long_size(_long_own.size()) {
            }

            SGCL_INLINE_HOT PlacedText(const ScratchVector<Placed>& borrowed, const ScratchVector<LongUnit>& longs) noexcept
            : _data(borrowed.data())
            , _long(longs.data())
            , _size(borrowed.size())
            , _long_size(longs.size())
            , _borrowed(true) {
            }

            SGCL_INLINE_HOT PlacedText(const PlacedText& other) noexcept
            : _own(other._own)
            , _long_own(other._long_own)
            , _data(other._borrowed ? other._data : _own.data())
            , _long(other._borrowed ? other._long : _long_own.data())
            , _size(other._size)
            , _long_size(other._long_size)
            , _borrowed(other._borrowed) {
            }

            SGCL_INLINE_HOT PlacedText(PlacedText&& other) noexcept
            : _own(std::move(other._own))
            , _long_own(std::move(other._long_own))
            , _data(other._borrowed ? other._data : _own.data())
            , _long(other._borrowed ? other._long : _long_own.data())
            , _size(other._size)
            , _long_size(other._long_size)
            , _borrowed(other._borrowed) {
                other._data = nullptr;
                other._long = nullptr;
                other._size = 0;
                other._long_size = 0;
            }

            SGCL_INLINE_HOT PlacedText& operator=(PlacedText other) noexcept {
                _own = std::move(other._own);
                _long_own = std::move(other._long_own);
                _data = other._borrowed ? other._data : _own.data();
                _long = other._borrowed ? other._long : _long_own.data();
                _size = other._size;
                _long_size = other._long_size;
                _borrowed = other._borrowed;
                return *this;
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                return _size;
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return _size == 0;
            }

            SGCL_INLINE_HOT const Placed& operator[](size_t i) const noexcept {
                return _data[i];
            }

            // The end of the i-th element's combining sequence
            SGCL_INLINE_HOT size_t to(size_t i) const noexcept {
                const Placed& p = _data[i];
                const uint32_t s = p.size();
                if (s != Placed::LongSize) [[likely]] {
                    return p.from() + s;
                }
                return _long_to(p.from());
            }

        private:
            vector<Placed> _own;
            vector<LongUnit> _long_own;
            const Placed* _data = nullptr;
            const LongUnit* _long = nullptr;
            size_t _size = 0;
            size_t _long_size = 0;
            bool _borrowed = false;

            // the table's entry of a sequence starting at `from` (the table
            // is in the order of the text)
            SGCL_API size_t _long_to(size_t from) const noexcept;
        };

        inline constexpr uint8_t HeadsSequence = 1;    // a combining sequence begins here
        inline constexpr uint8_t FirstOfLetter = 2;    // and this is the first element it weighs
        inline constexpr uint8_t LastOfLetter = 4;     // or the last

    }

    namespace detail {
        struct CollatorState;

        // collator::compare and key_to: the state read in the caller, one
        // call into the library (src/txt/collate.cpp)
        SGCL_API int collator_compare(const CollatorState* s, std::string_view a, std::string_view b) noexcept;
        SGCL_API size_t collator_key_to(const CollatorState* s, span<byte> buffer, std::string_view text) noexcept;
    }

    // A collator puts texts in order. It holds the locale it was made
    // with, how much of a difference counts and what else was asked of
    // it; it is a value, cheap to copy, and it may be used as the
    // comparator of a sorted container or of a sort.
    class collator {
    public:
        // Where a match was found, in the bytes of the text as it was
        // given. The size is the text's own and not the pattern's: six
        // letters of a pattern may be found in eight bytes of text, an
        // accent taking bytes that the pattern never had.
        struct match {
            size_t at;
            size_t size;
        };

        // What a collator does beside putting the letters in order: the
        // settings CLDR names, under the names it gives them. They are a
        // value handed to the constructor rather than methods that change a
        // collator afterwards, because a collator is a comparator — it is
        // copied into a sort and shared between threads, and a setter would
        // make it a thing that can change under one of them. An aggregate
        // also reads at the call site the way the setting reads in CLDR:
        // collator{locale("da"), {.numeric = true}}. Nested, because
        // they are this class's and no other's: txt::options named nothing
        // that said so.
        //
        // Four of them are things a language asks for, and those are the
        // four that are not set here: a collator made for a locale starts
        // with what that language's rules ask for, and what is written here
        // is what the caller wants instead. `numeric` is not among them
        // because no language asks for it — it is a thing a program wants
        // for its file names, never a thing a language wants for its words.
        struct options {
            txt::strength strength = txt::strength::tertiary;
            optional<txt::punctuation> punctuation;    // CLDR ka / alternate
            optional<txt::case_order> case_order;      // CLDR kf / caseFirst
            optional<bool> case_level;                 // CLDR kc / caseLevel
            optional<bool> backwards;                  // CLDR kb, the accents from the end
            bool numeric = false;                      // CLDR kn, file9 before file10
            optional<txt::collation_type> type;        // CLDR co: nullopt is the language's default
        };

        SGCL_API collator() noexcept;

        SGCL_INLINE_HOT explicit collator(locale where, strength level = strength::tertiary) noexcept
        : collator(where, options{.strength = level}) {
        }

        // The same for a language named by its tag: txt::collator("pl"),
        // a BCP-47 tag or a POSIX name, read as locale(tag) reads it (an
        // unknown one is the root). A constructor of its own rather than
        // a locale made of text by itself: every function that takes a
        // locale would then take any text, and a misspelt tag would pass
        // as the root without a word
        //
        // The tag's -u-co- is read here, as Intl.Collator and ICU read it:
        // collator("zh-u-co-stroke") is the Chinese order by strokes. A
        // keyword nobody knows is the language's default.
        SGCL_INLINE_HOT explicit collator(string_view tag, strength level = strength::tertiary) noexcept
        : collator(locale(tag), options{.strength = level, .type = detail::collation_keyword(tag)}) {
        }

        SGCL_INLINE_HOT collator(string_view tag, const options& how) noexcept
        : collator(locale(tag), _with_keyword(how, tag)) {
        }

        // A null pointer is no tag: refused where it is written, which a
        // string_view would take in C++20 and read as undefined (DESIGN 962 Q2)
        collator(std::nullptr_t, strength = strength::tertiary) = delete;
        collator(std::nullptr_t, const options&) = delete;

        SGCL_INLINE_HOT explicit collator(strength level) noexcept
        : collator(locale(), options{.strength = level}) {
        }

        SGCL_INLINE_HOT explicit collator(const options& how) noexcept
        : collator(locale(), how) {
        }

        // What the language asks for is what the collator starts with,
        // and what the caller writes is what it takes instead. Danish
        // sorts its capitals first and Thai shifts its punctuation
        // aside; a caller who wants the Danish order with the small
        // letters first says so and the language is overruled, and one
        // who says nothing gets the language's own answer rather than
        // silence.
        // The order is the locale's whose rules it reads, so the collator
        // keeps that locale: a collator of pl-PL is one of pl, and equal
        // to it, and one of sr-Latn-RS is one of sr-Latn
        SGCL_API collator(locale where, const options& how) noexcept;

        // Negative when a comes first, zero when the texts are one and
        // the same to this collator.
        //
        // The first level is walked through both texts side by side and
        // the walk stops at the first difference, which in a sorted list
        // is nearly always the first letter: neither text is taken apart
        // any further than that. What has been read is kept, because the
        // levels below need it when the first says nothing.
        SGCL_INLINE_HOT int compare(string_view a, string_view b) const noexcept {
            return detail::collator_compare(_s.get(), a, b);
        }

        SGCL_INLINE_HOT bool equal(string_view a, string_view b) const noexcept {
            return compare(a, b) == 0;
        }

        // A key that compares byte by byte the way the collator compares
        // texts: worth making once for a text that is sorted or looked up
        // many times, and worth storing in an index
        SGCL_API vector<byte> key(string_view text) const noexcept;

        // The same key into a buffer the caller owns, which is what a
        // sort and an index builder want: there a key lives no longer
        // than the pass that uses it, and one allocation a word is the
        // whole cost. Returns the bytes the key takes; when that is more
        // than the buffer holds, nothing is written — a truncated key
        // would compare as a different text, which is worse than none —
        // so a caller may ask with an empty buffer first, or try again
        // with a larger one.
        SGCL_INLINE_HOT size_t key_to(span<byte> buffer, string_view text) const noexcept {
            return detail::collator_key_to(_s.get(), buffer, text);
        }

        //----------------------------------------------------------------
        // finding one text inside another, section 8 of the algorithm
        //----------------------------------------------------------------
        // Where the pattern is found in the text, counting as equal
        // whatever this collator counts as equal: at primary strength
        // "resume" finds "résumé", and with the punctuation shifted
        // "resume" finds "re-sume". The position and the size are in the
        // bytes of the text as it was given, not of any decomposed or
        // folded form of it.
        //
        // A match begins and ends on a boundary, and the boundary taken
        // here is the combining sequence: a letter with the marks that
        // belong to it. That is the definition because it is the one the
        // elements are already made on — the algorithm gathers a letter
        // and its marks before it weighs them — so a match can neither
        // begin in the middle of an "é" written as two code points nor
        // end before the accent that belongs to the letter it ends on.
        // Two smaller things follow from the same rule: a match may not
        // begin or end inside what one letter weighs, so a pattern of
        // "a" does not match the first half of an "æ" that a language
        // weighs as two letters, and it may not cut a contraction, a
        // Czech "ch" being one letter and not an occurrence of "c".
        //
        // What is left of the letter a match ends on may only be what
        // this collator does not look at, and that is what makes the
        // answer the same for both spellings of a text: at the first
        // strength "resume" finds a "résumé" written either way, accent
        // and all, and at any strength above it finds neither, because
        // there the accent is a difference and the match would be
        // stopping in front of it.
        //
        // The whole text is weighed to answer, so a loop over every
        // occurrence weighs it once for each: `from` is there for a
        // caller who wants the next one, not to make that loop cheap.
        //
        // Both texts are only read: weighed into memory the thread lends,
        // neither kept (collated_text and collated_searcher keep theirs)
        SGCL_API optional<match> find(string_view text, string_view pattern, size_t from = 0) const noexcept;
        SGCL_API bool contains(string_view text, string_view pattern) const noexcept;
        SGCL_API bool starts_with(string_view text, string_view pattern) const noexcept;
        SGCL_API bool ends_with(string_view text, string_view pattern) const noexcept;

        // Whether two collators put text in the same order, which is
        // what a prepared searcher and a prepared text have to agree on
        // before one can answer about the other. Every member takes
        // part, and the two that are worked out rather than given — the
        // language's own table and the note that nothing was asked for
        // — follow from the ones that are, so comparing them costs a
        // word and cannot say no where the rest said yes.
        SGCL_API bool operator==(const collator& other) const noexcept;

        // So that a collator may stand where a comparator is asked for
        SGCL_INLINE_HOT bool operator()(string_view a, string_view b) const noexcept {
            return compare(a, b) < 0;
        }

        SGCL_API locale where() const noexcept;

        SGCL_API strength level() const noexcept;

        // What the collator settled on: the language's answer where the
        // caller gave none, the caller's where it gave one. The
        // `optional` of the options is there to say "not given, so take
        // the language's", and that is a question about what was asked
        // for; these are the answers, and an answer is a bool.
        //
        // Each of the five has two values that matter once it is
        // settled — the punctuation is counted or shifted, the capitals
        // come first or they do not — so a bool says all of it, and a
        // name that reads as a question keeps the type names free:
        // a member called `punctuation` would hide the type of that
        // name inside this class.
        SGCL_API bool shifts_punctuation() const noexcept;

        SGCL_API bool capitals_first() const noexcept;

        SGCL_API bool case_level() const noexcept;

        SGCL_API bool backwards() const noexcept;

        SGCL_API bool numeric() const noexcept;

        // Whether the library has an order of its own for that language,
        // or puts its text in the root order
        SGCL_API bool tailored() const noexcept;

        // The collation type settled on: the one asked for where its
        // table is in the program, else the language's default (zh:
        // pinyin, zh-Hant: stroke, every other language: standard) where
        // that is, else standard, the root order
        SGCL_API collation_type type() const noexcept;

    private:
        // The three shapes of a prepared search, which weigh a text or a
        // pattern with this collator and then ask it what is equal to
        // what. They are the collator's own machinery under other names.
        friend class collated_searcher;
        friend class collated_text;
        friend class collated_matches;
        friend struct detail::CollatorState;

        using elements = detail::SmallVector<detail::Element, detail::TextElements>;
        using places = vector<detail::Placed>;

        // The options with the tag's -u-co- where they name no type
        SGCL_INLINE_HOT static options _with_keyword(options how, std::string_view tag) noexcept {
            if (!how.type) {
                how.type = detail::collation_keyword(tag);
            }
            return how;
        }

        // What the collator was made with and the walks that weigh and
        // compare with it, in the library (DESIGN 571: detail::CollatorState,
        // src/txt/collate_state.h): one word, shared by the copies, as a
        // collator never changes once made
        tracked_ptr<const detail::CollatorState> _s;

        // == stays the comparison of the settings above (two collators made
        // apart with the same settings are equal; identity implies it),
        // which the prepared searches ask (DESIGN 1028)
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT collator(sgcl::detail::FromWord, const tracked_ptr<const detail::CollatorState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::CollatorState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::CollatorState>& _handle_word() const noexcept {
            return _s;
        }

    };

    namespace detail {
        // A collator's settings and the walks that weigh and compare texts
        // with them (collator::_s)
        struct CollatorState;   // src/txt/collate_state.h (the library's alone)
    }

    //--------------------------------------------------------------------
    // a search prepared: the pattern weighed once, the text weighed once
    //--------------------------------------------------------------------
    // A pattern weighed once, for the loop that asks the same question
    // of many texts. It keeps the pattern as it was given, as
    // txt::searcher does, so that it can say what it looks for, and the
    // collator it was weighed with, since the weights are that
    // collator's.
    //
    // A searcher made with one collator and asked of a text made with
    // another answers about neither: its elements were filtered by what
    // the one collator looks at and are then compared by what the other
    // calls equal. A searcher weighed with the punctuation shifted has
    // no hyphen among its elements, and a text weighed with it counted
    // once found "re-sume" inside "resume" that way — an answer neither
    // collator gives. So the text weighs the pattern again, with its
    // own, and the answer is the one the text's collator would have
    // given a pattern of its own making.
    //
    // Weighing again rather than refusing, because the two are both
    // answers a caller cannot check and only one of them is right: a
    // refusal reads as "not found", which is a wrong answer that looks
    // like an ordinary one, while the reweighing costs the pattern and
    // never the text and lands on the answer find(const string&) gives.
    // It happens where a caller has mixed two collators, which is a
    // mistake and not a road, so it is not on anybody's loop.
    class collated_searcher {
    public:
        SGCL_API collated_searcher(const collator& by, const string& pattern) noexcept;

        // A copy is the pattern again; a searcher moved from is the empty
        // pattern of the root collator, its pattern() empty too
        collated_searcher(const collated_searcher&) = default;
        collated_searcher& operator=(const collated_searcher&) = default;

        SGCL_INLINE_HOT collated_searcher(collated_searcher&& other) noexcept
        : _by(other._by)
        , _pattern(other._pattern)
        , _wanted(std::move(other._wanted)) {
            other._reset();
        }

        SGCL_INLINE_HOT collated_searcher& operator=(collated_searcher&& other) noexcept {
            if (this != &other) {
                _by = other._by;
                _pattern = other._pattern;
                _wanted = std::move(other._wanted);
                other._reset();
            }
            return *this;
        }

        SGCL_INLINE_HOT const string& pattern() const noexcept {
            return _pattern;
        }

        SGCL_INLINE_HOT const collator& by() const noexcept {
            return _by;
        }

        // The elements the collator looks at, which is not the length of
        // the pattern in letters: an "æ" a language weighs as two counts
        // twice, and an accent at primary strength counts not at all
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _wanted.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _wanted.size() == 0;
        }

    private:
        friend class collated_text;
        friend class collated_matches;

        SGCL_INLINE_HOT void _reset() noexcept {
            _by = collator();
            _pattern = string();
            _wanted.clear();
        }

        collator _by;
        string _pattern;
        collator::elements _wanted;
    };

    // A text weighed once and asked many times. Weighing is the whole
    // cost of a search by collation — every letter goes through the
    // tables, the contractions are matched, the marks are put in
    // canonical order — so a caller with more than one question builds
    // this and keeps it. The positions it answers with are in the text
    // as it was given.
    class collated_text
    : public mixin::prepared_text<collated_text> {
    public:
        using families = sgcl::families<family::prepared_text>;

        using searcher_type = collated_searcher;
        using match = collator::match;

        collated_text() noexcept = default;

        // A copy is the text again; a text moved from is the empty text
        // of the root collator, as the one above
        collated_text(const collated_text&) = default;
        collated_text& operator=(const collated_text&) = default;

        SGCL_INLINE_HOT collated_text(collated_text&& other) noexcept
        : _by(other._by)
        , _text(other._text)
        , _places(std::move(other._places)) {
            other._reset();
        }

        SGCL_INLINE_HOT collated_text& operator=(collated_text&& other) noexcept {
            if (this != &other) {
                _by = other._by;
                _text = other._text;
                _places = std::move(other._places);
                other._reset();
            }
            return *this;
        }

        // The text is kept as the string it is and not as a slice of
        // it. A slice is two raw pointers into a managed buffer beside
        // the owner that keeps it alive, which is what a slice is for
        // and is right on a stack — but a collated_matches holds one of
        // these inside a managed object, and a raw pointer from one
        // managed object into another is the one thing the collector
        // does not read as data: it said so on stderr in every build
        // without NDEBUG. A string is a single tracked_ptr and the
        // slice is made where it is asked for.
        //
        // Any other text converts to the string: a piece of a text keeps
        // that piece, which is a copy of those bytes (the positions this
        // answers with are the piece's own, so what it holds has to be
        // the piece and not the text behind it, and there is no way to
        // name a piece of a managed buffer without a raw pointer into
        // it), a literal or another array of char is read up to its first
        // NUL or its end, a pointer up to its NUL (a null one the empty
        // text), a std::string copied
        SGCL_API collated_text(const collator& by, const string& text) noexcept;

        // A pattern weighed the way this text was, which is the only
        // kind this text can be asked about
        SGCL_INLINE_HOT searcher_type searcher(const string& pattern) const noexcept {
            return searcher_type(_by, pattern);
        }

        // Where the pattern is found at or after the byte position
        // `from`, or nothing. The position and the size are in the bytes
        // of the text as it was given; the size is the text's own and
        // not the pattern's, an accent taking bytes the pattern never
        // had.
        SGCL_API optional<match> find(const searcher_type& pattern, size_t from = 0) const noexcept;

        // The same of a text, only read: weighed as a searcher would weigh
        // it, into memory the thread lends, and not kept
        SGCL_API optional<match> find(string_view pattern, size_t from = 0) const noexcept;

        // contains(pattern), of a searcher_type or a text: from
        // mixin::prepared_text, find from the start

        // Whether the text begins with the pattern, and whether it ends
        // with it — the same equality and the same boundaries as find,
        // asked at one end of the text rather than everywhere in it
        // At one end of the text means: with nothing in front of it, or
        // nothing behind it, that this collator looks at. Not at byte
        // zero and not up to the last byte, because those are questions
        // about the bytes and this is a search by collation — with the
        // punctuation shifted a hyphen is not there to be found around,
        // and it is not there at the ends either. `find` has always
        // answered that way and these two did not: "-resume" contained
        // "resume" and did not start with it, which is two rules where
        // the header promises one.
        SGCL_API bool starts_with(const searcher_type& pattern) const noexcept;

        SGCL_API bool starts_with(string_view pattern) const noexcept;

        // A match that ends at the end of the text takes the last
        // elements this collator looks at and no others — one fewer and
        // something it looks at would be left behind it, one more and
        // the pattern would not be as long as it is — so there is a
        // single element it can begin at, and finding it is a walk back
        // over the pattern's length rather than over the text's. It was
        // the text's: every position was tried, from the last to the
        // first, and over a hundred kilobytes that is 658 us against the
        // 6 ns starts_with costs for the same question at the other end.
        SGCL_API bool ends_with(const searcher_type& pattern) const noexcept;

        SGCL_API bool ends_with(string_view pattern) const noexcept;

        // The occurrences that do not overlap, counted left to right
        SGCL_API size_t count(const searcher_type& pattern) const noexcept;

        SGCL_API size_t count(string_view pattern) const noexcept;

        // The text this was built from, which the matches are positions
        // in. A slice made here rather than kept, for the reason the
        // constructor gives.
        SGCL_INLINE_HOT string_slice text() const noexcept {
            return _text.as_slice();
        }

        SGCL_INLINE_HOT const string& bytes() const noexcept {
            return _text;
        }

        SGCL_INLINE_HOT const collator& by() const noexcept {
            return _by;
        }

        // How many elements it weighed to
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _places.size();
        }

        // And where in the text the i-th of them came from: the start
        // of the combining sequence that produced it, which is what the
        // bisection below rests on — these ascend
        SGCL_INLINE_HOT size_t at(size_t i) const noexcept {
            return _places[i].from();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _places.empty();
        }

    private:
        friend class collator;
        friend class collated_matches;

        // Over elements weighed for one call and lent by the thread
        // (collator::find and its kind): kept no longer than the call
        SGCL_INLINE_HOT collated_text(const collator& by, const string& text, const detail::ScratchVector<detail::Placed>& weighed,
                                      const detail::ScratchVector<detail::LongUnit>& longs) noexcept
        : _by(by)
        , _text(text)
        , _places(weighed, longs) {
        }

        // The elements of a text a collated_matches holds as a slice
        // beside it: weighed here, the string left empty (its bytes() and
        // text() are never asked; the range answers from its slice)
        struct WeighedOnly {};

        SGCL_API collated_text(const collator& by, string_view text, WeighedOnly) noexcept;

        // Whether a searcher was weighed by some other collator than
        // the one this text was weighed by, in which case it answers
        // about neither and this text weighs the pattern again with its
        // own. One comparison of a few words where the two agree, which
        // is every road but the mistake.
        SGCL_INLINE_HOT bool _weighed_elsewhere(const searcher_type& pattern) const noexcept {
            return !(pattern.by() == _by);
        }

        // The four questions over the elements of a pattern weighed by this
        // text's collator, `none` saying that the pattern was the empty text
        // (one this collator merely does not look at is not); the searcher
        // and the text of a call come through them alike
        SGCL_API optional<match> _find_in(const collator::elements& wanted, bool none, size_t from) const noexcept;
        SGCL_API bool _starts_in(const collator::elements& wanted, bool none) const noexcept;
        SGCL_API bool _ends_in(const collator::elements& wanted, bool none) const noexcept;
        SGCL_API size_t _count_in(const collator::elements& wanted) const noexcept;

        // Whether everything from the k-th element on is something this
        // collator does not look at, which is what "at the end of the
        // text" means to a search by collation
        SGCL_API bool _nothing_after(size_t k) const noexcept;

        // The first element at or after a byte position. The positions
        // ascend — an element belongs to the combining sequence it came
        // from, and the sequences are weighed in the order they stand —
        // so this is a bisection and not a walk, which is what keeps a
        // loop over the occurrences linear. The canonical ordering that
        // moves a mark inside a sequence cannot move it out of one, and
        // every element of a sequence carries that sequence's bytes.
        SGCL_API size_t _from(size_t from) const noexcept;

        SGCL_INLINE_HOT void _reset() noexcept {
            _by = collator();
            _text = string();
            _places = detail::PlacedText();
        }

        collator _by;
        string _text;
        detail::PlacedText _places;
    };

    // Every occurrence, the text weighed once for all of them. A range
    // in the manner of segment.h and of the match ranges of search.h:
    // constructed from the text and the pattern, deciding as it walks,
    // the element a slice of the original text — the bytes the match
    // covers, which need not be as many as the pattern has, since a
    // pattern of "resume" matches eight of them in "résumé".
    //
    // The weighed text is too large to copy into every iterator and must
    // outlive the range where an iterator is taken from a temporary, so
    // one tracked object holds it and the iterator holds a pointer to
    // that rather than to the range. A loop over a temporary is safe
    // here as it is there, and so is an iterator that outlives the range
    // it came from.
    //
    // The occurrences do not overlap: the next is looked for past the
    // end of the last.
    class collated_matches
    : public sgcl::mixin::container_ops<collated_matches, string_slice> {
    public:
        using searcher_type = collated_searcher;
        using value_type = string_slice;
        using families = sgcl::families<family::occurrences>;
        using size_type = size_t;

    private:
        struct state {
            // A pattern weighed by another collator is weighed again
            // here, once, rather than at every step of the walk: this
            // is the one place the range brings the two together
            SGCL_INLINE_HOT state(const collator& by, const string_slice& t, searcher_type p) noexcept
            : slice(t)
            , text(by, t.as_string_view(), collated_text::WeighedOnly{})
            , pattern(p.by() == by ? std::move(p) : searcher_type(by, p.pattern())) {
            }

            // The text as it was given, a slice with its owner, so that
            // the elements are pieces of the caller's object (DESIGN 978,
            // 1013): a piece of a string kept as that piece of that
            // string, no copy. The owner is a tracked word of this managed
            // object and keeps the characters; the slice's two addresses
            // lie inside them
            string_slice slice;
            collated_text text;
            searcher_type pattern;

            // An empty pattern matches nowhere here, as count counts
            // none of it: a range of every position is not what anyone
            // asking this question wants, and it would not end
            SGCL_API size_t next(size_t i, size_t& ended) const noexcept;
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
                // rules-lint: ok E5: a dereferenceable iterator's position and size come from its own walk of the slice
                return _state->slice.subslice(pos(), size());
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                _at = _state->next(_ended, _ended);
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
                return _state->text._places[_at].from();
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                size_t from = pos();
                size_t to = _state->text._places.to(_ended - 1);
                return to > from ? to - from : 0;
            }

        private:
            friend class collated_matches;

            SGCL_INLINE_HOT iterator(tracked_ptr<const state> s, size_t at, size_t ended) noexcept
            : _state(std::move(s))
            , _at(at)
            , _ended(ended) {
            }

            tracked_ptr<const state> _state;
            size_t _at = npos;
            size_t _ended = 0;
        };

        using const_iterator = iterator;

        // An empty text and an empty pattern under the root collator,
        // held as the other constructors hold theirs: the range has no
        // occurrence, and its text and its pattern are there to be asked
        SGCL_INLINE_HOT collated_matches() noexcept
        : collated_matches(collator(), string(), string()) {
        }

        // A copy shares the walk's state; a range moved from is the empty
        // one, as the one above
        collated_matches(const collated_matches&) = default;
        collated_matches& operator=(const collated_matches&) = default;

        SGCL_INLINE_HOT collated_matches(collated_matches&& other) noexcept
        : _state(other._state) {
            other._reset();
        }

        SGCL_INLINE_HOT collated_matches& operator=(collated_matches&& other) noexcept {
            if (this != &other) {
                _state = other._state;
                other._reset();
            }
            return *this;
        }

        // The matches are pieces of the text: a slice is held as it is,
        // with its owner, and the elements are slices of that owner (the
        // positions this answers with are the slice's own), no copy
        // (DESIGN 978)
        SGCL_INLINE_HOT collated_matches(const collator& by, const string_slice& text, const string& pattern) noexcept
        : collated_matches(by, text, searcher_type(by, pattern)) {
        }

        SGCL_INLINE_HOT collated_matches(const collator& by, const string_slice& text, searcher_type pattern) noexcept
        : _state(make_tracked<state>(by, text, std::move(pattern))) {
        }

        // A whole string, held through a slice of all of it: the same
        // object, no copy; a literal or another array of char (up to its
        // first NUL or its end), a pointer (up to its NUL, a null one the
        // empty text), a std::string, a string_view as string(view): a
        // string made once at the call, which the range holds
        SGCL_INLINE_HOT collated_matches(const collator& by, const string& text, const string& pattern) noexcept
        : collated_matches(by, text.as_slice(), searcher_type(by, pattern)) {
        }

        SGCL_INLINE_HOT collated_matches(const collator& by, const string& text, searcher_type pattern) noexcept
        : collated_matches(by, text.as_slice(), std::move(pattern)) {
        }

        SGCL_INLINE_HOT iterator begin() const noexcept {
            size_t ended = 0;
            size_t at = _state ? _state->next(0, ended) : npos;
            return iterator(_state, at, ended);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(_state, npos, 0);
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            size_t ended = 0;
            return !_state || _state->next(0, ended) == npos;
        }

        // Walked and counted, not stored
        SGCL_INLINE_HOT size_type count() const noexcept {
            return _state ? _state->text.count(_state->pattern) : 0;
        }

        SGCL_INLINE_HOT string_slice text() const noexcept {
            return _state->slice;
        }

        SGCL_INLINE_HOT const searcher_type& pattern() const noexcept {
            return _state->pattern;
        }

    private:
        SGCL_INLINE_HOT void _reset() noexcept {
            _state = make_tracked<state>(collator(), string_slice(), searcher_type(collator(), string()));
        }

        tracked_ptr<state> _state;
    };

    // The short way to ask once: both sides weighed on the call, which
    // is what makes a loop over the occurrences quadratic. A
    // collated_text kept, or collated_matches, is the way to ask more
    // than once.
    //
    // The text is weighed into scratch the thread lends, and nothing of
    // it outlives the call.

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::collator) == 8);
    static_assert(alignof(sgcl::txt::collator) == 8);
    static_assert(sizeof(sgcl::txt::collated_searcher) == 2088);
    static_assert(alignof(sgcl::txt::collated_searcher) == 8);
    static_assert(sizeof(sgcl::txt::collated_text) == 104);
    static_assert(alignof(sgcl::txt::collated_text) == 8);
}
#endif
// ABI layout end
