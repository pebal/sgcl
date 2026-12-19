//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/html.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

// Selectors over the tree of txt::html: Selectors Level 3 (W3C
// Recommendation, 2018) and the pseudo-classes of Level 4 that a static
// document answers — :is, :where, :not of a list, :has, :scope, :any-link,
// the nth-child of a selector — what querySelectorAll, jsoup, goquery and
// BeautifulSoup's select take. Written from the two specifications and
// CSS Syntax Level 3's tokens for identifiers, strings and escapes.
//
// A selector is read once into a list of complex selectors, each a row of
// compound ones joined by combinators, and matched right to left: the last
// compound against the element, then its combinator walked to the parent,
// an ancestor or a sibling the rest must match. What depends on a user or a
// browser (:hover, :focus, :visited, :target) is read and matches nothing;
// a pseudo-element (::before) selects no element and is refused.
namespace sgcl::inline v1::txt {
    // Why a text is not a selector: a sentence and the byte of the text
    class SGCL_TYPE_VISIBLE selector_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT selector_error(const string& message, size_t offset) noexcept
        : _message(message)
        , _offset(offset) {
        }

        // lint-rules-grep: ok the library composes _message from a literal of the parser and a byte offset alone
        // (src/txt/css.cpp, css_compile; CssParser::why is set only from literals): no byte of the selector reaches it
        SGCL_INLINE_HOT string message() const noexcept {
            return _message;
        }

        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT friend bool operator==(const selector_error& a, const selector_error& b) noexcept {
            return a._offset == b._offset && a._message == b._message;
        }

    private:
        string _message;
        size_t _offset;
    };

    namespace detail {
        struct CssSelectorData;   // src/txt/css_state.h (the library's alone)
        struct CssAccess;         // a selector of the library's own, for one call (html_node::select)
    }

    // A selector of CSS read once and asked of many elements: Selectors
    // Level 3 and Level 4's :is, :where, :not of a list, :has, :scope,
    // :any-link and nth-child of a selector, over the tree of txt::html.
    // A handle of one word, shared by copying; nothing about it changes, and
    // any number of threads ask one at once.
    class css_selector {
    public:
        // An empty selector (DESIGN 782, 1028): operator bool is false and
        // == compares, every other operation throws std::logic_error
        // ("sgcl::txt::css_selector: an operation on an empty handle
        // (default-constructed)"). A selector moved from is the same one
        css_selector() noexcept = default;

        // The selector a text from outside is, or why it is not one
        SGCL_API static expected<css_selector, selector_error> parse(const string& text) noexcept;

        // The selector a literal of the program spells: parse's value, or
        // bad_expected_access<selector_error> with parse's message (DESIGN 234)
        SGCL_INLINE_HOT explicit css_selector(const string& text)
        : css_selector(parse(text).value()) {
        }

        SGCL_API const string& text() const;

        // Whether the element matches (an element node; nothing else does).
        // Here, in select and in select_first: where the match finds less
        // than the library's reserve of the thread's stack left (a selector
        // nested deeper than the stack holds; DESIGN 1625) the call throws
        // bad_expected_access<selector_error> and returns nothing of its
        // result
        SGCL_API bool matches(const html_node& element) const;

        // The descendant elements of `scope` that match, in document order;
        // :scope is `scope` (the document's root element when it is the
        // document); a template's contents are not searched, as in the DOM
        SGCL_API vector<html_node> select(const html_node& scope) const;

        SGCL_API vector<html_node> select(const html_document& doc) const;

        // The first of them, or the empty node
        SGCL_API html_node select_first(const html_node& scope) const;

        SGCL_INLINE_HOT html_node select_first(const html_document& doc) const {
            return select_first(doc.root());
        }

        // The complex selectors of the list (a, b > c: two)
        SGCL_API size_t size() const;

        // The specificity of the i-th complex selector (Selectors 4, 17): its
        // ids, its classes, attributes and pseudo-classes, its types, as
        // a << 16 | b << 8 | c, each saturated at 255; :is, :not and :has
        // count their most specific argument, :where none, nth-child of S
        // a pseudo-class and S's most specific. 0 past size()
        SGCL_API uint32_t specificity(size_t i) const;

        // Whether the element matches the i-th complex selector alone (the
        // same throw as matches above)
        SGCL_API bool matches(const html_node& element, size_t i) const;

        // Whether the handle holds a selector: false for an empty one
        // (default-constructed)
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_d);
        }

        // The same selector: a copy of it, not another of the same
        // content (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const css_selector& a, const css_selector& b) noexcept {
            return a._d == b._d;
        }

    private:
        friend struct detail::CssAccess;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT css_selector(sgcl::detail::FromWord, const tracked_ptr<const detail::CssSelectorData>& w) noexcept
        : _d(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::CssSelectorData>& _handle_word() noexcept {
            return _d;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::CssSelectorData>& _handle_word() const noexcept {
            return _d;
        }

        SGCL_INLINE_HOT explicit css_selector(const tracked_ptr<const detail::CssSelectorData>& d) noexcept
        : _d(d) {
        }

        template<class F>
        void _walk(const html_node& scope, F&& take) const {
            _walk_erased(scope, &take, [](void* p, const html_node& e) -> bool {
                return (*static_cast<std::remove_reference_t<F>*>(p))(e);
            });
        }

        // the walk of _walk in the library (the state is its alone, DESIGN
        // 571): take behind a pointer
        SGCL_API void _walk_erased(const html_node& scope, void* take, bool (*each)(void*, const html_node&)) const;

        tracked_ptr<const detail::CssSelectorData> _d;
    };
}

//------------------------------------------------------------------------------
// The stylesheet half (DESIGN 615): the tokens of CSS Syntax Level 3, a
// stylesheet read as its "parse a stylesheet" reads it (with the nesting of
// style rules CSS Nesting adds), a minifier that never changes a meaning,
// and an inliner that writes a sheet's declarations into the style
// attributes of a page's elements, as mail programs that drop <style> need.
//------------------------------------------------------------------------------
namespace sgcl::inline v1::txt {
    // A token of CSS Syntax Level 3 (4): its kind and where it is in the text
    enum class css_token_kind : uint8_t {
        ident, function, at_keyword, hash, string, bad_string, url, bad_url, delim, number, percentage, dimension,
        whitespace, cdo, cdc, colon, semicolon, comma, open_square, close_square, open_paren, close_paren,
        open_curly, close_curly, comment,
    };

    struct css_token {
        css_token_kind kind = css_token_kind::delim;
        uint32_t begin = 0;      // its bytes in the text: [begin, end)
        uint32_t end = 0;
        double number = 0;       // a number's, a percentage's, a dimension's value
        bool integer = false;    // the type flag: an integer (no . nor exponent)
        bool id = false;         // a hash: the "id" type flag (it would start an identifier)
    };

    // Why a text gave no tokens: a limit, and the byte of the text where
    // the reading stopped — the end of the last token it took for more than
    // max_tokens tokens, 0 for a text of 4 GiB or more. A value of two
    // words, made without an allocation; message() says it in words
    class SGCL_TYPE_VISIBLE css_token_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        enum class reason : uint8_t {
            too_many_tokens,   // more than max_tokens tokens
            too_large          // a text of 4 GiB or more
        };

        constexpr css_token_error(reason r, size_t offset) noexcept
        : _reason(r)
        , _offset(offset) {
        }

        constexpr reason why() const noexcept {
            return _reason;
        }

        constexpr size_t offset() const noexcept {
            return _offset;
        }

        // "css_tokens: more than max_tokens tokens", "css_tokens: a text of
        // 4 GiB or more"
        SGCL_API string message() const noexcept;

        friend constexpr bool operator==(const css_token_error&, const css_token_error&) noexcept = default;

    private:
        reason _reason;
        size_t _offset;
    };

    // The tokens of a text, as the tokenizer of CSS Syntax 3 reads them after
    // the text's preprocessing (3.3: CR LF, CR and FF a line feed, NUL and an
    // invalid byte U+FFFD); comments kept as tokens of their own (the
    // standard drops them; a minifier and tools need them). They follow one
    // another and cover the whole text. More than max_tokens, or a text of
    // 4 GiB or more: the error
    SGCL_API expected<vector<css_token>, css_token_error> css_tokens(string_view text, size_t max_tokens = size_t(1) << 22);

    // A declaration: its name, its value as its source text (white space
    // around it and !important taken off), !important
    struct css_declaration {
        string name;
        string value;
        bool important = false;
    };

    enum class css_rule_kind : uint8_t {
        style,   // a selector list and a block of declarations (and rules nested in it)
        at,      // an at-rule: @media, @import, @font-face …
    };

    // A rule of a stylesheet. The rules are kept in document order, a rule
    // before the rules nested in it: those are the `descendants` rules after
    // it, its own children the ones whose parent it is
    struct css_rule {
        static constexpr size_t npos = size_t(-1);

        css_rule_kind kind = css_rule_kind::style;
        string name;                           // an at-rule's, without its @ ("media"); empty for a style rule
        string prelude;                        // a style rule's selector list, an at-rule's prelude: source text, trimmed
        vector<css_declaration> declarations;  // of its block, in order
        string block;                          // an at-rule of no grammar known here: its block's text
        bool has_block = false;                // false: an at-rule ended by ; (@import)
        size_t parent = npos;                  // the rule it is nested in (an index of rules()), npos at the top
        size_t descendants = 0;                // the rules nested in it, at any depth, after it
    };

    // A fault the reading recovered from, as the standard recovers (a
    // declaration dropped, a block closed at the end): where and why. The
    // why is one of the reading's own sentences, of static storage, pointed
    // to: a sheet of faults keeps 16 bytes a fault, not a copy of its
    // sentence (about 100 bytes a fault, and a fault can be every 3 bytes)
    struct css_parse_error {
        size_t offset = 0;
        const char* message = "";
    };

    struct css_parse_options {
        size_t max_tokens = size_t(1) << 22;   // past it the rest of the text is not read (an error says so)
        size_t max_depth = 1024;               // blocks nested deeper are kept as their text
    };

    namespace detail {
        struct CssSheetState;   // src/txt/css_sheet.cpp (the library's alone)
    }

    // A stylesheet as CSS Syntax 3's "parse a stylesheet" reads it: style
    // rules and at-rules — @media, @supports, @layer, @container, @scope and
    // @document hold rules; @font-face, @page, @property, @counter-style,
    // @font-palette-values and @viewport declarations; @keyframes its keyframes;
    // @import, @charset, @namespace and @layer's statement no block; any other
    // at-rule's block kept as its text. Never fails: what the standard
    // recovers from is recovered and listed. A handle of one word, immutable
    class css_stylesheet {
    public:
        // An empty sheet
        SGCL_API css_stylesheet() noexcept;

        SGCL_API static css_stylesheet parse(string_view text, const css_parse_options& options = {});

        // The rules at the top level
        SGCL_API size_t size() const noexcept;

        // Every rule, in document order (a rule before those nested in it)
        SGCL_API slice<const css_rule> rules() const noexcept;

        SGCL_API slice<const css_parse_error> errors() const noexcept;

        // The sheet written out: a rule a line, a block's declarations as
        // "name: value;" after one another; the same sheet read again writes
        // the same text
        SGCL_API string to_string() const;

        // The same sheet: a copy of it, not another of the same
        // content (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const css_stylesheet& a, const css_stylesheet& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT css_stylesheet(sgcl::detail::FromWord, const tracked_ptr<detail::CssSheetState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::CssSheetState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::CssSheetState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::CssSheetState> _s;
    };

    struct css_minify_options {
        bool keep_license_comments = true;   // a comment beginning /*! kept
    };

    // The same sheet in fewer bytes, never another meaning: comments and the
    // white space the grammar does not need taken out, the last ; of a
    // block; in declarations' values (never in a custom property's, which is
    // copied as it is): a zero length's unit (0px → 0; a percentage only
    // where it is a length's: margin, padding, inset, width, height), a
    // number's leading zero (0.5 → .5), a colour by its shortest spelling
    // (#aabbcc → #abc, #ff0000 → red, white → #fff in properties that hold
    // only a colour) — none inside a function (calc(), var(), url() …).
    // Rules are never merged or reordered; a token is never changed but by
    // these rewrites, so a sheet the standard reads one way reads so after
    SGCL_API string minify_css(string_view css, const css_minify_options& options = {});

    struct css_inline_options {
        bool keep_style_elements = true;   // what cannot be inlined (@media, :hover, ::before, @font-face) kept in a <style>
        bool remove_classes = false;       // the class attributes dropped once their rules are inlined
    };

    // The page with a stylesheet's declarations written into the style
    // attribute of every element its rules match, as mail programs that drop
    // <style> need it: the cascade of CSS Cascade 4 for one origin — a
    // declaration that is !important over one that is not, then the more
    // specific selector, then the later in the sheet; an element's own style
    // attribute over the sheet but for the sheet's !important. `css` empty:
    // the page's own <style> elements are inlined, and removed. What a style
    // attribute cannot hold (rules inside @media and other at-rules,
    // selectors with :hover, :focus and the like or a pseudo-element) is
    // kept in a <style> at the end of the head (keep_style_elements), else
    // dropped. Bounded: past 10 000 rules or 2^26 matches of a selector
    // against an element, the rest is kept in the <style> as it was
    SGCL_API string inline_css(string_view html, string_view css = {}, const css_inline_options& options = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::selector_error) == 16);
    static_assert(alignof(sgcl::txt::selector_error) == 8);
    static_assert(sizeof(sgcl::txt::css_selector) == 8);
    static_assert(alignof(sgcl::txt::css_selector) == 8);
    static_assert(sizeof(sgcl::txt::css_parse_error) == 16);
    static_assert(alignof(sgcl::txt::css_parse_error) == 8);
    static_assert(sizeof(sgcl::txt::css_token_error) == 16);
    static_assert(alignof(sgcl::txt::css_token_error) == 8);
}
#endif
// ABI layout end
