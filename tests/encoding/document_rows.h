//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The shared rows of DESIGN 857's table, held on every node of every format
// (tests/encoding/document_ops.cpp): expect_row holds one node to one row —
// its text, its four conversions with and without a fallback, its five
// questions, and that outside numbers it answers true to one question alone
// and that a question answered true has its conversion — and
// expect_shared_rows holds the rows every format shares (a string "8080",
// "abc", " 8080", "1e2", "", "true", null, true and false).
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <string>

namespace sgcl_test {
    // One row of DESIGN 857's table: as_string(), the four conversions
    // (nullopt where none exists) and the five questions
    struct DocumentRow {
        const char* text;
        sgcl::optional<int64_t> i;
        sgcl::optional<uint64_t> u;
        sgcl::optional<double> d;
        sgcl::optional<bool> b;
        bool is_int, is_uint, is_double, is_bool, is_string;
    };

    // The flags of a row by its kind: a string's, a boolean's, a number's
    // (int, uint, double), none
    struct RowKind {
        bool is_int, is_uint, is_double, is_bool, is_string;
    };
    inline constexpr RowKind string_kind{false, false, false, false, true};
    inline constexpr RowKind boolean_kind{false, false, false, true, false};
    inline constexpr RowKind no_kind{false, false, false, false, false};
    inline constexpr RowKind number_kind(bool i, bool u, bool d) {
        return {i, u, d, false, false};
    }

    inline DocumentRow row(const char* text, sgcl::optional<int64_t> i, sgcl::optional<uint64_t> u, sgcl::optional<double> d,
                           sgcl::optional<bool> b, RowKind k) {
        return {text, i, u, d, b, k.is_int, k.is_uint, k.is_double, k.is_bool, k.is_string};
    }

    // A row of no conversion: null, an array, a map, bytes, a date
    inline DocumentRow none_row(const char* text) {
        return row(text, sgcl::nullopt, sgcl::nullopt, sgcl::nullopt, sgcl::nullopt, no_kind);
    }

    inline void expect_double(sgcl::optional<double> got, sgcl::optional<double> want, const char* what) {
        ASSERT_EQ(got.has_value(), want.has_value()) << what;
        if (want && std::isnan(*want)) {
            EXPECT_TRUE(std::isnan(*got)) << what;
        } else if (want) {
            EXPECT_EQ(*got, *want) << what;
        }
    }

    template<class D>
    void expect_row(const D& n, const DocumentRow& r, const char* what) {
        SCOPED_TRACE(what);
        EXPECT_EQ(std::string(n.as_string().as_string_view()), std::string(r.text));
        // the conversions: the value when one exists
        EXPECT_EQ(n.as_int(), r.i);
        EXPECT_EQ(n.as_uint(), r.u);
        expect_double(n.as_double(), r.d, "as_double()");
        EXPECT_EQ(n.as_bool(), r.b);
        // the fallback exactly when no conversion exists (as_x().value_or)
        EXPECT_EQ(n.as_int(80), r.i.value_or(80));
        EXPECT_EQ(n.as_uint(80), r.u.value_or(80));
        if (!(r.d && std::isnan(*r.d))) {
            EXPECT_EQ(n.as_double(0.25), r.d.value_or(0.25));
        }
        EXPECT_EQ(n.as_bool(true), r.b.value_or(true));
        EXPECT_EQ(n.as_bool(false), r.b.value_or(false));
        // the questions: the kind
        EXPECT_EQ(n.is_int(), r.is_int);
        EXPECT_EQ(n.is_uint(), r.is_uint);
        EXPECT_EQ(n.is_double(), r.is_double);
        EXPECT_EQ(n.is_bool(), r.is_bool);
        EXPECT_EQ(n.is_string(), r.is_string);
        // outside numbers one question alone, and a question asked true
        // has its conversion
        const int outside = int(n.is_bool()) + int(n.is_string());
        EXPECT_LE(outside, 1);
        if (outside) {
            EXPECT_FALSE(n.is_int() || n.is_uint() || n.is_double());
        }
        EXPECT_TRUE(!n.is_int() || n.as_int());
        EXPECT_TRUE(!n.is_uint() || n.as_uint());
        EXPECT_TRUE(!n.is_double() || n.as_double());
        EXPECT_TRUE(!n.is_bool() || n.as_bool());
    }

    // The rows every format shares, by the format's own nodes: a string
    // "8080", "abc", " 8080", "1e2", "", "true", null (where the format has
    // one), true and false
    template<class D>
    void expect_shared_rows(const D& s8080, const D& abc, const D& spaced, const D& e2, const D& empty, const D& word,
                            const D* null, const D& yes, const D& no) {
        using sgcl::nullopt;
        expect_row(s8080, row("8080", 8080, 8080, 8080.0, true, string_kind), "\"8080\"");
        expect_row(abc, row("abc", nullopt, nullopt, nullopt, nullopt, string_kind), "\"abc\"");
        expect_row(spaced, row(" 8080", nullopt, nullopt, nullopt, nullopt, string_kind), "\" 8080\"");
        expect_row(e2, row("1e2", 100, 100, 100.0, true, string_kind), "\"1e2\"");
        expect_row(empty, row("", nullopt, nullopt, nullopt, nullopt, string_kind), "\"\"");
        // a string "true" is a boolean's word, no number
        expect_row(word, row("true", nullopt, nullopt, nullopt, true, string_kind), "\"true\"");
        if (null) {
            expect_row(*null, none_row(""), "null");
        }
        // a boolean is cast to 1 and 0 (DESIGN 857 point 3)
        expect_row(yes, row("true", 1, 1, 1.0, true, boolean_kind), "true");
        expect_row(no, row("false", 0, 0, 0.0, false, boolean_kind), "false");
    }
}
