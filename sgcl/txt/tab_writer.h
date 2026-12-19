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
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>

// Elastic tabstops as Go's text/tabwriter sets them: cells ended by tabs,
// the tab-ended cells of consecutive lines a column as wide as its widest
// cell and the padding.
//
//     print("{}", txt::align_tabs("name\tsize\tkind\nmain.cpp\t1204\tsource\n"));
//
// A cell is as wide as a terminal shows it: an East Asian wide character two
// columns, a combining mark none, where Go counts code points; for text of
// one column a character the output is Go's byte for byte.
namespace sgcl::inline v1::txt {
    struct tab_options {
        size_t min_width = 0;
        size_t tab_width = 8;
        size_t padding = 1;
        char pad_char = ' ';
        bool align_right = false;
        bool discard_empty_columns = false;
        bool tab_indent = false;
        bool filter_html = false;
        bool strip_escape = false;
        bool debug = false;
    };

    namespace detail {
        struct TabState;   // src/txt/tab_writer_state.h (the library's alone)
    }

    // The whole text aligned: cells end at '\t' (or '\v'), lines at '\n'
    // (or '\f', which also ends every column)
    SGCL_API string align_tabs(string_view text, const tab_options& o = {});

    // The same, streamed: text held until its block of columns ends, then
    // given back aligned. A handle: copies share the writer
    class tab_writer {
    public:
        SGCL_API explicit tab_writer(const tab_options& o = {});

        // The lines whose block of columns the text ended, aligned; often
        // nothing
        SGCL_API string write(string_view text);

        // Everything still held, aligned: the block in hand ends
        SGCL_API string flush();

        // The same writer: a copy of it, not another of the same
        // content (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const tab_writer& a, const tab_writer& b) noexcept {
            return a._state == b._state;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT tab_writer(sgcl::detail::FromWord, const tracked_ptr<detail::TabState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::TabState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::TabState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::TabState> _state;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::tab_options) == 32);
    static_assert(alignof(sgcl::txt::tab_options) == 8);
    static_assert(sizeof(sgcl::txt::tab_writer) == 8);
    static_assert(alignof(sgcl::txt::tab_writer) == 8);
}
#endif
// ABI layout end
