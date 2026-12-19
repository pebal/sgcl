//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/collected_array.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstdint>
#include <utility>

// HTML as a browser reads it: the WHATWG HTML parsing algorithm — the
// tokenizer, every insertion mode of the tree construction, the adoption
// agency, foster parenting, templates, SVG and MathML — over UTF-8 text, a
// document of immutable nodes over its result, the HTML serialization
// algorithm, and an allowlist sanitizer built on the two.
//
//     auto doc = txt::html_document::parse(page);
//     for (auto a : doc.root().elements("a")) {
//         println("{}", a.attribute("href").value_or(""));
//     }
//     string safe = txt::sanitize_html(user_comment);
//
// Parsing never fails: the algorithm recovers from every error, as a browser
// does, and reports them only when asked (html_options::collect_errors).
// gumbo-parser is the oracle of the tests; where it lags the standard (it
// does not join adjacent text nodes, does not know <search>, replaces C1
// controls) the standard is followed.
namespace sgcl::inline v1::txt {
    enum class html_node_kind : uint8_t {
        document,
        doctype,
        element,
        text,
        comment,
        fragment,   // a template's contents
    };

    enum class html_namespace : uint8_t {
        html,
        svg,
        mathml,
    };

    // An attribute: its name as the tokenizer lowercased it (an SVG or MathML
    // name adjusted: viewBox, definitionURL; a foreign prefix kept: xlink:href)
    struct html_attribute {
        string name;
        string value;
    };

    struct html_parse_error {
        size_t offset;   // in the text after its line breaks were normalized
        string code;     // the standard's code: "unexpected-null-character"
    };

    struct html_options {
        bool scripting = true;          // the scripting flag: <noscript> holds text when on
        bool collect_errors = false;    // keep the parse errors
    };

    class html_node;
    class html_document;

    namespace detail {
        struct HtmlNodeData;
        struct HtmlDocData;
        struct HtmlBuilder;
    }

    // A node of a parsed document: a handle of one word to an immutable node,
    // shared by copies; the empty handle is no node
    class html_node {
    public:
        html_node() noexcept = default;

        explicit operator bool() const noexcept {
            return bool(_n);
        }

        html_node_kind kind() const noexcept;

        // An element's local name ("div", "svg", "foreignObject"); empty for
        // other nodes
        string name() const noexcept;

        html_namespace ns() const noexcept;

        slice<const html_attribute> attributes() const noexcept;

        // An attribute's value by its name
        SGCL_API optional<string> attribute(string_view name) const noexcept;

        // A text's or a comment's text, a DOCTYPE's name
        string data() const noexcept;

        html_node parent() const noexcept;

        // the children
        size_t size() const noexcept;
        html_node operator[](size_t i) const noexcept;
        html_node first_child() const noexcept;
        SGCL_API html_node next_sibling() const noexcept;
        SGCL_API html_node previous_sibling() const noexcept;

        // A template's contents (a fragment); no node for anything else
        html_node content() const noexcept;

        // textContent: the text of every descendant text node, in order
        SGCL_API string text() const;

        // The HTML fragment serialization algorithm (13.3) of the children,
        // and of the node itself
        SGCL_API string inner_html() const;
        SGCL_API string outer_html() const;

        // The descendant elements in document order, of a name or all
        SGCL_API vector<html_node> elements(string_view name = {}) const;

        // The first descendant element whose id is id
        SGCL_API html_node element_by_id(string_view id) const noexcept;

        // The descendant elements a CSS selector matches, in document order,
        // the first of them, and whether this element matches it (css.h:
        // Selectors Level 3 and the static part of Level 4). The selector is
        // a literal of the program: a malformed one throws
        // bad_expected_access<selector_error>, as does a match deeper than
        // the thread's stack holds (css.h); one from outside is read by
        // css_selector::parse
        SGCL_API vector<html_node> select(string_view selector) const;
        SGCL_API html_node select_first(string_view selector) const;
        SGCL_API bool matches(string_view selector) const;

        friend bool operator==(const html_node& a, const html_node& b) noexcept {
            return a._n.get() == b._n.get();
        }

    private:
        tracked_ptr<const detail::HtmlNodeData> _n;

        explicit html_node(tracked_ptr<const detail::HtmlNodeData> n) noexcept
        : _n(std::move(n)) {
        }

        friend struct detail::HtmlBuilder;
        friend class html_document;
    };

    // A parsed document: a handle of one word, shared by copies
    class html_document {
    public:
        html_document() noexcept = default;

        // A document of any text: the standard's algorithm, which never fails
        SGCL_API static html_document parse(string_view text, const html_options& o = {});

        // A fragment (13.4) read as the children of an element of the
        // context's name (in the HTML namespace): what innerHTML reads; its
        // root is an html element holding the fragment
        SGCL_API static html_document parse_fragment(string_view text, string_view context = "body",
                                                     const html_options& o = {});

        // The document node (for a fragment, the html element holding it)
        SGCL_API html_node root() const noexcept;

        SGCL_API html_node html() const noexcept;
        SGCL_API html_node head() const noexcept;
        SGCL_API html_node body() const noexcept;

        // The text of the first <title>, its white space collapsed
        SGCL_API string title() const;

        SGCL_API slice<const html_parse_error> errors() const noexcept;

        // The quirks mode the DOCTYPE set (or its absence)
        SGCL_API bool quirks() const noexcept;
        SGCL_API bool limited_quirks() const noexcept;

        // The serialization of the document's children (a fragment: of its children)
        SGCL_API string to_string() const;

        // root().select(selector) and root().select_first(selector)
        SGCL_API vector<html_node> select(string_view selector) const;
        SGCL_API html_node select_first(string_view selector) const;

        // The same document: a copy of it, not another of the same
        // content (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const html_document& a, const html_document& b) noexcept {
            return a._d == b._d;
        }

    private:
        tracked_ptr<const detail::HtmlDocData> _d;

        friend struct detail::HtmlBuilder;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT html_document(sgcl::detail::FromWord, const tracked_ptr<const detail::HtmlDocData>& w) noexcept
        : _d(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::HtmlDocData>& _handle_word() noexcept {
            return _d;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::HtmlDocData>& _handle_word() const noexcept {
            return _d;
        }

    };

    // What a sanitizer keeps: an allowlist. Empty lists take the defaults:
    // the elements and attributes of text people write (paragraphs, links,
    // emphasis, lists, quotes, code, headings, images, tables), URLs of http,
    // https or mailto (and relative ones), comments dropped; script, style,
    // iframe, object, embed, template, noscript, textarea, select and title
    // dropped with their content, any other element not allowed unwrapped
    // (its children kept).
    struct html_sanitizer_options {
        vector<string> elements;        // empty: the defaults
        vector<string> attributes;      // "a:href", "*:title"; empty: the defaults
        vector<string> url_schemes;     // empty: http, https, mailto
        bool relative_urls = true;      // URLs without a scheme
        bool nofollow = false;          // rel="nofollow noopener noreferrer" on every link
        bool keep_comments = false;
    };

    // HTML that can be put into a page: parsed as a fragment of a body,
    // the allowed part written by the serialization algorithm
    SGCL_API string sanitize_html(string_view html, const html_sanitizer_options& o = {});

    namespace detail {
        struct HtmlNodeData {
            uint8_t kind = 0;
            uint8_t ns = 0;
            uint32_t index = 0;                     // in its parent's children
            uint32_t order = 0;                     // its number in the document (0 to the nodes - 1)
            string name;
            string data;
            // made once, the elements dying with their buffer: a slice of
            // them outlives the node (detail::CollectedArray, DESIGN 1069)
            sgcl::detail::CollectedArray<html_attribute> attrs;
            dynamic_array<html_node> children;
            tracked_ptr<const HtmlNodeData> parent;
            html_node content;
        };

    }

    //--------------------------------------------------------------------
    // html_node
    //--------------------------------------------------------------------
    SGCL_INLINE_HOT html_node_kind html_node::kind() const noexcept {
        return _n ? html_node_kind(_n->kind) : html_node_kind::document;
    }

    SGCL_INLINE_HOT string html_node::name() const noexcept {
        return _n && _n->kind == uint8_t(html_node_kind::element) ? _n->name : string();
    }

    SGCL_INLINE_HOT html_namespace html_node::ns() const noexcept {
        return _n ? html_namespace(_n->ns) : html_namespace::html;
    }

    SGCL_INLINE_HOT slice<const html_attribute> html_node::attributes() const noexcept {
        return _n ? _n->attrs.as_slice() : slice<const html_attribute>();
    }

    SGCL_INLINE_HOT string html_node::data() const noexcept {
        return _n ? _n->data : string();
    }

    SGCL_INLINE_HOT html_node html_node::parent() const noexcept {
        return _n ? html_node(_n->parent) : html_node();
    }

    SGCL_INLINE_HOT size_t html_node::size() const noexcept {
        return _n ? _n->children.size() : 0;
    }

    inline html_node html_node::operator[](size_t i) const noexcept {
        return _n && i < _n->children.size() ? _n->children[i] : html_node();
    }

    SGCL_INLINE_HOT html_node html_node::first_child() const noexcept {
        return (*this)[0];
    }

    SGCL_INLINE_HOT html_node html_node::content() const noexcept {
        return _n ? _n->content : html_node();
    }

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::html_attribute) == 16);
    static_assert(alignof(sgcl::txt::html_attribute) == 8);
    static_assert(sizeof(sgcl::txt::html_parse_error) == 16);
    static_assert(alignof(sgcl::txt::html_parse_error) == 8);
    static_assert(sizeof(sgcl::txt::html_options) == 2);
    static_assert(alignof(sgcl::txt::html_options) == 1);
    static_assert(sizeof(sgcl::txt::html_node) == 8);
    static_assert(alignof(sgcl::txt::html_node) == 8);
    static_assert(sizeof(sgcl::txt::html_document) == 8);
    static_assert(alignof(sgcl::txt::html_document) == 8);
    static_assert(sizeof(sgcl::txt::html_sanitizer_options) == 80);
    static_assert(alignof(sgcl::txt::html_sanitizer_options) == 8);
    static_assert(sizeof(sgcl::txt::detail::HtmlNodeData) == 80);
    static_assert(alignof(sgcl::txt::detail::HtmlNodeData) == 8);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, kind) == 0);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, ns) == 1);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, index) == 4);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, order) == 8);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, name) == 16);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, data) == 24);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, attrs) == 32);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, children) == 48);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, parent) == 64);
    static_assert(offsetof(sgcl::txt::detail::HtmlNodeData, content) == 72);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
