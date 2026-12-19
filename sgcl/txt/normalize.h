//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/normalize_tables.h>
#include <sgcl/txt/detail/tables.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// The same text can be written in more than one way: "é" is one code
// point or two, and a Korean syllable is one or three. Normalization
// (UAX #15) puts a text into one of four forms so that two texts a reader
// would call the same compare the same — which is what a search, a key of
// a map and a file name need.
//
// The form is a tag, not an enum with a branch: normalize(s, nfc) reads
// like the enum would at the call site, the walk has no runtime switch,
// and a program that never asks for the compatibility forms does not
// carry their table, which is the larger half of the data.
namespace sgcl::inline v1::txt {
    // nfd, nfkd: decomposed — every character taken apart into its base
    // and its marks, the marks in canonical order. nfc, nfkc: composed —
    // decomposed first and then put back together, which is the form the
    // web and most file systems want. The k forms decompose by
    // compatibility as well, so that "ﬁ" becomes "fi", "①" becomes "1"
    // and a fullwidth letter becomes a plain one: the same meaning, not
    // the same appearance, and the mapping cannot be undone.
    struct nfc_t {};
    struct nfd_t {};
    struct nfkc_t {};
    struct nfkd_t {};

    inline constexpr nfc_t nfc {};
    inline constexpr nfd_t nfd {};
    inline constexpr nfkc_t nfkc {};
    inline constexpr nfkd_t nfkd {};

    namespace detail {
        // The code points of a text while a call works on it: the
        // decomposed text of a normalization, the mapped one of a case
        // mapping, of IDNA and of the searches. None of them leaves the
        // call as it is, and none holds anything the collector has to
        // see, so they live in plain memory, lent by the thread
        // (detail/lent.h): in a vector of the library they were a
        // managed buffer and its garbage per call — a kilobyte of
        // combining text normalized left 6.8 KB behind it. What leaves is
        // the string encoded() makes of them, which is made once.
        using CodePoints = ScratchVector<char32_t>;

        // The Hangul syllables are not in any table: they decompose and
        // compose by arithmetic, eleven thousand of them from nineteen
        // leading jamo, twenty-one vowels and twenty-seven finals
        inline constexpr char32_t HangulSBase = 0xAC00;
        inline constexpr char32_t HangulLBase = 0x1100;
        inline constexpr char32_t HangulVBase = 0x1161;
        inline constexpr char32_t HangulTBase = 0x11A7;
        inline constexpr unsigned HangulLCount = 19;
        inline constexpr unsigned HangulVCount = 21;
        inline constexpr unsigned HangulTCount = 28;
        inline constexpr unsigned HangulNCount = HangulVCount * HangulTCount;
        inline constexpr unsigned HangulSCount = HangulLCount * HangulNCount;

        SGCL_INLINE_HOT constexpr bool is_hangul_syllable(char32_t c) noexcept {
            return c >= HangulSBase && c < HangulSBase + HangulSCount;
        }

        SGCL_INLINE_HOT constexpr uint8_t ccc_fn(char32_t c) noexcept {
            return c < 0x300 ? 0 : uint8_t(value_of(c, normalize_tables::CombiningClass));
        }

        // A code point joins the sequence before it although its
        // combining class is zero: three in the whole of Unicode, whose
        // decomposition begins with a mark. The generator asserts that
        // these three are the only ones.
        SGCL_INLINE_HOT constexpr bool joins_sequence(char32_t c) noexcept {
            return c == 0x0F73 || c == 0x0F75 || c == 0x0F81;
        }

        // Whether a code point opens a combining sequence of its own —
        // a letter and the marks that belong with it.
        //
        // It lives here, above both of them, because all three searches
        // of this module ask it and they must not answer it differently:
        // a match may neither begin nor end inside a combining
        // sequence, and while collate.h reads that off the elements it
        // has already gathered and search.h off the code points it
        // mapped, the rule itself is one rule. When it was two, "cafe"
        // was found inside a "café" written as a base and a mark and
        // not inside one written as a single code point, which is the
        // same text.
        //
        // And it is what makes the rule a rule about a set, although it
        // is asked of the two ends of a match alone. The canonical
        // ordering below moves marks and never one across a code point
        // this answers true for, so a match that begins and ends at such
        // code points holds the whole of every sequence it touches,
        // whatever the ordering did inside them: every mark of the
        // letters it took and none of any other. A "d" is therefore not
        // found in a "ḋ" with a dot below it, although the ordering puts
        // the dot below between the d and the dot above; and a match of
        // the whole letter is reported by both searches as the bytes of
        // the letter, from the first of them to the last, where before
        // search.h answered with the position of the mark the ordering
        // put first, which in a text that begins with marks is not the
        // first byte.
        SGCL_INLINE_HOT constexpr bool opens_sequence(char32_t c) noexcept {
            return ccc_fn(c) == 0 && !joins_sequence(c);
        }

        // Two bits a form, in the order nfc, nfd, nfkc, nfkd. Nothing
        // below U+00A0 has a decomposition of any kind, so ASCII and the
        // C1 controls are in every form without a table; the bound is
        // asserted where the tables are generated, and it is not the
        // U+0300 of the combining class — e and acute compose below it
        SGCL_INLINE_HOT constexpr unsigned quick_check(char32_t c, unsigned form) noexcept {
            return c < 0xA0 ? QuickCheckYes : (value_of(c, normalize_tables::QuickCheck) >> (2 * form)) & 3;
        }

        // The tag as the two numbers the tables are indexed by: which
        // quick check column, and whether the compatibility mappings
        // take part
        SGCL_INLINE_HOT constexpr unsigned form_index(nfc_t) noexcept { return 0; }
        SGCL_INLINE_HOT constexpr unsigned form_index(nfd_t) noexcept { return 1; }
        SGCL_INLINE_HOT constexpr unsigned form_index(nfkc_t) noexcept { return 2; }
        SGCL_INLINE_HOT constexpr unsigned form_index(nfkd_t) noexcept { return 3; }

        SGCL_INLINE_HOT constexpr bool composes(nfc_t) noexcept { return true; }
        SGCL_INLINE_HOT constexpr bool composes(nfd_t) noexcept { return false; }
        SGCL_INLINE_HOT constexpr bool composes(nfkc_t) noexcept { return true; }
        SGCL_INLINE_HOT constexpr bool composes(nfkd_t) noexcept { return false; }

        SGCL_INLINE_HOT constexpr bool compatible(nfc_t) noexcept { return false; }
        SGCL_INLINE_HOT constexpr bool compatible(nfd_t) noexcept { return false; }
        SGCL_INLINE_HOT constexpr bool compatible(nfkc_t) noexcept { return true; }
        SGCL_INLINE_HOT constexpr bool compatible(nfkd_t) noexcept { return true; }

        // What a and b compose to, or zero. The Hangul cases are the
        // arithmetic ones: a leading jamo and a vowel make a syllable,
        // and a syllable without a final takes one
        SGCL_INLINE_HOT constexpr char32_t compose_pair(char32_t a, char32_t b) noexcept {
            if (a >= HangulLBase && a < HangulLBase + HangulLCount
                && b >= HangulVBase && b < HangulVBase + HangulVCount) {
                return HangulSBase + ((a - HangulLBase) * HangulVCount + (b - HangulVBase)) * HangulTCount;
            }
            if (is_hangul_syllable(a) && (a - HangulSBase) % HangulTCount == 0
                && b > HangulTBase && b < HangulTBase + HangulTCount) {
                return a + (b - HangulTBase);
            }
            return composed(a, b, normalize_tables::Composition);
        }

        // One code point, taken apart as far as it goes. A canonical
        // decomposition can chain (a letter with two accents is written
        // with one of them precomposed), and a compatibility one can end
        // in something with a canonical decomposition of its own, so both
        // are followed to the bottom.
        // The buffer is a template so that the collator can decompose
        // into a few words of stack rather than into a container: it
        // takes a text apart one combining sequence at a time and never
        // holds more than one
        template<bool Compatibility, class Buffer>
        void decompose_into(Buffer& out, char32_t c) noexcept(noexcept(out.push_back(c))) {
            if (is_hangul_syllable(c)) {
                unsigned s = unsigned(c - HangulSBase);
                out.push_back(HangulLBase + s / HangulNCount);
                out.push_back(HangulVBase + (s % HangulNCount) / HangulTCount);
                if (unsigned t = s % HangulTCount) {
                    out.push_back(HangulTBase + t);
                }
                return;
            }
            // whether it comes apart at all is one read, where looking
            // for the decomposition is a search: almost nothing does, and
            // this is asked about every code point of every text
            bool canonical = in_set(c, normalize_tables::HasCanonical);
            if (!canonical && !(Compatibility && in_set(c, normalize_tables::HasCompat))) {
                out.push_back(c);
                return;
            }
            auto d = canonical ? decomposition_of(c, normalize_tables::CanonicalDecomposition)
                               : decomposition_of(c, normalize_tables::CompatDecomposition);
            if (!d) {
                out.push_back(c);
                return;
            }
            for (size_t i = 0; i < d.size; ++i) {
                char32_t x = d.units[i];
                if (x >= 0xD800 && x < 0xDC00 && i + 1 < d.size) {
                    x = 0x10000 + ((x - 0xD800) << 10) + (d.units[i + 1] - 0xDC00);
                    ++i;
                }
                // rules-lint: ok 4 levels at most: the chains of the tables, the library's data from UnicodeData.txt, a test over every code point holds them (TxtRecursionRows.DecompositionChainsOfTheTables)
                decompose_into<Compatibility>(out, x);
            }
        }

        // The longest run of marks the insertion sort below orders by
        // itself. Honest text has a handful (the Stream-Safe Text Format
        // of UAX #15 allows 30); nothing requires a text to keep to it,
        // and over a run of k marks the insertion moves up to k²/2 of
        // them: "a" followed by 100 000 U+0301 and 100 000 U+0316 was
        // 10¹⁰ moves, tens of seconds in normalize() or in
        // idna::to_ascii of a host name (the audit of 2026-10-09,
        // txt-unicode 1).
        inline constexpr size_t LongMarkRun = 32;

        // A run of marks past LongMarkRun, ordered whole by a counting
        // sort over the 256 classes: stable, O(k + 256) whatever the
        // order. The run is the one that holds `i`, from its first mark
        // to its last; what of it the insertion has already ordered is
        // ordered again, which a stable sort leaves as it was. Returns
        // the end of the run.
        template<class Buffer>
        SGCL_NOINLINE size_t order_long_run(Buffer& buffer, size_t i) noexcept {
            size_t begin = i;
            while (begin > 0 && ccc_fn(buffer[begin - 1]) != 0) {
                --begin;
            }
            size_t end = i + 1;
            while (end < buffer.size() && ccc_fn(buffer[end]) != 0) {
                ++end;
            }
            size_t start[257] = {};
            for (size_t k = begin; k < end; ++k) {
                ++start[ccc_fn(buffer[k]) + 1];
            }
            for (size_t c = 1; c < 257; ++c) {
                start[c] += start[c - 1];
            }
            // every slot of the scratch is written once before the copy
            // back, so it is reserved, not zero-filled
            Lent<ScratchVector<char32_t>> sorted;
            sorted->reserve(end - begin);
            char32_t* to = sorted->data();
            for (size_t k = begin; k < end; ++k) {
                to[start[ccc_fn(buffer[k])]++] = buffer[k];
            }
            sgcl::detail::copy_bytes(&buffer[begin], to, (end - begin) * sizeof(char32_t));
            return end;
        }

        // The marks of every combining sequence put in the order the
        // standard fixes: a stable sort by the combining class, which
        // over runs this short is an insertion sort, and over a longer
        // one (LongMarkRun) a counting sort of the whole run
        template<class Buffer>
        void canonical_order(Buffer& buffer, size_t from = 1) noexcept {
            size_t run = 0;                    // the marks of the current run met so far
            for (size_t i = from < 1 ? 1 : from; i < buffer.size(); ++i) {
                uint8_t cc = ccc_fn(buffer[i]);
                if (cc == 0) {
                    run = 0;
                    continue;
                }
                if (++run > LongMarkRun) [[unlikely]] {
                    i = order_long_run(buffer, i) - 1;
                    run = 0;
                    continue;
                }
                char32_t c = buffer[i];
                size_t j = i;
                while (j > 0) {
                    uint8_t before = ccc_fn(buffer[j - 1]);
                    if (before == 0 || before <= cc) {
                        break;
                    }
                    buffer[j] = buffer[j - 1];
                    --j;
                }
                buffer[j] = c;
            }
        }

        // The composition of UAX #15: walk the decomposed text keeping
        // the last starter, and put back together what is not blocked
        // from it — a character is blocked when something between it and
        // the starter has a combining class of its own that is not lower
        SGCL_API void compose_buffer(CodePoints& buffer) noexcept;

        // Whether the text is already in the form, by the quick check
        // properties alone: "no" settles it, "maybe" does not and the
        // caller has to do the work.
        //
        // An invalid byte is "no". It decodes as U+FFFD, whose own
        // answer is "yes", and taken that way the byte stayed in a text
        // the check passed and was replaced in one it did not: the same
        // byte normalized two ways and called normalized or not by what
        // stood elsewhere in the text. Now it is in no form, and a text
        // with one is rebuilt with U+FFFD in its place.
        SGCL_API bool quick_check_text(std::string_view text, unsigned form, bool& maybe) noexcept;

        // The loop below runs at a speed that depends on where it lands
        // against a 64-byte boundary: with the same instructions, NFD of a
        // line measured 6.7% slower when code elsewhere moved it, and the
        // same with every function aligned to 64. Pinned to the boundary
        // it does not move with what is built around it; the padding goes
        // before the loop, which is entered by a jump, so it never runs.
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::code_align)
#define SGCL_TXT_ALIGN_LOOP [[clang::code_align(64)]]
#endif
#endif
#ifndef SGCL_TXT_ALIGN_LOOP
#define SGCL_TXT_ALIGN_LOOP
#endif

        template<class Form>
        void normalized_points(std::string_view text, Form form, CodePoints& buffer) noexcept {
            buffer.reserve(text.size());
            SGCL_TXT_ALIGN_LOOP
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                i += n;
                decompose_into<compatible(form)>(buffer, c);
            }
            canonical_order(buffer);
            if constexpr (composes(form)) {
                compose_buffer(buffer);
            }
        }

        // A string is immutable, so the bytes are laid out first and the
        // string made once from them
        // The room is taken from the widths and the bytes are written
        // through a pointer, not appended one code point at a time: this
        // is the common exit of every normalization, of the full case
        // mappings and of decompose(), and appending cost 1021 ns over
        // two hundred code points where writing costs 355. Every point
        // must be a scalar value (one decoded from UTF-8 or out of a
        // table): the room counts no bytes for any other, and encode
        // would write three.
        SGCL_API string encoded(const CodePoints& points);
    }

    // Whether the text is in the form already. The quick check properties
    // answer most texts without looking at a single decomposition; where
    // they say "maybe", the text is normalized and compared.
    template<class Form>
    bool is_normalized(string_view text, Form form) {
        bool maybe = false;
        if (!detail::quick_check_text(text, detail::form_index(form), maybe)) {
            return false;
        }
        if (!maybe) {
            return true;
        }
        detail::Lent<detail::CodePoints> points;
        detail::normalized_points(text, form, *points);
        return detail::encoded(*points) == text;
    }

    // The text in the form. A text that is in it already comes back as
    // the same object — the strings of the library are shared by copying,
    // so nothing is allocated and nothing is copied for the common case.
    // The quick check is asked here rather than through is_normalized,
    // because that one normalizes to answer "maybe" and the answer was
    // then thrown away and the work done again: a text that does need
    // normalizing cost 1510 ns where the check alone costs 793.
    template<class Form>
    string normalize(const string& text, Form form) {
        bool maybe = false;
        if (detail::quick_check_text(text.as_string_view(), detail::form_index(form), maybe) && !maybe) {
            return text;
        }
        detail::Lent<detail::CodePoints> points;
        detail::normalized_points(text.as_string_view(), form, *points);
        auto made = detail::encoded(*points);
        // The same text keeps the object it came in, which a shared and
        // immutable string is worth holding on to
        return made == text ? text : made;
    }

    // Whether two texts are the same text written differently: canonical
    // equivalence, which is what a search and a key of a map want
    SGCL_API bool equal_normalized(string_view a, string_view b) noexcept;

    // The order of two texts, blind to the way they are written: negative
    // when a comes first, zero when they are the same text. Not a
    // language's order — that is what a collator is for
    SGCL_API int compare_normalized(string_view a, string_view b) noexcept;

    // A hash two texts share when equal_normalized says they are one: the
    // key of a map that must not care which form a name arrived in
    SGCL_API size_t hash_normalized(string_view text) noexcept;

    // The canonical combining class: zero for a starter, and for a mark
    // the number that decides the order the marks are put in
    inline constexpr sgcl::detail::CodePointFn<detail::ccc_fn> combining_class_of {};

    // What two code points compose to, or zero when they do not — the
    // Hangul syllables included, which compose by arithmetic
    inline constexpr sgcl::detail::CodePointFn<detail::compose_pair> compose {};

    // One code point taken apart as far as it goes, canonically. A value
    // that is no code point (a surrogate, one past U+10FFFF) is the
    // replacement character, as a text of the module writes one
    SGCL_INLINE_HOT string decompose(char32_t c) noexcept {
        detail::Lent<detail::CodePoints> out;
        detail::decompose_into<false>(*out, utf8::valid(c) ? c : utf8::replacement);
        detail::canonical_order(*out);
        return detail::encoded(*out);
    }

    // The text with its accents taken off: decomposed canonically, the
    // nonspacing marks dropped, composed again. "café" becomes "cafe",
    // "Grüße" becomes "Gruße" — the umlaut goes and the ß stays — and
    // "ἄνθρωπος" loses its breathing and its accent.
    //
    // What it does not do is worth more than what it does, because the
    // name of this operation promises more than any implementation of it
    // can give:
    //
    //   It is not a transliteration. A letter whose mark is part of the
    //   letter and not a mark at all comes through untouched, because it
    //   has no canonical decomposition to take apart: Ł, ø, đ, ħ, ı and
    //   ß are letters of their alphabets, and "Łódź" comes back as
    //   "Łodz" with its Ł still an Ł. Turning those into Latin letters
    //   is a mapping a language chooses, not one Unicode holds.
    //
    //   It is not a slug. It does not lower the case, it does not touch
    //   the spaces or the punctuation, and it does not drop what is not
    //   a letter. Compose it with to_lower_full and with whatever rule
    //   the caller's URLs want.
    //
    //   It is not a way of comparing names. Two words that differ only
    //   in an accent are different words in most languages that write
    //   accents, and a comparison that ignores them will say Polish
    //   "łasa" and "lasa" are one word. fold_case, nfkc_casefold and the
    //   collator at its first strength are what compare text.
    //
    // The spacing marks (Mc) and the enclosing ones (Me) stay: an Indic
    // vowel sign is spelling and not an accent, and dropping it would
    // take the vowel out of the syllable rather than the accent off a
    // letter.
    SGCL_API string without_marks(const string& text);
}
