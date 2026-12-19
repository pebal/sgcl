//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::css_selector over a parsed page of 2000 rows of a table and a list of
// items. No reference on this machine: Go's standard library has no CSS
// selectors (cascadia is not in the module cache), Python's neither; the
// numbers are compared with earlier runs.
//
//   css <case>
//
//   parse     css_selector::parse of "div.item > a[href]:not(.x)"
//   class     select(".item") over the page, ns an element of the page
//   child     select("table tr:nth-child(2n+1) > td.v"), ns an element
//   has       select("li:has(> a[href])"), ns an element
//   inline    inline_css of 4000 paragraphs and three rules, ns a call
//   inline-collide, inline-spread
//             inline_css of 300 spans of class x among fillers, eight rules
//             .x{...}: in -collide the 300 spans' orders (the numbers the
//             parser gives the nodes, which keyed the inlining's tables
//             before DESIGN 658) are multiples of P, the buckets
//             std::unordered_map<size_t, ...> has for 300 keys, so under
//             std::hash of libc++ (the identity) all 300 share one bucket; in
//             -spread the same count of nodes and spans, each span's order in
//             a bucket of its own; ns a call.
//             Both check the orders they claim (HtmlBuilder::data, the
//             parser's own numbers) and that the colliding ones share a
//             bucket under std::hash
//   minify    txt::minify_css of a sheet of 400 rules (comments, white space,
//             colours, zero lengths, calc(), @media), 113 160 bytes to 82 070, ns a sheet
//   minify-small  txt::minify_css of one rule, 120 bytes to 85, ns a sheet
//
// No reference for minify either: Go's standard library has no CSS, and no
// minifier (esbuild, lightningcss, csso) is installed here.
#include <benchmarks/common.h>
#include <sgcl/txt.h>
#include <src/txt/html_state.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

using namespace sgcl;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: css <parse|class|child|has|inline|inline-collide|inline-spread|minify|minify-small>\n");
        return 2;
    }
    std::string what = argv[1];
    if (what == "inline" || what == "inline-collide" || what == "inline-spread") {
        std::string html;
        std::string css;
        if (what == "inline") {
            html = "<html><head></head><body>";
            for (int i = 0; i < 4000; ++i) {
                html += i % 4 ? "<p class=a>text</p>" : "<div class=b><p>text</p></div>";
            }
            html += "</body></html>";
            css = ".a{color:red} p{margin:0} .b{padding:1px}";
        } else {
            constexpr size_t K = 300;
            std::unordered_map<size_t, int> probe;
            for (size_t i = 0; i < K; ++i) {
                probe[i] = 0;
            }
            const size_t buckets = probe.bucket_count();
            // the document's first nodes: the document, html, head, body (orders 0..3)
            std::vector<size_t> orders;
            for (size_t m = 1; m <= K; ++m) {
                orders.push_back(what == "inline-collide" ? m * buckets : m * buckets + m);
            }
            html = "<html><head></head><body>";
            size_t next = 4;
            for (size_t o : orders) {
                for (; next < o; ++next) {
                    html += "<span></span>";
                }
                html += "<span class=x></span>";
                ++next;
            }
            html += "</body></html>";
            for (int r = 0; r < 8; ++r) {
                css += ".x{c" + std::to_string(r) + ":v}";
            }
            // the orders checked against the parser's, and the buckets against std::hash's
            auto doc = txt::html_document::parse(string(html));
            std::vector<size_t> seen;
            for (const txt::html_node& e : doc.select(".x")) {
                seen.push_back(txt::detail::HtmlBuilder::data(e)->order);
            }
            std::unordered_map<size_t, int> table;
            for (size_t o : seen) {
                table[o] = 0;
            }
            size_t most = 0;
            for (size_t o : seen) {
                most = std::max(most, table.bucket_size(table.bucket(o)));
            }
            const bool collide = what == "inline-collide";
            if (seen != orders || (collide ? most != K : most != 1)) {
                std::fprintf(stderr, "css %s: the orders or the buckets are not what the case claims (bucket %zu)\n",
                             what.c_str(), most);
                return 1;
            }
        }
        string h(html), c(css);
        size_t out = txt::inline_css(h, c).size();   // warm-up: the first run's pages and tables
        auto t0 = bench::Clock::now();
        size_t calls = 0;
        double wall = 0;
        do {
            out += txt::inline_css(h, c).size();
            ++calls;
            wall = bench::seconds_since(t0);
        } while (wall < 0.4);
        if (out == 42) {
            std::printf(" ");
        }
        std::printf("css %s variant=sgcl ns/op=%.2f\n", what.c_str(), wall * 1e9 / double(calls));
        return 0;
    }
    std::string page = "<html><body><table>";
    for (int i = 0; i < 2000; ++i) {
        page += "<tr><td class=k>" + std::to_string(i) + "</td><td class=v>x</td></tr>";
    }
    page += "</table><ul>";
    for (int i = 0; i < 2000; ++i) {
        page += i % 3 ? "<li class=item><a href=/x>a</a></li>" : "<li class=item><span>s</span></li>";
    }
    page += "</ul></body></html>";
    auto doc = txt::html_document::parse(string(page));
    size_t elements = doc.select("*").size();
    auto run = [&](auto f, size_t per) {
        auto t0 = bench::Clock::now();
        size_t calls = 0, acc = 0;
        double wall = 0;
        do {
            acc += f();
            calls += per;
            wall = bench::seconds_since(t0);
        } while (wall < 2.0);
        if (acc == 42) {
            std::printf(" ");
        }
        return wall * 1e9 / double(calls);
    };
    double ns = 0;
    // one rule of a sheet: what a hand-written stylesheet holds
    auto rule = [](int k) {
        std::string n = std::to_string(k);
        return "/* section " + n + " */\n.menu-" + n + " > a , .menu-" + n + " b:hover {\n  color : #FF0000 ;\n"
               "  margin: 0px 0.5em ;\n  padding: 0% 10px;\n  background-color: white;\n"
               "  width: calc(100% - 0px);\n  font-family: \"Helvetica Neue\", Arial, sans-serif;\n}\n"
               "@media (max-width: 600px) {\n  .x-" + n + " { display : none ; }\n}\n";
    };
    if (what == "minify" || what == "minify-small") {
        std::string text;
        if (what == "minify") {
            for (int k = 0; k < 400; ++k) {
                text += rule(k);
            }
        } else {
            text = ".menu > a , .menu b {\n  color : #FF0000 ;\n  margin: 0px 0.5em ;\n"
                   "  width: calc(100% - 0px);\n  background-color: white;\n}\n";
        }
        string sheet(text);
        // the case's property: the sheet shrinks, to under three quarters
        if (txt::minify_css(sheet).size() * 4 > sheet.size() * 3) {
            std::fprintf(stderr, "css: the sheet does not shrink\n");
            return 1;
        }
        ns = run([&] { return txt::minify_css(sheet).size(); }, 1);
    } else if (what == "parse") {
        string text("div.item > a[href]:not(.x)");
        ns = run([&] { return size_t(txt::css_selector::parse(text).has_value()); }, 1);
    } else {
        if (what != "class" && what != "child" && what != "has") {
            std::fprintf(stderr, "css: unknown case %s\n", what.c_str());
            return 2;
        }
        const char* sel = what == "class" ? ".item" : what == "child" ? "table tr:nth-child(2n+1) > td.v" : "li:has(> a[href])";
        txt::css_selector s(sel);
        ns = run([&] { return s.select(doc).size(); }, elements);
    }
    std::printf("css %s variant=sgcl ns/op=%.2f\n", what.c_str(), ns);
    return 0;
}
