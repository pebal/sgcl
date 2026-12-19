//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::css_selector over a selector and a document from outside, split at
// the first NUL, each read from a buffer of exactly its size. What must hold:
//   - parse is a selector or an error with its byte inside the text;
//   - select gives elements in document order, each once, each matching the
//     selector (matches), and select_first is the first of them;
//   - a selector list "*, a" selects every element.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/css_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/txt.h>
#include <src/txt/css_state.h>    // the library's own: css_compile, HtmlBuilder
#include <tests/fuzz/input.h>

#include <cstdint>
#include <set>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data), size);
    size_t nul = in.find('\0');
    std::string_view sel = in.substr(0, nul);
    std::string_view html = nul == std::string_view::npos ? std::string_view("<div id=a class=b><p>x</p><p class=c>y</p></div>")
                                                          : in.substr(nul + 1);
    sgcl_fuzz::exact sel_bytes(sel);
    sgcl_fuzz::exact html_bytes(html);
    auto s = txt::detail::css_compile(std::string_view(sel_bytes.data(), sel.size()));
    if (!s) {
        check(s.error().offset() <= sel.size());
        return 0;
    }
    auto parsed = txt::css_selector::parse(string(sel));
    check(parsed.has_value());
    txt::html_document doc = txt::detail::HtmlBuilder::parse(std::string_view(html_bytes.data(), html.size()), {});
    auto found = parsed->select(doc);
    std::set<const void*> seen;
    for (const auto& e : found) {
        check(parsed->matches(e));
        check(seen.insert(txt::detail::HtmlBuilder::data(e)).second);
    }
    auto first = parsed->select_first(doc);
    check(found.empty() ? !first : first == found[0]);
    // the union with the universal selector is every element: "*" put in
    // front, as the selector may end in what runs to the end of the text (a
    // comment it opened, a string or a parenthesis left open) and would
    // take in what came after it
    auto all = txt::css_selector::parse(string("*"));
    auto both = txt::css_selector::parse(string("*, " + std::string(sel)));
    if (both) {
        check(both->select(doc).size() == all->select(doc).size());
    }
    return 0;
}
