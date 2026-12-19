//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): Open Packaging Conventions
// (ECMA-376 Part 2): a package's relationships and content types, read
// and written — the shape every OOXML document shares (XLSX here; DOCX
// and PPTX later)
#include <sgcl/compress/zip.h>
#include <sgcl/core/expected.h>
#include <sgcl/office/error.h>
#include <src/office/detail/package.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    struct Relationship {
        std::string id;
        std::string type;
        std::string target;     // a part's name, resolved (no leading '/'); a URI as it is for an external one
        bool external = false;

        // Whether the type's last segment is s: ".../relationships/worksheet",
        // the transitional and strict forms alike
        bool type_ends_with(std::string_view s) const noexcept;
    };

    // The relationships of a part ("xl/_rels/workbook.xml.rels"), the
    // targets resolved against the source's directory ("xl/"); none for a
    // part that is not there
    expected<std::vector<Relationship>, error> read_relationships(const compress::zip::archive& z, const PartLimits& l, std::string_view rels_part,
                                                                  std::string_view source_dir);

    // "xl/workbook.xml" → "xl/_rels/workbook.xml.rels"
    std::string rels_part_of(std::string_view part);

    // "xl/workbook.xml" → "xl/"
    std::string directory_of(std::string_view part);

    // A target against a directory: "/xl/a.xml" → "xl/a.xml", "../b.xml"
    // from "xl/worksheets/" → "xl/b.xml"
    std::string resolve_target(std::string_view directory, std::string_view target);

    // ---- writing

    inline constexpr const char* XmlHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

    // A part's relationships: (id, type's URI, target) each
    std::string relationships_xml(const std::vector<Relationship>& rels);

    // [Content_Types].xml: the defaults for .rels and .xml, an override a part
    std::string content_types_xml(const std::vector<std::pair<std::string, std::string>>& overrides);
}
