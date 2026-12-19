//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

// The module specifiers of a JavaScript module, for http::assets' preload
// lists: a lexer of ECMAScript's tokens just deep enough to skip what can
// hold the word "import" without being one — strings, template literals
// (their ${ } nested, an explicit stack), comments, regular expression
// literals (a "/" after a token that ends an expression is a division: the
// previous significant token decides) — and to read
//     import "x";  import a, {b as c} from "x";  import * as n from "x";
//     export * from "x";  export * as n from "x";  export {a, b} from "x";
//     import("x")  (dynamic, listed apart: never preloaded)
// Nothing is evaluated. A misread costs a preload hint at most: the import
// map covers every file. Bounded: a file of at most JsImportsMaxBytes, at
// most JsImportsMaxSpecifiers found, templates and braces nested at most
// JsImportsMaxNesting deep (past any: the lexing stops, what was found
// kept); time linear in the text.
namespace sgcl::inline v1::net::http::detail {
    inline constexpr size_t JsImportsMaxBytes = size_t(16) << 20;
    inline constexpr size_t JsImportsMaxSpecifiers = 10000;
    inline constexpr size_t JsImportsMaxNesting = 256;

    // A specifier found: where its text lies in the source (inside the
    // quotes, escapes as written), and whether it is import()'s
    struct JsSpecifier {
        uint32_t at = 0;
        uint32_t size = 0;
        bool dynamic = false;
    };

    struct JsImports {
        std::vector<JsSpecifier> specifiers;
        bool truncated = false;   // a bound reached: the lexing stopped there
    };

    SGCL_API JsImports js_imports(std::string_view source);
}
