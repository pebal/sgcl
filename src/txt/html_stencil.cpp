//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/html_stencil.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/byte_class.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/stencil.h>
#include <src/txt/stencil_state.h>
#include <src/txt/html_stencil_link.h>
#include <src/txt/detail/html_entities.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        bool operator==(const HtmlCtx& a, const HtmlCtx& b) noexcept {
            if (a.state != b.state || a.delim != b.delim || a.url != b.url || a.js != b.js || a.attr != b.attr
                || a.element != b.element || a.braces != b.braces || a.script_js != b.script_js
                || a.type_read != b.type_read || a.name_dash != b.name_dash || a.name_src != b.name_src
                || a.srcdoc != b.srcdoc || a.srcdoc_raw != b.srcdoc_raw || a.url_field != b.url_field
                || a.tag_name_cut != b.tag_name_cut || a.css_field != b.css_field || a.js_tail != b.js_tail
                || a.js_tail_size != b.js_tail_size || a.nonce_tag != b.nonce_tag) {
                return false;
            }
            for (uint8_t i = 0; i < a.js_tail_size && i < 10; ++i) {
                if (a.js_tail_text[i] != b.js_tail_text[i]) {
                    return false;
                }
            }
            for (uint8_t i = 0; i < a.braces && i < 8; ++i) {
                if (a.depth[i] != b.depth[i]) {
                    return false;
                }
            }
            return true;
        }

        void html_hex(std::string& out, uint32_t v, int digits) {
            static constexpr char hex[] = "0123456789abcdef";
            for (int k = digits - 1; k >= 0; --k) {
                out.push_back(hex[(v >> (4 * k)) & 15]);
            }
        }

        // The runs between the bytes of `specials` in one append each, found
        // sixteen bytes a step through the class's nibble tables; each
        // special to escape(byte)
        template<class Escape>
        SGCL_ALWAYS_INLINE void escape_runs(std::string& out, std::string_view s, const sgcl::detail::ByteClass& specials,
                                            Escape escape) {
            const char* p = s.data();
            const char* const end = p + s.size();
            for (;;) {
                const char* q = sgcl::detail::text_simd::find_in_class(p, end, specials);
                out.append(p, size_t(q - p));
                if (q == end) {
                    return;
                }
                escape(*q);
                p = q + 1;
            }
        }

        constexpr sgcl::detail::ByteClass HtmlTextSpecials = sgcl::detail::byte_class("\0\"&'+<>");
        constexpr sgcl::detail::ByteClass HtmlNospaceSpecials = sgcl::detail::byte_class("\0\t\n\v\f\r \"&'+<=>`");
        static_assert(HtmlTextSpecials.exact && HtmlNospaceSpecials.exact);

        void escape_html_text(std::string& out, std::string_view s, bool keep_amp) {
            escape_runs(out, s, HtmlTextSpecials, [&](char c) {
                switch (c) {
                    case '\0': out.append("\xEF\xBF\xBD"); break;
                    case '"': out.append("&#34;"); break;
                    case '&': out.append(keep_amp ? "&" : "&amp;"); break;
                    case '\'': out.append("&#39;"); break;
                    case '+': out.append("&#43;"); break;
                    case '<': out.append("&lt;"); break;
                    default: out.append("&gt;"); break;
                }
            });
        }

        void escape_html_nospace(std::string& out, std::string_view s, bool keep_amp) {
            if (s.empty() && !keep_amp) {
                out.append("ZgotmplZ");
                return;
            }
            escape_runs(out, s, HtmlNospaceSpecials, [&](char c) {
                if (c == '&' && keep_amp) {
                    out.push_back(c);
                    return;
                }
                switch (c) {
                    case '\0': out.append("&#xfffd;"); break;
                    case '\t': out.append("&#9;"); break;
                    case '\n': out.append("&#10;"); break;
                    case '\v': out.append("&#11;"); break;
                    case '\f': out.append("&#12;"); break;
                    case '\r': out.append("&#13;"); break;
                    case ' ': out.append("&#32;"); break;
                    case '"': out.append("&#34;"); break;
                    case '&': out.append("&amp;"); break;
                    case '\'': out.append("&#39;"); break;
                    case '+': out.append("&#43;"); break;
                    case '<': out.append("&lt;"); break;
                    case '=': out.append("&#61;"); break;
                    case '>': out.append("&gt;"); break;
                    default: out.append("&#96;"); break;   // '`'
                }
            });
        }

        uint32_t css_paren_kind(std::string_view after) noexcept {
            char a = after.size() > 0 ? html_lower(after[0]) : 0;
            char b = after.size() > 1 ? html_lower(after[1]) : 0;
            char c = after.size() > 2 ? html_lower(after[2]) : 0;
            return a == '(' ? 1 : (a == 'l' && b == '(') ? 2 : (a == 'r' && b == 'l' && c == '(') ? 3 : 0;
        }

        bool css_url_end(std::string_view v, uint32_t kind) noexcept {
            std::string_view part = std::string_view("url").substr(0, 4 - kind);
            if (v.size() < part.size()) {
                return false;
            }
            for (size_t i = 0; i < part.size(); ++i) {
                if (html_lower(v[v.size() - part.size() + i]) != part[i]) {
                    return false;
                }
            }
            if (v.size() == part.size()) {
                return true;
            }
            char p = v[v.size() - part.size() - 1];
            bool ident = (p >= 'a' && p <= 'z') || (p >= 'A' && p <= 'Z') || (p >= '0' && p <= '9') || p == '_'
                || p == '$' || (unsigned char)p >= 0x80;
            return !ident;
        }

        bool html_name_unsafe(std::string_view n) noexcept {
            static constexpr std::string_view unsafe[] = {
                "async", "challenge", "charset", "content", "crossorigin", "defer", "enctype", "form",
                "formenctype", "formmethod", "formnovalidate", "keytype", "language", "method", "novalidate",
                "pattern", "rel", "sandbox", "type", "value",
            };
            for (std::string_view u : unsafe) {
                if (n == u) {
                    return true;
                }
            }
            return false;
        }

        void filter_html_name(std::string& out, std::string_view s) {
            std::string n;
            for (char c : s) {
                char l = html_lower(c);
                if (!((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9'))) {
                    out.append("ZgotmplZ");
                    return;
                }
                n.push_back(l);
            }
            if (n.empty() || html_attr_kind(n) != HaNone || html_name_unsafe(n)) {
                out.append("ZgotmplZ");
                return;
            }
            out.append(n);
        }

        bool url_scheme_allowed(std::string_view s) noexcept {
            size_t colon = s.find(':');
            if (colon == std::string_view::npos || s.substr(0, colon).find('/') != std::string_view::npos) {
                return true;
            }
            std::string p;
            for (char c : s.substr(0, colon)) {
                p.push_back(html_lower(c));
            }
            return p == "http" || p == "https" || p == "mailto";
        }

        bool url_scheme_whole(std::string_view s) noexcept {
            if (s.size() < 4 || s.size() > 6) {
                return false;
            }
            char l[6];
            for (size_t i = 0; i < s.size(); ++i) {
                l[i] = html_lower(s[i]);
            }
            std::string_view p(l, s.size());
            return p == "http" || p == "https" || p == "mailto";
        }

        void normalize_url(std::string& out, std::string_view s) {
            for (size_t i = 0; i < s.size(); ++i) {
                unsigned char c = (unsigned char)s[i];
                bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
                if (!keep) {
                    switch (c) {
                        case '-': case '.': case '_': case '~': case '!': case '#': case '$': case '&': case '*':
                        case '+': case ',': case '/': case ':': case ';': case '=': case '?': case '@': case '[':
                        case ']':
                            keep = true;
                            break;
                        case '%':
                            keep = i + 2 < s.size() && html_is_hex(s[i + 1]) && html_is_hex(s[i + 2]);
                            break;
                        default:
                            break;
                    }
                }
                if (keep) {
                    out.push_back(char(c));
                } else {
                    out.push_back('%');
                    html_hex(out, c, 2);
                }
            }
        }

        void escape_url_query(std::string& out, std::string_view s) {
            for (unsigned char c : s) {
                bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'
                    || c == '.' || c == '_' || c == '~';
                if (keep) {
                    out.push_back(char(c));
                } else {
                    out.push_back('%');
                    html_hex(out, c, 2);
                }
            }
        }

        void filter_srcset(std::string& out, std::string_view s, bool trusted) {
            if (trusted) {
                // a trusted URL: one candidate, normalized, its commas
                // encoded so that they cannot begin another (Go's %2c)
                std::string u;
                normalize_url(u, s);
                for (char c : u) {
                    if (c == ',') {
                        out.append("%2c");
                    } else {
                        out.push_back(c);
                    }
                }
                return;
            }
            size_t b = 0;
            while (true) {
                size_t e = s.find(',', b);
                std::string_view cand = s.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b);
                size_t i = 0;
                while (i < cand.size() && html_space(cand[i])) {
                    ++i;
                }
                size_t u = i;
                while (i < cand.size() && !html_space(cand[i])) {
                    ++i;
                }
                std::string_view url = cand.substr(u, i - u), rest = cand.substr(i);
                bool ok = trusted || url_scheme_allowed(url);
                for (char c : rest) {
                    if (!(html_space(c) || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                          || c == '.')) {
                        ok = false;
                    }
                }
                if (ok) {
                    out.append(cand.substr(0, u));
                    normalize_url(out, url);
                    out.append(rest);
                } else {
                    out.append("#ZgotmplZ");
                }
                if (e == std::string_view::npos) {
                    break;
                }
                out.push_back(',');
                b = e + 1;
            }
        }

        char32_t html_decode(std::string_view s, size_t i, size_t& len) noexcept {
            unsigned char c = (unsigned char)s[i];
            if (c < 0x80) {
                len = 1;
                return c;
            }
            int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            if (n == 1 || i + size_t(n) > s.size()) {
                len = 1;
                return 0xFFFD;
            }
            char32_t v = c & (0x7F >> n);
            for (int k = 1; k < n; ++k) {
                unsigned char d = (unsigned char)s[i + k];
                if ((d & 0xC0) != 0x80) {
                    len = 1;
                    return 0xFFFD;
                }
                v = v << 6 | (d & 0x3F);
            }
            len = size_t(n);
            return v;
        }

        void escape_js_string(std::string& out, std::string_view s, uint8_t kind) {
            if (kind == HeJsRegexp && s.empty()) {
                out.append("(?:)");   // an empty pattern would make a comment of //
                return;
            }
            for (size_t i = 0; i < s.size();) {
                size_t len;
                char32_t c = html_decode(s, i, len);
                if (c == 0x2028 || c == 0x2029) {
                    out.append(c == 0x2028 ? "\\u2028" : "\\u2029");
                    i += len;
                    continue;
                }
                if (c >= 0x80) {
                    out.append(s.substr(i, len));
                    i += len;
                    continue;
                }
                i += len;
                switch (c) {
                    case '\t': out.append("\\t"); continue;
                    case '\n': out.append("\\n"); continue;
                    case '\f': out.append("\\f"); continue;
                    case '\r': out.append("\\r"); continue;
                    case '"': case '&': case '\'': case '+': case '<': case '>':
                        out.append("\\u00");
                        html_hex(out, uint32_t(c), 2);
                        continue;
                    case '`':
                        if (kind == HeJsRegexp) {
                            out.push_back('`');
                        } else {
                            out.append("\\u0060");
                        }
                        continue;
                    case '/': out.append("\\/"); continue;
                    case '\\': out.append("\\\\"); continue;
                    default: break;
                }
                if (c < 0x20) {
                    out.append("\\u00");
                    html_hex(out, uint32_t(c), 2);
                    continue;
                }
                if (kind == HeJsRegexp) {
                    switch (c) {
                        case '$': case '(': case ')': case '*': case '-': case '.': case '?': case '[': case ']':
                        case '^': case '{': case '|': case '}':
                            out.push_back('\\');
                            out.push_back(char(c));
                            continue;
                        default: break;
                    }
                }
                if (kind == HeJsTemplate && (c == '$' || c == '{' || c == '}')) {
                    out.append("\\u00");
                    html_hex(out, uint32_t(c), 2);
                    continue;
                }
                out.push_back(char(c));
            }
        }

        void json_string(std::string& out, std::string_view s) {
            out.push_back('"');
            for (size_t i = 0; i < s.size();) {
                size_t len;
                char32_t c = html_decode(s, i, len);
                bool bad = c == 0xFFFD && !(len == 3 && s.substr(i, 3) == "\xEF\xBF\xBD");
                if (bad) {
                    out.append("\\ufffd");
                    i += len;
                    continue;
                }
                if (c == 0x2028 || c == 0x2029) {
                    out.append(c == 0x2028 ? "\\u2028" : "\\u2029");
                    i += len;
                    continue;
                }
                if (c >= 0x80) {
                    out.append(s.substr(i, len));
                    i += len;
                    continue;
                }
                i += len;
                switch (c) {
                    case '"': out.append("\\\""); continue;
                    case '\\': out.append("\\\\"); continue;
                    case '\b': out.append("\\b"); continue;
                    case '\f': out.append("\\f"); continue;
                    case '\n': out.append("\\n"); continue;
                    case '\r': out.append("\\r"); continue;
                    case '\t': out.append("\\t"); continue;
                    case '<': case '>': case '&':
                        out.append("\\u00");
                        html_hex(out, uint32_t(c), 2);
                        continue;
                    default: break;
                }
                if (c < 0x20) {
                    out.append("\\u00");
                    html_hex(out, uint32_t(c), 2);
                    continue;
                }
                out.push_back(char(c));
            }
            out.push_back('"');
        }

        void json_number(std::string& out, double d) {
            if (!std::isfinite(d)) {
                out.append("null");
                return;
            }
            char buf[64];
            double a = std::fabs(d);
            std::to_chars_result r;
            if (a != 0 && (a < 1e-6 || a >= 1e21)) {
                r = std::to_chars(buf, buf + sizeof buf, d, std::chars_format::scientific);
                std::string t(buf, r.ptr);
                size_t e = t.find('e');
                // e-07 -> e-7
                if (e != std::string::npos && e + 2 < t.size() && t[e + 2] == '0') {
                    t.erase(e + 2, 1);
                }
                out.append(t);
                return;
            }
            r = std::to_chars(buf, buf + sizeof buf, d, std::chars_format::fixed);
            out.append(buf, r.ptr);
        }

        void json_value(std::string& out, const value& v, size_t most) {
            switch (v.kind()) {
                case value_kind::none: out.append("null"); return;
                case value_kind::boolean: out.append(v.truthy() ? "true" : "false"); return;
                case value_kind::integer: {
                    char buf[24];
                    auto r = std::to_chars(buf, buf + sizeof buf, *ValueReach::integer_of(v));
                    out.append(buf, r.ptr);
                    return;
                }
                case value_kind::real: json_number(out, *ValueReach::real_of(v)); return;
                case value_kind::text: json_string(out, v.text()->as_string_view()); return;
                case value_kind::list: {
                    const ValueList* l = ValueReach::list_of(v);
                    if (!l) {
                        out.append("[]");
                        return;
                    }
                    ValueStep step(l);
                    if (!step) {
                        out.append("null");
                        return;
                    }
                    out.push_back('[');
                    for (size_t i = 0; i < l->items.size() && out.size() <= most; ++i) {
                        if (i) {
                            out.push_back(',');
                        }
                        // rules-lint: ok MaxValueDepth (64) levels: ValueStep counts each list and mapping and writes null past them or inside itself
                        json_value(out, l->items[i], most);
                    }
                    out.push_back(']');
                    return;
                }
                default: {
                    const ValueObject* o = ValueReach::object_of(v);
                    if (!o) {
                        out.append("{}");
                        return;
                    }
                    ValueStep step(o);
                    if (!step) {
                        out.append("null");
                        return;
                    }
                    out.push_back('{');
                    bool first = true;
                    for (const auto& f : o->fields) {
                        if (out.size() > most) {
                            break;
                        }
                        if (!first) {
                            out.push_back(',');
                        }
                        first = false;
                        json_string(out, f.first.as_string_view());
                        out.push_back(':');
                        // rules-lint: ok MaxValueDepth (64) levels: ValueStep counts each list and mapping and writes null past them or inside itself
                        json_value(out, f.second, most);
                    }
                    out.push_back('}');
                    return;
                }
            }
        }

        void escape_js_value(std::string& out, const value& v, size_t most) {
            std::string j;
            json_value(j, v, most);
            bool pad = !j.empty() && j[0] != '"' && j[0] != '[' && j[0] != '{';
            if (pad) {
                out.push_back(' ');
            }
            out.append(j);
            if (pad) {
                out.push_back(' ');
            }
        }

        void escape_css_string(std::string& out, std::string_view s) {
            for (size_t i = 0; i < s.size(); ++i) {
                char c = s[i];
                const char* rep = nullptr;
                switch (c) {
                    case '\0': rep = "\\0"; break;
                    case '\t': rep = "\\9"; break;
                    case '\n': rep = "\\a"; break;
                    case '\f': rep = "\\c"; break;
                    case '\r': rep = "\\d"; break;
                    case '"': rep = "\\22"; break;
                    case '&': rep = "\\26"; break;
                    case '\'': rep = "\\27"; break;
                    case '(': rep = "\\28"; break;
                    case ')': rep = "\\29"; break;
                    case '+': rep = "\\2b"; break;
                    case '/': rep = "\\2f"; break;
                    case ':': rep = "\\3a"; break;
                    case ';': rep = "\\3b"; break;
                    case '<': rep = "\\3c"; break;
                    case '>': rep = "\\3e"; break;
                    case '\\': out.append("\\\\"); continue;
                    case '{': rep = "\\7b"; break;
                    case '}': rep = "\\7d"; break;
                    default: break;
                }
                if (!rep) {
                    out.push_back(c);
                    continue;
                }
                out.append(rep);
                if (i + 1 == s.size() || html_is_hex(s[i + 1]) || css_space(s[i + 1])) {
                    out.push_back(' ');
                }
            }
        }

        void filter_css_value(std::string& out, std::string_view s) {
            std::string d;
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] != '\\') {
                    d.push_back(s[i]);
                    continue;
                }
                size_t j = i + 1;
                uint32_t cp = 0;
                int n = 0;
                while (j < s.size() && n < 6 && html_is_hex(s[j])) {
                    char h = s[j];
                    cp = cp * 16 + uint32_t(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
                    ++j;
                    ++n;
                }
                if (n == 0) {
                    if (j < s.size()) {
                        d.push_back(s[j]);
                        i = j;
                    } else {
                        i = j - 1;
                    }
                    continue;
                }
                if (j < s.size() && css_space(s[j])) {
                    ++j;
                }
                if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                    cp = 0xFFFD;
                }
                html_utf8(d, cp);
                i = j - 1;
            }
            if (!d.empty() && d[0] == '*') {
                out.append("ZgotmplZ");
                return;
            }
            std::string letters;
            for (size_t k = 0; k < d.size(); ++k) {
                char c = d[k];
                switch (c) {
                    case '\0': case '"': case '\'': case '(': case ')': case '/': case ';': case '<': case '>':
                    case '@': case '[': case '\\': case ']': case '`': case '{': case '}':
                        out.append("ZgotmplZ");
                        return;
                    case '-':
                        if (k > 0 && d[k - 1] == '-') {   // <!-- and --> hold one
                            out.append("ZgotmplZ");
                            return;
                        }
                        break;
                    default: break;
                }
                char l = html_lower(c);
                if (l >= 'a' && l <= 'z') {
                    letters.push_back(l);
                }
            }
            if (letters.find("expression") != std::string::npos || letters.find("mozbinding") != std::string::npos) {
                out.append("ZgotmplZ");
                return;
            }
            out.append(d);
        }

        std::string strip_html_tags(std::string_view s) {
            std::string out;
            size_t i = 0;
            auto letter = [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); };
            while (i < s.size()) {
                char ch = s[i];
                if (ch != '<') {
                    out.push_back(ch);
                    ++i;
                    continue;
                }
                if (s.substr(i, 4) == "<!--") {
                    size_t e = s.find("-->", i + 4);
                    i = e == std::string_view::npos ? s.size() : e + 3;
                    continue;
                }
                bool end = i + 1 < s.size() && s[i + 1] == '/';
                size_t b = i + (end ? 2 : 1);
                if (b >= s.size() || !letter(s[b])) {
                    out.push_back(ch);
                    ++i;
                    continue;
                }
                size_t j = b;
                while (j < s.size() && (letter(s[j]) || (s[j] >= '0' && s[j] <= '9') || s[j] == '-' || s[j] == ':')) {
                    ++j;
                }
                std::string name;
                for (size_t k = b; k < j; ++k) {
                    name.push_back(html_lower(s[k]));
                }
                // to the tag's end, past quoted values
                char quote = 0;
                while (j < s.size() && (quote || s[j] != '>')) {
                    if (quote ? s[j] == quote : (s[j] == '"' || s[j] == '\'')) {
                        quote = quote ? 0 : s[j];
                    }
                    ++j;
                }
                i = j < s.size() ? j + 1 : s.size();
                if (!end && (name == "script" || name == "style")) {
                    std::string close = "</" + name;
                    size_t k = i;
                    while (k < s.size()) {
                        if (s[k] == '<' && k + close.size() <= s.size()) {
                            bool same = true;
                            for (size_t m = 0; m < close.size() && same; ++m) {
                                same = html_lower(s[k + m]) == close[m];
                            }
                            if (same) {
                                break;
                            }
                        }
                        ++k;
                    }
                    i = k;
                }
            }
            return out;
        }

        bool html_value_text(std::string& text, const value& v, const format_spec& spec,
                                    std::string_view nested, size_t most) {
            if (v.kind() == value_kind::none) {
                return true;
            }
            char room[256];
            format_sink first(room, sizeof room);
            v.write(first, spec, nested);
            if (first.size() > most) {
                return false;
            }
            if (first.size() <= sizeof room) {
                text.assign(room, first.size());
                return true;
            }
            text.resize(first.size());
            format_sink again(text.data(), text.size());
            v.write(again, spec, nested);
            text.resize(again.size() < text.size() ? again.size() : text.size());
            return true;
        }

        bool html_escape_shrinks(uint32_t code) noexcept {
            uint8_t inner = uint8_t(code), trust = uint8_t(code >> 16);
            if (code & HtmlSchemeField) {
                return true;
            }
            switch (inner) {
                case HeName: case HeTagDigits: case HeUrlFilter: case HeCssValue: case HeCssString: case HeSrcset:
                    return true;
                case HeNospace: case HeAttrHtml:
                    return trust == HtHtml;
                default:
                    return false;
            }
        }

        void html_write(format_sink& out, const value& v, const format_spec& spec, std::string_view nested,
                               uint32_t code) {
            uint8_t inner = uint8_t(code), outer = uint8_t(code >> 8), trust = uint8_t(code >> 16);
            std::string text, done;
            if (inner == HeNothing) {
                return;
            }
            const size_t most = stencil_escape_room;   // -1 but in a bounded render
            if (inner == HeJsValue) {
                if (trust == HtJs) {   // trusted JavaScript: only where an expression is
                    if (!html_value_text(done, v, spec, nested, most)) {
                        html_past_room(out, most);
                        return;
                    }
                } else {
                    escape_js_value(done, v, most);   // past the room a prefix: the page is longer anyway
                }
            } else {
                if (!html_value_text(text, v, spec, nested, html_text_room(code, most))) {
                    html_past_room(out, most);
                    return;
                }
                if ((code & HtmlSchemeField) && trust != HtUrl && !url_scheme_whole(text)) {
                    text = "#ZgotmplZ";   // the scheme the template's colon follows: none but these three
                }
                switch (inner) {
                    case HeHtml:
                        if (trust == HtHtml) {   // trusted HTML: only in text (html_field passes it nowhere else)
                            done = text;
                        } else {
                            escape_html_text(done, text);
                        }
                        break;
                    case HeRcdata:
                        escape_html_text(done, text, trust == HtHtml);   // trusted HTML keeps its references
                        break;
                    case HeNospace:
                        if (trust == HtHtml && !text.empty()) {
                            escape_html_nospace(done, strip_html_tags(text), true);
                        } else if (trust == HtHtml) {
                            done = "ZgotmplZ";
                        } else {
                            escape_html_nospace(done, text);
                        }
                        break;
                    case HeSrcdoc:
                        // text of the srcdoc's document, escaped once for it
                        // here and once more as the attribute's value (the
                        // outer escaping): data that is itself escaped
                        // (&lt;script&gt;) stays text in the iframe; trusted
                        // HTML is the document's markup
                        if (trust == HtHtml) {
                            done = text;
                        } else {
                            escape_html_text(done, text);
                        }
                        break;
                    case HeAttrHtml:
                        if (trust == HtHtml) {
                            escape_html_text(done, strip_html_tags(text), true);
                        } else {
                            escape_html_text(done, text);
                        }
                        break;
                    case HeName:
                        if (trust == HtAttr) {
                            done = text;
                        } else {
                            filter_html_name(done, text);
                        }
                        break;
                    case HeTagDigits: {
                        // what finishes a tag's name: digits only (DESIGN 543)
                        bool digits = true;
                        for (char ch : text) {
                            digits = digits && ch >= '0' && ch <= '9';
                        }
                        done = trust == HtAttr || digits ? text : std::string("ZgotmplZ");
                        break;
                    }
                    case HeUrlFilter:
                        if (trust != HtUrl && !url_scheme_allowed(text)) {
                            done = "#ZgotmplZ";
                        } else {
                            normalize_url(done, text);
                        }
                        break;
                    case HeUrlNormal: normalize_url(done, text); break;
                    case HeUrlQuery:
                        if (trust == HtUrl) {
                            normalize_url(done, text);   // a trusted URL keeps its own structure
                        } else {
                            escape_url_query(done, text);
                        }
                        break;
                    case HeSrcset: filter_srcset(done, text, trust == HtUrl); break;
                    case HeJsString: case HeJsRegexp: case HeJsTemplate:
                        escape_js_string(done, text, inner);
                        break;
                    case HeCssValue:
                        if (trust == HtCss) {
                            done = text;
                        } else {
                            filter_css_value(done, text);
                            uint32_t paren = (code >> HtmlCssParenShift) & 3;
                            if (paren && css_url_end(done, paren)) {
                                done = "ZgotmplZ";   // {{ x }}( with x = url
                            }
                        }
                        break;
                    case HeCssString:
                        // a CSS string may be read as a URL (@import, url()): filtered as one
                        // at its start, its query escaped as one
                        if (trust != HtUrl && !url_scheme_allowed(text)) {
                            done = "#ZgotmplZ";
                        } else {
                            escape_css_string(done, text);
                        }
                        break;
                    case HeCssStringPre: escape_css_string(done, text); break;
                    case HeCssStringQuery: {
                        std::string q;
                        escape_url_query(q, text);
                        escape_css_string(done, q);
                        break;
                    }
                    default: break;
                }
            }
            // what was made is written as it is, past the room or not: the
            // walk measures it (the escaping only lengthens the text, so
            // what it holds is bounded by the room above)
            if (outer == HoQuoted) {
                std::string a;
                escape_html_text(a, done);
                out.put(a.data(), a.size());
            } else if (outer == HoUnquoted) {
                std::string a;
                escape_html_nospace(a, done);
                out.put(a.data(), a.size());
            } else {
                out.put(done.data(), done.size());
            }
        }

        uint8_t HtmlScanner::js_after(std::string_view written) noexcept {
            size_t e = written.size();
            while (e > 0 && (html_space(written[e - 1]) || written[e - 1] == '\v')) {
                --e;
            }
            if (e == 0) {
                return HjRegexp;
            }
            char last = written[e - 1];
            if (last == '+' || last == '-') {
                // ++ and -- end an expression; a lone + or - begins one
                size_t k = e - 1;
                while (k > 0 && written[k - 1] == last) {
                    --k;
                }
                return (e - k) % 2 == 0 ? HjDiv : HjRegexp;
            }
            if (last == ')' || last == ']') {
                return HjDiv;
            }
            if (last == '.' && e >= 2 && written[e - 2] >= '0' && written[e - 2] <= '9') {
                return HjDiv;
            }
            if (!ident_char(last)) {
                return HjRegexp;
            }
            size_t b = e;
            while (b > 0 && ident_char(written[b - 1])) {
                --b;
            }
            std::string_view word = written.substr(b, e - b);
            // yield and await are keywords in a generator, an async
            // function or a module and names elsewhere: a slash after
            // them is a pattern or a division by where the text
            // stands, which this reading does not follow, so it is
            // refused (Go reads a division, wrong in a generator)
            if (word == "yield" || word == "await") {
                return HjUnknown;
            }
            static constexpr const char* keywords[] = {
                "break", "case", "continue", "delete", "do", "else", "finally", "in", "instanceof", "return",
                "throw", "try", "typeof", "void",
            };
            for (const char* kw : keywords) {
                if (word == kw) {
                    return HjRegexp;
                }
            }
            return HjDiv;
        }

        uint32_t html_field(HtmlCtx& c, uint8_t trust, const char*& error) noexcept {
            uint8_t outer = c.delim == HdNone ? HoNone : c.delim == HdSpace ? HoUnquoted : HoQuoted;
            c.js_tail = JtNone;   // a value in a script is padded, a string quoted: no token runs on
            c.js_tail_size = 0;
            if (c.state == HsBeforeValue) {
                // a field that starts an unquoted value
                c.delim = HdSpace;
                switch (c.attr) {
                    case HaScript: c.state = HsJs; c.js = HjRegexp; break;
                    case HaStyle: c.state = HsCss; break;
                    case HaUrl: c.state = HsUrl; c.url = HuNone; break;
                    case HaSrcset: c.state = HsSrcset; break;
                    default: c.state = HsAttr; break;
                }
                outer = HoUnquoted;
            }
            switch (c.state) {
                case HsText:
                    return html_escape_code(HeHtml, HoNone, trust);
                case HsRcdata:
                    return html_escape_code(HeRcdata, HoNone, trust);
                case HsTag:
                case HsAfterName:
                {
                    // Straight after a tag's name the field goes on with it:
                    // only digits from data (<h{{ level }}>; DESIGN 543), so
                    // no data makes another element (<b{{ x }}> with x = ase
                    // a <base>, <scr{{ x }}> a script read as text), and none
                    // after script, style, title or textarea, which a digit
                    // would unmake (<title{{ x }}>). A trusted attribute is
                    // written as it is, as a name is (Go writes it)
                    uint8_t cut = c.tag_name_cut;
                    if (cut == TnSpecial && trust != HtAttr) {
                        error = "a field inside a tag's name";
                        return 0;
                    }
                    c.tag_name_cut = TnNone;
                    // a name of its own: the data's, filtered to a plain one
                    c.state = HsAttrName;
                    c.attr = HaNone;
                    c.name_dash = HnNone;
                    c.name_src = false;
                    return html_escape_code(cut != TnNone ? HeTagDigits : HeName, HoNone, trust);
                }
                case HsAttrName: {
                    // A name the text (or a field) began, which the field
                    // continues. The kind the begun name gave stays, as in
                    // Go: on{{ ev }} is an event handler whatever the data
                    // writes after on, and a URL, a style or a srcset name
                    // keeps the stricter escaping. A name of no special kind
                    // could become one (hr + ef, o + nclick, two fields), and
                    // a <script>'s type decides whether its content runs: no
                    // field may finish those, but trusted attributes may.
                    // Except a data- or an aria- name: data-{{ k }},
                    // aria-{{ k }}. What the filter lets through is letters
                    // and digits of no kind and none of the unsafe names,
                    // and none of the escaper's kinds can be finished across
                    // the - (src, uri and url cannot span one, data- is
                    // stripped to the filtered part, on must begin the
                    // name), so the whole name is of no kind either. After
                    // any other prefix ending with - a field is refused with
                    // a reason of its own (html_dash_name): http-equiv,
                    // accept-charset and the names frameworks read as code
                    // (hx-on, x-init, v-html) are such names
                    // A URL name that could still become srcdoc or srcset
                    // (src{{ x }} with x = doc, srcs{{ x }} with x = et) is
                    // refused too: neither value is a URL
                    bool plain = c.attr == HaNone && c.name_dash == HnData;
                    bool other_dash = c.attr == HaNone && c.name_dash == HnOther;
                    bool srcdoc = c.name_src;
                    c.name_dash = HnNone;
                    c.name_src = false;
                    if (trust != HtAttr && other_dash) {
                        error = "a field after an attribute name's prefix ending with - other than data- or aria- "
                                "(only data- and aria- names may be completed from data)";
                        return 0;
                    }
                    if (trust != HtAttr && (srcdoc || (!plain && (c.attr == HaNone || c.attr == HaScriptType)))) {
                        error = "a field inside an attribute's name that something before it began";
                        return 0;
                    }
                    return html_escape_code(HeName, HoNone, trust);
                }
                case HsComment:
                case HsJsBlockComment:
                case HsJsLineComment:
                case HsCssBlockComment:
                case HsCssLineComment:
                    return html_escape_code(HeNothing, HoNone, trust);
                case HsAttr:
                    if (c.attr == HaSrcdoc) {
                        if (c.srcdoc != SdText && c.srcdoc != SdRcdata) {
                            error = "a field in an srcdoc's document outside its text (in a tag, a comment, a script "
                                    "or a style, or where the reading cannot follow the document)";
                            return 0;
                        }
                        // in its title or textarea (RCDATA) trusted HTML is
                        // text too: its </title> would end the element
                        return html_escape_code(c.srcdoc == SdRcdata ? HeRcdata : HeSrcdoc,
                                                outer == HoNone ? HoQuoted : outer, trust);
                    }
                    if (outer == HoUnquoted) {
                        return html_escape_code(HeNospace, HoNone, trust);
                    }
                    return html_escape_code(HeAttrHtml, HoNone, trust);
                case HsUrl:
                case HsCssDqUrl:
                case HsCssSqUrl:
                case HsCssUrl: {
                    uint8_t part = c.url;
                    if (part == HuUnknown) {
                        error = "a field in a URL whose part the branches before it leave unknown";
                        return 0;
                    }
                    uint8_t inner = part == HuNone ? HeUrlFilter : part == HuPre ? HeUrlNormal : HeUrlQuery;
                    // The part stays where the text left it, as in Go: only
                    // the template's text moves it on. A field at the start
                    // may write nothing (a missing prefix, "javascript"), so
                    // the next field at the start is filtered as well; and
                    // while a field at the start may still be writing the
                    // scheme (no / ? # since), a field after the text is
                    // filtered too ({{ a }}p{{ b }}: java + script:...)
                    if (part == HuPre && c.url_field) {
                        inner = HeUrlFilter;
                    }
                    if (part == HuNone) {
                        c.url_field = true;
                    }
                    return html_escape_code(inner, outer, trust);
                }
                case HsSrcset:
                    return html_escape_code(HeSrcset, outer, trust);
                case HsJs:
                    c.js = HjDiv;
                    return html_escape_code(HeJsValue, outer, trust);
                case HsJsDq:
                case HsJsSq:
                    return html_escape_code(HeJsString, outer, trust);
                case HsJsTmpl:
                    return html_escape_code(HeJsTemplate, outer, trust);
                case HsJsRegexp:
                    return html_escape_code(HeJsRegexp, outer, trust);
                case HsCss:
                    return html_escape_code(HeCssValue, outer, trust);
                case HsCssDq:
                case HsCssSq: {
                    uint8_t part = c.url;
                    if (part == HuUnknown) {
                        error = "a field in a CSS string whose URL part the branches before it leave unknown";
                        return 0;
                    }
                    // as in a URL: the part stays where the text left it. A
                    // string is no URL to the browser's script, so the
                    // scheme a field may write is not followed here
                    // (content: "{{ h }}:{{ m }}" is a time, as in Go)
                    return html_escape_code(part == HuNone ? HeCssString : part == HuPre ? HeCssStringPre
                                                                                        : HeCssStringQuery,
                                            outer, trust);
                }
                default:
                    error = "a field where the HTML around it has no place for one";
                    return 0;
            }
        }

        bool html_join(const HtmlCtx& a, const HtmlCtx& b, HtmlCtx& out) noexcept {
            if (a == b) {
                out = a;
                return true;
            }
            HtmlCtx x = a, y = b;
            // Go's nudge: a branch that ends in a tag (or after a name)
            // meets one that ends in an attribute's name of no kind as that
            // name (<input{{ if b }} checked{{ end }}>): what follows must
            // end the name, a field there is refused
            auto nudge = [](HtmlCtx& t, const HtmlCtx& other) {
                if ((t.state == HsTag || t.state == HsAfterName) && other.state == HsAttrName) {
                    t.state = HsAttrName;
                }
            };
            nudge(x, b);
            nudge(y, a);
            uint8_t state = x.state;
            x.url = y.url = HuNone;
            x.js = y.js = HjRegexp;
            x.url_field = y.url_field = false;
            x.type_read = y.type_read = false;
            x.tag_name_cut = y.tag_name_cut = TnNone;
            x.css_field = y.css_field = false;
            x.js_tail = y.js_tail = JtNone;
            x.js_tail_size = y.js_tail_size = 0;
            x.nonce_tag = y.nonce_tag = 0;
            if (!(x == y)) {
                return false;
            }
            out = a;
            out.state = state;
            // a nonce attribute of the tag's own in either branch: none
            // written (the tag keeps what it has)
            out.nonce_tag = std::max(a.nonce_tag, b.nonce_tag);
            if (a.url != b.url) {
                out.url = HuUnknown;
            }
            if (a.js != b.js) {
                out.js = HjUnknown;
            }
            out.url_field = a.url_field || b.url_field;
            // a type read in one branch: a later type is not read (where
            // the other branch had none, the browser reads that one, and
            // reading the script as JavaScript is the stricter mistake)
            out.type_read = a.type_read || b.type_read;
            // a tag's name a run ended in, in one branch (<s{{ if b }}
            // class="x"{{ end }}>): what follows must end it in both
            out.tag_name_cut = std::max(a.tag_name_cut, b.tag_name_cut);   // the stricter
            out.css_field = a.css_field || b.css_field;   // a field before, in either branch
            bool same_tail = a.js_tail == b.js_tail && a.js_tail_size == b.js_tail_size
                && std::equal(a.js_tail_text, a.js_tail_text + a.js_tail_size, b.js_tail_text);
            if (!same_tail) {
                out.js_tail = JtAny;
                out.js_tail_size = 0;
            }
            return true;
        }

        uint8_t HtmlStencilBuilder::trust_of(const stencil& s, std::string_view source, const StencilExpr& e) noexcept {
            if (!e.pipe_size) {
                return HtNone;
            }
            const StencilStage& last = s._s->stages()[e.pipe_at + e.pipe_size - 1];
            std::string_view name = source.substr(last.name_at, last.name_size);
            return name == "safe_html" ? HtHtml : name == "safe_url" ? HtUrl : name == "safe_attr" ? HtAttr
                : name == "safe_js" ? HtJs : name == "safe_css" ? HtCss : HtNone;
        }

        auto HtmlStencilBuilder::split_openings(const HtmlCtx& c) noexcept -> SplitOpenings {
            SplitOpenings o;
            uint8_t state = c.state;
            if (state == HsJs || state == HsJsRegexp) {
                o.list[o.count++] = "//";
                o.list[o.count++] = "/*";
                o.list[o.count++] = "<!--";
                o.list[o.count++] = "-->";
            } else if (state == HsCss) {
                o.list[o.count++] = "//";
                o.list[o.count++] = "/*";
                o.list[o.count++] = "url(";   // read only whole (css): its content is a URL
            } else if (state == HsJsBlockComment || state == HsCssBlockComment) {
                o.list[o.count++] = "*/";
            } else if (state == HsJsTmpl) {
                o.list[o.count++] = "${";   // a substitution, its expression code
            }
            // in a script's code and a style's content but its comments
            // (whose text is dropped): the end tag. In a script's string,
            // template literal or pattern any < that could begin one, or
            // <!-- or <script, is written \x3C (literal_markup); RCDATA
            // writes a < that ends nothing &lt;
            o.tags = o.count;
            if (c.delim == HdNone) {
                if (c.element == HeScript && (state == HsJs || state == HsJsRegexp)) {   // a code's < before a /
                    o.list[o.count++] = "</script";
                } else if (c.element == HeStyle && state != HsText && state != HsCssBlockComment
                           && state != HsCssLineComment) {
                    o.list[o.count++] = "</style";
                }
            }
            return o;
        }

        size_t HtmlStencilBuilder::split_pending(std::string_view text, const SplitOpenings& o, size_t first) noexcept {
            size_t most = 0;
            for (size_t k = first; k < o.count; ++k) {
                std::string_view w = o.list[k];
                size_t from = text.size() >= w.size() ? text.size() - w.size() + 1 : 0;
                for (size_t p = from; p < text.size(); ++p) {
                    bool prefix = true;
                    for (size_t q = 0; p + q < text.size() && prefix; ++q) {
                        prefix = html_lower(text[p + q]) == w[q];
                    }
                    if (prefix) {
                        most = std::max(most, text.size() - p);
                        break;   // the longest part of this one
                    }
                }
            }
            return most;
        }

        bool HtmlStencilBuilder::split_across(std::string_view meet, size_t before, const SplitOpenings& o) noexcept {
            for (size_t k = 0; k < o.count; ++k) {
                std::string_view w = o.list[k];
                size_t from = before >= w.size() ? before - w.size() + 1 : 0;
                for (size_t p = from; p < before && p + w.size() <= meet.size(); ++p) {
                    bool same = true;
                    for (size_t q = 0; q < w.size() && same; ++q) {
                        same = html_lower(meet[p + q]) == w[q];
                    }
                    if (same) {
                        return true;
                    }
                }
            }
            return false;
        }

        auto HtmlStencilBuilder::split_after(const stencil& s, std::string_view source, size_t k, bool decode,
                                       SplitHeads& heads, size_t& next) -> std::string {
            constexpr size_t window = HtmlScanner::SplitWindow;
            std::string after;
            for (; k < s._s->n_steps && after.size() < window; ++k) {
                const StencilStep& t = s._s->steps()[k];
                if (t.op != StencilOp::text) {
                    break;
                }
                std::string_view run = source.substr(t.a, t.b);
                if (!decode) {
                    after.append(run.substr(0, window - after.size()));
                    continue;
                }
                if (heads.done.empty()) {
                    heads.head.resize(s._s->n_steps);
                    heads.done.assign(s._s->n_steps, false);
                }
                if (!heads.done[k]) {
                    heads.head[k] = HtmlScanner::decode_entities(run, window);
                    heads.done[k] = true;
                }
                after.append(heads.head[k], 0, window - after.size());
            }
            next = k;
            return after;
        }

        const char* HtmlStencilBuilder::split_token(const stencil& s, std::string_view source, size_t pc, const HtmlCtx& c,
                                       std::string_view tail, SplitHeads& heads) {
            SplitOpenings o = split_openings(c);
            if (o.count == 0 || !split_pending(tail, o)) {
                return nullptr;
            }
            const char* why = "a comment, a tag or a substitution of a script or a style that an action of the "
                              "template splits";
            bool decode = c.delim != HdNone;
            size_t n = s._s->n_steps;
            struct Look {
                size_t at;
                std::string tail;
            };
            std::vector<Look> work;
            work.push_back({pc + 1, std::string(tail)});
            std::vector<Look> seen;
            while (!work.empty()) {
                Look l = std::move(work.back());
                work.pop_back();
                if (l.at >= n) {
                    continue;   // the page ends
                }
                bool again = false;
                for (const Look& v : seen) {
                    again = again || (v.at == l.at && v.tail == l.tail);
                }
                if (again) {
                    continue;
                }
                if (seen.size() == 64) {
                    return "a comment, a tag or a substitution of a script or a style that an action may "
                           "split, the text after it past more blocks than the reading follows (64 steps)";
                }
                seen.push_back(l);
                const StencilStep& t = s._s->steps()[l.at];
                switch (t.op) {
                    case StencilOp::text: {
                        size_t next = l.at + 1;
                        std::string after = split_after(s, source, l.at, decode, heads, next);
                        std::string meet = l.tail + after;
                        if (split_across(meet, l.tail.size(), o)) {
                            return why;
                        }
                        // runs shorter than the opening, a block after them
                        if (after.size() < HtmlScanner::SplitWindow && split_pending(meet, o)) {
                            size_t keep = std::min(meet.size(), HtmlScanner::SplitWindow);
                            work.push_back({next, meet.substr(meet.size() - keep)});
                        }
                        break;
                    }
                    case StencilOp::write: {
                        size_t tag = split_pending(l.tail, o, o.tags);
                        bool url = c.state == HsCssUrl || c.state == HsCssDqUrl || c.state == HsCssSqUrl;
                        if (tag >= 2 || (tag == 1 && url)) {
                            return why;
                        }
                        // a CSS value's letters could finish a url( begun
                        // (u{{ x }}( with x = rl)
                        if (c.state == HsCss) {
                            for (uint32_t kind = 1; kind <= 3; ++kind) {
                                if (css_url_end(l.tail, kind)) {
                                    return why;   // u{{ x }}( with x = rl (not menu{{ x }})
                                }
                            }
                        }
                        if (c.state != HsJs && c.state != HsJsRegexp) {
                            work.push_back({l.at + 1, l.tail});
                        }
                        break;
                    }
                    case StencilOp::branch:
                    case StencilOp::enter:
                    case StencilOp::loop:
                    case StencilOp::repeat:
                        work.push_back({l.at + 1, l.tail});
                        work.push_back({size_t(t.b), l.tail});
                        break;
                    case StencilOp::jump:
                        work.push_back({size_t(t.b), l.tail});
                        break;
                    case StencilOp::call:
                    case StencilOp::ret:
                        // a template's text before it or after its end
                        // (another reading of its own, in whatever
                        // context the set links): nothing begun may be
                        // finished across it
                        return "a comment, a tag or a substitution of a script or a style that a template's "
                               "call or end splits";
                    default:   // leave, nonce
                        work.push_back({l.at + 1, l.tail});
                        break;
                }
            }
            return nullptr;
        }

        auto HtmlStencilBuilder::error_at(std::string_view v, size_t offset, const char* why) noexcept -> stencil_error {
            size_t line = 1, column = 1;
            for (size_t i = 0; i < offset && i < v.size(); ++i) {
                if (v[i] == '\n') {
                    ++line;
                    column = 1;
                } else {
                    ++column;
                }
            }
            return stencil_error(offset, line, column, why);
        }

        optional<stencil_error> html_compile(const stencil& s, std::string_view source, size_t begin, size_t end,
                                             const HtmlCtx& start, std::string& extra, HtmlCopy& copy,
                                             HtmlStencilBuilder::SplitHeads& heads) {
            using B = HtmlStencilBuilder;
            const StencilState& state = StencilSetAccess::state(s);
            const auto steps_of = state.steps();
            const size_t n = end - begin;
            std::vector<HtmlCtx> in(n + 1);
            std::vector<bool> known(n + 1, false);
            std::vector<std::vector<StencilStep>> made(n);
            // the steps a block's step jumps to: more than one way leads there
            std::vector<bool> targeted(n + 1, false);
            for (size_t pc = begin; pc < end; ++pc) {
                const StencilStep& t = steps_of[pc];
                if (html_targets(t.op)) {
                    targeted[t.b - begin] = true;
                }
            }
            size_t last_offset = 0;
            in[0] = start;
            known[0] = true;
            auto flow = [&](size_t to, const HtmlCtx& ctx, size_t at) -> const char* {
                to -= begin;
                if (!known[to]) {
                    in[to] = ctx;
                    known[to] = true;
                    return nullptr;
                }
                HtmlCtx joined;
                if (!html_join(in[to], ctx, joined)) {
                    (void)at;
                    return "branches end in different HTML contexts";
                }
                in[to] = joined;
                return nullptr;
            };
            // A run of text written: as it is (a step of the source's run), or
            // the text the reading rewrote (comments dropped, a lone < escaped),
            // split where a render's nonce goes (before the > of the template's
            // own <script> and <style> tags)
            auto put_text = [&](std::vector<StencilStep>& to, const StencilStep& st, std::string_view orig,
                                const HtmlScanner& scan) {
                const bool same = scan.out == orig;
                if (scan.nonce_at.empty()) {
                    if (same) {
                        to.push_back(st);
                    } else if (!scan.out.empty()) {
                        StencilStep x;
                        x.op = StencilOp::extra;
                        x.a = uint32_t(extra.size());
                        x.b = uint32_t(scan.out.size());
                        extra.append(scan.out);
                        to.push_back(x);
                    }
                    return;
                }
                size_t base = same ? st.a : extra.size();
                if (!same) {
                    extra.append(scan.out);
                }
                size_t from = 0;
                auto piece = [&](size_t upto) {
                    if (upto > from) {
                        StencilStep x;
                        x.op = same ? StencilOp::text : StencilOp::extra;
                        x.a = uint32_t(base + from);
                        x.b = uint32_t(upto - from);
                        to.push_back(x);
                    }
                    from = upto;
                };
                for (size_t at : scan.nonce_at) {
                    piece(at);
                    StencilStep x;
                    x.op = StencilOp::nonce;
                    to.push_back(x);
                }
                piece(scan.out.size());
            };
            for (size_t pc = begin; pc < end; ++pc) {
                const size_t rel = pc - begin;
                const StencilStep& st = steps_of[pc];
                if (!known[rel]) {
                    // reached by nothing: written as it is, in text
                    in[rel] = HtmlCtx();
                    known[rel] = true;
                }
                HtmlCtx c = in[rel];
                const char* why = nullptr;
                switch (st.op) {
                    case StencilOp::text: {
                        last_offset = st.a + st.b;
                        // A style's ( (or l(, rl() after a field that this
                        // step does not follow at once, the one field
                        // before it (another field, a block between):
                        // the field's own escape could not see it
                        if (c.css_field && c.state == HsCss) {
                            size_t next = pc + 1;
                            std::string after = B::split_after(s, source, pc, c.delim != HdNone, heads, next);
                            bool direct = pc > begin && steps_of[pc - 1].op == StencilOp::write && !targeted[rel]
                                && !in[rel - 1].css_field;
                            if (css_paren_kind(after) && !direct) {
                                return B::error_at(source, st.a, "a ( of a style after a field that another field or "
                                                                 "a block parts from it, which with the field could "
                                                                 "make url(");
                            }
                        }
                        HtmlScanner scan;
                        scan.c = c;
                        scan.run(source.substr(st.a, st.b));
                        if (scan.error) {
                            return B::error_at(source, st.a, scan.error);
                        }
                        c = scan.c;
                        c.css_field = false;   // the run's text stands between
                        // Runs of text an action parts (a /{{/**/}}*,
                        // a /{{ if b }}*) that would meet in what
                        // changes the reading: a comment's opening or
                        // end of a script or a style (//, /*, <!--,
                        // -->, */), a template literal's ${, a style's
                        // url(, or the end tag of a script's code or of
                        // a style: each run was read without the next. The run's last characters
                        // as it was read: in a value, decoded
                        std::string_view orig = source.substr(st.a, st.b);
                        std::string_view tail = scan.ends_in_value
                            ? std::string_view(scan.value_tail)
                            : orig.substr(orig.size() > HtmlScanner::SplitWindow
                                              ? orig.size() - HtmlScanner::SplitWindow : 0);
                        if (const char* split = B::split_token(s, source, pc, c, tail, heads)) {
                            return B::error_at(source, st.a + st.b, split);
                        }
                        put_text(made[rel], st, orig, scan);
                        why = flow(pc + 1, c, st.a);
                        break;
                    }
                    case StencilOp::write: {
                        const char* err = nullptr;
                        bool scheme_open = c.url_field;
                        uint32_t code = html_field(c, B::trust_of(s, source, state.exprs()[st.a]), err);
                        if (err) {
                            return B::error_at(source, last_offset, err);
                        }
                        // A field at a URL's start that the next step's
                        // text follows with a colon at once
                        // ({{ scheme }}://): the whole scheme, filtered
                        // as one; its colon is then the text's own. With
                        // another field before it at the start, the two
                        // would write the scheme together: refused
                        if (c.url_field && !scheme_open && pc + 1 < end
                            && steps_of[pc + 1].op == StencilOp::text && steps_of[pc + 1].b > 0
                            && source[steps_of[pc + 1].a] == ':') {
                            code |= HtmlSchemeField;
                            c.url_field = false;
                        }
                        // A field in a style's code that the next text
                        // follows with what would finish url( after the
                        // field's own letters ({{ x }}( with x = url)
                        // (reached by any other way, past another field
                        // or a block: refused where the text is read)
                        if (c.state == HsCss && pc + 1 < end && steps_of[pc + 1].op == StencilOp::text) {
                            size_t next = pc + 2;
                            std::string after = B::split_after(s, source, pc + 1, c.delim != HdNone, heads, next);
                            code |= css_paren_kind(after) << HtmlCssParenShift;
                        }
                        c.css_field = c.state == HsCss;
                        StencilStep x;
                        x.op = StencilOp::escaped;
                        x.a = st.a;
                        x.b = code;
                        made[rel].push_back(x);
                        why = flow(pc + 1, c, last_offset);
                        break;
                    }
                    case StencilOp::branch:
                    case StencilOp::enter:
                    case StencilOp::loop:
                        made[rel].push_back(st);
                        why = flow(pc + 1, c, last_offset);
                        if (!why) {
                            why = flow(st.b, c, last_offset);
                        }
                        break;
                    case StencilOp::jump:
                        made[rel].push_back(st);
                        why = flow(st.b, c, last_offset);
                        break;
                    case StencilOp::repeat: {
                        made[rel].push_back(st);
                        const size_t head_rel = st.b - begin;
                        // the loop's body begins again where it began.
                        // Whether a field may be writing a URL's scheme
                        // is not compared: a body that ends in the URL's
                        // part it began in reads the same either way (a
                        // field at the start is filtered, and a colon or
                        // a field after text would have moved the part)
                        HtmlCtx back = c;
                        back.url_field = in[head_rel].url_field;
                        // nor whether a style's field ends the body, but
                        // where the body begins with a ( (the field and
                        // it could make url( on the next turn)
                        {
                            const StencilStep& head = steps_of[st.b];
                            size_t next = st.b + 1;
                            bool paren = head.op == StencilOp::text
                                && css_paren_kind(B::split_after(s, source, st.b, c.delim != HdNone, heads, next));
                            if (!paren) {
                                back.css_field = in[head_rel].css_field;
                            }
                        }
                        // Nor is the token a script's text ends with, where
                        // the body begins with a field or with text whose
                        // first character continues no token: the reading
                        // of a slash after it is in js, which is compared
                        // (0{{ range xs }} + {{ . }}{{ end }})
                        const StencilStep& first = steps_of[st.b];
                        if (first.op == StencilOp::write
                            || (first.op == StencilOp::text && first.b > 0
                                && !HtmlScanner::js_continues(source[first.a]))) {
                            back.js_tail = in[head_rel].js_tail;
                            back.js_tail_size = in[head_rel].js_tail_size;
                            std::copy(in[head_rel].js_tail_text, in[head_rel].js_tail_text + 10, back.js_tail_text);
                        }
                        if (!(in[head_rel] == back)) {
                            HtmlCtx j;
                            if (!html_join(in[head_rel], back, j) || !(j == in[head_rel])) {
                                return B::error_at(source, last_offset,
                                                   "a range whose body ends in another HTML context than it begins");
                            }
                        }
                        why = flow(pc + 1, c, last_offset);
                        break;
                    }
                    case StencilOp::call: {
                        // The template called is read from the call's context
                        // and must end in it (the call is then nothing to the
                        // reading of what follows, whichever template a set
                        // links the name to): the program's own reading of it
                        // is the caller's to make (html_stencil, the set)
                        made[rel].push_back(st);
                        copy.calls.push_back({0, st.b, html_call_ctx(c)});
                        why = flow(pc + 1, html_after_call(c), last_offset);
                        break;
                    }
                    case StencilOp::ret:
                        made[rel].push_back(st);
                        copy.end = c;
                        copy.ends = true;
                        break;
                    default:
                        made[rel].push_back(st);
                        why = flow(pc + 1, c, last_offset);
                        break;
                }
                if (why) {
                    return B::error_at(source, last_offset, why);
                }
            }
            if (!copy.ends) {
                copy.end = in[n];
                copy.ends = known[n];
            }
            // the new steps, their targets moved
            std::vector<uint32_t> at(n + 1);
            uint32_t k = 0;
            for (size_t rel = 0; rel < n; ++rel) {
                at[rel] = k;
                k += uint32_t(made[rel].size());
            }
            at[n] = k;
            copy.steps.clear();
            copy.steps.reserve(k);
            size_t next_call = 0;
            for (size_t rel = 0; rel < n; ++rel) {
                for (auto x : made[rel]) {
                    if (html_targets(x.op)) {
                        x.b = at[x.b - begin];
                    } else if (x.op == StencilOp::call) {
                        copy.calls[next_call++].step = copy.steps.size();
                    }
                    copy.steps.push_back(x);
                }
            }
            return nullopt;
        }

        HtmlCtx html_call_ctx(HtmlCtx c) noexcept {
            if (c.js_tail != JtNone) {
                c.js_tail = JtAny;
                c.js_tail_size = 0;
                std::fill(c.js_tail_text, c.js_tail_text + 10, '\0');
            }
            return c;
        }

        HtmlCtx html_after_call(HtmlCtx c) noexcept {
            c = html_call_ctx(c);
            // What the called template's text leaves of the parts a branch's
            // end may leave differently too (html_join): any token a script's
            // text may end with, the reading of a slash, the part of a URL,
            // whether a field may still be writing its scheme, whether a
            // style's field stands right before. Whichever template a set
            // links the name to, the text after the call reads the same
            if (c.state == HsJs) {
                c.js_tail = JtAny;
                c.js_tail_size = 0;
                c.js = HjUnknown;
            }
            if (c.state == HsUrl || c.state == HsCssUrl || c.state == HsCssDqUrl || c.state == HsCssSqUrl) {
                if (c.state == HsUrl) {
                    c.url = HuUnknown;
                }
                c.url_field = true;
            }
            if (c.state == HsCss) {
                c.css_field = true;
            }
            return c;
        }

        bool html_same_end(HtmlCtx a, HtmlCtx b) noexcept {
            for (HtmlCtx* x : {&a, &b}) {
                x->js_tail = JtNone;
                x->js_tail_size = 0;
                std::fill(x->js_tail_text, x->js_tail_text + 10, '\0');
                x->js = HjRegexp;
                x->url = HuNone;
                x->url_field = false;
                x->css_field = false;
            }
            return a == b;
        }

        // Where a program's end leaves the page: text, nothing open
        static const char* html_end_error(const HtmlCtx& end) noexcept {
            if (!(end.state == HsText && end.element == HeNone) && end.state != HsText) {
                return "the template ends inside a tag, an attribute, a script, a style or a comment";
            }
            return nullptr;
        }

        auto HtmlStencilBuilder::rewrite(stencil& s, std::string_view source) -> optional<stencil_error> {
            StencilState& state = StencilSetAccess::state(s);
            SplitHeads heads;
            std::string extra;
            if (!state.links) {
                // A template without others: read once, from text
                HtmlCopy copy;
                if (auto e = html_compile(s, source, 0, state.n_steps, HtmlCtx(), extra, copy, heads)) {
                    return e;
                }
                if (copy.ends) {
                    if (const char* why = html_end_error(copy.end)) {
                        return error_at(source, source.size(), why);
                    }
                }
                state.set_program(state.exprs(), state.args(), state.stages(), {copy.steps.data(), copy.steps.size()},
                                  {state.path_ids(), state.path_count});
                state.extra = string(std::string_view(extra));
                state.escaper = &html_write;
                return nullopt;
            }
            // Its templates, each read from every context a call enters it
            // in: the main one from text, then each a call of a copy made
            // leads to, once per context (a copy per routine and context)
            const StencilLinks& links = *state.links;
            struct Want {
                uint32_t routine;
                HtmlCtx ctx;
            };
            std::vector<Want> wanted{{0, HtmlCtx()}};
            // each (routine, context) wanted, by the context's number: a
            // scan of every one wanted for each call made 20 000 calls 0.9 s
            HtmlCtxTable table;
            std::map<std::pair<uint32_t, uint32_t>, uint32_t> found_at{{{0, table.id(HtmlCtx())}, 0}};
            std::vector<HtmlCopy> copies;
            std::vector<StencilCall> calls;
            const size_t budget = HtmlMaxExpansion * state.n_steps + 64;
            size_t total = 0;
            for (size_t w = 0; w < wanted.size(); ++w) {
                const Want want = wanted[w];
                const StencilRoutine& r = links.routines[want.routine];
                HtmlCopy copy;
                if (auto e = html_compile(s, source, r.begin, r.begin + r.size, want.ctx, extra, copy, heads)) {
                    return e;
                }
                if (want.routine == 0) {
                    if (const char* why = html_end_error(copy.end)) {
                        return error_at(source, source.size(), why);
                    }
                } else if (copy.ends && !html_same_end(copy.end, want.ctx)) {
                    return error_at(source, r.at, "a template that ends in another HTML context than the one it "
                                                  "is called in");
                }
                for (auto& c : copy.calls) {
                    StencilCall call = links.calls[c.call];
                    auto [at, fresh] = found_at.try_emplace({call.target, table.id(c.ctx)}, uint32_t(wanted.size()));
                    if (fresh) {
                        wanted.push_back({call.target, c.ctx});
                    }
                    call.target = at->second;
                    copy.steps[c.step].b = uint32_t(calls.size());
                    calls.push_back(call);
                }
                total += copy.steps.size();
                if (total > budget) {
                    return error_at(source, r.at, "templates entered in so many HTML contexts that their copies "
                                                  "pass 16 times the template");
                }
                copies.push_back(std::move(copy));
            }
            // one program: the copies one after another
            tracked_ptr<StencilLinks> made = make_tracked<StencilLinks>();
            made->names = links.names;
            std::vector<StencilStep> steps;
            steps.reserve(total);
            for (size_t k = 0; k < copies.size(); ++k) {
                StencilRoutine r = links.routines[wanted[k].routine];
                r.origin = wanted[k].routine;
                r.begin = uint32_t(steps.size());
                r.size = uint32_t(copies[k].steps.size());
                for (auto x : copies[k].steps) {
                    if (html_targets(x.op)) {
                        x.b += r.begin;
                    }
                    steps.push_back(x);
                }
                made->routines.push_back(r);
            }
            made->calls.assign(calls.begin(), calls.end());
            state.set_program(state.exprs(), state.args(), state.stages(), {steps.data(), steps.size()},
                              {state.path_ids(), state.path_count});
            state.links = made;
            state.extra = string(std::string_view(extra));
            state.escaper = &html_write;
            return nullopt;
        }

        stencil_functions html_functions(const stencil_functions& base) {
            stencil_functions f = base;
            auto same = [](const value& v, span<const value>) { return v; };
            for (const char* name : {"safe_html", "safe_url", "safe_attr", "safe_js", "safe_css"}) {
                f.add(string(name), same);
            }
            return f;
        }
    }
}

namespace sgcl::inline v1::txt::detail {
    expected<stencil, stencil_error> HtmlStencilBuilder::make_stencil(std::string_view text, const string& keep,
                                                                      const stencil_functions& functions) {
        StencilReader parser{keep, text, functions, stencil()};
        parser.out._s->source = keep;
        if (!parser.run() || !parser.link()) {
            return unexpected<stencil_error>(parser.why);
        }
        parser.finish();
        if (auto e = rewrite(parser.out, text)) {
            return unexpected<stencil_error>(*e);
        }
        return std::move(parser.out);
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        uint8_t html_attr_kind(std::string_view name) noexcept {
            std::string n;
            for (char c : name) {
                n.push_back(html_lower(c));
            }
            if (n.size() > 6 && n.compare(0, 6, "xmlns:") == 0) {
                return HaUrl;
            }
            size_t colon = n.find(':');
            if (colon != std::string::npos) {
                n.erase(0, colon + 1);
            } else if (n.size() > 5 && n.compare(0, 5, "data-") == 0) {
                n.erase(0, 5);
            }
            if (n.size() >= 2 && n[0] == 'o' && n[1] == 'n') {
                return HaScript;
            }
            if (n == "style") {
                return HaStyle;
            }
            if (n == "srcset") {
                return HaSrcset;
            }
            if (n == "srcdoc") {
                return HaSrcdoc;   // a document of HTML, not a URL (Go's contentTypeHTML)
            }
            static constexpr const char* urls[] = {
                "action", "archive", "background", "cite", "classid", "codebase", "data", "formaction", "href",
                "icon", "longdesc", "manifest", "poster", "profile", "src", "usemap", "xmlns",
            };
            for (const char* u : urls) {
                if (n == u) {
                    return HaUrl;
                }
            }
            if (n.find("src") != std::string::npos || n.find("uri") != std::string::npos
                || n.find("url") != std::string::npos) {
                return HaUrl;
            }
            return HaNone;
        }

        bool html_special_prefix(std::string_view name) noexcept {
            size_t colon = name.find(':');
            if (colon != std::string_view::npos) {
                name.remove_prefix(colon + 1);
            } else if (name.size() > 5 && html_lower(name[0]) == 'd' && html_lower(name[1]) == 'a'
                       && html_lower(name[2]) == 't' && html_lower(name[3]) == 'a' && name[4] == '-') {
                name.remove_prefix(5);
            }
            if (name.size() < 3 || name.size() >= 6) {
                return false;
            }
            auto prefix_of = [&](std::string_view whole) {
                for (size_t i = 0; i < name.size(); ++i) {
                    if (html_lower(name[i]) != whole[i]) {
                        return false;
                    }
                }
                return true;
            };
            return prefix_of("srcdoc") || prefix_of("srcset");
        }

        uint8_t html_dash_name(std::string_view name) noexcept {
            if (name.empty() || name.back() != '-') {
                return HnNone;
            }
            auto begins = [&](std::string_view w) {
                if (name.size() < w.size()) {
                    return false;
                }
                for (size_t i = 0; i < w.size(); ++i) {
                    if (html_lower(name[i]) != w[i]) {
                        return false;
                    }
                }
                return true;
            };
            return begins("data-") || begins("aria-") ? HnData : HnOther;
        }

        void html_utf8(std::string& out, char32_t cp) {
            if (cp < 0x80) {
                out.push_back(char(cp));
            } else if (cp < 0x800) {
                out.push_back(char(0xC0 | cp >> 6));
                out.push_back(char(0x80 | (cp & 63)));
            } else if (cp < 0x10000) {
                out.push_back(char(0xE0 | cp >> 12));
                out.push_back(char(0x80 | (cp >> 6 & 63)));
                out.push_back(char(0x80 | (cp & 63)));
            } else {
                out.push_back(char(0xF0 | cp >> 18));
                out.push_back(char(0x80 | (cp >> 12 & 63)));
                out.push_back(char(0x80 | (cp >> 6 & 63)));
                out.push_back(char(0x80 | (cp & 63)));
            }
        }

        bool HtmlScanner::js_type(std::string_view t) noexcept {
            size_t semi = t.find(';');
            t = t.substr(0, semi);
            while (!t.empty() && html_space(t.front())) {
                t.remove_prefix(1);
            }
            while (!t.empty() && html_space(t.back())) {
                t.remove_suffix(1);
            }
            std::string l;
            for (char ch : t) {
                l.push_back(html_lower(ch));
            }
            static constexpr const char* types[] = {
                "", "application/ecmascript", "application/javascript", "application/json",
                "application/ld+json", "application/x-ecmascript", "application/x-javascript", "module",
                "text/ecmascript", "text/javascript", "text/javascript1.0", "text/javascript1.1",
                "text/javascript1.2", "text/javascript1.3", "text/javascript1.4", "text/javascript1.5",
                "text/jscript", "text/livescript", "text/x-ecmascript", "text/x-javascript",
                "importmap", "speculationrules",   // JSON the browser acts on: a value written as JSON
            };
            for (const char* x : types) {
                if (l == x) {
                    return true;
                }
            }
            return false;
        }

        size_t HtmlScanner::element_end(std::string_view s, size_t i) noexcept {
            const char* name = c.element == HeScript ? "script" : c.element == HeStyle ? "style"
                : c.element == HeTextarea ? "textarea" : "title";
            size_t n = std::char_traits<char>::length(name);
            if (s.size() - i < n + 2 || s[i] != '<' || s[i + 1] != '/') {
                return std::string_view::npos;
            }
            if (!same_ci(s.substr(i + 2, n), name)) {
                return std::string_view::npos;
            }
            if (i + 2 + n == s.size()) {
                error = "an end tag whose name the run's end cuts (what follows could go on with the name)";
                return std::string_view::npos;
            }
            char after = s[i + 2 + n];
            if (!(html_space(after) || after == '/' || after == '>')) {
                return std::string_view::npos;
            }
            return i;
        }

        void HtmlScanner::to_text() noexcept {
            c = HtmlCtx();
            js_tokens.clear();
            js_line = true;
            open_escape = false;
        }

        void HtmlScanner::enter_element_content() {
            js_tokens.clear();
            js_line = true;
            js_line_assumed = false;
            if (c.element == HeScript) {
                c.state = c.script_js ? HsJs : HsText;
                if (!c.script_js) {
                    c.element = HeNone;
                }
                c.js = HjRegexp;
            } else if (c.element == HeStyle) {
                c.state = HsCss;
            } else if (c.element == HeTextarea || c.element == HeTitle) {
                c.state = HsRcdata;
            } else {
                c.state = HsText;
            }
        }

        void HtmlScanner::run(std::string_view s) {
            if (c.state == HsJs && !s.empty() && (unsigned char)s[0] >= 0x80 && (unsigned char)s[0] < 0xC0) {
                // a character an action splits (a no-break space whose
                // second byte begins this run): whether it is a space of
                // JavaScript, before a -->, is read only whole
                error = "a character of a script's text that an action splits";
                return;
            }
            if (c.state == HsJs && c.js_tail != JtNone && c.js_tail != JtAny) {
                js_tokens.assign(c.js_tail_text, c.js_tail_size);
            }
            size_t i = 0;
            while (i < s.size() && !error) {
                i = step(s, i);
            }
            if (!error && open_escape) {
                error = "a backslash at the end of a string's text, which what follows it (a field, or text after "
                        "an action) would escape";
            }
            c.js_tail = JtNone;
            c.js_tail_size = 0;
            if (!error && c.state == HsJs && !js_tokens.empty()) {
                char t = js_tokens.back();
                size_t b = js_tokens.size() - 1;
                if (ident_char(t)) {
                    while (b > 0 && ident_char(js_tokens[b - 1])) {
                        --b;
                    }
                    c.js_tail = JtWord;
                } else if (t == '+' || t == '-') {
                    while (b > 0 && js_tokens[b - 1] == t) {
                        --b;
                    }
                    c.js_tail = t == '+' ? JtPlus : JtMinus;
                    b = (js_tokens.size() - b) % 2 == 0 ? js_tokens.size() - 2 : js_tokens.size() - 1;
                }
                if (c.js_tail != JtNone) {
                    // a word longer than ten stays no keyword however it
                    // goes on: kept as _ and its last nine characters,
                    // which no continuation makes one either
                    bool long_word = js_tokens.size() - b > 10;
                    size_t from = long_word ? js_tokens.size() - 9 : b;
                    size_t n = 0;
                    if (long_word) {
                        c.js_tail_text[n++] = '_';
                    }
                    for (size_t k = from; k < js_tokens.size(); ++k) {
                        c.js_tail_text[n++] = js_tokens[k];
                    }
                    c.js_tail_size = uint8_t(n);
                }
            }
        }

        size_t HtmlScanner::step(std::string_view s, size_t i) {
            switch (c.state) {
                case HsText: return text(s, i);
                case HsComment: return comment(s, i);
                case HsRcdata: return rcdata(s, i);
                case HsTag: return tag(s, i);
                case HsAttrName: return attr_name_run(s, i);
                case HsAfterName: return after_name(s, i);
                case HsBeforeValue: return before_value(s, i);
                default: return in_value_or_element(s, i);
            }
        }

        size_t HtmlScanner::comment(std::string_view s, size_t i) {
            size_t e = s.find("-->", i);
            if (e == std::string_view::npos) {
                return s.size();
            }
            c.state = HsText;
            return e + 3;
        }

        size_t HtmlScanner::rcdata(std::string_view s, size_t i) {
            for (size_t k = i; k < s.size(); ++k) {
                if (s[k] != '<') {
                    out.push_back(s[k]);
                    continue;
                }
                if (element_end(s, k) != std::string_view::npos) {
                    to_text();
                    return k;
                }
                if (s.size() - k >= 9 && s[k + 1] == '!' && same_ci(s.substr(k + 2, 7), "doctype")) {
                    out.push_back('<');
                    continue;
                }
                out.append("&lt;");   // a < that is not the element's end tag
            }
            return s.size();
        }

        size_t HtmlScanner::tag(std::string_view s, size_t i) {
            if (c.tag_name_cut != TnNone) {
                // a run after one that ended in a tag's name that is or
                // could still become script, style, title or textarea:
                // anything but a space, / or > goes on with the name
                // (<scr + ipt>), which the browser reads whole and this
                // reading did not. Any other name the template's own
                // text may go on with (<h{{/* c */}}1>)
                bool special = c.tag_name_cut >= TnPrefix;
                c.tag_name_cut = TnNone;
                if (special && i < s.size() && !html_space(s[i]) && s[i] != '/' && s[i] != '>') {
                    error = "the template's text continues a tag's name that something before it began";
                    return s.size();
                }
            }
            while (i < s.size() && html_space(s[i])) {
                out.push_back(s[i++]);
            }
            if (i >= s.size()) {
                return i;
            }
            if (s[i] == '>') {
                if (c.nonce_tag == 1 && !end_tag) {
                    nonce_at.push_back(out.size());
                }
                out.push_back('>');
                if (end_tag) {
                    to_text();
                } else {
                    bool js_script = c.script_js;
                    uint8_t element = c.element;
                    to_text();
                    c.element = element;
                    c.script_js = js_script;
                    enter_element_content();
                }
                end_tag = false;
                return i + 1;
            }
            if (s[i] == '"' || s[i] == '\'' || s[i] == '<' || s[i] == '=') {
                error = "a quote, < or = where an attribute's name was expected";
                return s.size();
            }
            if (s[i] == '/') {
                out.push_back('/');
                return i + 1;
            }
            // an attribute's name
            size_t b = i;
            while (i < s.size() && !html_space(s[i]) && s[i] != '=' && s[i] != '>' && s[i] != '/') {
                if (s[i] == '"' || s[i] == '\'' || s[i] == '<') {
                    error = "a quote or < in an attribute's name";
                    return s.size();
                }
                ++i;
            }
            if (i == b) {
                out.push_back(s[i]);   // a stray character of the tag
                return i + 1;
            }
            attr_name.assign(s.substr(b, i - b));
            out.append(s.substr(b, i - b));
            c.state = i < s.size() ? HsAfterName : HsAttrName;
            if (c.state == HsAfterName) {
                name_read();
            }
            c.name_dash = c.state == HsAttrName ? html_dash_name(attr_name) : uint8_t(HnNone);
            c.name_src = c.state == HsAttrName && html_special_prefix(attr_name);
            set_attr_kind();
            return i;
        }

        void HtmlScanner::set_attr_kind() {
            c.attr = html_attr_kind(attr_name);
            if (c.element == HeScript && same_ci(attr_name, "type")) {
                c.attr = c.type_read ? HaNone : HaScriptType;
            }
        }

        size_t HtmlScanner::attr_name_run(std::string_view s, size_t i) {
            size_t b = i;
            while (i < s.size() && !html_space(s[i]) && s[i] != '=' && s[i] != '>' && s[i] != '/') {
                if (s[i] == '"' || s[i] == '\'' || s[i] == '<') {
                    error = "a quote or < in an attribute's name";
                    return s.size();
                }
                ++i;
            }
            if (i > b) {
                if (c.attr == HaNone || c.attr == HaScriptType || c.name_src) {
                    error = "the template's text continues an attribute's name that something before it began";
                    return s.size();
                }
                attr_name.append(s.substr(b, i - b));
                out.append(s.substr(b, i - b));
                c.name_dash = html_dash_name(attr_name);
            }
            if (i < s.size()) {
                c.state = HsAfterName;
                c.name_dash = HnNone;
                c.name_src = false;
                name_read();
            }
            return i;
        }

        size_t HtmlScanner::after_name(std::string_view s, size_t i) {
            while (i < s.size() && html_space(s[i])) {
                out.push_back(s[i++]);
            }
            if (i >= s.size()) {
                return i;
            }
            if (s[i] == '=') {
                out.push_back('=');
                c.state = HsBeforeValue;
                return i + 1;
            }
            if (c.attr == HaScriptType) {
                c.type_read = true;   // a type with no value: empty, JavaScript
            }
            c.state = HsTag;
            c.attr = HaNone;
            return i;
        }

        size_t HtmlScanner::before_value(std::string_view s, size_t i) {
            while (i < s.size() && html_space(s[i])) {
                out.push_back(s[i++]);
            }
            if (i >= s.size()) {
                return i;
            }
            if (s[i] == '"' || s[i] == '\'') {
                out.push_back(s[i]);
                c.delim = s[i] == '"' ? HdDouble : HdSingle;
                start_value();
                return i + 1;
            }
            if (s[i] == '>') {
                if (c.attr == HaScriptType) {
                    c.type_read = true;
                }
                c.state = HsTag;
                c.attr = HaNone;
                return i;
            }
            c.delim = HdSpace;
            start_value();
            return i;
        }

        void HtmlScanner::start_value() {
            type_value.clear();
            reading_type = c.attr == HaScriptType;
            js_tokens.clear();   // a handler is a script of its own: nothing of the one before carries over
            js_line = true;      // and its start is a line's (InputElementHashbangOrRegExp)
            js_line_assumed = false;
            c.url_field = false;
            c.js_tail = JtNone;
            c.js_tail_size = 0;
            switch (c.attr) {
                case HaScript: c.state = HsJs; c.js = HjRegexp; break;
                case HaStyle: c.state = HsCss; break;
                case HaUrl: c.state = HsUrl; c.url = HuNone; break;
                case HaSrcset: c.state = HsSrcset; break;
                default: c.state = HsAttr; break;
            }
        }

        void HtmlScanner::end_value() {
            if (c.attr == HaScriptType) {
                if (reading_type) {
                    c.script_js = js_type(type_value);
                }
                c.type_read = true;
            }
            reading_type = false;
            js_tokens.clear();
            js_line = true;
            open_escape = false;   // a value's quote ends a string its handler or style left open
            c.url_field = false;
            c.js_tail = JtNone;
            c.js_tail_size = 0;
            c.state = HsTag;
            c.attr = HaNone;
            c.delim = HdNone;
            c.url = HuNone;
            c.js = HjRegexp;
            c.braces = 0;
            c.srcdoc = SdText;
            c.srcdoc_raw = 0;
        }

        bool HtmlScanner::open_reference(std::string_view raw) noexcept {
            size_t amp = raw.rfind('&');
            if (amp == std::string_view::npos) {
                return false;
            }
            std::string_view rest = raw.substr(amp + 1);
            if (!rest.empty() && rest[0] == '#') {
                size_t k = 1;
                bool hex = k < rest.size() && (rest[k] == 'x' || rest[k] == 'X');
                if (hex) {
                    ++k;
                }
                for (; k < rest.size(); ++k) {
                    if (!(hex ? html_is_hex(rest[k]) : (rest[k] >= '0' && rest[k] <= '9'))) {
                        return false;
                    }
                }
                return true;
            }
            if (rest.size() > 32) {
                return false;
            }
            for (char ch : rest) {
                if (!ref_alnum(ch)) {
                    return false;
                }
            }
            return true;
        }

        bool HtmlScanner::reference_matters(std::string_view raw) const noexcept {
            if (c.state == HsAttr && c.attr != HaSrcdoc) {
                return false;
            }
            if (c.state == HsUrl && c.url == HuQuery) {
                return false;
            }
            size_t amp = raw.rfind('&');
            if (amp == std::string_view::npos) {
                return false;
            }
            if (c.state == HsUrl) {
                return raw.substr(0, amp).find_first_of("/?#:") == std::string_view::npos;
            }
            return true;
        }

        auto HtmlScanner::decode_entities(std::string_view s, size_t limit) -> std::string {
            std::string d;
            size_t i = 0;
            while (i < s.size() && d.size() < limit) {
                std::string_view look = s.substr(i, limit - d.size());
                size_t amp = look.find('&');
                if (amp == std::string_view::npos) {
                    d.append(look);
                    i += look.size();
                    continue;
                }
                amp += i;
                d.append(s.substr(i, amp - i));
                i = amp + 1;
                if (i < s.size() && s[i] == '#') {
                    size_t k = i + 1;
                    bool hex = k < s.size() && (s[k] == 'x' || s[k] == 'X');
                    if (hex) {
                        ++k;
                    }
                    size_t digits = k;
                    uint32_t cp = 0;
                    while (k < s.size() && (hex ? html_is_hex(s[k]) : (s[k] >= '0' && s[k] <= '9'))) {
                        char ch = s[k++];
                        cp = cp * (hex ? 16 : 10) + uint32_t(ch <= '9' ? ch - '0' : (ch | 32) - 'a' + 10);
                        if (cp > 0x10FFFF) {
                            cp = 0x110000;   // saturated: the reference is U+FFFD however long it runs
                        }
                    }
                    if (k == digits) {
                        d.push_back('&');    // &# or &#x without a digit: text
                        continue;
                    }
                    if (k < s.size() && s[k] == ';') {
                        ++k;
                    }
                    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                        cp = 0xFFFD;
                    } else if (cp >= 0x80 && cp <= 0x9F) {
                        static constexpr char32_t c1[32] = {
                            0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030,
                            0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D,
                            0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E,
                            0x0178,
                        };
                        cp = c1[cp - 0x80];
                    }
                    html_utf8(d, cp);
                    i = k;
                    continue;
                }
                // a named reference: the longest name of the table that the text begins with
                size_t end = i;
                while (end < s.size() && end - i < 32 && ref_alnum(s[end])) {
                    ++end;
                }
                if (end < s.size() && s[end] == ';' && end - i < 32) {
                    ++end;
                }
                using html::NamedReference;
                using html::NamedReferences;
                const NamedReference* found = nullptr;
                size_t len = 0;
                for (size_t n = end - i; n > 0 && !found; --n) {
                    std::string_view cand = s.substr(i, n);
                    const NamedReference* b = NamedReferences;
                    const NamedReference* e = NamedReferences + std::size(NamedReferences);
                    auto it = std::lower_bound(b, e, cand, [](const NamedReference& r, std::string_view k) {
                        return r.name < k;
                    });
                    if (it != e && it->name == cand) {
                        found = it;
                        len = n;
                    }
                }
                if (!found) {
                    d.push_back('&');
                    continue;
                }
                char next = i + len < s.size() ? s[i + len] : '\0';
                if (found->name.back() != ';' && (next == '=' || ref_alnum(next))) {
                    d.push_back('&');        // the historical rule of attributes: text
                    continue;
                }
                html_utf8(d, found->first);
                if (found->second) {
                    html_utf8(d, found->second);
                }
                i += len;
            }
            return d;
        }

        size_t HtmlScanner::in_value_or_element(std::string_view s, size_t i) {
            if (c.delim != HdNone) {
                // the value runs to its delimiter
                size_t e = i;
                if (c.delim == HdSpace) {
                    while (e < s.size() && !html_space(s[e]) && s[e] != '>') {
                        ++e;
                    }
                } else {
                    e = s.find(c.delim == HdDouble ? '"' : '\'', i);
                    if (e == std::string_view::npos) {
                        e = s.size();
                    }
                }
                std::string_view raw = s.substr(i, e - i);
                if (c.delim == HdSpace && raw.find_first_of("\"'<=`") != std::string_view::npos) {
                    error = "a quote, <, = or ` in an unquoted attribute value";
                    return s.size();
                }
                std::string decoded = decode_entities(raw);
                if (reading_type) {
                    type_value.append(decoded);   // text/j&#97;vascript is JavaScript to the browser
                }
                if (e == s.size()) {
                    // the run ends in the value: what an action after it
                    // could split is in the decoded text (a/{{/**/}}&#42;)
                    ends_in_value = true;
                    value_tail.assign(decoded, decoded.size() > SplitWindow ? decoded.size() - SplitWindow : 0);
                }
                // the analysis over the decoded text, the raw text written
                std::string saved;
                saved.swap(out);
                inner(decoded);
                out.swap(saved);
                out.append(raw);
                // A value that runs on past this run, into a field or
                // another block's text, and whose text here ends in a
                // reference that what comes next could finish or change
                // (&#39 before a digit, &quot before a letter, & before
                // #106;): the browser decodes what the analysis could not
                // see. Refused where the value is read as something more
                // than text: a script, a style, a URL before its query
                // (href="&{{ x }}" with x = #106;avascript:...), a
                // srcset, an srcdoc (& before lt; is a <, &excl; after
                // a < a !). A query escapes the # and ; a reference
                // needs; a URL whose scheme this run's text settled (a /
                // ? # or : before the &) cannot be given one.
                if (!error && e == s.size() && reference_matters(raw) && open_reference(raw)) {
                    error = "a character reference at the end of an attribute's text, which what follows "
                            "could change";
                    return s.size();
                }
                if (e < s.size()) {
                    if (c.delim != HdSpace) {
                        out.push_back(s[e]);
                        ++e;
                    }
                    end_value();
                }
                return e;
            }
            // an element's content, a transition at a time, each up to
            // the element's end tag — except inside a string, a pattern or
            // a comment of a script, where the end tag is text (a < of it
            // in a string written \x3C), as Go's html/template reads it
            //
            // The end tag is looked for once and its place kept: the
            // place does not depend on the state, only whether the
            // reading stops there does, so it is looked for again only
            // once a literal has carried the reading past it (each
            // transition looking from where it stood made a script of
            // many strings quadratic to read)
            std::string_view rest = s.substr(i);
            size_t pos = 0;
            size_t end_at = 0;           // the first end tag at or after `searched`, or rest.size()
            size_t searched = std::string_view::npos;
            while (pos < rest.size() && !error) {
                bool literal = c.state == HsJsDq || c.state == HsJsSq || c.state == HsJsTmpl
                    || c.state == HsJsRegexp || c.state == HsJsLineComment || c.state == HsJsBlockComment;
                size_t cut = rest.size();
                if (!(literal && c.element == HeScript)) {
                    if (searched == std::string_view::npos || end_at < pos) {
                        end_at = rest.size();
                        size_t j = rest.find('<', pos);
                        while (j != std::string_view::npos) {
                            if (element_end(rest, j) != std::string_view::npos) {
                                end_at = j;
                                break;
                            }
                            j = rest.find('<', j + 1);
                        }
                        searched = pos;
                    }
                    cut = end_at;
                }
                if (cut == pos) {
                    if ((c.state == HsCssBlockComment || c.state == HsJsBlockComment) && i + pos > 0) {
                        out.push_back(' ');   // the comment the end tag cuts inside a run: one more space, as Go writes
                    }
                    to_text();
                    return i + pos;
                }
                pos += inner_step(rest.substr(pos, cut - pos));
            }
            return s.size();
        }

        void HtmlScanner::inner(std::string_view s) {
            size_t i = 0;
            while (i < s.size() && !error) {
                i += inner_step(s.substr(i));
            }
        }

        size_t HtmlScanner::inner_step(std::string_view s) {
            size_t i = 0;
            uint8_t before = c.state;
            open_escape = false;   // only the last piece of a run can leave one
            {
                switch (c.state) {
                    case HsAttr:
                        out.append(s.substr(i));
                        if (c.attr == HaSrcdoc) {
                            srcdoc_text(s.substr(i));
                        }
                        i = s.size();
                        break;
                    case HsUrl: i = url(s, i); break;
                    case HsSrcset: out.append(s.substr(i)); i = s.size(); break;
                    case HsJs: i = js(s, i); break;
                    case HsJsDq: case HsJsSq: case HsJsTmpl: i = js_string(s, i); break;
                    case HsJsRegexp: i = js_regexp(s, i); break;
                    case HsJsBlockComment: {
                        // a transition in a comment writes one space, a line
                        // break when what it read holds one (ES5 7.4)
                        size_t e = s.find("*/", i);
                        size_t to = e == std::string_view::npos ? s.size() : e + 2;
                        std::string_view read = s.substr(i, to - i);
                        bool line = read.find_first_of("\n\r") != std::string_view::npos
                            || read.find("\xE2\x80\xA8") != std::string_view::npos
                            || read.find("\xE2\x80\xA9") != std::string_view::npos;
                        if (c.delim == HdNone) {
                            out.push_back(line ? '\n' : ' ');
                        }
                        if (line) {
                            js_line = true;   // a comment that breaks a line is a line break
                            js_line_assumed = false;
                        }
                        if (e != std::string_view::npos) {
                            c.state = HsJs;
                            if (!js_tokens.empty() && js_tokens.back() != ' ') {
                                push_token(' ');   // a comment parts the tokens around it
                            }
                        }
                        i = to;
                        break;
                    }
                    case HsJsLineComment: {
                        // to a line terminator of JavaScript: LF, CR,
                        // U+2028 or U+2029 (read by js() after it)
                        size_t e = i;
                        while (e < s.size() && s[e] != '\n' && s[e] != '\r' && !js_wide_break(s, e)) {
                            ++e;
                        }
                        if (e < s.size()) {
                            c.state = HsJs;
                        }
                        i = e;
                        break;
                    }
                    case HsCss: i = css(s, i); break;
                    case HsCssDq: case HsCssSq: i = css_string(s, i); break;
                    case HsCssDqUrl: case HsCssSqUrl: case HsCssUrl: i = css_url(s, i); break;
                    case HsCssBlockComment: {
                        size_t e = s.find("*/", i);
                        if (c.delim == HdNone) {
                            out.push_back(' ');
                        }
                        if (e == std::string_view::npos) {
                            i = s.size();
                        } else {
                            c.state = HsCss;
                            i = e + 2;
                        }
                        break;
                    }
                    case HsCssLineComment: {
                        size_t e = i;
                        while (e < s.size() && s[e] != '\n' && s[e] != '\r' && s[e] != '\f') {
                            ++e;
                        }
                        if (e < s.size()) {
                            c.state = HsCss;
                        }
                        i = e;
                        break;
                    }
                    default: out.append(s.substr(i)); i = s.size(); break;
                }
            }
            return i > 0 || c.state != before ? i : s.size();
        }

        void HtmlScanner::srcdoc_tag_closed() noexcept {
            if (c.srcdoc_raw == 0) {
                c.srcdoc = SdText;
            } else if (c.srcdoc_raw == SrcdocLost) {
                c.srcdoc = SdRaw;
            } else {
                c.srcdoc = c.srcdoc_raw >= SrcdocRcdata ? SdRcdata : SdRaw;
            }
        }

        void HtmlScanner::srcdoc_text(std::string_view s) noexcept {
            size_t k = 0;
            while (k < s.size()) {
                if (c.srcdoc == SdRaw && c.srcdoc_raw == SrcdocLost) {
                    return;
                }
                char ch = s[k];
                switch (c.srcdoc) {
                    case SdText: {
                        size_t lt = s.find('<', k);
                        if (lt == std::string_view::npos) {
                            return;
                        }
                        k = lt + 1;
                        if (k == s.size()) {
                            srcdoc_lost();
                            return;
                        }
                        char n = s[k];
                        if (n == '!') {
                            std::string_view after = s.substr(k + 1);
                            if (after.size() < 2 && cut_prefix_ci(after, "--")) {
                                srcdoc_lost();
                                return;
                            }
                            if (after.substr(0, 2) == "--") {
                                c.srcdoc = SdCommentStart;
                                k += 3;
                            } else {
                                c.srcdoc = SdBogus;   // a DOCTYPE, CDATA outside foreign content
                                k += 1;
                            }
                            break;
                        }
                        if (n == '?') {
                            c.srcdoc = SdBogus;
                            k += 1;
                            break;
                        }
                        bool end = n == '/';
                        if (end) {
                            ++k;
                            if (k == s.size()) {
                                srcdoc_lost();
                                return;
                            }
                            if (!letter(s[k])) {
                                c.srcdoc = SdBogus;   // </> and </ x> end at the first >
                                break;
                            }
                        } else if (!letter(n)) {
                            break;                    // a < that is text
                        }
                        size_t e = k;
                        while (e < s.size() && !srcdoc_tag_end(s[e])) {
                            ++e;
                        }
                        if (e == s.size()) {
                            srcdoc_lost();            // the name runs on past the run
                            return;
                        }
                        c.srcdoc = SdBeforeName;
                        c.srcdoc_raw = 0;
                        if (!end) {
                            std::string_view name = s.substr(k, e - k);
                            for (size_t r = 0; r < std::size(SrcdocElements); ++r) {
                                if (same_ci(name, SrcdocElements[r])) {
                                    c.srcdoc_raw = uint8_t(r + 1);
                                }
                            }
                            for (std::string_view lost : SrcdocLostElements) {
                                if (same_ci(name, lost)) {
                                    c.srcdoc_raw = SrcdocLost;
                                }
                            }
                        }
                        k = e;
                        break;
                    }
                    case SdBeforeName:
                        // after a tag's name, a value or a /: = here begins a name
                        if (ch == '>') {
                            srcdoc_tag_closed();
                        } else if (!html_space(ch) && ch != '/') {
                            c.srcdoc = SdAttrName;
                        }
                        ++k;
                        break;
                    case SdAttrName:
                        if (html_space(ch)) {
                            c.srcdoc = SdAfterName;
                        } else if (ch == '/') {
                            c.srcdoc = SdBeforeName;
                        } else if (ch == '=') {
                            c.srcdoc = SdBeforeValue;
                        } else if (ch == '>') {
                            srcdoc_tag_closed();
                        }
                        ++k;
                        break;
                    case SdAfterName:
                        if (ch == '/') {
                            c.srcdoc = SdBeforeName;
                        } else if (ch == '=') {
                            c.srcdoc = SdBeforeValue;
                        } else if (ch == '>') {
                            srcdoc_tag_closed();
                        } else if (!html_space(ch)) {
                            c.srcdoc = SdAttrName;
                        }
                        ++k;
                        break;
                    case SdBeforeValue:
                        if (ch == '"') {
                            c.srcdoc = SdDq;
                        } else if (ch == '\'') {
                            c.srcdoc = SdSq;
                        } else if (ch == '>') {
                            srcdoc_tag_closed();
                        } else if (!html_space(ch)) {
                            c.srcdoc = SdUnquoted;
                        }
                        ++k;
                        break;
                    case SdDq:
                    case SdSq: {
                        size_t q = s.find(c.srcdoc == SdDq ? '"' : '\'', k);
                        if (q == std::string_view::npos) {
                            return;
                        }
                        c.srcdoc = SdBeforeName;      // after a quoted value: as before a name
                        k = q + 1;
                        break;
                    }
                    case SdUnquoted:
                        if (html_space(ch)) {
                            c.srcdoc = SdBeforeName;
                        } else if (ch == '>') {
                            srcdoc_tag_closed();
                        }
                        ++k;
                        break;
                    case SdCommentStart:
                        c.srcdoc = ch == '-' ? SdCommentStartDash : ch == '>' ? SdText : SdComment;
                        ++k;
                        break;
                    case SdCommentStartDash:
                        c.srcdoc = ch == '-' ? SdCommentEnd : ch == '>' ? SdText : SdComment;
                        ++k;
                        break;
                    case SdComment: {
                        size_t d = s.find('-', k);
                        if (d == std::string_view::npos) {
                            return;
                        }
                        c.srcdoc = SdCommentEndDash;
                        k = d + 1;
                        break;
                    }
                    case SdCommentEndDash:
                        c.srcdoc = ch == '-' ? SdCommentEnd : SdComment;
                        ++k;
                        break;
                    case SdCommentEnd:
                        c.srcdoc = ch == '>' ? SdText : ch == '!' ? SdCommentEndBang : ch == '-' ? SdCommentEnd
                                                                                                : SdComment;
                        ++k;
                        break;
                    case SdCommentEndBang:
                        c.srcdoc = ch == '-' ? SdCommentEndDash : ch == '>' ? SdText : SdComment;
                        ++k;
                        break;
                    case SdBogus: {
                        size_t g = s.find('>', k);
                        if (g == std::string_view::npos) {
                            return;
                        }
                        c.srcdoc = SdText;
                        k = g + 1;
                        break;
                    }
                    default: {   // SdRaw, SdRcdata: up to the element's own end tag
                        std::string_view name = SrcdocElements[c.srcdoc_raw - 1];
                        size_t lt = s.find('<', k);
                        if (lt == std::string_view::npos) {
                            return;
                        }
                        std::string_view rest = s.substr(lt);
                        if (c.srcdoc_raw == 1 && (rest.substr(0, 4) == "<!--" || cut_prefix_ci(rest, "<!--"))) {
                            srcdoc_lost();            // a script's escaped text, or perhaps
                            return;
                        }
                        size_t want = 2 + name.size();
                        if (rest.size() <= want) {
                            if (rest.size() == 1 || (rest[1] == '/' && cut_prefix_ci(rest.substr(2), name))) {
                                srcdoc_lost();        // an end tag the run's end cuts, perhaps
                                return;
                            }
                            k = lt + 1;
                            break;
                        }
                        if (rest[1] == '/' && same_ci(rest.substr(2, name.size()), name)
                            && srcdoc_tag_end(rest[want])) {
                            c.srcdoc = SdBeforeName;  // the end tag, read as a tag to its >
                            c.srcdoc_raw = 0;
                            k = lt + want;
                            break;
                        }
                        k = lt + 1;
                        break;
                    }
                }
            }
        }

        bool HtmlScanner::url_char(char ch) noexcept {
            if (c.url_field) {
                if (ch == ':') {
                    error = "a colon after a field at a URL's start, which the field and the template's text "
                            "would make a scheme of together";
                    return false;
                }
                if (ch == '/' || ch == '?' || ch == '#') {
                    c.url_field = false;
                }
            }
            if (c.url == HuNone) {
                if ((unsigned char)ch > 0x20) {
                    c.url = (ch == '?' || ch == '#') ? HuQuery : HuPre;
                }
            } else if (c.url == HuPre && (ch == '?' || ch == '#')) {
                c.url = HuQuery;
            }
            return true;
        }

        size_t HtmlScanner::url(std::string_view s, size_t i) {
            for (; i < s.size(); ++i) {
                char ch = s[i];
                if (!url_char(ch)) {
                    return s.size();
                }
                out.push_back(ch);
            }
            return i;
        }

        void HtmlScanner::push_token(char ch) {
            js_tokens.push_back(ch);
            if (js_tokens.size() > 64) [[unlikely]] {
                size_t cut = js_tokens.size() - 32;
                char at = js_tokens[cut];
                if ((at == '+' || at == '-') && js_tokens[cut - 1] == at) {
                    size_t b = cut;
                    while (b > 0 && js_tokens[b - 1] == at) {
                        --b;
                    }
                    if ((cut - b) % 2 != 0) {
                        --cut;
                    }
                }
                js_tokens.erase(0, cut);
            }
        }

        size_t HtmlScanner::js_wide_space(std::string_view s, size_t i) noexcept {
            unsigned char a = (unsigned char)s[i];
            unsigned char b = i + 1 < s.size() ? (unsigned char)s[i + 1] : 0;
            unsigned char d = i + 2 < s.size() ? (unsigned char)s[i + 2] : 0;
            if (a == 0xC2 && b == 0xA0) {
                return 2;
            }
            bool space = (a == 0xE1 && b == 0x9A && d == 0x80) || (a == 0xE2 && b == 0x80 && d <= 0x8A && d >= 0x80)
                || (a == 0xE2 && b == 0x80 && d == 0xAF) || (a == 0xE2 && b == 0x81 && d == 0x9F)
                || (a == 0xE3 && b == 0x80 && d == 0x80) || (a == 0xEF && b == 0xBB && d == 0xBF);
            return space ? 3 : 0;
        }

        size_t HtmlScanner::js(std::string_view s, size_t i) {
            if (c.js_tail != JtNone && i < s.size()) {
                char ch = s[i];
                bool joins = (ident_char(ch) && !js_wide_break(s, i) && !js_wide_space(s, i)) || ch == '+'
                    || ch == '-';
                if (c.js_tail == JtAny && joins) {
                    error = "a JavaScript token that branches of the template end differently and the text "
                            "after them continues";
                    return s.size();
                }
                c.js_tail = JtNone;   // taken up into js_tokens by run()
                c.js_tail_size = 0;
            }
            while (i < s.size()) {
                char ch = s[i];
                if ((unsigned char)ch >= 0x80) {
                    // U+2028, U+2029: line terminators of JavaScript; the
                    // spaces beyond ASCII: spaces; neither a token
                    bool wide_break = js_wide_break(s, i);
                    size_t wide = wide_break ? 3 : js_wide_space(s, i);
                    if (wide) {
                        out.append(s.substr(i, wide));
                        if (!js_tokens.empty() && js_tokens.back() != ' ') {
                            push_token(' ');
                        }
                        js_line = js_line || wide_break;
                        js_line_assumed = js_line_assumed && !wide_break;
                        i += wide;
                        continue;
                    }
                }
                // The start of a line, where --> is a comment, ends at a
                // token: a character that is no space of JavaScript (tab,
                // \v, \f, space, the wide ones above) and no comment's
                // opening. Exact within a run both ways (in an attribute's
                // value the template's text is written as it is, comments
                // too); at a run's start see js_line_assumed
                if (ch == '\n' || ch == '\r') {
                    js_line = true;
                    js_line_assumed = false;
                } else if (ch != '\t' && ch != '\v' && ch != '\f' && ch != ' '
                           && !(ch == '-' && js_line && s.substr(i, 3) == "-->")
                           && !(ch == '/' && i + 1 < s.size() && s[i + 1] == '*')) {
                    js_line = false;   // a token on this line (a block comment is no token)
                }
                if (ch == '"' || ch == '\'' || ch == '`') {
                    settle_js();
                    out.push_back(ch);
                    c.state = ch == '"' ? HsJsDq : ch == '\'' ? HsJsSq : HsJsTmpl;
                    js_tokens.clear();
                    return i + 1;
                }
                if (ch == '/') {
                    settle_js();
                    if (i + 1 < s.size() && s[i + 1] == '/') {
                        c.state = HsJsLineComment;
                        return i + 2;
                    }
                    if (i + 1 < s.size() && s[i + 1] == '*') {
                        c.state = HsJsBlockComment;
                        return i + 2;
                    }
                    uint8_t ctx = c.js;
                    if (ctx == HjUnknown) {
                        error = "a slash that could start a division or a regular expression";
                        return s.size();
                    }
                    out.push_back('/');
                    js_tokens.clear();
                    if (ctx == HjRegexp) {
                        c.state = HsJsRegexp;
                        return i + 1;
                    }
                    c.js = HjRegexp;
                    return i + 1;
                }
                if (ch == '<' && s.substr(i, 4) == "<!--") {
                    settle_js();
                    c.state = HsJsLineComment;   // an HTML-like comment of JavaScript
                    return i + 4;
                }
                if (ch == '-' && js_line && s.substr(i, 3) == "-->") {
                    // only where nothing but spaces and comments stands
                    // before it on its line: elsewhere i-->0 is i-- > 0
                    if (js_line_assumed && c.delim != HdNone) {
                        // a value's text before this run is not seen, and
                        // the browser reads the --> as this reading does
                        // only at a line's start (i{{/**/}}-->x is i-- > x)
                        error = "an HTML-like comment (-->) at the start of a run of a handler's text, whose line "
                                "the text before the action may have begun";
                        return s.size();
                    }
                    settle_js();
                    c.state = HsJsLineComment;
                    return i + 3;
                }
                if (ch == '#' && i + 1 < s.size() && s[i + 1] == '!') {
                    settle_js();
                    c.state = HsJsLineComment;   // a hashbang
                    return i + 2;
                }
                if (ch == '#') {
                    settle_js();
                    out.push_back(ch);
                    js_tokens.clear();
                    ++i;
                    continue;
                }
                if (ch == '{' || ch == '}') {
                    if (c.braces > 0) {
                        if (ch == '{') {
                            if (c.depth[c.braces - 1] == 255) {
                                error = "more than 255 braces open inside a template literal's ${";
                                return s.size();
                            }
                            ++c.depth[c.braces - 1];
                        } else if (c.depth[c.braces - 1] == 0) {
                            settle_js();
                            --c.braces;
                            out.push_back('}');
                            c.state = HsJsTmpl;
                            js_tokens.clear();
                            return i + 1;
                        } else {
                            --c.depth[c.braces - 1];
                        }
                    }
                    out.push_back(ch);
                    js_tokens.clear();
                    c.js = HjRegexp;
                    ++i;
                    continue;
                }
                out.push_back(ch);
                if (!html_space(ch)) {
                    push_token(ch);
                } else if (!js_tokens.empty() && js_tokens.back() != ' ') {
                    push_token(' ');
                }
                ++i;
            }
            settle_js();
            return i;
        }

        bool HtmlScanner::literal_markup(std::string_view s, size_t i) const noexcept {
            if (c.element != HeScript || c.delim != HdNone) {
                return false;
            }
            std::string_view rest = s.substr(i, 8);
            for (std::string_view w : {std::string_view("<!--"), std::string_view("<script"),
                                       std::string_view("</script")}) {
                if (rest.size() >= w.size() ? same_ci(rest.substr(0, w.size()), w)
                                            : i + rest.size() == s.size() && cut_prefix_ci(rest, w)) {
                    return true;
                }
            }
            return false;
        }

        size_t HtmlScanner::js_escape(std::string_view s, size_t i) {
            if (i + 1 == s.size()) {
                out.push_back('\\');
                open_escape = true;
                return s.size();
            }
            if (s[i + 1] == '<' && literal_markup(s, i + 1)) {
                out.append("\\x3C");
                return i + 2;
            }
            out.push_back('\\');
            out.push_back(s[i + 1]);
            return i + 2;
        }

        size_t HtmlScanner::js_string(std::string_view s, size_t i) {
            char quote = c.state == HsJsDq ? '"' : c.state == HsJsSq ? '\'' : '`';
            while (i < s.size()) {
                char ch = s[i];
                if (ch == '\\') {
                    i = js_escape(s, i);
                    continue;
                }
                if (ch == '<' && literal_markup(s, i)) {
                    out.append("\\x3C");
                    ++i;
                    continue;
                }
                if (ch == quote) {
                    out.push_back(ch);
                    c.state = HsJs;
                    c.js = HjDiv;
                    return i + 1;
                }
                if (quote == '`' && ch == '$' && i + 1 < s.size() && s[i + 1] == '{') {
                    if (c.braces == 8) {
                        // the ninth would share the eighth's count, and its } end the wrong one
                        error = "template literals nested more than 8 deep";
                        return s.size();
                    }
                    out.append("${");
                    c.depth[c.braces++] = 0;
                    c.state = HsJs;
                    c.js = HjRegexp;
                    js_tokens.clear();
                    return i + 2;
                }
                if (quote != '`' && (ch == '\n' || ch == '\r')) {
                    error = "a line break inside a JavaScript string";
                    return s.size();
                }
                out.push_back(ch);
                ++i;
            }
            return i;
        }

        size_t HtmlScanner::js_regexp(std::string_view s, size_t i) {
            bool in_class = false;
            while (i < s.size()) {
                char ch = s[i];
                if (ch == '\\') {
                    i = js_escape(s, i);
                    continue;
                }
                if (ch == '<' && literal_markup(s, i)) {
                    out.append("\\x3C");
                    ++i;
                    continue;
                }
                if (ch == '[') {
                    in_class = true;
                } else if (ch == ']') {
                    in_class = false;
                } else if (ch == '/' && !in_class) {
                    out.push_back(ch);
                    c.state = HsJs;
                    c.js = HjDiv;
                    js_tokens = "x";
                    return i + 1;
                } else if (ch == '\n' || ch == '\r') {
                    error = "a line break inside a JavaScript regular expression";
                    return s.size();
                }
                out.push_back(ch);
                ++i;
            }
            if (in_class) {
                error = "a field inside the character class of a JavaScript regular expression";
            }
            return i;
        }

        size_t HtmlScanner::css(std::string_view s, size_t i) {
            while (i < s.size()) {
                char ch = s[i];
                if (ch == '"' || ch == '\'') {
                    out.push_back(ch);
                    c.state = ch == '"' ? HsCssDq : HsCssSq;
                    c.url = HuNone;
                    return i + 1;
                }
                if (ch == '/' && i + 1 < s.size() && s[i + 1] == '*') {
                    c.state = HsCssBlockComment;
                    return i + 2;
                }
                if (ch == '/' && i + 1 < s.size() && s[i + 1] == '/') {
                    c.state = HsCssLineComment;
                    return i + 2;
                }
                if (ch == '(' && i >= 3 && (s[i - 1] | 32) == 'l' && (s[i - 2] | 32) == 'r' && (s[i - 3] | 32) == 'u'
                    && (i == 3 || !ident_char(s[i - 4]))) {
                    out.push_back('(');
                    size_t j = i + 1;
                    while (j < s.size() && css_space(s[j])) {
                        out.push_back(s[j++]);
                    }
                    if (j < s.size() && (s[j] == '"' || s[j] == '\'')) {
                        out.push_back(s[j]);
                        c.state = s[j] == '"' ? HsCssDqUrl : HsCssSqUrl;
                        c.url = HuNone;
                        return j + 1;
                    }
                    c.state = HsCssUrl;
                    c.url = HuNone;
                    return j;
                }
                out.push_back(ch);
                ++i;
            }
            return i;
        }

        size_t HtmlScanner::css_escape(std::string_view s, size_t i) {
            out.push_back('\\');
            if (i + 1 == s.size()) {
                open_escape = true;
                return s.size();
            }
            out.push_back(s[i + 1]);
            return i + 2;
        }

        size_t HtmlScanner::css_string(std::string_view s, size_t i) {
            char quote = c.state == HsCssDq ? '"' : '\'';
            while (i < s.size()) {
                char ch = s[i];
                if (ch == '\\') {
                    i = css_escape(s, i);
                    continue;
                }
                if (ch == quote) {
                    out.push_back(ch);
                    c.state = HsCss;
                    c.url = HuNone;
                    c.url_field = false;
                    return i + 1;
                }
                if (!url_char(ch)) {
                    return s.size();
                }
                out.push_back(ch);
                ++i;
            }
            return i;
        }

        size_t HtmlScanner::css_url(std::string_view s, size_t i) {
            while (i < s.size()) {
                char ch = s[i];
                if (ch == '\\') {
                    i = css_escape(s, i);
                    continue;
                }
                bool close = c.state == HsCssDqUrl ? ch == '"' : c.state == HsCssSqUrl ? ch == '\'' : ch == ')';
                if (close) {
                    out.push_back(ch);
                    c.state = HsCss;
                    c.url = HuNone;
                    c.url_field = false;
                    return i + 1;
                }
                if (!url_char(ch)) {
                    return s.size();
                }
                out.push_back(ch);
                ++i;
            }
            return i;
        }
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        size_t html_text_room(uint32_t code, size_t most) noexcept {
            constexpr size_t floor = size_t(16) << 20;
            return html_escape_shrinks(code) ? std::max(most, floor) : most;
        }

        bool HtmlScanner::same_ci(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (html_lower(a[i]) != html_lower(b[i])) {
                    return false;
                }
            }
            return true;
        }

        size_t HtmlScanner::text(std::string_view s, size_t i) {
            size_t lt = s.find('<', i);
            if (lt == std::string_view::npos) {
                out.append(s.substr(i));
                return s.size();
            }
            out.append(s.substr(i, lt - i));
            if (s.substr(lt, 4) == "<!--") {
                c.state = HsComment;
                return lt + 4;
            }
            char next = lt + 1 < s.size() ? s[lt + 1] : '\0';
            bool end = next == '/' && lt + 2 < s.size() && letter(s[lt + 2]);
            if (letter(next) || end) {
                size_t j = lt + (end ? 2 : 1);
                size_t b = j;
                // a tag's name, as the browser's tokenizer reads it: to a
                // space, / or > (<script.x> is no script)
                while (j < s.size() && !html_space(s[j]) && s[j] != '/' && s[j] != '>') {
                    ++j;
                }
                tag_name.assign(s.substr(b, j - b));
                end_tag = end;
                out.append(s.substr(lt, j - lt));
                c.state = HsTag;
                c.element = HeNone;
                c.script_js = true;
                c.type_read = false;
                // what follows the run could go on with the name (HtmlTagCut)
                c.tag_name_cut = TnNone;
                if (j == s.size()) {
                    bool special = same_ci(tag_name, "script") || same_ci(tag_name, "style")
                        || same_ci(tag_name, "title") || same_ci(tag_name, "textarea");
                    bool prefix = cut_prefix_ci(tag_name, "script") || cut_prefix_ci(tag_name, "style")
                        || cut_prefix_ci(tag_name, "title") || cut_prefix_ci(tag_name, "textarea");
                    c.tag_name_cut = end ? TnName : special ? TnSpecial : prefix ? TnPrefix : TnName;
                }
                c.nonce_tag = 0;
                if (!end) {
                    if (same_ci(tag_name, "script")) {
                        c.element = HeScript;
                        c.nonce_tag = 1;
                    } else if (same_ci(tag_name, "style")) {
                        c.element = HeStyle;
                        c.nonce_tag = 1;
                    } else if (same_ci(tag_name, "textarea")) {
                        c.element = HeTextarea;
                    } else if (same_ci(tag_name, "title")) {
                        c.element = HeTitle;
                    }
                }
                return j;
            }
            if (next == '!' && s.size() - lt >= 9 && same_ci(s.substr(lt + 2, 7), "doctype")) {
                out.push_back('<');
                return lt + 1;
            }
            out.append("&lt;");
            return lt + 1;
        }

        void HtmlScanner::srcdoc_lost() noexcept {
            c.srcdoc = SdRaw;
            c.srcdoc_raw = SrcdocLost;
        }

        void HtmlScanner::settle_js() noexcept {
            if (!js_tokens.empty()) {
                c.js = js_after(js_tokens);
            }
        }

        const stencil_functions& html_builtin_functions() {
            static root_ptr<stencil_functions> table =
                make_tracked<stencil_functions>(html_functions(stencil_functions::builtin()));
            return *table;
        }
    }

    expected<html_stencil, stencil_error> html_stencil::parse(const string& source) noexcept {
        static const stencil_functions& table = detail::html_builtin_functions();
        return _parse(source, table);
    }

    expected<html_stencil, stencil_error> html_stencil::parse(const string& source, const stencil_functions& functions) {
        return _parse(source, detail::html_functions(functions));
    }

    html_stencil::html_stencil(const string& source)
    : html_stencil(parse(source).value()) {
    }

    html_stencil::html_stencil(const string& source, const stencil_functions& functions)
    : html_stencil(parse(source, functions).value()) {
    }

    size_t html_stencil::render_to(span<char> buffer, const value& data) const {
        return _stencil.render_to(buffer, data);
    }

    auto html_stencil::render_to(span<char> buffer, const value& data,
                                              const stencil_options& options) const -> expected<size_t, stencil_error> {
        return _stencil.render_to(buffer, data, options);
    }

    namespace detail {
        bool html_nonce_valid(std::string_view nonce) noexcept {
            if (nonce.size() < 16 || nonce.size() > 128) {
                return false;
            }
            for (char c : nonce) {
                bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+'
                       || c == '/' || c == '=' || c == '-' || c == '_';
                if (!ok) {
                    return false;
                }
            }
            return true;
        }
    }

    auto html_stencil::render(const value& data, const html_render_options& options) const
        -> expected<string, stencil_error> {
        if (!options.nonce.empty() && !detail::html_nonce_valid(options.nonce.as_string_view())) {
            return unexpected<stencil_error>(stencil_error(0, 1, 1, "the nonce is not 16 to 128 characters of base64"));
        }
        char room[1024];
        growing_sink out(room, sizeof room);
        detail::StencilBudget budget{options.max_output, options.max_steps, nullptr, options.max_depth,
                                     options.nonce.as_string_view()};
        detail::stencil_render<true>(detail::StencilSetAccess::state(_stencil), 0, out, data, &budget, nullptr);
        if (budget.why) {
            return unexpected<stencil_error>(stencil_error(0, 1, 1, budget.why));
        }
        return out.text();
    }
}
