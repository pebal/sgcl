//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::html_to_text on any page (DESIGN 615). The first byte picks the width,
// the links' style, the images and a small max_output; the rest is the page.
// What must hold: the text is valid UTF-8 (the parser reads any byte as
// text), ends with a line feed, is no longer than max_output, is the same
// twice; with no limit hit, a width's lines are no wider than the width but
// for one word, a table's or a pre's (not checked: they may be).
// Built with libFuzzer: tests/fuzz/run.sh tests/txt/fuzz/html_text_fuzz.cpp 300
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    const uint8_t mode = bytes[0];
    std::string_view page(reinterpret_cast<const char*>(bytes + 1), size - 1);
    txt::html_text_options o;
    o.width = (mode & 3) == 0 ? 0 : (mode & 3) == 1 ? 10 : 78;
    o.links = txt::link_style((mode >> 2) % 3);
    o.images = (mode >> 4) & 1;
    o.max_output = (mode >> 5) & 1 ? 200 : size_t(4) << 20;
    string html(page);
    string text = txt::html_to_text(html, o);
    sgcl_fuzz::output(2 * text.size());
    check(utf8::valid(text.as_string_view()));
    check(!text.empty() && text.as_string_view().back() == '\n');
    check(text.size() <= std::max<size_t>(o.max_output, 4));
    check(txt::html_to_text(html, o) == text);
    return 0;
}
