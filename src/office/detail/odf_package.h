//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): an OpenDocument package
// (OASIS ODF 1.3 Part 2): the mimetype entry first and stored, the
// manifest, the encryption a manifest declares — shared by ODS here and
// ODT later
#include <sgcl/compress/zip.h>
#include <sgcl/core/expected.h>
#include <sgcl/office/error.h>
#include <src/office/detail/package.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    inline constexpr std::string_view OdsMimeType = "application/vnd.oasis.opendocument.spreadsheet";

    // The package's mimetype entry's text, "" when it has none
    expected<std::string, error> odf_mimetype(const compress::zip::archive& z, const PartLimits& l);

    // META-INF/manifest.xml of a package of that mimetype and those parts (each "content.xml", "text/xml")
    std::string odf_manifest_xml(std::string_view mimetype, const std::vector<std::pair<std::string, std::string>>& parts);

    // An entry of a package written again from another (decrypt_package's
    // plain package, encrypt_package's encrypted one) as the source has it:
    // its name, time, mode and comment, of method m. Neither call writes the
    // clock's time: the same bytes give the same entries (DESIGN 1111, 1148)
    compress::zip::entry as_in_file(const compress::zip::entry& in, compress::zip::method m);

    // Whether the source's entry e can be written again as it is: a name or
    // comment that is not UTF-8 under the zip's UTF-8 flag (APPNOTE 4.4.4,
    // bit 11; without the flag the reader gives CP437 as UTF-8), or a name
    // that leaves the package (absolute, a '..' above its start, a '\' or a
    // NUL: APPNOTE 4.4.17), is the zip's own damage, corrupt with the entry
    // named; a name or comment longer than 65535 bytes as zip::entry gives it
    // (code page 437 without the UTF-8 flag, given as UTF-8: up to three
    // bytes a byte) is valid data no zip record can hold again, unsupported
    // with the entry named; never the writer's refusal answered as io
    expected<void, error> odf_rewritable(const compress::zip::entry& e);

    // The namespaces of ODF's elements and attributes that the readers match
    inline constexpr std::string_view OfficeNs = "urn:oasis:names:tc:opendocument:xmlns:office:1.0";
    inline constexpr std::string_view TableNs = "urn:oasis:names:tc:opendocument:xmlns:table:1.0";
    inline constexpr std::string_view TextNs = "urn:oasis:names:tc:opendocument:xmlns:text:1.0";
    inline constexpr std::string_view StyleNs = "urn:oasis:names:tc:opendocument:xmlns:style:1.0";
    inline constexpr std::string_view NumberNs = "urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0";
    inline constexpr std::string_view FoNs = "urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0";
    inline constexpr std::string_view CalcextNs = "urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0";
}
