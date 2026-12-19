//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The lexer of JavaScript module specifiers (http::assets) on any text. What
// must hold:
//   - never a crash, time linear in the text (libFuzzer's timeout);
//   - every specifier found lies inside the text, right after a quote ('
//     or "), and holds no line break (a string token's text);
//   - at most JsImportsMaxSpecifiers, more only with `truncated`;
//   - the same text gives the same specifiers (no state between calls);
//   - a prefix of `import "x";` before the text is found first, as
//     static: the lexing starts in a known state.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/js_imports_fuzz.cpp)
// or the library's own driver.
#include <src/net/http/detail/js_imports.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace {
    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace sgcl::net::http::detail;
    // the text in malloc memory of its exact size: ASan sees a read past it
    char* p = static_cast<char*>(std::malloc(size ? size : 1));
    std::memcpy(p, data, size);
    const std::string_view text(p, size);
    const JsImports a = js_imports(text);
    check(a.specifiers.size() <= JsImportsMaxSpecifiers);
    for (const auto& s : a.specifiers) {
        check(s.at >= 1 && uint64_t(s.at) + s.size <= size);
        const char q = text[s.at - 1];
        check(q == '"' || q == '\'');
        const std::string_view v = text.substr(s.at, s.size);
        check(v.find('\n') == std::string_view::npos && v.find('\r') == std::string_view::npos);
        check(v.find('\\') == std::string_view::npos);
    }
    const JsImports b = js_imports(text);
    check(a.specifiers.size() == b.specifiers.size() && a.truncated == b.truncated);
    for (size_t i = 0; i < a.specifiers.size(); ++i) {
        check(a.specifiers[i].at == b.specifiers[i].at && a.specifiers[i].size == b.specifiers[i].size &&
              a.specifiers[i].dynamic == b.specifiers[i].dynamic);
    }
    std::free(p);
    if (size < (size_t(1) << 20)) {
        const std::string prefixed = "import \"x\";\n" + std::string(reinterpret_cast<const char*>(data), size);
        const JsImports c = js_imports(prefixed);
        check(!c.specifiers.empty() && c.specifiers[0].at == 8 && c.specifiers[0].size == 1 && !c.specifiers[0].dynamic);
    }
    return 0;
}
