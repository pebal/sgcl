//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// How far apart two texts are: the edits that turn one into the other —
// Levenshtein's insertions, deletions and substitutions, with transpositions
// of neighbours (the optimal string alignment, and Damerau's unrestricted
// distance) — the longest common subsequence, and the similarity of Jaro
// and Winkler for names.
//
//     txt::levenshtein("kitten", "sitting")                 // 3
//     txt::levenshtein(typed, word, {.max = 2}) <= 2         // a spelling suggestion
//     txt::jaro_winkler("MARTHA", "MARHTA")                 // 0.961
//
// A unit is a code point (a byte that is not UTF-8 one of its own), or a
// byte when asked. Levenshtein and the subsequence are bit-parallel (Myers
// 1999, Hyyrö 2003, Allison and Dix 1986): 64 units of the shorter text a
// machine word, a step a unit of the longer.
namespace sgcl::inline v1::txt {
    struct distance_options {
        size_t max = SIZE_MAX;
        bool bytes = false;
    };

    struct jaro_options {
        double prefix_scale = 0.1;
        size_t max_prefix = 4;
        double threshold = 0.7;
        bool bytes = false;
    };

    namespace detail::distance {
        // the measures run by the library (the bit-parallel rows and the
        // units of a text: src/txt/detail/distance.h)
        enum class Measure { levenshtein, osa, damerau, lcs };

        SGCL_API size_t run(Measure what, std::string_view a, std::string_view b, const distance_options& o);

        SGCL_API double jaro_run(std::string_view a, std::string_view b, const jaro_options& o, bool winkler);
    }

    // The fewest insertions, deletions and substitutions of units that turn
    // a into b
    SGCL_INLINE_HOT size_t levenshtein(string_view a, string_view b, const distance_options& o = {}) {
        return detail::distance::run(detail::distance::Measure::levenshtein, a, b, o);
    }

    // ... and transpositions of neighbouring units, no unit edited twice
    // (the optimal string alignment)
    SGCL_INLINE_HOT size_t osa_distance(string_view a, string_view b, const distance_options& o = {}) {
        return detail::distance::run(detail::distance::Measure::osa, a, b, o);
    }

    // ... and transpositions without that restriction: Damerau's distance,
    // a metric
    SGCL_INLINE_HOT size_t damerau_levenshtein(string_view a, string_view b, const distance_options& o = {}) {
        return detail::distance::run(detail::distance::Measure::damerau, a, b, o);
    }

    // The length of the longest subsequence both texts have
    SGCL_INLINE_HOT size_t lcs_length(string_view a, string_view b, const distance_options& o = {}) {
        return detail::distance::run(detail::distance::Measure::lcs, a, b, o);
    }

    // Jaro's similarity: 1 for equal texts, 0 for none in common
    SGCL_INLINE_HOT double jaro(string_view a, string_view b, const jaro_options& o = {}) {
        return detail::distance::jaro_run(a, b, o, false);
    }

    // Jaro's similarity raised for a common prefix (Winkler)
    SGCL_INLINE_HOT double jaro_winkler(string_view a, string_view b, const jaro_options& o = {}) {
        return detail::distance::jaro_run(a, b, o, true);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::distance_options) == 16);
    static_assert(alignof(sgcl::txt::distance_options) == 8);
    static_assert(sizeof(sgcl::txt::jaro_options) == 32);
    static_assert(alignof(sgcl::txt::jaro_options) == 8);
}
#endif
// ABI layout end
