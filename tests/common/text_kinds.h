//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Every kind of text a caller passes, for the probes of the sets that take a
// text in one form (RULES section 4 "Text in", DESIGN 662): a literal, a char
// array (const and not), a char pointer (const and not), a std::string, a
// string and a piece of a string (a slice with its owner), all holding the
// same characters; a slice always holds its owner (DESIGN 682, 825), so a
// slice without one is no kind of text.
//
//     same_as_string(sgcl_test::each_text("abc", [&](const auto& t) { return s.find(t); }));
//
// each_text calls f with each kind, which is the compile probe of the set,
// and returns f's answers in that order (an sgcl::vector, since an answer may hold
// a string); same_as_string holds every answer to
// the string's (index 6), the form the sets always had. each_kept_text gives
// the kinds as a caller gives them to a set that keeps the text: every kind
// but a string and its piece copied into a string.
#pragma once

#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace sgcl_test {
    inline constexpr size_t StringKind = 6;

    template<size_t N, class F>
    auto each_text(const char (&lit)[N], F&& f) {
        using R = decltype(f(lit));
        sgcl::vector<R> out;   // the answers may hold strings: an sgcl container (RULES 3.1)
        const size_t n = std::strlen(lit);
        char array[N];
        std::copy(lit, lit + N, array);
        const char* pointer = lit;
        char* mutable_pointer = array;
        std::string std_text(lit, n);
        sgcl::string text(lit);
        sgcl::string wrapped = sgcl::string::concat("<<", text, ">>");
        sgcl::string_slice piece = wrapped.substr(2, n);
        out.push_back(f(lit));
        out.push_back(f(static_cast<const char (&)[N]>(array)));
        out.push_back(f(array));
        out.push_back(f(pointer));
        out.push_back(f(mutable_pointer));
        out.push_back(f(std_text));
        out.push_back(f(text));
        out.push_back(f(piece));
        return out;
    }

    // The same kinds given to a set that keeps the text, which takes a slice
    // with its owner (RULES section 4, DESIGN 682, 825): a string and a piece
    // of one as they are, every other kind copied into a string first, as its
    // caller copies it. The answers stand in each_text's order, so
    // same_as_string reads them alike
    template<size_t N, class F>
    auto each_kept_text(const char (&lit)[N], F&& f) {
        return each_text(lit, [&f](const auto& t) {
            using T = std::remove_cvref_t<decltype(t)>;
            if constexpr (std::is_same_v<T, sgcl::string> || std::is_same_v<T, sgcl::string_slice>) {
                return f(t);
            } else {
                return f(sgcl::string(t));
            }
        });
    }

    // The kinds of each_text and a std::string_view after them (index 8), for
    // the sets that only read a text and take a string_view (RULES section 4
    // "Text in", DESIGN 672): the view is the parameter's own type, every
    // other kind converts to it
    template<size_t N, class F>
    auto each_text_and_view(const char (&lit)[N], F&& f) {
        auto out = each_text(lit, f);
        const std::string_view view(lit, std::strlen(lit));
        out.push_back(f(view));
        return out;
    }

    // Every answer of each_text_and_view equal to the string's
    template<class R>
    void same_as_string_and_view(const sgcl::vector<R>& answers) {
        ASSERT_EQ(answers.size(), 9u);
        for (size_t i = 0; i < answers.size(); ++i) {
            EXPECT_EQ(answers[i], answers[StringKind]) << "kind " << i;
        }
    }

    template<class R>
    void same_as_string(const sgcl::vector<R>& answers) {
        ASSERT_EQ(answers.size(), 8u);
        for (size_t i = 0; i < answers.size(); ++i) {
            EXPECT_EQ(answers[i], answers[StringKind]) << "kind " << i;
        }
    }

    // The null pointer, which every set that takes the text as a slice or a
    // string reads as the empty text; a set that only reads it takes a
    // string_view, std's, which a null pointer is no text for, and is asked
    // with a view of nothing, string_view(), instead (DESIGN 672)
    inline const char* null_text() {
        return nullptr;
    }
}
