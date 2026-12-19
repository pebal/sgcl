//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Views across the shared library's boundary (ctest shared_mapper, DESIGN
// 589): a type described in the library (its describe out of line, in
// src/) has the operations of its fields made in the library's image, the
// program's view of such a field's type the program's own. The two tables
// of one type are two objects; a view is found for a value by the type's
// identity (same_ops), never by the address of its table. Linked with the
// shared library in both configurations, as shared_exceptions; every case
// prints `ok` or `FAILED`, the program fails when one fails.
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/graph.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/http/cookie_jar.h>

#include <cstdio>
#include <string_view>

namespace {
    using namespace sgcl;
    using net::http::detail::JarFile;
    using net::http::detail::JarRecord;

    int failed = 0;

    void expect(const char* name, bool ok, std::string_view got) {
        std::printf("%s %s\n", ok ? "ok    " : "FAILED", name);
        if (!ok) {
            std::printf("  got: %.*s\n", int(got.size()), got.data());
        }
        failed += !ok;
    }

    JarFile jar() {
        JarFile f;
        f.version = 1;
        JarRecord r;
        r.name = "a";
        r.domain = "d";
        f.cookies.push_back(r);
        return f;
    }
}

int main() {
    // JarFile's fields described by the library: the records in its vector
    // have the library's operations, the view the program's
    const JarFile f = jar();
    auto view = mapper_view<JarRecord>({{"name", &JarRecord::name}});
    auto text = encoding::json::stringify(f, view);
    const std::string_view got = text ? text->as_string_view() : std::string_view("error");
    expect("json::stringify: the program's view of a type the library describes", got == R"({"version":1,"cookies":[{"name":"a"}]})", got);
    auto back = encoding::json::parse<JarFile>(R"({"version":1,"cookies":[{"name":"b","domain":"x"}]})", mapper<JarRecord>({{"name", &JarRecord::name, &JarRecord::name}}));
    expect("json::parse: the program's mapper of a type the library describes", back && back->cookies.size() == 1 && back->cookies[0].name == "b" && back->cookies[0].domain.empty(),
           back ? std::string_view("parsed") : std::string_view("error"));
    const string shown = encoding::debug_string(f, view);
    expect("debug_string through the program's view", shown.as_string_view() == R"({version: 1, cookies: [{name: "a"}]})", shown.as_string_view());
    return failed ? 1 : 0;
}
