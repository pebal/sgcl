//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/mixin/renderer.h>
#include <sgcl/txt/stencil.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A template whose output is HTML: stencil's syntax and values, and every
// field written escaped for the place in the page where it lands, as Go's
// html/template writes it. The template's own text is read as HTML once,
// where the source is parsed, and each {{ }} is given the escaping of its
// context — text, an attribute, a URL, JavaScript, CSS:
//
//     txt::html_stencil page(R"(<a href="{{ url }}" title="{{ title }}">{{ name }}</a>)");
//     page.render(data);    // a javascript: URL becomes #ZgotmplZ, a quote &#34;
//
// The security model is html/template's: the template is trusted (it is
// code), the data is not. What a field writes cannot leave the context its
// template put it in: it cannot close an attribute or a string, open a tag
// or a script, or carry a scheme other than http, https or mailto into a
// URL. Where a value is trusted HTML, a URL, JavaScript or CSS, the template
// says so with the pipeline functions safe_html, safe_url, safe_attr,
// safe_js and safe_css, and the value is written unescaped in that context
// only; the data alone can never mark itself trusted.
//
// What the reading refuses, as Go refuses it: branches of an if, a with or
// a range that leave the page in different contexts, a source that ends
// inside a tag, an attribute, a script or a style, a URL whose part a
// field cannot tell (after branches that disagree), a slash in a script
// that could start a division or a regular expression, and the text of a
// script's string, template literal or pattern, or of a style's string or
// url(), that ends in a backslash before a field or an action, which would
// escape what follows. HTML, JavaScript and CSS comments in the template's
// text are dropped from the page.
//
// Where it does not follow Go: an object in a script is written in the
// order its fields were set, where Go's JSON sorts the keys; a list or an
// object in an HTML context is written as stencil writes it, where Go
// writes its fmt form; entities in an attribute's text are decoded for the
// analysis as a browser decodes them in an attribute (a legacy name without
// its semicolon stays text before = or a letter or digit), where Go decodes
// them as in text; a slash after a single - or after < in a script starts
// a regular expression (a - /re/), where Go reads a division; --> in a
// script is a comment only where nothing but spaces and comments stands
// before it on its line (i-->0 is i-- > 0), where Go takes it anywhere; a
// <script>'s first type is the one read, as the browser reads it, decoded,
// and an importmap or a speculationrules script is JSON written as a
// script's values; a CSS value beginning with * is ZgotmplZ (after the
// template's / it would open a comment), and one a style's text follows
// with ( that ends in u, ur or url where an identifier begins (a url( the
// reading did not see); a tag's name is read as the browser reads it, to a
// space, / or > (<script.x> is no script, <title=> no title, and <a=-->,
// which Go refuses as ambiguous, a tag); branches that end in a tag and
// in an attribute's name meet as that name, as Go nudges them. As
// Go since 1.21.1, the < of </script, <!-- or <script in a script's
// string, template literal or pattern is written \x3C, and so is a \<
// before one and a < that begins one which a run's end cuts ("<{{ x }}").
// And it refuses more: a field that continues an attribute's name the text
// began, unless that name already is an event handler, a URL, a style or a
// srcset, or is a data- or an aria- name ending with - (on{{ ev }} keeps
// the handler's escaping, as in Go; data-{{ k }} stays a plain name;
// hr{{ x }} could become href, http-{{ x }} http-equiv, hx-{{ x }} hx-on;
// src{{ x }} and srcs{{ x }} could become srcdoc and srcset); the template's
// text continuing a name a field wrote ({{ n }}nload); template literals
// nested more than 8 deep; a script's token that branches end differently
// and the text after them continues (a token an action merely splits,
// ret{{/**/}}urn, is read whole); a comment's opening or end, a
// template literal's ${, a style's url(, or the end tag of a script's code
// or of a style, that an action splits (/{{/**/}}*, and /{{ if b }}* as
// well: the text the blocks between may lead to is looked at, and the
// text after a field that may write nothing), or that a field could finish
// (</scr{{ x }}, u{{ x }}(); an end tag whose name a run's end cuts
// (</script{{ x }}>); a style's ( after a field that another field or a
// block parts from it; a --> at the start of a run of a handler's
// text, whose line is not seen; a script's character an action splits; a
// tag's name that is script, style, title or textarea continued by a
// field, or that is or could still become one continued by the text after
// an action (<scr{{/**/}}ipt>); a slash after yield or await (a pattern in
// a generator, a division where they are names). A field may finish any
// other tag's name with digits only, its letters ZgotmplZ (<h{{ level }}>;
// <b{{ x }}> with x = ase would be a base, as Go writes it); a field
// at a URL's start that the template's text after it could make a scheme
// with (a colon after other text or another field). A field the text
// follows with a colon at once ({{ s }}://) is filtered as the whole
// scheme: http, https or mailto, #ZgotmplZ otherwise; and while a field at
// a URL's start may still be writing its scheme, a field after the text is
// filtered as at the start. A field in an srcdoc value is text of the
// iframe's document, escaped twice (as HTML text, then as the attribute's
// value; trusted HTML is its markup, but text in its title or textarea), and refused in that document's tags, comments, scripts and
// styles and wherever the reading cannot follow it (after svg, math,
// noscript, select, a script's <!--), where Go escapes it once as a plain
// attribute.
namespace sgcl::inline v1::txt {
    namespace detail {
        //----------------------------------------------------------------
        // The context of a point in the page
        //----------------------------------------------------------------
        enum HtmlState : uint8_t {
            HsText, HsTag, HsAttrName, HsAfterName, HsBeforeValue, HsComment, HsRcdata, HsAttr, HsUrl, HsSrcset,
            HsJs, HsJsDq, HsJsSq, HsJsTmpl, HsJsRegexp, HsJsBlockComment, HsJsLineComment,
            HsCss, HsCssDq, HsCssSq, HsCssDqUrl, HsCssSqUrl, HsCssUrl, HsCssBlockComment, HsCssLineComment,
            HsError,
        };

        enum HtmlDelim : uint8_t { HdNone, HdDouble, HdSingle, HdSpace };
        enum HtmlUrlPart : uint8_t { HuNone, HuPre, HuQuery, HuUnknown };
        enum HtmlJsCtx : uint8_t { HjRegexp, HjDiv, HjUnknown };
        enum HtmlAttr : uint8_t { HaNone, HaScript, HaScriptType, HaStyle, HaUrl, HaSrcset, HaSrcdoc };
        // where the document of an srcdoc value is, at its own level, in the
        // states of the WHATWG tokenizer (13.2.5) it needs: text; a tag
        // after its name (before an attribute's name, in it, after it,
        // before its value, in a quoted or an unquoted value); a raw-text
        // element (script data, RAWTEXT) or an RCDATA one (textarea, title)
        // up to its end tag; a comment and the states of its end; a bogus
        // comment or a DOCTYPE, up to the first >
        enum HtmlSrcdoc : uint8_t {
            SdText, SdBeforeName, SdAttrName, SdAfterName, SdBeforeValue, SdDq, SdSq, SdUnquoted, SdRaw, SdRcdata,
            SdCommentStart, SdCommentStartDash, SdComment, SdCommentEndDash, SdCommentEnd, SdCommentEndBang,
            SdBogus,
        };
        // the last token of a script's text where a run of the template's
        // text ends, which the next run's first character could continue
        // (ret{{/**/}}urn, a -{{/**/}}-): none, a word of at most ten
        // characters (a longer one stays no keyword however it goes on), a
        // run of + or of - (its parity), or one of several (branches that
        // end in different ones)
        enum HtmlJsTail : uint8_t { JtNone, JtWord, JtPlus, JtMinus, JtAny };
        enum HtmlElement : uint8_t { HeNone, HeScript, HeStyle, HeTextarea, HeTitle };
        // a name the template's text began that ends with -: none, data- or
        // aria- (which a field may finish), or another prefix (which not)
        enum HtmlDashName : uint8_t { HnNone, HnData, HnOther };
        // a tag's name the run's end cut, which what follows could go on
        // with: none; any name (a field may finish it with digits only,
        // DESIGN 543: <h{{ level }}>, never <b{{ x }}> with x = ase a base);
        // one that could still become script, style, title or textarea
        // (the template's text may not go on with it: <scr + ipt> would be
        // a script read as text); one that is such a name (no field either:
        // <script{{ x }}> with x = 1 is no script)
        enum HtmlTagCut : uint8_t { TnNone, TnName, TnPrefix, TnSpecial };

        struct HtmlCtx {
            uint8_t state = HsText;
            uint8_t delim = HdNone;
            uint8_t url = HuNone;
            uint8_t js = HjRegexp;
            uint8_t attr = HaNone;
            uint8_t element = HeNone;
            uint8_t braces = 0;          // template literals open: the depth of each ${ in `tmpl`
            uint8_t depth[8] = {};       // the braces open inside each
            bool script_js = true;       // a <script> whose type is JavaScript (or none)
            bool type_read = false;      // the <script> tag's first type has been read (the browser takes it)
            uint8_t name_dash = HnNone;  // HsAttrName: the name the text began ends with -: a data- or an aria-
                                         // name a field may finish, or another (html_dash_name)
            bool name_src = false;       // HsAttrName: the name the text began could still become srcdoc or srcset
            uint8_t srcdoc = SdText;     // HsAttr of an srcdoc: where its document is
            uint8_t srcdoc_raw = 0;      // the raw-text or RCDATA element its document's tag opens or is inside
                                         // (1 + index of SrcdocElements; 255: the reading cannot follow it)
            bool url_field = false;      // a URL or a CSS url(): a field stood at its start and no / ? # since,
                                         // so the field may still be writing the scheme
            bool css_field = false;      // HsCss: a field may stand right before (its value could end in u, ur
                                         // or url, which a ( after it makes a url( the reading did not see)
            uint8_t tag_name_cut = TnNone;   // HsTag: the tag's name ran to the end of a run (HtmlTagCut)
            uint8_t js_tail = JtNone;    // HsJs at the end of a run: the token the next run could continue,
            uint8_t js_tail_size = 0;    // its characters (a word's, or 1 or 2 of a + or - run: its parity)
            char js_tail_text[10] = {};
            // HsTag and its attribute states: a start tag of the template's
            // own <script> or <style> (1), which a render's nonce is written
            // into before its >, or one that has a nonce attribute of its
            // own (2), which keeps it; 0 in any other tag
            uint8_t nonce_tag = 0;

            SGCL_API friend bool operator==(const HtmlCtx& a, const HtmlCtx& b) noexcept;
        };

        // The escaping of a field: what the value is turned into in its
        // context (the inner), then for an attribute value its attribute's
        // escaping (the outer)
        enum HtmlEscape : uint8_t {
            HeHtml, HeRcdata, HeNospace, HeName, HeUrlFilter, HeUrlNormal, HeUrlQuery, HeSrcset,
            HeJsValue, HeJsString, HeJsRegexp, HeJsTemplate, HeCssValue, HeCssString, HeNothing, HeAttrHtml,
            HeCssStringPre, HeCssStringQuery, HeSrcdoc, HeTagDigits,
        };
        enum HtmlOuter : uint8_t { HoNone, HoQuoted, HoUnquoted };
        // the trusted kinds of the safe_ functions
        enum HtmlTrust : uint8_t { HtNone, HtHtml, HtUrl, HtAttr, HtJs, HtCss };

        SGCL_INLINE_HOT constexpr uint32_t html_escape_code(uint8_t inner, uint8_t outer, uint8_t trust) noexcept {
            return uint32_t(inner) | uint32_t(outer) << 8 | uint32_t(trust) << 16;
        }

        // A field at a URL's start (or a CSS url()'s) that the template's
        // text follows with a colon ({{ scheme }}://{{ host }}): the field
        // is the whole scheme, and is written only when it is http, https
        // or mailto (#ZgotmplZ otherwise), unless it is a trusted URL
        constexpr uint32_t HtmlSchemeField = uint32_t(1) << 24;

        // A field in a style's code that the template's text follows with
        // (, l( or rl( (bits 25-26: 1, 2, 3): a value ending in url, ur or u
        // where an identifier begins would make a url( of them, whose
        // content the reading took for a value: ZgotmplZ
        constexpr uint32_t HtmlCssParenShift = 25;

        //----------------------------------------------------------------
        // The escapers, each appending to a std::string
        //----------------------------------------------------------------
        SGCL_API void html_hex(std::string& out, uint32_t v, int digits);

        // keep_amp: trusted HTML, whose & begins its own references
        SGCL_API void escape_html_text(std::string& out, std::string_view s, bool keep_amp = false);

        // an unquoted attribute value: also the characters that would end it
        SGCL_API void escape_html_nospace(std::string& out, std::string_view s, bool keep_amp = false);

        inline char html_lower(char c) noexcept {
            return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        }

        // which of (, l(, rl( a style's text begins with (1, 2, 3), or 0
        SGCL_API uint32_t css_paren_kind(std::string_view after) noexcept;

        // whether v ends with the part of url a ( of kind (css_paren_kind)
        // finishes, where an identifier begins (not ...blur before l()
        SGCL_API bool css_url_end(std::string_view v, uint32_t kind) noexcept;

        // the kind of an attribute by its name: what its value holds
        SGCL_API uint8_t html_attr_kind(std::string_view name) noexcept;

        // whether a name the text began could still become srcdoc or
        // srcset, whose values a URL's escaping does not fit: src, srcd,
        // srcdo, srcs, srcse (s and sr are of no kind and refused anyway),
        // after the data- or prefix: html_attr_kind strips. Read in place,
        // nothing made
        SGCL_API bool html_special_prefix(std::string_view name) noexcept;

        // the names whose value is no plain text although they are of none
        // of the kinds above: Go's contentTypeUnsafe (attr.go). A <script>'s
        // first type decides whether it runs, a <meta>'s content may refresh
        // to a URL, a form's method and enctype change what is sent, and so
        // on; from data, such a name is refused. accept-charset and
        // http-equiv hold a -, which no name from data alone may; a field
        // after the template's http- or accept- is refused by
        // html_dash_name, which lets a field finish only data- and aria-
        SGCL_API bool html_name_unsafe(std::string_view n) noexcept;

        // an attribute's name from data: ASCII letters and digits, a name
        // of no special kind and none of the unsafe ones; lowercased
        SGCL_API void filter_html_name(std::string& out, std::string_view s);

        // A name the template's text began, ending with -: whether a field
        // may finish it. Only a data- or an aria- name, in any case (the
        // owner's decision, P5 review E): the filtered data cannot make
        // either of a special kind, while after another prefix it could
        // make a name that is no plain text — http-equiv (a refresh, a
        // policy of the page's) and accept-charset among Go's unsafe ones,
        // and the names script frameworks read as code (htmx's hx-on,
        // Alpine's x-init, Vue's v-html). The one place that says which
        // prefixes a field may finish
        SGCL_API uint8_t html_dash_name(std::string_view name) noexcept;

        // a URL whose scheme is not http, https or mailto: #ZgotmplZ
        SGCL_API bool url_scheme_allowed(std::string_view s) noexcept;

        // a field that is a URL's whole scheme (HtmlSchemeField): http,
        // https or mailto, in any case
        SGCL_API bool url_scheme_whole(std::string_view s) noexcept;

        inline bool html_is_hex(char c) noexcept {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        }

        // a code point as UTF-8
        SGCL_API void html_utf8(std::string& out, char32_t cp);

        // percent-encoding made valid: what a URL may hold is kept, a %
        // that begins an escape kept, the rest encoded
        SGCL_API void normalize_url(std::string& out, std::string_view s);

        // a part of a query: everything but the unreserved encoded
        SGCL_API void escape_url_query(std::string& out, std::string_view s);

        inline bool html_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
        }

        // the candidates of a srcset, each URL filtered and normalized, each
        // descriptor of letters, digits and dots only
        SGCL_API void filter_srcset(std::string& out, std::string_view s, bool trusted);

        // the code point at i of UTF-8 text (a bad byte U+FFFD, its length 1)
        SGCL_API char32_t html_decode(std::string_view s, size_t i, size_t& len) noexcept;

        // inside a JavaScript string, regular expression or template literal
        SGCL_API void escape_js_string(std::string& out, std::string_view s, uint8_t kind);

        // a JSON string, as a JavaScript value
        SGCL_API void json_string(std::string& out, std::string_view s);

        // a double as Go's JSON writes it: the shortest digits, an
        // exponent below 1e-6 and from 1e21
        SGCL_API void json_number(std::string& out, double d);

        // A value as JSON. A list or an object is a level of ValueStep, as
        // in value::write: past MaxValueDepth levels, where it is one of
        // its own ancestors (a value put inside itself, under any number of
        // names), or where the stack the thread has left is under the
        // library's reserve (DESIGN 1625), it is null, so a ring is cut
        // where it closes and its breadth is never walked. Past `most` bytes it stops (a bounded
        // render's room, stencil_escape_room): what it made is longer than
        // the page may be, and a value of shared parts is never walked whole
        SGCL_API void json_value(std::string& out, const value& v, size_t most = size_t(-1));

        // a value in a script's expression: JSON, padded with spaces where
        // it could run into the tokens around it
        SGCL_API void escape_js_value(std::string& out, const value& v, size_t most = size_t(-1));

        inline bool css_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
        }

        // inside a CSS string or url(): \hex escapes, a space after one
        // where the next character could be read as part of it
        SGCL_API void escape_css_string(std::string& out, std::string_view s);

        // a CSS value: its escapes decoded, kept only when it holds nothing
        // that could leave the value (a quote, a bracket, a semicolon, a
        // slash, a backslash, an at, --) and no expression() or
        // -moz-binding: Go's cssValueFilter. A backslash left in the value
        // would escape the template's next character (red\\ before the
        // template's } makes the brace part of a name), and a * at its start
        // would open a comment after the template's / (calc(1px/{{ x }})),
        // which Go lets through
        SGCL_API void filter_css_value(std::string& out, std::string_view s);

        // the text of trusted HTML without its tags, comments and the
        // content of its scripts and styles: what an attribute may hold of it
        SGCL_API std::string strip_html_tags(std::string_view s);

        //----------------------------------------------------------------
        // Writing a value in its context
        //----------------------------------------------------------------
        // The value's text as stencil writes it; false, and nothing made,
        // where it is longer than `most` (a bounded render's room)
        SGCL_API bool html_value_text(std::string& text, const value& v, const format_spec& spec,
                                    std::string_view nested, size_t most = size_t(-1));

        // A field whose value's text was too long to be made in a bounded
        // render: one byte more than the room counted (format_sink writes
        // what fits, counts the rest), so the walk reports max_output
        inline void html_past_room(format_sink& out, size_t most) noexcept {
            out.fill(' ', most + 1);
        }

        // Whether the escaping of a field can write less than the value's
        // text: a filter that refuses it (a name, a URL's start, a CSS
        // value, a srcset, a scheme), tags stripped from trusted HTML in an
        // attribute. Everywhere else what is written is at least the text
        SGCL_API bool html_escape_shrinks(uint32_t code) noexcept;

        // The longest value's text a bounded render makes for a field with
        // `most` bytes of room left: the room where what is written is at
        // least the text (a longer text passes it whatever the escaping
        // does), and at least 16 MiB where the escaping could drop it, so a
        // page within the limits is the plain render's but for a refused
        // value's text longer than that (the room's error then)
        SGCL_API size_t html_text_room(uint32_t code, size_t most) noexcept;

        SGCL_API void html_write(format_sink& out, const value& v, const format_spec& spec, std::string_view nested,
                               uint32_t code);

        //----------------------------------------------------------------
        // The reading of the template's text: the context after a run of
        // it, and the text written (comments dropped, a lone < escaped)
        //----------------------------------------------------------------
        struct HtmlScanner {
            HtmlCtx c;
            std::string out;              // what the run writes
            const char* error = nullptr;
            // the name of the attribute being read, and the tag's
            std::string attr_name;
            std::string tag_name;
            bool end_tag = false;
            std::string type_value;       // a <script>'s type, read in its value (decoded)
            bool reading_type = false;    // the type's value began in this run
            // a script's text since its last line break holds nothing but
            // spaces and comments: where --> begins a comment (ECMA-262
            // B.1.1, SingleLineHTMLCloseComment). True at a run's start,
            // where what came before is not seen (js_line_assumed): in an
            // element a --> taken for a comment is dropped from the page,
            // which breaks the line but never leaves the script's text
            // unread; in an attribute's value, whose text is written as it
            // is, such a --> is refused
            bool js_line = true;
            bool js_line_assumed = true;   // js_line holds only for the run's start
            // the last piece a string, a pattern, a CSS string or a url()
            // read ended in a backslash that escapes nothing yet: what
            // follows the run (a field, text after an action) would be the
            // character it escapes (Go's "unfinished escape sequence")
            bool open_escape = false;
            // a run that ends inside an attribute's value: the last
            // characters of the value's text in it as the browser decodes
            // them (at most SplitWindow), for the check of what an action
            // splits (HtmlStencilBuilder::split_token)
            bool ends_in_value = false;
            std::string value_tail;
            static constexpr size_t SplitWindow = 7;   // </script less one: the longest opening split
            // where in out a render's nonce goes: before the > of each start
            // tag of a <script> or a <style> without a nonce of its own
            std::vector<size_t> nonce_at;

            // an attribute's whole name read in a start tag: a nonce of its own
            void name_read() noexcept {
                c.nonce_tag = c.nonce_tag == 1 && same_ci(attr_name, "nonce") ? uint8_t(2) : c.nonce_tag;
            }

            static bool letter(char ch) noexcept {
                return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
            }

            SGCL_API static bool same_ci(std::string_view a, std::string_view b) noexcept;

            SGCL_API static bool js_type(std::string_view t) noexcept;

            // the end tag of the element whose content this is, at s[i]. One
            // whose name the run's end cuts (</script{{ x }}>) is refused:
            // what follows could go on with the name, which then ends nothing
            SGCL_API size_t element_end(std::string_view s, size_t i) noexcept;

            // back in text: nothing of a tag, a value or a script left over
            SGCL_API void to_text() noexcept;

            // a script begins (an element's content, a handler's value): its
            // reading of a slash starts afresh, nothing of the script or
            // handler before it carried over (Go's jsCtxRegexp)
            SGCL_API void enter_element_content();

            // a run of text from the start of the template's piece
            //
            // A script's token the run before this one ended with is taken
            // up where this one begins (ret{{/**/}}urn is return, a
            // -{{/**/}}- is a --), so the slash after it is read as the
            // whole token has it; one of several (branches) that this run's
            // first character would continue is refused in js()
            SGCL_API void run(std::string_view s);

            // one transition; the index after what it consumed
            SGCL_API size_t step(std::string_view s, size_t i);

            SGCL_API size_t text(std::string_view s, size_t i);

            SGCL_API size_t comment(std::string_view s, size_t i);

            SGCL_API size_t rcdata(std::string_view s, size_t i);

            SGCL_API size_t tag(std::string_view s, size_t i);

            // A <script>'s type is read only the first time in its tag, as
            // the browser reads the first of two attributes of one name; a
            // second type is a name of no kind
            SGCL_API void set_attr_kind();

            // The rest of a name that the step before this run began: the
            // text before an action (a comment, a block) or a field. Only
            // tag() reads a name inside a run, and a name it reads to the
            // run's end is the one way here, so what this reads continues a
            // name whose characters this run has not seen. The kind the
            // begun name gave stays (Go's tAttrName); where it was of no
            // special kind, or a <script>'s type, what this reads could
            // make it one (o + nclick, a field's "o" + nload), and the run
            // is refused
            SGCL_API size_t attr_name_run(std::string_view s, size_t i);

            SGCL_API size_t after_name(std::string_view s, size_t i);

            SGCL_API size_t before_value(std::string_view s, size_t i);

            SGCL_API void start_value();

            // A type's value read whole in this run decides whether the
            // script's content is JavaScript; one a field or another block
            // split leaves it JavaScript (the stricter reading). Either way
            // the tag's first type has been read
            SGCL_API void end_value();

            static bool ref_alnum(char ch) noexcept {
                return letter(ch) || (ch >= '0' && ch <= '9');
            }

            // Whether text ends inside what could still become a
            // character reference: an & and then a name of at most 32
            // letters and digits (none at all included), or &# and digits
            SGCL_API static bool open_reference(std::string_view raw) noexcept;

            // Whether a reference left open at the end of this run's text
            // of a value could change what the analysis read (see
            // in_value_or_element): nothing in plain text or a query; in a
            // URL before its query, only while no / ? # or : of this run's
            // text before the & has settled the scheme; everywhere else any
            // (a script, a style, a srcset, an srcdoc: a reference the data
            // finishes is a character of the inner document, which with the
            // text before it can make markup, &excl; a <!--, &Tab; the end
            // of a </title)
            SGCL_API bool reference_matters(std::string_view raw) const noexcept;

            // The text of an attribute value as a browser decodes it, for
            // the analysis (WHATWG HTML 13.2.5.72, the character reference
            // state with an attribute as its return state): a numeric
            // reference of any length, its semicolon optional, 0, a
            // surrogate and past U+10FFFF as U+FFFD and 0x80-0x9F as
            // windows-1252; a named one the longest name of the table the
            // text begins with, where a legacy name without its semicolon
            // (&quot, &amp) stays text before = or a letter or a digit.
            // Linear: a reference reads at most 32 characters (a numeric
            // one its digits). With a limit, it stops once the text holds
            // at least limit bytes, having read only what made them
            SGCL_API static std::string decode_entities(std::string_view s, size_t limit = std::string_view::npos);

            SGCL_API size_t in_value_or_element(std::string_view s, size_t i);

            //------------------------------------------------------------
            // JavaScript, CSS, URLs and plain attribute text
            //------------------------------------------------------------
            static bool ident_char(char ch) noexcept {
                return letter(ch) || (ch >= '0' && ch <= '9') || ch == '_' || ch == '$' || (unsigned char)ch >= 0x80;
            }

            // the context of a slash after the text so far (its last token)
            SGCL_API static uint8_t js_after(std::string_view written) noexcept;

            std::string js_tokens;   // the significant JavaScript text so far, for js_after

            SGCL_API void inner(std::string_view s);

            // one transition over s: what it consumed (nothing, when only
            // the state changed)
            SGCL_API size_t inner_step(std::string_view s);

            // The document of an srcdoc value, as far as a field in it
            // needs: a field may stand only in its text or in an RCDATA
            // element's (textarea, title), where the double escaping keeps
            // it text. Everywhere else (a tag, a comment, a raw-text
            // element) text escaping is not enough, and the field is
            // refused. The states are the WHATWG tokenizer's (13.2.5) that
            // move a document between those places: a tag's name to a
            // space, / or >; its attributes, quotes opening only a value;
            // a comment to --> or --!> (<!--> and <!---> at once); a bogus
            // comment, a DOCTYPE, <? and </ before no letter to the first
            // >; a raw-text or RCDATA element to </ its name and a space,
            // / or >. Where the reading cannot follow the document it
            // stops, refusing every later field of this srcdoc (srcdoc_raw
            // SrcdocLost): what a run's end cuts (a tag's name, <!-, an
            // end tag), a script's <!-- (its escaped text, where </script>
            // may not end it), noscript (raw text or markup, by whether the
            // iframe runs scripts), plaintext (never ends), svg and math
            // (foreign content, where a script's text is markup), select
            // (whose parser ignores a title or a style inside it, and not a
            // script, in browsers that keep the older insertion mode)
            static constexpr std::string_view SrcdocElements[] = {
                "script", "style", "xmp", "iframe", "noembed", "noframes", "textarea", "title",
            };
            static constexpr uint8_t SrcdocRcdata = 7;     // from this index on (1 + index): RCDATA
            static constexpr uint8_t SrcdocLost = 255;
            static constexpr std::string_view SrcdocLostElements[] = {
                "noscript", "plaintext", "svg", "math", "select",
            };

            SGCL_API void srcdoc_lost() noexcept;

            static bool srcdoc_tag_end(char ch) noexcept {
                return html_space(ch) || ch == '/' || ch == '>';
            }

            // s, a piece the run ends with, is the start of what (case
            // aside) — the run cut what follows, which could finish it
            static bool cut_prefix_ci(std::string_view s, std::string_view what) noexcept {
                return s.size() <= what.size() && same_ci(s, what.substr(0, s.size()));
            }

            // the > that ends a tag: the element's content, or text
            SGCL_API void srcdoc_tag_closed() noexcept;

            SGCL_API void srcdoc_text(std::string_view s) noexcept;

            // A character of a URL (or of a CSS string, which may be read as
            // one) moves its part: spaces and controls at its start are not
            // the URL's (the URL parser strips them), ? and # begin its
            // query; and in a URL or a CSS url() (a CSS string never sets
            // url_field), while a field at its start may still be writing
            // the scheme (url_field), a / ? or # ends that and a colon is
            // refused: the field and the text would make the scheme together
            // ({{ s }}x:, a colon from another block). A field the text
            // follows with a colon at once is filtered as the whole scheme
            // where the template is read (HtmlSchemeField)
            SGCL_API bool url_char(char ch) noexcept;

            SGCL_API size_t url(std::string_view s, size_t i);

            // js_after reads only the last token of the text: a word (a
            // keyword is at most ten characters), a run of + or -, or one
            // character. So once the text kept passes 64 characters it is
            // cut to its last 32, an even part of a run of + or - across
            // the cut going with it so that the run keeps its parity: the
            // reading of a slash in constant room, where every character
            // read it again from the start of a long run
            SGCL_API void push_token(char ch);

            // the reading of a slash after the text read so far, kept in
            // the context: worked out where the context is handed on (a
            // transition, the end of the run), not after every character
            SGCL_API void settle_js() noexcept;

            // JavaScript's expression text. A slash is read by the text
            // since the last special character (a quote, a slash, a brace,
            // #) as Go's html/template reads it: # leaves the reading as it
            // was, a brace makes the next slash a pattern. Unlike Go, - and
            // < are tokens like any other: after a - that is no -- and
            // after a <, a slash begins a pattern (a - /re/, a < /re/),
            // where Go kept the reading from before them and took it for a
            // division
            //
            // Where branches before this run ended in different tokens
            // (JtAny), a first character that would continue one of them is
            // refused: which token it makes cannot be told
            // a first character of a run that could continue the token
            // before it: a word's, a + or a -; & (in a value, perhaps a
            // reference that decodes to one)
            static bool js_continues(char ch) noexcept {
                return ident_char(ch) || ch == '+' || ch == '-' || ch == '&' || ch == '.';   // 1 + .5
            }

            // The length of the space of JavaScript beyond ASCII at s[i]
            // (ECMA-262 WhiteSpace: U+00A0, U+1680, U+2000-U+200A, U+202F,
            // U+205F, U+3000, U+FEFF), 0 where there is none: no token, and
            // no end of the start of a line where --> is a comment
            SGCL_API static size_t js_wide_space(std::string_view s, size_t i) noexcept;

            static bool js_wide_break(std::string_view s, size_t i) noexcept {
                return s.substr(i, 3) == "\xE2\x80\xA8" || s.substr(i, 3) == "\xE2\x80\xA9";   // U+2028, U+2029
            }

            SGCL_API size_t js(std::string_view s, size_t i);

            // A < of a script's string, template literal or pattern that the
            // browser's HTML reading of the script could take for markup
            // whatever JavaScript makes of it: </script, which ends the
            // script, and <!-- and <script, which take the tokenizer to the
            // escaped states where </script> may end nothing (Go's escaping
            // of them since 1.21.1); and a < that begins one of them which
            // the run's end cuts, whatever comes after it (a field, the text
            // after an action: "<{{ x }}" with x = !--). Written \x3C, which
            // means the same in a string and in a pattern
            SGCL_API bool literal_markup(std::string_view s, size_t i) const noexcept;

            // A backslash in a string or a pattern at s[i] and what it
            // escapes; the index after them. One the piece ends with is
            // left open (open_escape). One before a < the browser reads as
            // markup (literal_markup) escapes nothing it sees: \< is <, so
            // the pair is written \x3C
            SGCL_API size_t js_escape(std::string_view s, size_t i);

            SGCL_API size_t js_string(std::string_view s, size_t i);

            SGCL_API size_t js_regexp(std::string_view s, size_t i);

            SGCL_API size_t css(std::string_view s, size_t i);

            // A backslash in a CSS string or url() at s[i] and what it
            // escapes; the index after them. One the piece ends with is
            // left open (open_escape)
            SGCL_API size_t css_escape(std::string_view s, size_t i);

            SGCL_API size_t css_string(std::string_view s, size_t i);

            // a url()'s escapes as a string's: \) and \" are text of the
            // URL, not its end (CSS Syntax 4.3.6)
            SGCL_API size_t css_url(std::string_view s, size_t i);
        };

        // The escaping of a field written where ctx is, and the context
        // after it; nullptr error when it may be written there
        SGCL_API uint32_t html_field(HtmlCtx& c, uint8_t trust, const char*& error) noexcept;

        // two contexts where branches meet: equal, or equal but for the
        // part of a URL or the reading of a slash, which become unknown,
        // whether a field may be writing a URL's scheme, whether a tag's
        // name may still go on and whether a style's field stands right
        // before, each taken where either branch has it, and
        // the token a script's text ends with, which becomes any token
        SGCL_API bool html_join(const HtmlCtx& a, const HtmlCtx& b, HtmlCtx& out) noexcept;

        struct HtmlStencilBuilder {
            SGCL_API static uint8_t trust_of(const stencil& s, std::string_view source, const StencilExpr& e) noexcept;

            // What changes the reading of a script's or a style's text where
            // it stands (its own text, an element's or a value's): a
            // comment's opening or end, an HTML-like comment, and in an
            // element the end tag that closes it whatever the text around
            // it is. Each is read within one run; one an action splits is
            // read by neither run
            struct SplitOpenings {
                std::string_view list[8];
                size_t count = 0;
                size_t tags = 8;    // list[tags] on: the HTML tokenizer's, in an element's content
            };

            SGCL_API static SplitOpenings split_openings(const HtmlCtx& c) noexcept;

            // How much of an opening (of list[first] on) text ends with,
            // begun and not finished (ASCII case aside): what comes next
            // could finish it; 0 where none, else the longest such part
            SGCL_API static size_t split_pending(std::string_view text, const SplitOpenings& o, size_t first = 0) noexcept;

            // whether an opening stands across the place `before` in meet
            SGCL_API static bool split_across(std::string_view meet, size_t before, const SplitOpenings& o) noexcept;

            // The decoded first characters of the text steps, each decoded
            // once however many looks reach it (a chain of else ifs that all
            // lead to one step): the reading stays linear
            struct SplitHeads {
                std::vector<std::string> head;
                std::vector<bool> done;
            };

            // The first characters (at most SplitWindow) of the runs of
            // text from step k on, adjacent text steps gathered, decoded
            // as the browser decodes an attribute's text where they are in
            // one; next: the step after them
            SGCL_API static std::string split_after(const stencil& s, std::string_view source, size_t k, bool decode,
                                           SplitHeads& heads, size_t& next);

            // The reason the run of text step pc, whose reading ended in c
            // with tail (its last characters as read), is refused, or
            // nullptr (see rewrite): an opening that begins in its tail and
            // that the text which may follow it on the page finishes — the
            // next runs of text, through the steps of the blocks between
            // (a /{{ if b }}* is a comment where b holds). A field may write
            // nothing (in a comment, a CSS value, a string), so the look
            // goes on past it, but for one in a script's code, which writes
            // a value or a pattern that ends any opening (padded, or begun
            // by a quote or a bracket; a pattern's * is \*). What it writes
            // never finishes a comment's opening (a CSS value beginning with
            // * or holding / is refused), but its letters could finish an
            // end tag (</scr{{ x }}): a field after one begun is refused —
            // after its < alone only in a url(), the one place of a style
            // where a field writes a / as it is (in a script's string,
            // template literal or pattern such a < is written \x3C by
            // literal_markup, and no end tag is looked for there).
            // Bounded: past 64 steps looked at it is refused
            SGCL_API static const char* split_token(const stencil& s, std::string_view source, size_t pc, const HtmlCtx& c,
                                           std::string_view tail, SplitHeads& heads);

            SGCL_API static stencil_error error_at(std::string_view v, size_t offset, const char* why) noexcept;

            // Reads the template's text as HTML and rewrites its program:
            // a field becomes an escaped step, a run of text the text it
            // writes; nullopt or where the HTML stops making sense
            SGCL_API static optional<stencil_error> rewrite(stencil& s, std::string_view source);

            // The template of text read where it lies (the caller's memory,
            // which a fuzzer's tools watch), keep the library's string of
            // the same text the template holds
            template<class H>
            static expected<H, stencil_error> make(std::string_view text, const string& keep,
                                                   const stencil_functions& functions) {
                auto s = make_stencil(text, keep, functions);
                if (!s) {
                    return unexpected<stencil_error>(s.error());
                }
                H h;
                h._stencil = std::move(*s);
                return h;
            }

            // make's template read and rewritten, in the library
            SGCL_API static expected<stencil, stencil_error> make_stencil(std::string_view text, const string& keep,
                                                                          const stencil_functions& functions);
        };

        SGCL_API stencil_functions html_functions(const stencil_functions& base);

        // the six functions every template has and the five safe_ ones
        SGCL_API const stencil_functions& html_builtin_functions();

        SGCL_API stencil_functions html_functions(const stencil_functions& base);
    }

    // The limits of a render of an html template (stencil_options') and a
    // nonce of the page's Content Security Policy. With a nonce, every
    // <script> and <style> start tag the template's own text writes gets
    // nonce="…" before its >, unless it has a nonce attribute of its own,
    // which it keeps; a tag of the data is never touched (the data cannot
    // open one). The nonce is base64 (A-Z a-z 0-9 + / = and the URL form's
    // - _) of 16 to 128 characters, or the render fails. Where the tags are
    // is known when the template is read: the render writes the nonce at
    // those places and looks at nothing else of the page
    struct html_render_options {
        size_t max_output = size_t(16) << 20;      // the bytes of the page: 16 MiB
        uint64_t max_steps = uint64_t(1) << 24;    // the steps walked
        size_t max_depth = 256;                    // the templates called inside one another
        string nonce;                              // empty: none written
    };

    namespace detail {
        // Whether a nonce may be written into a page: html_render_options'
        // rule (16 to 128 characters of base64 or base64url)
        SGCL_API bool html_nonce_valid(std::string_view nonce) noexcept;
    }

    class html_stencil
    : public mixin::renderer<html_stencil> {
    public:
        using families = sgcl::families<family::renderer>;

        html_stencil() = default;

        // A template read from outside the program: the template, or where
        // and why it is not one (as stencil::parse), or where the HTML
        // around a field gives it no safe place
        SGCL_API static expected<html_stencil, stencil_error> parse(const string& source) noexcept;

        SGCL_API static expected<html_stencil, stencil_error> parse(const string& source, const stencil_functions& functions);

        // The template a literal of the program spells: parse's value, or
        // bad_expected_access<stencil_error> (DESIGN 234)
        SGCL_API explicit html_stencil(const string& source);

        SGCL_API explicit html_stencil(const string& source, const stencil_functions& functions);

        // parses(source): from mixin::renderer

        string render(const value& data) const {
            return _stencil.render(data);
        }

        SGCL_API size_t render_to(span<char> buffer, const value& data) const;

        // Within the options' limits, for a template read from outside the
        // program (stencil::render): the page, or which limit it reached
        expected<string, stencil_error> render(const value& data, const stencil_options& options) const {
            return _stencil.render(data, options);
        }

        SGCL_API expected<size_t, stencil_error> render_to(span<char> buffer, const value& data,
                                                  const stencil_options& options) const;

        // Within the options' limits and with their nonce written into the
        // template's own <script> and <style> tags (html_render_options)
        SGCL_API expected<string, stencil_error> render(const value& data, const html_render_options& options) const;

        const string& source() const noexcept {
            return _stencil.source();
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h):
        // the stencil's, which the html_stencil is one word over
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT html_stencil(sgcl::detail::FromWord, const tracked_ptr<detail::StencilState>& w) noexcept
        : _stencil(sgcl::detail::HandleWord::make<stencil>(w)) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::StencilState>& _handle_word() noexcept {
            return sgcl::detail::HandleWord::word(_stencil);
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::StencilState>& _handle_word() const noexcept {
            return sgcl::detail::HandleWord::word(_stencil);
        }

        stencil _stencil;

        friend struct detail::HtmlStencilBuilder;

        static expected<html_stencil, stencil_error> _parse(const string& source, const stencil_functions& functions) {
            return detail::HtmlStencilBuilder::make<html_stencil>(source.as_string_view(), source, functions);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::html_stencil) == 8);
    static_assert(alignof(sgcl::txt::html_stencil) == 8);
}
#endif
// ABI layout end
