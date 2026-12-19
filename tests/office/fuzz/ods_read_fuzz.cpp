//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The ODS reader on any bytes. The first byte chooses: the input whole as
// the file, or the input cut into styles.xml's styles and content.xml's
// automatic styles and spreadsheet body inside a package made here
// (stored, the mimetype first). Every table is read row by row, whole
// (read_all, max_cells 2^14), and for its merges; a workbook that reads is
// written back as ODS and as XLSX and read again: the same cells
// (tests/office/fuzz/sheet_check.h).
//
//   tests/fuzz/run.sh tests/office/fuzz/ods_read_fuzz.cpp 300
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>
#include <tests/office/fuzz/sheet_check.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace sgcl;
    if (size < 3) {
        return 0;
    }
    office::sheet_read_options o;
    o.max_cells = 1u << 14;
    o.max_part_bytes = 4u << 20;
    vector<std::byte> file;
    if (data[0] & 1) {
        file = vector<std::byte>(reinterpret_cast<const std::byte*>(data + 1), reinterpret_cast<const std::byte*>(data + size));
    } else {
        std::string_view in(reinterpret_cast<const char*>(data) + 3, size - 3);
        size_t a = std::min<size_t>(in.size(), size_t(data[1]) * 8);
        size_t b = std::min<size_t>(in.size() - a, size_t(data[2]) * 8);
        const char* ns =
            " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
            " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
            " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\" xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
            " xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\"";
        file = office_fuzz::stored({
            {"mimetype", "application/vnd.oasis.opendocument.spreadsheet"},
            {"styles.xml", std::string("<office:document-styles") + ns + "><office:styles>" + std::string(in.substr(0, a)) + "</office:styles></office:document-styles>"},
            {"content.xml", std::string("<office:document-content") + ns + "><office:automatic-styles>" + std::string(in.substr(a, b))
                                + "</office:automatic-styles><office:body><office:spreadsheet>" + std::string(in.substr(a + b))
                                + "</office:spreadsheet></office:body></office:document-content>"},
        });
    }
    auto book = office::workbook::from_bytes(file, o);
    if (!book) {
        return 0;
    }
    (void)book->properties();
    (void)book->defined_names();
    bool whole = true;
    for (size_t i = 0; i < book->sheet_count() && i < 8; ++i) {
        auto s = book->sheet_at(i);
        if (!s) {
            whole = false;
            continue;
        }
        (void)s->merged();
        for (auto& r : s->rows()) {
            if (!r) {
                whole = false;
                break;
            }
            for (auto& c : *r) {
                sgcl_fuzz::output(c.text().size() + c.formula().size() + c.format().size() + 48);
                (void)c.to_string();
                (void)c.date();
            }
        }
        auto all = s->read_all();
        if (all) {
            for (auto& r : *all) {
                sgcl_fuzz::output(r.size() * 48 + 24);
            }
        }
    }
    if (whole) {
        office_fuzz::round_trip(*book, office::workbook_format::ods, 2000);
        office_fuzz::round_trip(*book, office::workbook_format::xlsx, 2000);
    }
    return 0;
}
