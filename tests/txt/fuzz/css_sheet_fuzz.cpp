//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The stylesheet half of txt::css on any text (DESIGN 615). What must hold:
//   - css_tokens: the tokens follow one another and cover the text;
//   - css_stylesheet: a rule's descendants follow it and name it (or a
//     rule inside it) as their parent; to_string read again writes itself;
//   - minify_css: twice is once; the minified sheet reads as the same rules
//     (their kinds, at-rules' names, declarations' names and !important),
//     each rule's prelude, each block of no known grammar and each
//     declaration's value the same tokens (white space and comments aside)
//     but for the documented rewrites: a zero dimension or percentage as the
//     number 0, a colour's hash as its name or a name as its hash, a number
//     without its leading zero (the same value), and the brackets the end of
//     the text left open closed after them; and it holds no more <!--, -->
//     or </style (in any case) than the text did, and none across two of its
//     tokens but those a custom property's value, kept as it is, had (DESIGN
//     660): taking out white space and comments makes none;
//     and it declares an encoding (its first bytes `@charset "…";`) only
//     where the text declared the same name, and keeps a declaration of a
//     name that is a label in form;
//   - inline_css of a small page with the text as its sheet answers a page.
// Built with libFuzzer: tests/fuzz/run.sh tests/txt/fuzz/css_sheet_fuzz.cpp 300
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    using K = txt::css_token_kind;

    // a value's tokens but white space and comments; a bad string or url
    // is kept and compared by its kind (the line feed minify writes after
    // a bad string is white space): a piece holding one is compared too, so
    // a CDO a join makes after it is seen (DESIGN 660)
    bool value_tokens(const string& v, std::vector<txt::css_token>& out) {
        auto t = txt::css_tokens(v, size_t(-1));
        check(t.has_value());
        for (const auto& x : *t) {
            if (x.kind != K::whitespace && x.kind != K::comment) {
                out.push_back(x);
            }
        }
        return true;
    }

    bool numeric(K k) {
        return k == K::number || k == K::percentage || k == K::dimension;
    }

    // a token of the source and the one minify wrote for it
    bool same_token(const txt::css_token& a, const txt::css_token& b) {
        if (a.kind == b.kind) {
            return !numeric(a.kind) || a.number == b.number || (a.number != a.number && b.number != b.number);
        }
        if ((a.kind == K::dimension || a.kind == K::percentage) && b.kind == K::number) {
            return a.number == 0 && b.number == 0;
        }
        return (a.kind == K::hash && b.kind == K::ident) || (a.kind == K::ident && b.kind == K::hash);
    }

    // a piece of the minified sheet reads as the source's piece: the same
    // tokens, white space and comments aside, but for the rewrites, and
    // the closers minify adds for what the end of the text left open (a [,
    // a (, a {) after them
    void same_tokens(const string& x, const string& y) {
        sgcl_fuzz::unmetered oracle;   // the two pieces' tokens, the check's own
        std::vector<txt::css_token> tx, ty;
        if (value_tokens(x, tx) && value_tokens(y, ty)) {
            check(tx.size() <= ty.size());
            for (size_t m = 0; m < tx.size(); ++m) {
                check(same_token(tx[m], ty[m]));
            }
            for (size_t m = tx.size(); m < ty.size(); ++m) {
                check(ty[m].kind == K::close_paren || ty[m].kind == K::close_square || ty[m].kind == K::close_curly);
            }
        }
    }

    // the name a sheet's first bytes declare as its encoding (CSS Syntax 3,
    // 3.2): within its first 1024 bytes exactly `@charset "`, bytes other than
    // `"`, then `";`; the name trimmed of ASCII white space and in lower case,
    // as the Encoding standard's "get an encoding" reads a label; none where
    // the bytes are not that form
    std::optional<std::string> declared_charset(std::string_view s) {
        std::string_view head = "@charset \"";
        if (!s.starts_with(head)) {
            return std::nullopt;
        }
        size_t quote = s.find('"', head.size());
        if (quote == std::string_view::npos || quote + 2 > 1024 || quote + 1 >= s.size() || s[quote + 1] != ';') {
            return std::nullopt;
        }
        std::string_view name = s.substr(head.size(), quote - head.size());
        auto white = [](char c) { return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' '; };
        while (!name.empty() && white(name.front())) {
            name.remove_prefix(1);
        }
        while (!name.empty() && white(name.back())) {
            name.remove_suffix(1);
        }
        std::string lower(name);
        for (char& c : lower) {
            c = char(uint8_t(c - 'A') < 26 ? c + 32 : c);
        }
        return lower;
    }

    // the length of <!--, --> or </style (in any case) at k of a text, 0 for none
    size_t html_marker_at(std::string_view s, size_t k) {
        auto lower = [](char c) { return char(uint8_t(c - 'A') < 26 ? c + 32 : c); };
        std::string_view r = s.substr(k);
        if (r.starts_with("<!--")) {
            return 4;
        }
        if (r.starts_with("-->")) {
            return 3;
        }
        if (r.size() < 7 || r[0] != '<' || r[1] != '/') {
            return 0;
        }
        for (size_t i = 0; i < 5; ++i) {
            if (lower(r[2 + i]) != "style"[i]) {
                return 0;
            }
        }
        return 7;
    }

    // the places of the markers in a text, overlapping ones too
    size_t html_markers(std::string_view s) {
        size_t n = 0;
        for (size_t k = 0; k < s.size(); ++k) {
            n += html_marker_at(s, k) != 0;
        }
        return n;
    }

    // the markers of a text that do not lie inside one of its tokens (a
    // string, a url, a comment, a CDO or CDC): one across two tokens is what
    // joining them made, or the source's own where minify keeps the text as
    // it is (a custom property's value)
    size_t html_markers_across_tokens(const string& text) {
        sgcl_fuzz::unmetered oracle;   // the check's own tokens, not minify's memory
        auto t = txt::css_tokens(text, size_t(-1));
        check(t.has_value());
        std::string_view s = text.as_string_view();
        size_t n = 0;
        size_t at = 0;   // the token holding k
        for (size_t k = 0; k < s.size(); ++k) {
            while ((*t)[at].end <= k) {
                ++at;
            }
            if (size_t len = html_marker_at(s, k)) {
                n += k + len > (*t)[at].end;
            }
        }
        return n;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
    if (size > (size_t(1) << 20)) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(bytes), size);
    string css(text);
    auto tokens = txt::css_tokens(css);
    check(tokens.has_value());
    size_t at = 0;
    for (const auto& t : *tokens) {
        check(t.begin == at && t.end > t.begin);
        at = t.end;
    }
    check(at == size);
    auto sheet = txt::css_stylesheet::parse(css);
    auto rules = sheet.rules();
    size_t top = 0;
    for (size_t k = 0; k < rules.size(); ++k) {
        check(k + rules[k].descendants < rules.size());
        if (rules[k].parent == txt::css_rule::npos) {
            ++top;
        } else {
            check(rules[k].parent < k && k <= rules[k].parent + rules[rules[k].parent].descendants);
        }
    }
    check(top == sheet.size());
    string written = sheet.to_string();
    sgcl_fuzz::output(written.size());
    string again = txt::css_stylesheet::parse(written).to_string();
    check(again == written);
    string small = txt::minify_css(css);
    sgcl_fuzz::output(small.size());
    check(txt::minify_css(small) == small);
    check(html_markers(small.as_string_view()) <= html_markers(text));
    {
        // it declares no encoding the text did not declare, by name; and where the text
        // declares a name that is a label in form (no white space, /, *, \ or " inside),
        // the minified sheet declares the same
        auto now = declared_charset(small.as_string_view());
        auto was = declared_charset(text);
        check(!now || now == was);
        if (was && was->find_first_of(" \t\n\f\r/*\\\"") == std::string::npos) {
            check(now == was);
        }
    }
    auto b = txt::css_stylesheet::parse(small);
    check(b.rules().size() == rules.size());
    size_t kept_across = 0;   // the markers across tokens of the custom properties' values, kept as they are
    for (size_t k = 0; k < rules.size(); ++k) {
        const auto& x = rules[k];
        const auto& y = b.rules()[k];
        check(x.kind == y.kind && x.name == y.name && x.declarations.size() == y.declarations.size());
        same_tokens(x.prelude, y.prelude);
        same_tokens(x.block, y.block);
        for (size_t d = 0; d < x.declarations.size(); ++d) {
            check(x.declarations[d].name == y.declarations[d].name);
            check(x.declarations[d].important == y.declarations[d].important);
            same_tokens(x.declarations[d].value, y.declarations[d].value);
            if (x.declarations[d].name.as_string_view().starts_with("--")) {
                kept_across += html_markers_across_tokens(x.declarations[d].value);
            }
        }
    }
    // a marker across tokens of the minified sheet is one a custom property's
    // value had; minify makes none (where the count alone would let one through
    // for each marker of a dropped comment)
    check(html_markers_across_tokens(small) <= kept_across);
    if (size <= 4096) {
        string page = txt::inline_css(string("<p class=a id=b><a href=x>t</a></p><div><span>u</span></div>"), css);
        sgcl_fuzz::output(page.size());
        check(!page.empty());
    }
    return 0;
}
