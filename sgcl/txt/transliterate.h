//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <cstdint>

// Text from one script to another by CLDR's transform rules (UTS #35 Part 2,
// section 10, Transforms): "Привет мир" in Latin letters, "Ελληνικά" too,
// Han in pinyin, and the Latin of any of them in ASCII:
//
//     txt::transliterate(text);                            // Any-Latin, an expected
//     txt::transliterator("Any-Latin; Latin-ASCII").transform(text);
//     txt::to_ascii("Zażółć gęślą jaźń");                  // "zazolc-gesla-jazn", an expected
//
// The rules of the built-in transforms are CLDR 46's, compiled by the
// library the first time each is found; a program's own rules are read by
// transliterator::from_rules in the same syntax.
namespace sgcl::inline v1::txt {
    // Why an ID names no transform, or a text of rules is not one (rules: the
    // byte of the rules where the reading stopped, 0 for an ID), or why a
    // transform stopped short of its text (limit_exceeded: a bound of
    // transform passed, the byte of the text from which on it was not done):
    // a sentence and the place
    class SGCL_TYPE_VISIBLE transform_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        enum class reason : uint8_t {
            rules,            // an ID that names no transform, a text of rules that is not one
            limit_exceeded    // transform passed a bound: its output, its work, a loop of its rules
        };

        // The sentence kept with what a terminal or a log would act on, and
        // the bytes that are not UTF-8, written as \xHH (RULES 4 "Errors":
        // a sentence may quote the rules read); unchanged, the same string
        SGCL_API transform_error(size_t offset, const string& message) noexcept;

        SGCL_API transform_error(reason why, size_t offset, const string& message) noexcept;

        SGCL_INLINE_HOT reason why() const noexcept {
            return _reason;
        }

        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        // lint-rules-grep: ok the text is escaped where it is stored (the constructors, src/txt/transliterate.cpp, escape_controls)
        SGCL_INLINE_HOT string message() const noexcept {
            return _message;
        }

    private:
        string _message;
        size_t _offset;
        reason _reason = reason::rules;
    };

    // A transform: text from one script to another (Cyrillic-Latin), a
    // normalization (NFD), a mapping (Latin-ASCII, Any-Lower), or a compound
    // of them ("Any-Latin; Latin-ASCII"), with a filter on what it changes
    // ("[:Greek:] Greek-Latin"). Immutable; any number of threads use one. A
    // handle of one word
    class transliterator {
    public:
        // The identity: transform gives the text back
        SGCL_API transliterator() noexcept;

        // A built-in transform by its ID: CLDR's ("Cyrillic-Latin",
        // "Latin-ASCII", "Any-Accents"), also by its BCP 47 -t- form
        // ("und-Latn-t-und-cyrl"), Any-Latin (each run of a script by its
        // transform to Latin), the normalizations NFD, NFC, NFKD and NFKC,
        // Lower, Upper, Title, Null and Remove; a compound of them parted by
        // ";", each with a filter before it ("[:Greek:] Greek-Latin") and an
        // inverse after it in parentheses ("NFD (NFC)"), a filter alone
        // first for the whole. Names are read without regard to case. An ID
        // that names none: the error
        SGCL_API static expected<transliterator, transform_error> find(const string& id);

        // A transform of rules in UTS #35's syntax: conversion rules (a > b,
        // a < b, a <> b, and their arrows), contexts ({ }), the cursor (|
        // and @), segments (( ) and $1 … $9), quantifiers (* + ?, matched as
        // far as they go), anchors (^ $), sets ([a-z], [:Latin:], \p{Lu},
        // with & and -), variables ($name = …;), and other transforms by ID
        // (::NFD;, ::[:Latin:] Lower;), a filter of the whole first
        // (::[…];) and of its inverse last (::([…]);). Rules from outside
        // the program are read within bounds: 1 MiB of text, 65 536 rules and
        // steps, nesting 64 deep, nine segments, 48 bytes made a byte and 1 MiB
        SGCL_API static expected<transliterator, transform_error> from_rules(const string& rules,
                                                                             const string& id = string("Custom"));

        // The transform a literal of the program names: find's value, or
        // bad_expected_access<transform_error> (DESIGN 234)
        SGCL_API explicit transliterator(const string& id);

        // The text transformed. A text not valid UTF-8 is read with each bad
        // byte as U+FFFD. Bounded: output 32 times the text and 1 Mi code
        // points, work 1 024 steps a code point and 1 Mi, rules applied 64
        // times at one place or 16 times a code point in a pass without the
        // cursor moving on; past any of them the error, its reason
        // limit_exceeded (never a text with its rest untransformed). The
        // bounds are for rules that hand what they wrote back to themselves
        // through the cursor (a program's, by from_rules); some built-ins
        // do so too, by a code point or two: over all of Unicode none made
        // more than 21 of one at a step, measured, not proved. A rule of
        // one code point or one set quantified (a*, [a-z]+) is read once
        // over its run however many places it is tried at
        SGCL_API expected<string, transform_error> transform(const string& text) const;

        // The transform the other way, where its rules or its ID define one
        // (Latin-Cyrillic of Cyrillic-Latin); the identity where none is
        // (has_inverse says which)
        SGCL_API transliterator inverse() const;

        SGCL_API bool has_inverse() const noexcept;

        // Its ID: as found, or as given to from_rules
        SGCL_API const string& id() const noexcept;

        // The IDs of the built-in transforms, sorted
        SGCL_API static vector<string> ids();

        friend bool operator==(const transliterator& a, const transliterator& b) noexcept {
            return a._s.get() == b._s.get();
        }

    private:
        struct State;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT transliterator(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<State> _s;
    };

    // The text by a built-in transform, the ID a literal of the program
    // (bad_expected_access<transform_error> where it names none): "Привет
    // мир" → "Privet mir". transform's bounds hold, so a text passing one
    // is the error, reason limit_exceeded. The growth bound of 32 times is
    // above the most any built-in makes of one code point at any step (21,
    // U+FDFA inside Any-Latin); the rules of some built-ins hand what they
    // wrote back to themselves through the cursor (Greek-Latin, Hebrew-Latin,
    // Han-Latin and others Any-Latin reaches), so their tables do not put
    // the bounds out of reach by arithmetic
    SGCL_API expected<string, transform_error> transliterate(const string& text,
                                                             const string& id = string("Any-Latin"));

    // A slug or a search key: Any-Latin, then Latin-ASCII, lowercased, every
    // run of characters other than ASCII letters and digits one "-", none at
    // either end. The chain's bounds are transform's: past one, the error
    // (limit_exceeded), as transliterate says
    SGCL_API expected<string, transform_error> to_ascii(const string& text);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::transform_error) == 24);
    static_assert(alignof(sgcl::txt::transform_error) == 8);
    static_assert(sizeof(sgcl::txt::transliterator) == 8);
    static_assert(alignof(sgcl::txt::transliterator) == 8);
}
#endif
// ABI layout end
