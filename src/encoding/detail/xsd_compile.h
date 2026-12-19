//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): a set of XML Schema documents
// compiled (Part 1, Structures) into an XsdSchema, and a document
// validated against one.
#include <src/encoding/detail/xsd_model.h>
#include <src/encoding/detail/xsd_types.h>

#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/io/reader.h>
#include <sgcl/txt/regex.h>

#include <cstdint>
#include <string>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    // What a compiled set holds: its components, and its patterns by the
    // index the facets name (handles: the set lives in a managed object)
    struct XsdSet {
        XsdSchema s;   // its components (managed lists, xsd_model.h)
        sgcl::vector<txt::regex> patterns;
        uint64_t translated = 0;   // the bytes the patterns' translations made (each distinct text once; a counter for tests)
    };

    // A document of the set: its text, and its location in the options'
    // tree ("" for a text given)
    struct XsdSource {
        std::string text;
        std::string location;
    };

    // The documents compiled into `out`: "" or what refused them
    std::string xsd_compile(const std::vector<XsdSource>& given, const schema_options& o, XsdSet& out);

    // A document validated: its tree, its text, or a stream (one of them)
    void xsd_validate_tree(const XsdSet& set, const xml& root, const validate_options& o, vector<schema_violation>& out);
    // `work`: the validation's steps (charged to its budget), for tests
    void xsd_validate_text(const XsdSet& set, const string& text, const validate_options& o, vector<schema_violation>& out, uint64_t* work = nullptr);
    void xsd_validate_stream(const XsdSet& set, const io::reader& in, const validate_options& o, vector<schema_violation>& out);

    // The context of a value read where no prefix is bound, the set's
    // patterns matched
    XsdContext xsd_context(const XsdSet& set);
}
