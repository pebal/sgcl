//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/html.h>

#include <cstddef>
#include <cstdint>

// A page of HTML as plain text: what the text part of a mail, a preview or a
// log line needs of it. The page is read by txt::html (the WHATWG parser,
// entities decoded), then written a block at a time: paragraphs parted by
// an empty line and wrapped by txt::wrap at a number of columns (graphemes,
// East Asian width), headings as Markdown's setext and ATX forms, lists with
// their markers, quotes with "> ", preformatted text as it is, tables aligned
// by txt::align_tabs, links as footnotes.
namespace sgcl::inline v1::txt {
    // How a link is written: "text [1]" and "[1] https://…" at the end; the
    // URL after the text, "text <https://…>"; the text alone
    enum class link_style : uint8_t { footnotes, inline_url, text_only };

    struct html_text_options {
        size_t width = 78;                         // the columns a line is wrapped at; 0: lines are not wrapped
        link_style links = link_style::footnotes;
        bool images = true;                        // an image's alt as "[alt]"; false: nothing
        size_t max_output = size_t(16) << 20;      // past it the text is cut at a grapheme and ends with "…\n"
    };

    // The page as plain text: block elements as paragraphs parted by one
    // empty line; h1 underlined with = and h2 with - (Markdown's setext),
    // h3 to h6 after "### " to "###### "; ul's items after "* ", ol's after
    // their numbers ("1. ", its start and reversed honoured, an item's value
    // too), a nested list indented under its item; blockquote after "> ";
    // pre kept as it is and never wrapped; br a line break; hr "----";
    // tables aligned in columns, a cell's text on one line (a table of more
    // than 256 columns, a cell of more than 4 KiB or a table wider than the
    // room left is written a row a line, its cells parted by two spaces);
    // head, script, style, template, noscript, select, and an element with
    // the hidden attribute or aria-hidden="true", left out; white space
    // collapsed as CSS's white-space: normal. The text is valid UTF-8 and
    // ends with one line feed (a page with no text: "\n")
    SGCL_API string html_to_text(string_view html, const html_text_options& options = {});

    // The same of a parsed document
    SGCL_API string html_to_text(const html_document& doc, const html_text_options& options = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::html_text_options) == 24);
    static_assert(alignof(sgcl::txt::html_text_options) == 8);
}
#endif
// ABI layout end
