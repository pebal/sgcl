//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): XML Schema 1.0 Part 2 — the
// built-in types, the lexical spaces of the primitives, white space, the
// facets, a simple type's validation of a text.
#include <src/encoding/detail/xsd_model.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    inline constexpr std::string_view XsNamespace = "http://www.w3.org/2001/XMLSchema";
    inline constexpr std::string_view XsiNamespace = "http://www.w3.org/2001/XMLSchema-instance";

    // A prefix's namespace where a value is read (a QName's), and the
    // patterns of the set (txt::regex, kept by the State)
    struct XsdContext {
        const void* scope = nullptr;
        bool (*lookup)(const void* scope, std::string_view prefix, std::string& ns) = nullptr;
        const void* patterns = nullptr;
        bool (*match)(const void* patterns, int32_t pattern, std::string_view text) = nullptr;
        // the work a value took, added to: a union's member tried 1, a
        // pattern matched the value's length + 1, an enumeration's search
        // its steps (the validator charges it to its budget)
        uint64_t* work = nullptr;
    };

    // The built-in types appended to the set (anyType and anySimpleType first)
    void xsd_add_builtins(XsdSchema& s);

    // A type's facets made its own (a copy of the entry it shares with its
    // base, or a new one): the entry's index, set in the type
    int32_t xsd_own_facets(XsdSchema& s, int32_t type);

    // The text with its white space handled; whether that leaves it as it is
    std::string xsd_white_space(std::string_view text, XsdWs ws);
    bool ws_clean(std::string_view text, XsdWs ws) noexcept;

    // A text of a simple type: its value in `out`, or the reason it is none
    // (empty: valid). The type's facets checked, a list's items and a
    // union's members each by its own type; patterns through the context
    std::string xsd_validate(const XsdSchema& s, int32_t type, std::string_view text, const XsdContext& c, XsdValue& out);

    // The value of a facet's text in its type's primitive (a bound, an
    // enumeration): read as that primitive's lexical form after collapse
    std::string xsd_parse_primitive(XsdPrim prim, std::string_view text, const XsdContext& c, XsdValue& out);

    // Whether the text is an NCName, a QName, a Name of XML
    bool xsd_is_ncname(std::string_view s);
    bool xsd_is_qname(std::string_view s);

    // The count of code points of UTF-8 text
    uint64_t xsd_char_count(std::string_view s) noexcept;

    // The type's name as the model writes it: "xs:decimal" for a built-in, "{ns}name", "(anonymous)"
    std::string xsd_type_name(const XsdSchema& s, int32_t type);

    // The facets a primitive takes (XsdFacetBit), and whether the
    // enumeration and pattern facets apply (always but for none)
    uint32_t xsd_facets_of(XsdPrim prim, XsdVariety variety);
}
