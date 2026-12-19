//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <cstdint>

// Differences between texts: the edit script that turns one into the other —
// by lines, by words or by code points — found by Myers' algorithm (a shortest
// script, in linear space) or by patience diff (lines unique to both sides
// anchoring first); the unified format of diff -u and git diff; a unified
// patch applied as patch(1) applies it, with its offsets and fuzz; and the
// three-way merge of diff3 and git merge-file.
//
//     auto patch = txt::unified_diff(before, after, {.old_name = "a/f.txt", .new_name = "b/f.txt"});
//     auto again = txt::apply_patch(before, patch);              // after
//     auto m = txt::merge3(base, ours, theirs);                  // m.conflicts, m.text
//
// An edit is a pair of byte ranges of the two texts, whatever the unit: whole
// lines with their line feeds, words, code points. /usr/bin/patch and git
// merge-file are the oracles of the tests.
namespace sgcl::inline v1::txt {
    enum class diff_algorithm : uint8_t {
        myers,
        patience,
    };

    enum class diff_kind : uint8_t {
        equal,
        insert,
        remove,
    };

    struct diff_edit {
        diff_kind kind = diff_kind::equal;
        size_t old_begin = 0, old_end = 0;   // bytes of the old text
        size_t new_begin = 0, new_end = 0;   // bytes of the new text
    };

    // max_cost: the edits Myers' search may go to in one part of the texts
    // before it stops looking for the shortest script there and cuts the
    // part where its paths have reached furthest, as git's xdiff does: a
    // script still right, not always the shortest, and two unrelated texts
    // of a megabyte no longer 4·10¹² steps (the audit of 2026-10-09,
    // txt-unicode 19). 0, the default, is git's own: the square root of the
    // units of the two texts, at least 256. SIZE_MAX searches to the end:
    // always the shortest script, in O((N+M)·D).
    struct diff_options {
        diff_algorithm algorithm = diff_algorithm::myers;
        bool ignore_whitespace = false;
        size_t max_cost = 0;
    };

    struct unified_options {
        size_t context = 3;
        string old_name = string("a");
        string new_name = string("b");
        diff_algorithm algorithm = diff_algorithm::myers;
        bool ignore_whitespace = false;
        size_t max_cost = 0;
    };

    struct patch_options {
        size_t fuzz = 2;
        bool reverse = false;
    };

    class SGCL_TYPE_VISIBLE patch_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT patch_error(size_t hunk, size_t line, const char* reason) noexcept
        : _hunk(hunk)
        , _line(line)
        , _reason(reason) {
        }

        // The hunk that failed, from 1; 0 when the patch itself is not one
        SGCL_INLINE_HOT size_t hunk() const noexcept {
            return _hunk;
        }

        // Its line in the patch, from 1
        SGCL_INLINE_HOT size_t line() const noexcept {
            return _line;
        }

        // Why, in a few words
        SGCL_INLINE_HOT string message() const noexcept {
            return string(_reason);
        }

    private:
        size_t _hunk;
        size_t _line;
        const char* _reason;
    };

    // The labels in the order of merge3(base, ours, theirs)
    struct merge_options {
        string base_label = string("base");
        string ours_label = string("ours");
        string theirs_label = string("theirs");
        bool diff3 = false;
    };

    struct merge_result {
        string text;
        size_t conflicts = 0;
    };


    // The edit script from a to b by lines (each with its line feed)
    SGCL_API vector<diff_edit> diff_lines(string_view a, string_view b, const diff_options& o = {});

    // by words: runs of letters and digits, runs of white space, each other character
    SGCL_API vector<diff_edit> diff_words(string_view a, string_view b, const diff_options& o = {});

    // by code points
    SGCL_API vector<diff_edit> diff_chars(string_view a, string_view b, const diff_options& o = {});


    // The unified format of diff -u and git diff; empty when a and b are equal
    SGCL_API string unified_diff(string_view a, string_view b, const unified_options& o = {});

    // A unified patch (its first file's hunks) applied as patch(1) applies
    // it: each hunk where its line numbers say, else at the nearest offset
    // where its lines stand, else with up to o.fuzz lines of context at both
    // ends not compared; a hunk with context at one end only stands at the
    // other end of the text
    SGCL_API expected<string, patch_error> apply_patch(string_view text, string_view patch,
                                                     const patch_options& o = {});

    // The three-way merge by lines of diff3 -m and git merge-file: a change
    // made on one side taken, the same change made on both taken once,
    // different changes of the same or touching lines a conflict
    SGCL_API merge_result merge3(string_view base, string_view ours, string_view theirs,
                               const merge_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::diff_edit) == 40);
    static_assert(alignof(sgcl::txt::diff_edit) == 8);
    static_assert(sizeof(sgcl::txt::diff_options) == 16);
    static_assert(alignof(sgcl::txt::diff_options) == 8);
    static_assert(sizeof(sgcl::txt::unified_options) == 40);
    static_assert(alignof(sgcl::txt::unified_options) == 8);
    static_assert(sizeof(sgcl::txt::patch_options) == 16);
    static_assert(alignof(sgcl::txt::patch_options) == 8);
    static_assert(sizeof(sgcl::txt::patch_error) == 24);
    static_assert(alignof(sgcl::txt::patch_error) == 8);
    static_assert(sizeof(sgcl::txt::merge_options) == 32);
    static_assert(alignof(sgcl::txt::merge_options) == 8);
    static_assert(sizeof(sgcl::txt::merge_result) == 16);
    static_assert(alignof(sgcl::txt::merge_result) == 8);
}
#endif
// ABI layout end
