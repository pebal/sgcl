//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Any bytes as an XML Schema document: compiled or refused, in time and
// memory the schema's size bounds (the content models' tables and work
// budgets, the documents' limits). A schema that compiles answers its model
// (every global element, the type of each) and validates an empty element
// of each global name by its text and by a stream read in pieces, the two
// verdicts and their first violation alike.
//
//   tests/fuzz/run.sh tests/encoding/fuzz/xsd_compile_fuzz.cpp 300
#include <sgcl/encoding/xml_schema.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstring>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    struct Pieces {
    public:
        using families = sgcl::families<io::family::reader>;

        std::string data;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> out) {
            size_t n = std::min({at % 5 + 1, out.size(), data.size() - at});
            std::memcpy(out.data(), data.data() + at, n);
            at += n;
            return n;
        }
    };

    std::string attr(std::string_view v) {
        std::string out;
        for (char c : v) {
            if (c == '"') out += "&quot;";
            else if (c == '<') out += "&lt;";
            else if (c == '&') out += "&amp;";
            else out += c;
        }
        return out;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const sgcl_fuzz::exact input(data, size);
    auto s = xml_schema::parse(input.view());   // the exact buffer's characters, read where they lie (DESIGN 969)
    if (!s) {
        return 0;
    }
    auto elements = s->elements();
    size_t n = 0;
    for (auto& e : elements) {
        if (++n > 8) break;
        (void)s->type(e.namespace_uri, e.name);
        std::string doc = "<p:" + std::string(e.name.as_string_view()) + " xmlns:p=\"" + attr(e.namespace_uri.as_string_view()) + "\"/>";
        if (e.namespace_uri.empty()) doc = "<" + std::string(e.name.as_string_view()) + "/>";
        auto by_text = s->validate(string(doc));
        sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{doc});
        auto by_stream = s->validate(io::reader(p));
        if (by_text.has_value() != by_stream.has_value()) {
            __builtin_trap();
        }
        if (!by_text && by_text.error()[0].message != by_stream.error()[0].message) {
            __builtin_trap();
        }
    }
    (void)s->target_namespace();
    return 0;
}
