//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// html_stencil on any input. The first byte picks the path; the rest is the
// input. What must hold:
//   - a template of any text is refused or renders, twice alike, render_to
//     telling render's size, valid UTF-8 from valid UTF-8, with any data
//     (a value that holds itself under two names among it); a render within
//     options whose max_output is the page's size writes the same page, and
//     one byte less is refused. A template is first rendered within small
//     limits (64 KiB, 65536 steps), and one past them is not rendered
//     unbounded: nested ranges over the data's lists write their product,
//     which a few hundred bytes of source make longer than any run's time;
//   - a value of any text, in each of the fixed contexts below, cannot leave
//     its context: in text and in an attribute no < > or quote of its own, a
//     URL never begins with a scheme other than http, https or mailto (nor
//     after a field that wrote nothing), a script string never closes, a
//     regular expression never ends early, a script never ends early, a
//     trusted srcset URL holds no comma, an attribute's name from data is
//     plain and of none of the unsafe names, a field the text follows with
//     a colon is http, https, mailto or #ZgotmplZ, a URL after spaces is
//     filtered as at its start, a handler's leading slash begins a pattern
//     whatever the handler before it ended with, text in an srcdoc
//     holds no markup after its two escapings, and a CSS value after the
//     template's / never begins with * (a comment).
// The template is read from libFuzzer's own buffer, never from a copy on the
// managed heap, where ASan does not see a read past the end.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/html_stencil_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    txt::value data_of(std::string_view v) {
        string s(v);
        txt::object ring;               // a value that holds itself under two names
        ring.set("a", ring);
        ring.set("b", ring);
        return txt::object{{"x", s}, {"n", 42}, {"b", true}, {"l", txt::list{s, 1.5}}, {"o", txt::object{{"k", s}}},
                           {"r", ring}};
    }

    void template_path(std::string_view in, uint8_t mode) {
        // parsed where libFuzzer's tools watch: from the input itself, of
        // exactly its size, the library's string kept only for the template
        auto t = txt::detail::HtmlStencilBuilder::make<txt::html_stencil>(in, string(in),
                                                                          txt::detail::html_builtin_functions());
        if (!t) {
            check(!t.error().message().empty());
            return;
        }
        // the data: a fixed text, or the input's first 16 bytes cut back to
        // a character's start (a cut character is invalid UTF-8 of the
        // data's own, which the page then rightly holds)
        size_t cut = in.size() < 16 ? in.size() : 16;
        while (cut > 0 && cut < in.size() && (static_cast<unsigned char>(in[cut]) & 0xC0) == 0x80) {
            --cut;
        }
        txt::value d = data_of(mode & 1 ? std::string_view("<script>\"'&") : in.substr(0, cut));
        // a page is what the template and the data make of it: the memory
        // is bounded per byte of the pages too (sgcl_fuzz::output)
        auto probe = t->render(d, txt::stencil_options{.max_output = 1 << 16, .max_steps = 1 << 16});
        sgcl_fuzz::output(probe.has_value() ? probe->size() : size_t(1) << 16);
        if (!probe) {
            check(!probe.error().message().empty() && probe.error().offset() == 0);
            return;
        }
        string a = t->render(d);
        check(*probe == a);
        string b = t->render(d);
        sgcl_fuzz::output(4 * a.size());   // a, b, the bounded page and the one a byte too long
        check(a == b);
        char room[64];
        check(t->render_to(span<char>(room, sizeof room), d) == a.size());
        check(!utf8::valid(in) || utf8::valid(a.as_string_view()));
        // within limits: the page that fits them exactly, and a byte less refused
        auto bounded = t->render(d, txt::stencil_options{.max_output = a.size(), .max_steps = UINT64_MAX});
        check(bounded.has_value() && *bounded == a);
        auto sized = t->render_to(span<char>(room, sizeof room), d,
                                  txt::stencil_options{.max_output = a.size(), .max_steps = UINT64_MAX});
        check(sized.has_value() && *sized == a.size());
        if (!a.empty()) {
            auto over = t->render(d, txt::stencil_options{.max_output = a.size() - 1, .max_steps = UINT64_MAX});
            check(!over.has_value() && !over.error().message().empty());
        }
    }

    // an attribute's name from data: plain letters and digits, of no kind
    // the escaper reads otherwise, none of Go's unsafe names (attr.go)
    bool plain_name(std::string_view n) {
        if (n == "ZgotmplZ") {
            return true;
        }
        if (n.empty()) {
            return false;
        }
        for (char ch : n) {
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))) {
                return false;
            }
        }
        static const char* refused[] = {
            "async", "challenge", "charset", "content", "crossorigin", "defer", "enctype", "form", "formenctype",
            "formmethod", "formnovalidate", "keytype", "language", "method", "novalidate", "pattern", "rel",
            "sandbox", "type", "value", "style", "srcset", "action", "archive", "background", "cite", "classid",
            "codebase", "data", "formaction", "href", "icon", "longdesc", "manifest", "poster", "profile",
            "usemap", "xmlns",
        };
        for (const char* r : refused) {
            if (n == r) {
                return false;
            }
        }
        return n.substr(0, 2) != "on" && n.find("src") == std::string_view::npos
            && n.find("uri") == std::string_view::npos && n.find("url") == std::string_view::npos;
    }

    bool lower_starts(std::string_view s, std::string_view prefix) {
        if (s.size() < prefix.size()) {
            return false;
        }
        for (size_t i = 0; i < prefix.size(); ++i) {
            char c = s[i];
            if (c >= 'A' && c <= 'Z') {
                c = char(c + 32);
            }
            if (c != prefix[i]) {
                return false;
            }
        }
        return true;
    }

    // what a field wrote between a context's prefix and suffix
    std::string_view between(const string& page, std::string_view pre, std::string_view post) {
        std::string_view p = page.as_string_view();
        check(p.size() >= pre.size() + post.size());
        check(p.substr(0, pre.size()) == pre);
        check(p.substr(p.size() - post.size()) == post);
        return p.substr(pre.size(), p.size() - pre.size() - post.size());
    }

    void context_path(std::string_view in, uint8_t mode) {
        struct Ctx {
            const char* pre;
            const char* post;
            const char* forbidden;   // bytes the field may not write
            int kind;                // 0 plain, 1 URL start, 2 script string (its quote among the forbidden
                                     // bytes), 3 a name, 4 a pattern, 5 a scheme,
                                     // 6 a CSS value after a /
            const char* field = "{{ x }}";
        };
        // the first table by (mode >> 1), the second by the low bits where
        // mode has 0x40 (the first table's seeds keep their contexts)
        static const Ctx more[] = {
            {"<a href=\"", "\">", "<>\"' ", 1, "{{ m }}{{ x }}"},          // the first field writes nothing
            {"<img srcset=\"", "\">", "<>\"' ,\t\n\f\r", 0, "{{ x | safe_url }}"},
            {"<a ", "=\"1\">", "<>\"' =", 3},
            {"<script>x = a - /", "/;</script>", "\n\r<>\"'", 4},
            {"<script>x = a < /", "/;</script>", "\n\r<>\"'", 4},
            {"<a href=\" ", "\">", "<>\"' ", 1},                          // after a space: still the start
            {"<a href=\"", "://x/\">", "<>\"' :/", 5},                    // the whole scheme
            {"<a onclick=\"f()\" onmouseover=\"/", "/\">", "\n\r<>\"'", 4},
            {"<iframe srcdoc=\"<p>", "</p>\">", "<>\"'", 0},             // text of the document, twice escaped
            {"<style>p{width:calc(1px/", ")}</style>", "<>\"'(){};\\/", 6},  // no * to open a comment with the /
        };
        static const Ctx contexts[] = {
            {"<p>", "</p>", "<>\"'", 0},
            {"<a title=\"", "\">", "<>\"'", 0},
            {"<a title='", "'>", "<>\"'", 0},
            {"<a title=", ">", "<>\"' \t\n\f\r=`", 0},
            {"<a href=\"", "\">", "<>\"' ", 1},
            {"<a href=\"/x?q=", "\">", "<>\"' &?#", 0},
            {"<script>var s = \"", "\";</script>", "\"'<>\n\r", 2},
            {"<script>var s = ", ";</script>", "<>\n\r", 0},
            {"<style>p { color: ", " }</style>", "<>\"'(){};\\", 0},
            {"<style>p { content: \"", "\" }</style>", "<>\"'\n", 0},
            {"<a onclick=\"f(", ")\">", "<>\"'", 0},
            {"<textarea>", "</textarea>", "<>", 0},
        };
        const Ctx& c = mode & 0x40 ? more[(mode & 0x3F) % (sizeof more / sizeof more[0])]
                                   : contexts[(mode >> 1) % (sizeof contexts / sizeof contexts[0])];
        std::string source = std::string(c.pre) + c.field + c.post;
        txt::html_stencil t{string(std::string_view(source))};
        string page = t.render(data_of(in));
        sgcl_fuzz::output(page.size());
        std::string_view field = between(page, c.pre, c.post);
        for (char ch : field) {
            for (const char* f = c.forbidden; *f; ++f) {
                check(ch != *f);
            }
        }
        if (c.kind == 1) {
            // no scheme but http, https and mailto
            size_t colon = field.find(':');
            if (colon != std::string_view::npos && field.substr(0, colon).find('/') == std::string_view::npos) {
                check(lower_starts(field, "http:") || lower_starts(field, "https:") || lower_starts(field, "mailto:"));
            }
        }
        if (c.kind == 3) {
            check(plain_name(field));
        }
        if (c.kind == 5) {
            // nothing but the three schemes, in any case, or the refusal
            std::string l(field);
            for (char& ch : l) {
                ch = ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch;
            }
            check(field == "#ZgotmplZ" || l == "http" || l == "https" || l == "mailto");
        }
        if (c.kind == 6) {
            check(field.empty() || field[0] != '*');
        }
        if (c.kind == 4) {
            // a pattern ends only at the suffix's slash: every slash of the field escaped
            for (size_t i = 0; i < field.size(); ++i) {
                if (field[i] == '\\') {
                    ++i;
                } else {
                    check(field[i] != '/');
                }
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    uint8_t mode = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    if (mode & 0x80) {
        context_path(rest, mode);
    } else {
        template_path(rest, mode);
    }
    return 0;
}
