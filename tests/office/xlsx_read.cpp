//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XLSX read: workbooks openpyxl writes compared cell by cell with what
// openpyxl itself reads back (tests/office/oracle/xlsx_oracle.py), and
// packages made here part by part from ECMA-376 Part 1's elements
// (18.3.1.4 c, 18.3.1.73 row, 18.4 shared strings, 18.3.1.40 f with its
// shared form, 18.2.19 sheet's state, 18.2.5 definedName), the expected
// values worked out from the spec's text in the comments. The edges: the
// grid's last cell and one past it, refused packages, the read limits.
#include <tests/office/common.h>
#include <sgcl/encoding/compound_file.h>
#include <tests/common/linearity.h>

#include <stdexcept>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    sgcl::expected<office::workbook, office::error> open_bytes(const std::string& data, const office::sheet_read_options& o = {}) {
        // the bytes in managed memory, kept by the workbook
        sgcl::vector<std::byte> v = bytes(data);
        return office::workbook::from_bytes(v, o);
    }

    // The rows of the first sheet, or the error's reason and cell
    sgcl::vector<sgcl::vector<office::cell>> rows_of(const office::workbook& w, size_t index = 0) {
        sgcl::vector<sgcl::vector<office::cell>> out;
        auto s = w.sheet_at(index);
        EXPECT_TRUE(s) << s.error().message();
        if (!s) {
            return out;
        }
        for (auto& r : s->rows()) {
            EXPECT_TRUE(r) << r.error().message();
            if (!r) {
                break;
            }
            out.push_back(*r);
        }
        return out;
    }

    office::error first_error(const office::workbook& w, size_t index = 0) {
        auto s = w.sheet_at(index);
        if (!s) {
            return s.error();
        }
        for (auto& r : s->rows()) {
            if (!r) {
                return r.error();
            }
        }
        return office::error();
    }
}

// A workbook of every value kind openpyxl writes (texts shared, numbers,
// booleans, dates of the 1900 system around its 29 February, formulas, a
// line break, padding, emoji, number formats, a merged range, a hidden
// sheet, a defined name), read cell by cell: what openpyxl itself reads
// back is the expected dump
TEST(OfficeXlsxRead, WhatOpenpyxlWritesCellByCell) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-xlsx");
    for (std::string system : {"", "date1904"}) {
        auto path = (dir.path() / ("oracle" + system + ".xlsx")).string();
        auto w = py("xlsx_oracle.py", "write " + q(path) + " " + system);
        ASSERT_EQ(w.code, 0) << w.out;
        auto expected = py("xlsx_oracle.py", "dump " + q(path));
        ASSERT_EQ(expected.code, 0) << expected.out;
        auto book = office::workbook::open(sgcl::string(path));
        ASSERT_TRUE(book) << book.error().message();
        EXPECT_EQ(book->date1904(), system == "date1904");
        EXPECT_EQ(first_difference(dump(*book), expected.out), "") << system;
    }
}

TEST(OfficeXlsxRead, TheWorkbooksSheetsNamesAndProperties) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-xlsx");
    auto path = (dir.path() / "oracle.xlsx").string();
    ASSERT_EQ(py("xlsx_oracle.py", "write " + q(path)).code, 0);
    auto book = office::workbook::open(sgcl::string(path));
    ASSERT_TRUE(book) << book.error().message();
    ASSERT_EQ(book->sheet_count(), 3u);
    auto names = book->sheet_names();
    ASSERT_EQ(names.size(), 3u);
    EXPECT_EQ(names[0], "Values");
    EXPECT_EQ(names[1], "Hidden");
    EXPECT_EQ(names[2], "Third sheet");
    EXPECT_FALSE(book->sheet_at(0)->hidden());
    EXPECT_TRUE(book->sheet_at(1)->hidden());
    EXPECT_EQ(book->sheet_named("Third sheet")->dimension().to_string(), "A1:B50");
    auto merged = book->sheet_at(0)->merged();
    ASSERT_TRUE(merged);
    ASSERT_EQ(merged->size(), 1u);
    EXPECT_EQ((*merged)[0].to_string(), "A8:C9");
    auto defined = book->defined_names();
    ASSERT_EQ(defined.count(sgcl::string("Prices")), 1u);
    EXPECT_EQ(defined.find(sgcl::string("Prices"))->second.to_string(), "A1:B4");
    auto props = book->properties();
    ASSERT_TRUE(props);
    EXPECT_EQ(props->find(sgcl::string("title"))->second, "Oracle workbook");
    EXPECT_EQ(props->find(sgcl::string("creator"))->second, "openpyxl");
    // the formats openpyxl gave, as cells show them (ECMA-376 18.8.31)
    auto rows = rows_of(*book);
    ASSERT_GE(rows.size(), 4u);
    EXPECT_EQ(rows[3][0].to_string(), "12.50%");          // 0.125 in 0.00%
    EXPECT_EQ(rows[3][1].to_string(), "1,234,567.89");    // 1234567.891 in #,##0.00
    EXPECT_EQ(rows[3][2].to_string(), "-1.23E-04");       // -0.000123 in 0.00E+00
    EXPECT_EQ(rows[1][0].to_string(), "2024-02-29 13:45:30");
}

// ECMA-376 Part 1, 18.3.1.4 and 18.4: the types of a cell. t="s" indexes
// the shared strings (18.4.8 si: the text of its t elements, runs joined,
// a phonetic reading rPh left out); t="inlineStr" holds its is; t="str" a
// formula's text result; t="b" 0 or 1; t="e" an error's code; t="d" an
// ISO 8601 date; no t a number. A cell's s indexes cellXfs, whose numFmtId
// 14 (built-in m/d/yyyy, 18.8.30) makes the number a date: serial 45351 is
// 2024-02-29 (45351 days after 1899-12-30)
TEST(OfficeXlsxRead, EveryCellTypeOfThePart) {
    std::string shared = "<si><t>plain</t></si><si><r><t>rich </t></r><r><rPr><b/></rPr><t>runs</t></r><rPh sb=\"0\" eb=\"1\"><t>READING</t></rPh></si>"
                         "<si><t xml:space=\"preserve\"> a_x000D_b </t></si>";
    std::string styles = "<numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"0.000\"/></numFmts>"
                         "<cellXfs count=\"3\"><xf numFmtId=\"0\"/><xf numFmtId=\"14\"/><xf numFmtId=\"164\"/></cellXfs>";
    std::string sheet = "<dimension ref=\"A1:I1\"/><sheetData><row r=\"1\">"
                        "<c r=\"A1\" t=\"s\"><v>0</v></c>"
                        "<c r=\"B1\" t=\"s\"><v>1</v></c>"
                        "<c r=\"C1\" t=\"inlineStr\"><is><t>inline</t></is></c>"
                        "<c r=\"D1\" t=\"str\"><f>CONCAT(\"a\",\"b\")</f><v>ab</v></c>"
                        "<c r=\"E1\" t=\"b\"><v>1</v></c>"
                        "<c r=\"F1\" t=\"e\"><v>#DIV/0!</v></c>"
                        "<c r=\"G1\" s=\"1\"><v>45351</v></c>"
                        "<c r=\"H1\" s=\"2\"><v>3.14159</v></c>"
                        "<c r=\"I1\" t=\"d\"><v>2024-02-29T06:00:00</v></c>"
                        "<c r=\"J1\" t=\"s\"><v>2</v></c>"
                        "</row></sheetData>";
    auto book = open_bytes(xlsx({{"S", sheet}}, shared, styles));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    auto& r = rows[0];
    ASSERT_EQ(r.size(), 10u);
    using kind = office::cell::kind;
    EXPECT_EQ(r[0].type(), kind::text);
    EXPECT_EQ(r[0].text(), "plain");
    EXPECT_EQ(r[1].text(), "rich runs");
    EXPECT_EQ(r[2].text(), "inline");
    EXPECT_EQ(r[3].type(), kind::text);
    EXPECT_EQ(r[3].text(), "ab");
    EXPECT_EQ(r[3].formula(), "CONCAT(\"a\",\"b\")");
    EXPECT_EQ(r[4].type(), kind::boolean);
    EXPECT_TRUE(r[4].boolean());
    EXPECT_EQ(r[5].type(), kind::error);
    EXPECT_EQ(r[5].text(), "#DIV/0!");
    EXPECT_EQ(r[6].type(), kind::date);
    EXPECT_EQ(r[6].number(), 45351);
    EXPECT_EQ(r[6].format(), "mm-dd-yy");
    EXPECT_EQ(r[6].date()->to_string(), "2024-02-29T00:00:00Z");
    EXPECT_EQ(r[7].type(), kind::number);
    EXPECT_EQ(r[7].format(), "0.000");
    EXPECT_EQ(r[7].to_string(), "3.142");
    EXPECT_EQ(r[8].type(), kind::date);
    EXPECT_EQ(r[8].date()->to_string(), "2024-02-29T06:00:00Z");
    EXPECT_EQ(r[9].text(), " a\rb ");   // _x000D_ (22.4.2.4) is a carriage return
    EXPECT_EQ(r[9].row(), 0u);
    EXPECT_EQ(r[9].column(), 9u);
}

// The same workbook in ISO 29500 Strict's namespaces (Part 1, the Strict
// schemas: http://purl.oclc.org/ooxml/...): read alike
TEST(OfficeXlsxRead, StrictNamespaces) {
    const char* main = "http://purl.oclc.org/ooxml/spreadsheetml/main";
    const char* rel = "http://purl.oclc.org/ooxml/officeDocument/relationships";
    std::string sheet = "<sheetData><row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\"><v>2.5</v></c></row></sheetData>";
    auto book = open_bytes(xlsx({{"Strict", sheet}}, "<si><t>strict</t></si>", {}, {}, main, rel));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0][0].text(), "strict");
    EXPECT_EQ(rows[0][1].number(), 2.5);
}

// 18.3.1.40: a shared formula's master holds its text and its range; a
// follower, its si alone, is the master's formula with the relative
// references moved by its distance from the master (B1's A1*2 is B3's
// A3*2; $A$1 stays); 18.3.1.73: a row without r follows the one before, a
// cell without r the cell before
TEST(OfficeXlsxRead, SharedFormulasAndImpliedReferences) {
    std::string sheet = "<sheetData>"
                        "<row r=\"1\"><c r=\"B1\"><f t=\"shared\" ref=\"B1:C3\" si=\"0\">A1*2+$A$1+Sheet2!A1+\"A1\"</f><v>2</v></c>"
                        "<c r=\"C1\"><f t=\"shared\" si=\"0\"/><v>4</v></c></row>"
                        "<row><c><v>1</v></c><c><f t=\"shared\" si=\"0\"/></c></row>"
                        "<row r=\"5\"><c r=\"C5\"><f t=\"shared\" si=\"0\"/></c><c><v>9</v></c></row>"
                        "</sheetData>";
    auto book = open_bytes(xlsx({{"S", sheet}}));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0][1].formula(), "A1*2+$A$1+Sheet2!A1+\"A1\"");
    EXPECT_EQ(rows[0][2].formula(), "B1*2+$A$1+Sheet2!B1+\"A1\"");
    EXPECT_EQ(rows[1][0].row(), 1u);
    EXPECT_EQ(rows[1][0].number(), 1);
    EXPECT_EQ(rows[1][1].formula(), "A2*2+$A$1+Sheet2!A2+\"A1\"");
    EXPECT_EQ(rows[2][2].formula(), "B5*2+$A$1+Sheet2!B5+\"A1\"");
    EXPECT_EQ(rows[2][3].column(), 3u);
    EXPECT_EQ(rows[2][3].number(), 9);
    // with formulas off, the texts are not kept
    office::sheet_read_options o;
    o.formulas = false;
    auto plain = open_bytes(xlsx({{"S", sheet}}), o);
    ASSERT_TRUE(plain);
    auto r2 = rows_of(*plain);
    EXPECT_TRUE(r2[0][1].formula().empty());
}

// The grid's last cell, XFD1048576, and one past it each way
TEST(OfficeXlsxRead, TheGridsEdges) {
    auto last = open_bytes(xlsx({{"S", "<sheetData><row r=\"1048576\"><c r=\"XFD1048576\"><v>7</v></c></row></sheetData>"}}));
    ASSERT_TRUE(last);
    auto s = last->sheet_at(0);
    ASSERT_TRUE(s);
    int n = 0;
    for (auto& r : s->rows()) {
        ASSERT_TRUE(r);
        ASSERT_EQ(r->size(), 16384u);
        EXPECT_EQ(r->back().row(), 1048575u);
        EXPECT_EQ(r->back().column(), 16383u);
        EXPECT_EQ(r->back().number(), 7);
        EXPECT_EQ((*r)[5].type(), office::cell::kind::empty);
        EXPECT_EQ((*r)[5].column(), 5u);
        ++n;
    }
    EXPECT_EQ(n, 1);
    auto column = open_bytes(xlsx({{"S", "<sheetData><row r=\"1\"><c r=\"XFE1\"><v>7</v></c></row></sheetData>"}}));
    ASSERT_TRUE(column);
    auto e = first_error(*column);
    EXPECT_EQ(e.why(), office::error::reason::corrupt);
    EXPECT_EQ(e.part(), "xl/worksheets/sheet1.xml");
    EXPECT_EQ(e.cell(), "XFE1");
    auto row = open_bytes(xlsx({{"S", "<sheetData><row r=\"1048577\"><c><v>7</v></c></row></sheetData>"}}));
    ASSERT_TRUE(row);
    EXPECT_EQ(first_error(*row).why(), office::error::reason::corrupt);
    auto other_row = open_bytes(xlsx({{"S", "<sheetData><row r=\"2\"><c r=\"A3\"><v>7</v></c></row></sheetData>"}}));
    EXPECT_EQ(first_error(*other_row).cell(), "A3");
}

TEST(OfficeXlsxRead, CorruptCellsAreNamed) {
    struct Case {
        std::string sheet;
        std::string cell;
    };
    std::vector<Case> cases = {
        {"<sheetData><row r=\"1\"><c r=\"B1\" t=\"s\"><v>5</v></c></row></sheetData>", "B1"},      // past the shared strings
        {"<sheetData><row r=\"1\"><c r=\"C1\" t=\"s\"><v>x</v></c></row></sheetData>", "C1"},      // no index
        {"<sheetData><row r=\"1\"><c r=\"D1\" t=\"q\"><v>1</v></c></row></sheetData>", "D1"},      // no such type
        {"<sheetData><row r=\"1\"><c r=\"E1\"><v>1.2.3</v></c></row></sheetData>", "E1"},          // no number
        {"<sheetData><row r=\"1\"><c r=\"F1\" t=\"d\"><v>yesterday</v></c></row></sheetData>", "F1"},
        {"<sheetData><row r=\"1\"><c r=\"G1\" s=\"9\"><v>1</v></c></row></sheetData>", "G1"},      // past the cell formats
    };
    for (auto& c : cases) {
        auto book = open_bytes(xlsx({{"S", c.sheet}}, "<si><t>only</t></si>", "<cellXfs count=\"1\"><xf numFmtId=\"0\"/></cellXfs>"));
        ASSERT_TRUE(book) << c.cell;
        auto e = first_error(*book);
        EXPECT_EQ(e.why(), office::error::reason::corrupt) << c.cell;
        EXPECT_EQ(e.cell(), c.cell);
        EXPECT_NE(std::string(e.message().as_string_view()).find("xl/worksheets/sheet1.xml " + c.cell + ": "), std::string::npos) << e.message();
    }
    // bad XML: the reader's words, the part named
    auto bad = open_bytes(xlsx({{"S", "<sheetData><row r=\"1\"><c r=\"A1\"><v>1</c></row></sheetData>"}}));
    ASSERT_TRUE(bad);
    auto e = first_error(*bad);
    EXPECT_EQ(e.why(), office::error::reason::corrupt);
    EXPECT_EQ(e.part(), "xl/worksheets/sheet1.xml");
    // elements nested past 64 (a sheet's XML is flat)
    std::string deep;
    for (int i = 0; i < 70; ++i) deep += "<x>";
    for (int i = 0; i < 70; ++i) deep += "</x>";
    auto nested = open_bytes(xlsx({{"S", "<sheetData><row r=\"1\"><c r=\"A1\"><v>1</v>" + deep + "</c></row></sheetData>"}}));
    ASSERT_TRUE(nested);
    EXPECT_EQ(first_error(*nested).why(), office::error::reason::corrupt);
}

TEST(OfficeXlsxRead, PackagesThatAreNoWorkbook) {
    auto none = open_bytes("plain text, no zip");
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().why(), office::error::reason::not_recognized);
    auto empty = open_bytes("");
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().why(), office::error::reason::not_recognized);
    auto other = open_bytes(package({{"readme.txt", "hello"}}));
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().why(), office::error::reason::not_recognized);
    // an OPC package with no workbook part (a document's)
    auto docx = open_bytes(package({{"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"},
                                    {"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"/>"}}));
    ASSERT_FALSE(docx);
    EXPECT_EQ(docx.error().why(), office::error::reason::not_recognized);
    // a CFB container (MS-CFB's signature): with an EncryptionInfo stream an
    // encrypted package (MS-OFFCRYPTO 2.3.4; c1-office-enc: opened with a
    // password, password_required without), else a legacy .xls; bytes that
    // are no compound file past the signature corrupt
    std::string cfb("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8);
    cfb += std::string(504, '\0');
    auto broken = open_bytes(cfb + "EncryptionInfo");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().why(), office::error::reason::corrupt);
    std::string plain = xlsx({{"S", "<sheetData/>"}});
    auto enc = office::encrypt_package(bytes(plain), sgcl::crypto::secret_text("pw"), {.spin_count = 10});
    ASSERT_TRUE(enc);
    std::string encrypted_file(reinterpret_cast<const char*>(enc->data()), enc->size());
    auto encrypted = open_bytes(encrypted_file);
    ASSERT_FALSE(encrypted);
    EXPECT_EQ(encrypted.error().why(), office::error::reason::password_required);
    sgcl::encoding::compound_file_writer legacy;
    ASSERT_TRUE(legacy.add_stream("Workbook", sgcl::vector<std::byte>(5000)));
    auto legacy_bytes = legacy.to_bytes();
    auto xls = open_bytes(std::string(reinterpret_cast<const char*>(legacy_bytes->data()), legacy_bytes->size()));
    ASSERT_FALSE(xls);
    EXPECT_EQ(xls.error().why(), office::error::reason::unsupported);
    // the same from a file
    sgcl_test::TempDir dir("office-xlsx");
    put(dir.path() / "enc.xlsx", encrypted_file);
    auto from_file = office::workbook::open(sgcl::string((dir.path() / "enc.xlsx").string()));
    ASSERT_FALSE(from_file);
    EXPECT_EQ(from_file.error().why(), office::error::reason::password_required);
    auto with_password = office::workbook::open(sgcl::string((dir.path() / "enc.xlsx").string()), {.password = sgcl::crypto::secret_text("pw")});
    ASSERT_TRUE(with_password);
    EXPECT_EQ(with_password->sheet_names()[0], "S");
    auto missing = office::workbook::open(sgcl::string((dir.path() / "missing.xlsx").string()));
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().why(), office::error::reason::io);
}

TEST(OfficeXlsxRead, SheetsByIndexAndName) {
    auto book = open_bytes(xlsx({{"One", "<sheetData/>"}, {"Two", "<sheetData/>"}}));
    ASSERT_TRUE(book);
    EXPECT_EQ(book->sheet_count(), 2u);
    EXPECT_TRUE(book->sheet_at(1));
    auto past = book->sheet_at(2);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().why(), office::error::reason::invalid_argument);
    EXPECT_TRUE(book->sheet_named("Two"));
    auto none = book->sheet_named("two");   // names are matched as written
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().why(), office::error::reason::invalid_argument);
    // an empty sheet: no rows, no extent, no merges
    auto s = book->sheet_at(0);
    int n = 0;
    for (auto& r : s->rows()) {
        (void)r;
        ++n;
    }
    EXPECT_EQ(n, 0);
    EXPECT_EQ(s->dimension(), office::cell_range{});
    EXPECT_TRUE(s->merged()->empty());
    auto all = s->read_all();
    ASSERT_TRUE(all);
    EXPECT_TRUE(all->empty());
    // a default workbook (no file): an empty handle, every operation a std::logic_error at the call
    // (DESIGN 782, 1012; it answered as a workbook of no sheets, which its page did not say)
    office::workbook nothing;
    EXPECT_THROW((void)nothing.sheet_count(), std::logic_error);
    EXPECT_THROW((void)nothing.sheet_names(), std::logic_error);
    EXPECT_THROW((void)nothing.date1904(), std::logic_error);
    EXPECT_THROW((void)nothing.sheet_at(0), std::logic_error);
}

// read_all: the rows from row 1, an empty row an empty vector, a row given
// twice (out of the file's order) its cells laid over the first
TEST(OfficeXlsxRead, ReadAllIsTheGrid) {
    std::string sheet = "<sheetData><row r=\"2\"><c r=\"B2\"><v>1</v></c></row><row r=\"4\"><c r=\"A4\"><v>2</v></c></row>"
                        "<row r=\"2\"><c r=\"A2\"><v>3</v></c></row></sheetData>";
    auto book = open_bytes(xlsx({{"S", sheet}}));
    ASSERT_TRUE(book);
    auto all = book->sheet_at(0)->read_all();
    ASSERT_TRUE(all) << all.error().message();
    ASSERT_EQ(all->size(), 4u);
    EXPECT_TRUE((*all)[0].empty());
    ASSERT_EQ((*all)[1].size(), 2u);
    EXPECT_EQ((*all)[1][0].number(), 3);
    EXPECT_EQ((*all)[1][1].number(), 1);
    EXPECT_TRUE((*all)[2].empty());
    EXPECT_EQ((*all)[3][0].number(), 2);
    // the dimension declared none: the rows' extent
    EXPECT_EQ(book->sheet_at(0)->dimension().to_string(), "A2:B4");
    office::sheet_read_options o;
    o.max_cells = 3;
    // the dimension declared, so that sheet_at does not read the rows for
    // it (that read counts the cells too: refused alike, below)
    auto small = open_bytes(xlsx({{"S", "<dimension ref=\"A2:B4\"/>" + sheet}}), o);
    auto refused = small->sheet_at(0)->read_all();
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().why(), office::error::reason::limit_exceeded);
    auto undeclared = open_bytes(xlsx({{"S", sheet}}), o)->sheet_at(0);
    ASSERT_FALSE(undeclared);
    EXPECT_EQ(undeclared.error().why(), office::error::reason::limit_exceeded);
}

// The limits: a part past max_part_bytes, a zip entry inflating past
// max_ratio times its size, shared strings past max_shared_strings_bytes,
// shared formulas' followers past 16 bytes of text a byte of the sheet
TEST(OfficeXlsxRead, TheLimits) {
    std::string rows;
    for (int r = 1; r <= 2000; ++r) {
        rows += "<row r=\"" + std::to_string(r) + "\"><c r=\"A" + std::to_string(r) + "\"><v>1</v></c></row>";
    }
    std::string data = xlsx({{"S", "<sheetData>" + rows + "</sheetData>"}});
    office::sheet_read_options o;
    o.max_part_bytes = 4096;
    auto book = open_bytes(data, o);
    ASSERT_TRUE(book) << book.error().message();
    auto e = first_error(*book);
    EXPECT_EQ(e.why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(e.part(), "xl/worksheets/sheet1.xml");
    office::sheet_read_options ratio;
    ratio.max_ratio = 2;   // the rows deflate about 20 to 1
    auto squeezed = open_bytes(data, ratio);
    ASSERT_TRUE(squeezed);
    EXPECT_EQ(first_error(*squeezed).why(), office::error::reason::limit_exceeded);
    EXPECT_TRUE(open_bytes(data));   // within the defaults
    office::sheet_read_options strings;
    strings.max_shared_strings_bytes = 100;
    std::string shared;
    for (int i = 0; i < 20; ++i) {
        shared += "<si><t>a shared string of some length</t></si>";
    }
    auto refused = open_bytes(xlsx({{"S", "<sheetData/>"}}, shared), strings);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(refused.error().part(), "xl/sharedStrings.xml");
    // a master formula of 64 KB and followers of a few bytes each
    std::string master(65536, '1');
    std::string sheet = "<sheetData><row r=\"1\"><c r=\"A1\"><f t=\"shared\" si=\"0\" ref=\"A1:A9999\">" + master + "</f></c></row>";
    for (int r = 2; r <= 3000; ++r) {
        sheet += "<row r=\"" + std::to_string(r) + "\"><c r=\"A" + std::to_string(r) + "\"><f t=\"shared\" si=\"0\"/></c></row>";
    }
    sheet += "</sheetData>";
    auto amplified = open_bytes(xlsx({{"S", sheet}}));
    ASSERT_TRUE(amplified);
    auto a = first_error(*amplified);
    EXPECT_EQ(a.why(), office::error::reason::limit_exceeded);
    EXPECT_FALSE(a.cell().empty());
}

TEST(OfficeXlsxRead, FromAFileTree) {
    auto tree = sgcl::io::memory_fs();
    ASSERT_TRUE(tree.mkdir("in"));
    std::string data = xlsx({{"S", "<sheetData><row r=\"1\"><c r=\"A1\"><v>5</v></c></row></sheetData>"}});
    ASSERT_TRUE(tree.write_file("in/book.xlsx", bytes(data)));
    auto book = office::workbook::open(tree, "in/book.xlsx");
    ASSERT_TRUE(book) << book.error().message();
    EXPECT_EQ(rows_of(*book)[0][0].number(), 5);
    auto missing = office::workbook::open(tree, "in/none.xlsx");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().why(), office::error::reason::io);
}

// A cell_range's text both ways (18.18.62 ST_Ref): one cell, a range, '$'
// marks, a range given backwards turned around, the grid's last cell
TEST(OfficeXlsxRead, CellRanges) {
    auto r = office::cell_range::parse("B2:D9");
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, (office::cell_range{1, 1, 8, 3}));
    EXPECT_EQ(r->to_string(), "B2:D9");
    EXPECT_EQ(office::cell_range::parse("$A$1")->to_string(), "A1");
    EXPECT_EQ(office::cell_range::parse("D9:B2")->to_string(), "B2:D9");
    EXPECT_EQ(office::cell_range::parse("XFD1048576")->to_string(), "XFD1048576");
    EXPECT_EQ(office::cell_range::parse("AA10")->first_column, 26u);
    for (const char* bad : {"", "A", "1", "A0", "XFE1", "A1048577", "A1:", ":A1", "A1:B2:C3", "1A", "A-1", "AAAA1"}) {
        auto p = office::cell_range::parse(sgcl::string(bad));
        EXPECT_FALSE(p) << bad;
        if (!p) {
            EXPECT_EQ(p.error().why(), office::error::reason::corrupt);
        }
    }
}

namespace {
    // A column's letters (0 → A, 16383 → XFD)
    std::string column_name(size_t c) {
        std::string s;
        for (++c; c; c = (c - 1) / 26) {
            s.insert(s.begin(), char('A' + (c - 1) % 26));
        }
        return s;
    }

    size_t cells_read(const std::string& data, const office::sheet_read_options& o = {}) {
        auto book = office::workbook::from_bytes(bytes(data), o);
        size_t n = 0;
        for (auto& r : book->sheet_at(0)->rows()) {
            if (!r) {
                break;
            }
            n += r->size();
        }
        return n;
    }
}

// Review c1-g14 C4: a row grown cell by cell placed every padding slot again
// at each cell (A..XFD in order: 16384^2 / 2 places a row, 3 s for 20 rows),
// and the padding was not counted against sheet_read_options::max_cells (one
// <c r="XFDn"/> a row: 16 384 cells from 30 bytes). Now a row costs its
// length (the work of a row of 8n cells is about 8 times a row of n:
// instructions counted, linearity.h; quadratic, 64) and rows() counts the
// cells it gives, the padding included.
TEST(OfficeXlsxRead, RowsCostAndCountTheirPadding) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string row = "<sheetData><row r=\"1\">";
            for (size_t c = 0; c < n; ++c) {
                row += "<c r=\"" + column_name(c) + "1\"><v>1</v></c>";
            }
            return xlsx({{"S", "<dimension ref=\"A1\"/>" + row + "</row></sheetData>"}});
        },
        [](const std::string& d) { return cells_read(d); }, linearity::Options{.n = 2048, .factor = 8, .max_ratio = 12, .max_n = 16384});
    std::string rows = "<dimension ref=\"A1\"/><sheetData>";
    for (int r = 1; r <= 10; ++r) {
        rows += "<row r=\"" + std::to_string(r) + "\"><c r=\"XFD" + std::to_string(r) + "\"><v>1</v></c></row>";
    }
    std::string data = xlsx({{"S", rows + "</sheetData>"}});
    EXPECT_EQ(cells_read(data), 10u * 16384u);
    office::sheet_read_options o;
    o.max_cells = 3 * 16384;   // three rows' cells, padding counted
    auto book = office::workbook::from_bytes(bytes(data), o);
    ASSERT_TRUE(book) << book.error().message();
    size_t given = 0;
    office::error last;
    for (auto& r : book->sheet_at(0)->rows()) {
        if (!r) {
            last = r.error();
            break;
        }
        ++given;
    }
    EXPECT_EQ(given, 3u);
    EXPECT_EQ(last.why(), office::error::reason::limit_exceeded);
}

// Review c1-g14 M3: each sheet searched every relationship (65 536 sheets
// and as many relationships: 3.5 s to open). Now the relationships are
// sorted once and each sheet's found by a binary search: 4n sheets and
// relationships cost about 4 times n's (n log n; quadratic, 16)
TEST(OfficeXlsxRead, SheetsFindTheirRelationshipsInLogTime) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string wb = std::string("<workbook xmlns=\"") + Main + "\" xmlns:r=\"" + Rel + "\"><sheets>";
            std::string rels = "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
            for (size_t i = 0; i < n; ++i) {
                std::string id = "rId" + std::to_string(i + 1);
                wb += "<sheet name=\"s" + std::to_string(i) + "\" sheetId=\"" + std::to_string(i + 1) + "\" r:id=\"" + id + "\"/>";
                rels += "<Relationship Id=\"" + id + "\" Type=\"" + std::string(Rel) + "/worksheet\" Target=\"worksheets/s" + std::to_string(i) + ".xml\"/>";
            }
            return package({{"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"},
                            {"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                            "<Relationship Id=\"rId1\" Type=\"" + std::string(Rel) + "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>"},
                            {"xl/workbook.xml", wb + "</sheets></workbook>"},
                            {"xl/_rels/workbook.xml.rels", rels + "</Relationships>"}});
        },
        [](const std::string& d) {
            auto book = office::workbook::from_bytes(bytes(d));
            return book ? book->sheet_count() : size_t(0);
        },
        linearity::Options{.n = 4096, .max_n = 65536});
    // the last of the same id, as before
    std::string rels = "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                       "<Relationship Id=\"rId1\" Type=\"" + std::string(Rel) + "/worksheet\" Target=\"worksheets/a.xml\"/>"
                       "<Relationship Id=\"rId1\" Type=\"" + std::string(Rel) + "/worksheet\" Target=\"worksheets/b.xml\"/></Relationships>";
    auto data = package({{"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                         "<Relationship Id=\"rId1\" Type=\"" + std::string(Rel) + "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>"},
                         {"xl/workbook.xml", std::string("<workbook xmlns=\"") + Main + "\" xmlns:r=\"" + Rel + "\"><sheets><sheet name=\"S\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
                         {"xl/_rels/workbook.xml.rels", rels},
                         {"xl/worksheets/b.xml", std::string("<worksheet xmlns=\"") + Main + "\"><sheetData><row r=\"1\"><c r=\"A1\"><v>2</v></c></row></sheetData></worksheet>"}});
    auto book = office::workbook::from_bytes(bytes(data));
    ASSERT_TRUE(book) << book.error().message();
    auto all = book->sheet_at(0)->read_all();
    ASSERT_TRUE(all) << all.error().message();
    ASSERT_EQ(all->size(), 1u);
    EXPECT_EQ((*all)[0][0].number(), 2);
}
