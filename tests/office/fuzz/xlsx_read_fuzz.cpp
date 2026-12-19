//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The XLSX reader on any bytes. The first byte chooses: the input whole as
// the file (any bytes: no crash, the limits held), or the input cut by its
// own bytes into a sheet's XML, the shared strings' and the styles' inside
// a package made here (stored, so the bytes reach the XML reader as they
// are). Every sheet is read row by row, whole (read_all, max_cells 2^14),
// and for its merges; a workbook that reads is written back as XLSX and as
// ODS and read again: the same cells (tests/office/fuzz/sheet_check.h).
//
//   tests/fuzz/run.sh tests/office/fuzz/xlsx_read_fuzz.cpp 300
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
        // the parts: [a][b] lengths from the first bytes, the rest the sheet
        std::string_view in(reinterpret_cast<const char*>(data) + 3, size - 3);
        size_t a = std::min<size_t>(in.size(), size_t(data[1]) * 8);
        size_t b = std::min<size_t>(in.size() - a, size_t(data[2]) * 8);
        std::string shared(in.substr(0, a));
        std::string styles(in.substr(a, b));
        std::string sheet(in.substr(a + b));
        const char* main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
        const char* rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
        file = office_fuzz::stored({
            {"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"},
            {"_rels/.rels", std::string("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"r\" Type=\"") + rel
                                + "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>"},
            {"xl/workbook.xml", std::string("<workbook xmlns=\"") + main + "\" xmlns:r=\"" + rel + "\"><workbookPr date1904=\"" + ((data[0] & 2) ? "1" : "0")
                                    + "\"/><sheets><sheet name=\"S\" sheetId=\"1\" r:id=\"rId1\"/><sheet name=\"T\" sheetId=\"2\" state=\"hidden\" r:id=\"rId1\"/></sheets></workbook>"},
            {"xl/_rels/workbook.xml.rels", std::string("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">")
                                               + "<Relationship Id=\"rId1\" Type=\"" + rel + "/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
                                               + "<Relationship Id=\"rId2\" Type=\"" + rel + "/sharedStrings\" Target=\"sharedStrings.xml\"/>"
                                               + "<Relationship Id=\"rId3\" Type=\"" + rel + "/styles\" Target=\"styles.xml\"/></Relationships>"},
            {"xl/worksheets/sheet1.xml", std::string("<worksheet xmlns=\"") + main + "\"><sheetData>" + sheet + "</sheetData><mergeCells><mergeCell ref=\"A1:B2\"/></mergeCells></worksheet>"},
            {"xl/sharedStrings.xml", std::string("<sst xmlns=\"") + main + "\">" + shared + "</sst>"},
            {"xl/styles.xml", std::string("<styleSheet xmlns=\"") + main + "\">" + styles + "</styleSheet>"},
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
        size_t cells = 0;
        for (auto& r : s->rows()) {
            if (!r) {
                whole = false;
                break;
            }
            cells += r->size();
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
        office_fuzz::round_trip(*book, office::workbook_format::xlsx, 2000);
        office_fuzz::round_trip(*book, office::workbook_format::ods, 2000);
    }
    return 0;
}
