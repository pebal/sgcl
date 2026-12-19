// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a string_view kept (RULES 4 "Text in", 3.5), code
// V1 — a field whose type is a std::basic_string_view or holds one, and a view captured by a lambda handed to a call
// that keeps the lambda. A view is a parameter and a local; a field or a deferred capture outlives the call whose
// caller holds the text. Each line with an "expect:" comment says what the lint must find on it; a line without one
// must give nothing.
#include <sgcl/core/core.h>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using namespace sgcl;

struct Token {
    std::string_view text;  // expect: V1
    int line = 0;
};

struct Lexer {  // expect: P2: a raw position beside its text, no zeroing destructor
    Token current;                                   // expect: V1: a struct that holds one
    string_view aliased;                             // expect: V1: the sgcl alias is the same type
    std::u32string_view wide;                        // expect: V1: every character type
    std::string_view many[2];                        // expect: V1: an array of them
    std::optional<std::string_view> label;           // expect: V1
    std::pair<int, std::string_view> named;          // expect: V1
    std::tuple<int, Token> packed;                   // expect: V1: through a pack
    std::vector<std::string_view> names;             // expect: V1: a container of views
    std::map<std::string_view, int> index;           // expect: V1
    vector<std::string_view> managed;                // expect: V1: an sgcl container of views
    const std::string_view* at = nullptr;            // expect: P1: a pointer to a view is no view (P1: the unit makes string_view managed, as vector<string_view> elements)
    std::function<void(std::string_view)> on_text;   // expect: none: a signature holds no view
    std::span<const std::string_view> seen;          // expect: V2: a span (V1 none: a view of views kept elsewhere)
    std::hash<std::string_view> hasher;              // expect: none: a functor
    string kept;                                     // expect: none: the text kept
    string_slice piece;                              // expect: none: a piece with its owner
};

template<class T>
struct Holder {
    T value;                // expect: none: a template parameter, its user's field
    std::string_view name;  // expect: V1: written so in the template
};

// a field whose type depends on a template parameter, read as the template wrote it
template<class C>
struct DepView {
    std::basic_string_view<C> text;                  // expect: V1
    sgcl::basic_string_view<C> aliased;              // expect: V1: the sgcl alias of std's template
    std::optional<sgcl::basic_string_view<C>> maybe; // expect: V1
    std::vector<std::basic_string_view<C>> many;     // expect: V1
    std::vector<C> chars;                            // expect: none
    C one;                                           // expect: none: a template parameter, its user's
};

void keep(function<void()> f);

size_t deferred(std::string_view text, const string& s) {
    Holder<std::string_view> held{text, text};  // expect: none: a local
    std::thread t([text] { (void)text.size(); });  // expect: V1
    t.join();
    keep([text] { (void)text; });                        // expect: V1
    keep([&text] { (void)text; });                       // expect: T1, V1
    keep([v = std::string_view(s)] { (void)v; });        // expect: V1: an init capture
    keep([pieces = std::vector<std::string_view>{text}] { (void)pieces; });  // expect: V1
    keep([s] { (void)s; });                              // expect: none: the string itself
    auto now = [text] { return text.size(); };          // expect: none: called here
    std::string_view local = text;                       // expect: none: a local
    return now() + local.size() + held.value.size();
}
