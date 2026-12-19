//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// problem::parse (RFC 9457, a peer's body) on any text. What must hold:
//   - never a crash, time linear in the text (libFuzzer's timeout);
//   - a problem parsed writes a JSON text that parses again to a problem
//     writing the same text (to_json a fixed point after one round);
//   - its to_xml is well-formed XML (encoding::xml parses it), whatever
//     names and values the extensions hold;
//   - a text that is no JSON object is the error, never a problem.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/problem_fuzz.cpp)
// or the library's own driver.
#include <sgcl/net/http/problem.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/xml.h>

#include <cstdint>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const string_view text(reinterpret_cast<const char*>(data), size);   // the input where it lies (problem::parse and json::parse read a view)
    auto p = http::problem::parse(text);
    auto j = encoding::json::parse(text);
    if (!j || !j->is_object()) {
        check(!p);
        return 0;
    }
    check(bool(p));
    const string once = p->to_json();
    auto q = http::problem::parse(once);
    check(bool(q));
    check(q->to_json() == once);
    check(bool(encoding::xml::parse(p->to_xml())));
    check(bool(encoding::xml::parse(p->to_xml(404))));
    return 0;
}
