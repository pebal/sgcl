//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The matching of one element of a pattern against one of a name in place
// (the library's alone, src/io/path.cpp): its characters as atoms, its
// classes compiled, the parts between its '*' matched where they first fit.
// path::detail::match_element_linear reads a pattern into these for one
// match; io::glob_pattern compiles every part with a wildcard once
// (GlobForms, sgcl/io/glob.h), so that a class is never read again at a
// component of a path (fix-glob-dos review B1: a class of 65 000 bytes read
// to its ']' at each of 32 767 components)
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io::path::detail {
    // A character of an element as the matching compares it: its code
    // point, or an invalid byte as itself past every code point (it matches
    // only the same byte, as the backtracking has it)
    inline constexpr uint32_t ElementInvalidByte = 0x200000;

    SGCL_INLINE_HOT uint32_t element_token(std::string_view s, size_t i, size_t& len) noexcept {
        auto [c, l] = utf8::decode(s, i);
        len = l;
        return c == utf8::replacement && l == 1 ? ElementInvalidByte | uint8_t(s[i]) : uint32_t(c);
    }

    // A class compiled: the code points below 128 as a set of 128 bits
    // (tested at once), the others as ranges sorted and merged in the
    // table's `ranges` [from, to) (a binary search); an invalid byte of a
    // name is tested as U+FFFD, as the backtracking has it
    struct ElementClass {
        uint64_t ascii[2] = {0, 0};
        uint32_t from = 0;
        uint32_t to : 31 = 0;
        uint32_t negate : 1 = 0;
    };

    struct ElementClasses {
        // managed: a compiled glob's state keeps them (DESIGN 886)
        vector<ElementClass> classes;
        vector<std::pair<char32_t, char32_t>> ranges;

        bool contains(uint32_t cls, uint32_t token) const noexcept;
    };

    // The class whose '[' is at pat[p] read into `out` (a new entry, its
    // index out.classes.size() - 1); the index of its ']', npos for a
    // malformed one. Linear in the class
    size_t element_class(std::string_view pat, size_t p, ElementClasses& out);

    // One character of a pattern: a literal (its token), '?', a class (its
    // index in an ElementClasses) or a run of '*' (one atom)
    struct ElementAtom {
        enum Kind : uint8_t { Literal, Any, Class, Star };
        uint32_t token = 0;
        Kind kind = Literal;
    };

    // The atoms matched in place against a name: the first part at the
    // name's start, the last at its end, each one between two '*' where it
    // first fits after the one before; nullopt for a part between two '*'
    // with more than MaxSegmentWildcards '?' and classes. Linear in the name
    // and in the atoms it reads (a part longer than what is left of the
    // name is not searched), times those wildcards
    optional<bool> element_match_atoms(const std::vector<ElementAtom>& atoms, const ElementClasses& classes, std::string_view name);
}

namespace sgcl::inline v1::io::detail {
    // A '*' run or a class of a part, by the place of its first byte: where
    // it ends (past its last byte) and, for a class, its index in the
    // compiled classes (StarRun for a run of '*')
    struct GlobSpan {
        static constexpr uint32_t StarRun = UINT32_MAX;
        uint32_t at = 0;
        uint32_t end = 0;
        uint32_t cls = StarRun;
    };

    // A part with a wildcard compiled: its spans in `spans` [from, to), the
    // characters a name needs at least (its atoms other than '*'), and
    // whether its last span is a run of '*' followed by ASCII literals only
    // (no '?', class or backslash: "[a-m]*_test.go", "*"), which a name
    // matches from there on when it ends with those bytes
    struct GlobForm {
        uint32_t from = 0;
        uint32_t to = 0;
        uint32_t least : 31 = 0;
        uint32_t literal_tail : 1 = 0;
    };

    // The compiled parts of a pattern, made once by glob_compile: one form
    // a part string (the alternatives share their strings), its classes
    // (24 bytes each, and their ranges past code point 127) and its spans
    // (12 bytes a class or a run of '*'), each vector made at its size
    struct GlobForms {
        path::detail::ElementClasses classes;
        vector<GlobSpan> spans;
        vector<GlobForm> forms;
    };
}
