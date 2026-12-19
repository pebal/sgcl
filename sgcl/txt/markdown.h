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
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstdint>
#include <utility>

// Markdown as CommonMark 0.31.2 reads it, with the extensions of GitHub
// Flavored Markdown: tables, strikethrough, extended autolinks, task list
// items and the tag filter.
//
//     auto html = txt::markdown_to_html("# Title\n\nSome *text*.\n");
//     auto doc = txt::markdown_document::parse(text);         // a tree to walk
//
// Safe by default: raw HTML is left out (as cmark leaves it, a comment in
// its place) and links to javascript:, vbscript:, file: and data: (but
// images) lose their URL, unless the options say otherwise.
namespace sgcl::inline v1::txt {
    enum class markdown_kind : uint8_t {
        document,
        block_quote,
        list,
        item,
        code_block,
        html_block,
        paragraph,
        heading,
        thematic_break,
        table,
        table_row,
        table_cell,
        text,
        soft_break,
        line_break,
        code,
        html_inline,
        emphasis,
        strong,
        strikethrough,
        link,
        image,
    };

    enum class markdown_align : uint8_t {
        none,
        left,
        center,
        right,
    };

    struct markdown_options {
        bool tables = true;
        bool strikethrough = true;
        bool autolinks = true;
        bool task_lists = true;
        bool raw_html = false;
        bool tag_filter = true;
        bool hard_breaks = false;
        bool safe_urls = true;
    };

    class markdown_node;
    class markdown_document;

    namespace detail {
        struct MarkdownNodeData;
        struct MarkdownDocData;
        struct MarkdownBuilder;
    }

    // A node of a parsed document: a handle of one word to an immutable
    // node, shared by copies; the empty handle is no node
    class markdown_node {
    public:
        markdown_node() noexcept = default;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_n);
        }

        SGCL_INLINE_HOT bool operator==(const markdown_node& other) const noexcept {
            return _n.get() == other._n.get();
        }

        markdown_kind kind() const noexcept;

        // the children
        size_t size() const noexcept;
        markdown_node operator[](size_t i) const noexcept;
        markdown_node parent() const noexcept;

        // text, code, a code block, raw HTML: its text
        string literal() const noexcept;

        // a link's or an image's destination and title
        string url() const noexcept;
        string title() const noexcept;

        // a code block's info string ("cpp"); empty for an indented block
        string info() const noexcept;

        // a heading's level, 1 to 6; 0 for other nodes
        int level() const noexcept;

        // a list's kind, first number and spacing
        bool ordered() const noexcept;
        int start() const noexcept;
        bool tight() const noexcept;

        // a task list item's box; nothing for an item that is no task
        optional<bool> checked() const noexcept;

        // a table cell's alignment
        markdown_align align() const noexcept;

        // a table row or cell of the header
        bool header() const noexcept;

        // The text of every descendant, line breaks as '\n'
        SGCL_API string text() const;

        // The node and its descendants as HTML
        SGCL_API string to_html(const markdown_options& o = {}) const;

    private:
        friend struct detail::MarkdownBuilder;
        tracked_ptr<const detail::MarkdownNodeData> _n;

        explicit markdown_node(tracked_ptr<const detail::MarkdownNodeData> n) noexcept
        : _n(std::move(n)) {
        }
    };

    // A parsed document: a handle of one word, shared by copies
    class markdown_document {
    public:
        markdown_document() noexcept = default;

        // Never fails: every text is a document
        SGCL_API static markdown_document parse(string_view text, const markdown_options& o = {});

        SGCL_API markdown_node root() const noexcept;

        // The HTML, with the options it was parsed with
        SGCL_API string to_html() const;

        // The same document: a copy of it, not another of the same
        // content (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const markdown_document& a, const markdown_document& b) noexcept {
            return a._d == b._d;
        }

    private:
        friend struct detail::MarkdownBuilder;
        tracked_ptr<const detail::MarkdownDocData> _d;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT markdown_document(sgcl::detail::FromWord, const tracked_ptr<const detail::MarkdownDocData>& w) noexcept
        : _d(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::MarkdownDocData>& _handle_word() noexcept {
            return _d;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::MarkdownDocData>& _handle_word() const noexcept {
            return _d;
        }

    };

    namespace detail {
        // A link's, an image's and a code block's fields, beside the node
        // that has them (close-txt T16: three string words in every node)
        struct MarkdownExtraData {
            string url, title, info;
        };

        struct MarkdownNodeData {
            markdown_kind kind = markdown_kind::document;
            markdown_align align = markdown_align::none;
            int8_t checked = -1;
            bool ordered = false;
            bool tight = true;
            bool header = false;
            int level = 0;
            int start = 1;
            uint32_t index = 0;
            string literal;
            tracked_ptr<const MarkdownExtraData> extra;   // a link's, an image's, a code block's; null for the rest
            dynamic_array<markdown_node> children;
            tracked_ptr<const MarkdownNodeData> parent;
        };
    }

    SGCL_INLINE_HOT markdown_kind markdown_node::kind() const noexcept {
        return _n ? _n->kind : markdown_kind::document;
    }

    SGCL_INLINE_HOT size_t markdown_node::size() const noexcept {
        return _n ? _n->children.size() : 0;
    }

    SGCL_INLINE_HOT markdown_node markdown_node::operator[](size_t i) const noexcept {
        return _n && i < _n->children.size() ? _n->children[i] : markdown_node();
    }

    SGCL_INLINE_HOT markdown_node markdown_node::parent() const noexcept {
        return _n ? markdown_node(_n->parent) : markdown_node();
    }

    SGCL_INLINE_HOT string markdown_node::literal() const noexcept {
        return _n ? _n->literal : string();
    }

    SGCL_INLINE_HOT string markdown_node::url() const noexcept {
        return _n && _n->extra ? _n->extra->url : string();
    }

    SGCL_INLINE_HOT string markdown_node::title() const noexcept {
        return _n && _n->extra ? _n->extra->title : string();
    }

    SGCL_INLINE_HOT string markdown_node::info() const noexcept {
        return _n && _n->extra ? _n->extra->info : string();
    }

    SGCL_INLINE_HOT int markdown_node::level() const noexcept {
        return _n ? _n->level : 0;
    }

    SGCL_INLINE_HOT bool markdown_node::ordered() const noexcept {
        return _n && _n->ordered;
    }

    SGCL_INLINE_HOT int markdown_node::start() const noexcept {
        return _n ? _n->start : 1;
    }

    SGCL_INLINE_HOT bool markdown_node::tight() const noexcept {
        return !_n || _n->tight;
    }

    SGCL_INLINE_HOT optional<bool> markdown_node::checked() const noexcept {
        if (!_n || _n->checked < 0) {
            return nullopt;
        }
        return _n->checked == 1;
    }

    SGCL_INLINE_HOT markdown_align markdown_node::align() const noexcept {
        return _n ? _n->align : markdown_align::none;
    }

    SGCL_INLINE_HOT bool markdown_node::header() const noexcept {
        return _n && _n->header;
    }

    // The HTML of a Markdown text: the document parsed and written at once
    SGCL_API string markdown_to_html(string_view text, const markdown_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::markdown_options) == 8);
    static_assert(alignof(sgcl::txt::markdown_options) == 1);
    static_assert(sizeof(sgcl::txt::markdown_node) == 8);
    static_assert(alignof(sgcl::txt::markdown_node) == 8);
    static_assert(sizeof(sgcl::txt::markdown_document) == 8);
    static_assert(alignof(sgcl::txt::markdown_document) == 8);
    static_assert(sizeof(sgcl::txt::detail::MarkdownNodeData) == 64);
    static_assert(alignof(sgcl::txt::detail::MarkdownNodeData) == 8);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, kind) == 0);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, align) == 1);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, checked) == 2);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, ordered) == 3);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, tight) == 4);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, header) == 5);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, level) == 8);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, start) == 12);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, index) == 16);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, literal) == 24);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, extra) == 32);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, children) == 40);
    static_assert(offsetof(sgcl::txt::detail::MarkdownNodeData, parent) == 56);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
