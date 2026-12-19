//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ODS: packages made here from OASIS ODF 1.3's elements (Part 3, 9.1
// table:table, 9.1.3 table:table-row with number-rows-repeated, 9.1.4
// table:table-cell and covered cells, 19.385 office:value-type with its
// value attributes, 6.1.3 text:s, 9.4.1 table:named-range, 16.27 the data
// styles; Part 2, 3.3 the mimetype entry), the expected values from the
// spec's text; ODS written and read back; the package's own edges.
// LibreOffice, the oracle the sketch names: tests/office/libreoffice.cpp.
#include <tests/office/common.h>
#include <tests/common/linearity.h>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    const char* Namespaces =
        " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
        " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
        " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
        " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
        " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\""
        " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
        " xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\""
        " xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\"";

    std::string ods(const std::string& styles, const std::string& body, const std::string& extra_parts_manifest = {},
                    std::vector<std::pair<std::string, std::string>> more = {}) {
        std::vector<std::pair<std::string, std::string>> parts;
        parts.emplace_back("mimetype", "application/vnd.oasis.opendocument.spreadsheet");
        parts.emplace_back("META-INF/manifest.xml", "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\">"
                                                    "<manifest:file-entry manifest:full-path=\"/\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>"
                                                    + extra_parts_manifest + "</manifest:manifest>");
        parts.emplace_back("content.xml", std::string("<?xml version=\"1.0\"?><office:document-content") + Namespaces + "><office:automatic-styles>" + styles
                                              + "</office:automatic-styles><office:body><office:spreadsheet>" + body
                                              + "</office:spreadsheet></office:body></office:document-content>");
        for (auto& p : more) {
            parts.push_back(p);
        }
        return package(parts);
    }

    sgcl::expected<office::workbook, office::error> open_bytes(const std::string& data, const office::sheet_read_options& o = {}) {
        sgcl::vector<std::byte> v = bytes(data);
        return office::workbook::from_bytes(v, o);
    }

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

// Part 3, 19.385: office:value-type float, percentage, currency (the value
// in office:value), date (office:date-value, ISO 8601), time
// (office:time-value, a duration), boolean, string (the text of the
// cell's text:p); 19.642 table:formula with its namespace prefix (of:)
TEST(OfficeOds, EveryValueType) {
    std::string body =
        "<table:table table:name=\"Values\"><table:table-column table:number-columns-repeated=\"9\"/><table:table-row>"
        "<table:table-cell office:value-type=\"float\" office:value=\"1.5\"><text:p>1.5</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"percentage\" office:value=\"0.25\"><text:p>25%</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"currency\" office:currency=\"EUR\" office:value=\"-3\"><text:p>-3 €</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"date\" office:date-value=\"2024-02-29\"><text:p>02/29/24</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"date\" office:date-value=\"1899-12-30T12:00:00\"/>"
        "<table:table-cell office:value-type=\"time\" office:time-value=\"PT36H30M\"/>"
        "<table:table-cell office:value-type=\"boolean\" office:boolean-value=\"true\"><text:p>TRUE</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"string\"><text:p>first</text:p><text:p>second</text:p></table:table-cell>"
        "<table:table-cell table:formula=\"of:=SUM([.A1:.C1];[$Other.B2])\" office:value-type=\"float\" office:value=\"-1.25\"/>"
        "<table:table-cell table:formula=\"of:=1/0\" calcext:value-type=\"error\"><text:p>#DIV/0!</text:p></table:table-cell>"
        "</table:table-row></table:table>";
    auto book = open_bytes(ods("", body));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    auto& r = rows[0];
    ASSERT_EQ(r.size(), 10u);
    using kind = office::cell::kind;
    EXPECT_EQ(r[0].type(), kind::number);
    EXPECT_EQ(r[0].number(), 1.5);
    EXPECT_EQ(r[1].number(), 0.25);
    EXPECT_EQ(r[1].to_string(), "25%");   // a percentage without a data style shows as 0%
    EXPECT_EQ(r[2].number(), -3);
    EXPECT_EQ(r[3].type(), kind::date);
    EXPECT_EQ(r[3].date()->to_string(), "2024-02-29T00:00:00Z");
    EXPECT_EQ(r[3].number(), 45351);      // days from the null date 1899-12-30
    EXPECT_EQ(r[4].number(), 0.5);
    EXPECT_EQ(r[4].date()->to_string(), "1899-12-30T12:00:00Z");
    EXPECT_EQ(r[5].type(), kind::date);
    EXPECT_EQ(r[5].number(), 36.5 / 24);  // a duration of 36 h 30 min as a part of days
    EXPECT_EQ(r[6].type(), kind::boolean);
    EXPECT_TRUE(r[6].boolean());
    EXPECT_EQ(r[7].text(), "first\nsecond");
    EXPECT_EQ(r[8].formula(), "SUM(A1:C1,Other!B2)");
    EXPECT_EQ(r[8].number(), -1.25);
    EXPECT_EQ(r[9].type(), kind::error);
    EXPECT_EQ(r[9].text(), "#DIV/0!");
    EXPECT_EQ(r[9].formula(), "1/0");
}

// Part 3, 9.1.3 and 9.1.4: number-rows-repeated and number-columns-repeated;
// a repeat of empty cells or rows is a gap, never made (LibreOffice ends a
// table with 1 048 000 empty rows of 1024 empty cells); a repeat of a value
// gives the value again
TEST(OfficeOds, RepeatedRowsAndCells) {
    std::string body =
        "<table:table table:name=\"S\">"
        "<table:table-row table:number-rows-repeated=\"2\"><table:table-cell table:number-columns-repeated=\"1024\"/></table:table-row>"
        "<table:table-row table:number-rows-repeated=\"3\"><table:table-cell table:number-columns-repeated=\"2\"/>"
        "<table:table-cell office:value-type=\"float\" office:value=\"7\" table:number-columns-repeated=\"2\"/>"
        "<table:table-cell table:number-columns-repeated=\"16000\"/></table:table-row>"
        "<table:table-row table:number-rows-repeated=\"1048570\"><table:table-cell table:number-columns-repeated=\"1024\"/></table:table-row>"
        "<table:table-row><table:table-cell office:value-type=\"string\"><text:p>last</text:p></table:table-cell></table:table-row>"
        "</table:table>";
    auto book = open_bytes(ods("", body));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 4u);
    for (int k = 0; k < 3; ++k) {
        ASSERT_EQ(rows[k].size(), 4u);
        EXPECT_EQ(rows[k][2].row(), uint32_t(2 + k));
        EXPECT_EQ(rows[k][2].number(), 7);
        EXPECT_EQ(rows[k][3].number(), 7);
        EXPECT_EQ(rows[k][0].type(), office::cell::kind::empty);
    }
    EXPECT_EQ(rows[3][0].row(), 1048575u);
    EXPECT_EQ(rows[3][0].text(), "last");
    EXPECT_EQ(book->sheet_at(0)->dimension().to_string(), "A3:D1048576");
    // the repeats count against max_cells
    office::sheet_read_options o;
    o.max_cells = 10;
    auto small = open_bytes(ods("", body), o);
    ASSERT_TRUE(small);
    EXPECT_EQ(first_error(*small).why(), office::error::reason::limit_exceeded);
}

// Part 3, 6.1.2 and 6.1.3: white space in a paragraph collapses to one
// space and none at its start; text:s c="n" is n spaces, text:tab a tab,
// text:line-break a line break; an office:annotation is a comment, not text
TEST(OfficeOds, TheTextOfACell) {
    std::string body =
        "<table:table table:name=\"S\"><table:table-row>"
        "<table:table-cell office:value-type=\"string\"><text:p>  a \n\t b<text:s text:c=\"3\"/>c<text:tab/>d<text:line-break/>e</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"string\"><office:annotation><text:p>a note</text:p></office:annotation><text:p><text:span>x</text:span> <text:a>y</text:a></text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"string\" office:string-value=\"from the attribute\"><text:p>shown</text:p></table:table-cell>"
        "</table:table-row></table:table>";
    auto book = open_bytes(ods("", body));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0][0].text(), "a b   c\td\ne");
    EXPECT_EQ(rows[0][1].text(), "x y");
    EXPECT_EQ(rows[0][2].text(), "from the attribute");
    // runs of spaces past the part's size: refused, not made
    std::string many;
    for (int i = 0; i < 64; ++i) {
        many += "<text:s text:c=\"100000\"/>";
    }
    auto big = open_bytes(ods("", "<table:table table:name=\"S\"><table:table-row><table:table-cell office:value-type=\"string\"><text:p>"
                                      + many + "</text:p></table:table-cell></table:table-row></table:table>"));
    ASSERT_TRUE(big);
    EXPECT_EQ(first_error(*big).why(), office::error::reason::limit_exceeded);
}

// 9.1.4: table:number-columns-spanned and number-rows-spanned make a merge,
// the cells under it covered (table:covered-table-cell); 9.4.1 a named
// range's cell-range-address; 16.27.2 table:display="false" hides a table;
// 9.1.2 table:null-date moves the dates' first day
TEST(OfficeOds, MergesNamesHiddenTablesAndTheNullDate) {
    std::string styles = "<style:style style:name=\"hide\" style:family=\"table\"><style:table-properties table:display=\"false\"/></style:style>";
    std::string body =
        "<table:calculation-settings><table:null-date table:date-value=\"1904-01-01\"/></table:calculation-settings>"
        "<table:table table:name=\"First\"><table:table-row>"
        "<table:table-cell table:number-columns-spanned=\"2\" table:number-rows-spanned=\"2\" office:value-type=\"string\"><text:p>m</text:p></table:table-cell>"
        "<table:covered-table-cell/><table:table-cell office:value-type=\"date\" office:date-value=\"1904-01-03\"/></table:table-row>"
        "<table:table-row><table:covered-table-cell table:number-columns-repeated=\"2\"/></table:table-row></table:table>"
        "<table:table table:name=\"Second sheet\" table:style-name=\"hide\"><table:table-row><table:table-cell/></table:table-row></table:table>"
        "<table:named-expressions><table:named-range table:name=\"Area\" table:base-cell-address=\"$First.$A$1\" table:cell-range-address=\"$First.$A$1:.$C$2\"/>"
        "<table:named-range table:name=\"Quoted\" table:cell-range-address=\"'Second sheet'.B3\"/></table:named-expressions>";
    auto book = open_bytes(ods(styles, body));
    ASSERT_TRUE(book) << book.error().message();
    ASSERT_EQ(book->sheet_count(), 2u);
    EXPECT_EQ(book->sheet_names()[1], "Second sheet");
    EXPECT_FALSE(book->sheet_at(0)->hidden());
    EXPECT_TRUE(book->sheet_at(1)->hidden());
    auto merged = book->sheet_at(0)->merged();
    ASSERT_TRUE(merged);
    ASSERT_EQ(merged->size(), 1u);
    EXPECT_EQ((*merged)[0].to_string(), "A1:B2");
    auto names = book->defined_names();
    EXPECT_EQ(names.find(sgcl::string("Area"))->second.to_string(), "A1:C2");
    EXPECT_EQ(names.find(sgcl::string("Quoted"))->second.to_string(), "B3");
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0][2].number(), 2);   // two days after the null date 1904-01-01
    EXPECT_EQ(rows[0][2].date()->to_string(), "1904-01-03T00:00:00Z");
    EXPECT_FALSE(book->date1904());
    EXPECT_TRUE(book->sheet_at(1)->read_all()->empty());
}

// 16.27: a cell's data style, through its cell style (style:data-style-name,
// its parent's when it has none), the row's or the column's default cell
// style: the format's code
TEST(OfficeOds, TheDataStylesAsFormats) {
    std::string styles =
        "<number:number-style style:name=\"N2\"><number:number number:decimal-places=\"2\" number:min-integer-digits=\"1\" number:grouping=\"true\"/></number:number-style>"
        "<number:percentage-style style:name=\"P1\"><number:number number:decimal-places=\"1\" number:min-integer-digits=\"1\"/><number:text>%</number:text></number:percentage-style>"
        "<number:date-style style:name=\"D1\"><number:year number:style=\"long\"/><number:text>-</number:text><number:month number:style=\"long\"/><number:text>-</number:text><number:day number:style=\"long\"/></number:date-style>"
        "<number:time-style style:name=\"T1\"><number:hours number:style=\"long\"/><number:text>:</number:text><number:minutes number:style=\"long\"/></number:time-style>"
        "<style:style style:name=\"ce1\" style:family=\"table-cell\" style:data-style-name=\"N2\"/>"
        "<style:style style:name=\"ce2\" style:family=\"table-cell\" style:data-style-name=\"P1\"/>"
        "<style:style style:name=\"ce3\" style:family=\"table-cell\" style:parent-style-name=\"base\"/>"
        "<style:style style:name=\"base\" style:family=\"table-cell\" style:data-style-name=\"D1\"/>"
        "<style:style style:name=\"ce4\" style:family=\"table-cell\" style:data-style-name=\"T1\"/>";
    std::string body =
        "<table:table table:name=\"S\"><table:table-column table:default-cell-style-name=\"ce4\" table:number-columns-repeated=\"5\"/>"
        "<table:table-row>"
        "<table:table-cell table:style-name=\"ce1\" office:value-type=\"float\" office:value=\"1234.567\"/>"
        "<table:table-cell table:style-name=\"ce2\" office:value-type=\"percentage\" office:value=\"0.125\"/>"
        "<table:table-cell table:style-name=\"ce3\" office:value-type=\"date\" office:date-value=\"2024-02-29\"/>"
        "<table:table-cell office:value-type=\"time\" office:time-value=\"PT7H5M\"/>"
        "</table:table-row></table:table>";
    auto book = open_bytes(ods(styles, body));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0][0].format(), "#,##0.00");
    EXPECT_EQ(rows[0][0].to_string(), "1,234.57");
    EXPECT_EQ(rows[0][1].format(), "0.0%");
    EXPECT_EQ(rows[0][1].to_string(), "12.5%");
    EXPECT_EQ(rows[0][2].format(), "yyyy-mm-dd");
    EXPECT_EQ(rows[0][2].to_string(), "2024-02-29");
    EXPECT_EQ(rows[0][3].format(), "hh:mm");
    EXPECT_EQ(rows[0][3].to_string(), "07:05");
}

TEST(OfficeOds, PackagesAndTheirEdges) {
    // Part 2, 4.4 manifest:encryption-data: without its algorithm (4.5) corrupt;
    // with legacy Blowfish (4.16.1) an encryption not read (c1-office-enc)
    std::string manifest = "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"><manifest:encryption-data/></manifest:file-entry>";
    auto encrypted = open_bytes(ods("", "<table:table table:name=\"S\"/>", manifest));
    ASSERT_FALSE(encrypted);
    EXPECT_EQ(encrypted.error().why(), office::error::reason::corrupt);
    std::string blowfish = "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"><manifest:encryption-data>"
                           "<manifest:algorithm manifest:algorithm-name=\"Blowfish CFB\"/><manifest:key-derivation manifest:key-derivation-name=\"PBKDF2\"/>"
                           "</manifest:encryption-data></manifest:file-entry>";
    auto legacy = open_bytes(ods("", "<table:table table:name=\"S\"/>", blowfish));
    ASSERT_FALSE(legacy);
    EXPECT_EQ(legacy.error().why(), office::error::reason::unsupported_encryption);
    // a text document's mimetype: no spreadsheet
    auto text = open_bytes(package({{"mimetype", "application/vnd.oasis.opendocument.text"}, {"content.xml", "<x/>"}}));
    ASSERT_FALSE(text);
    EXPECT_EQ(text.error().why(), office::error::reason::not_recognized);
    // no content.xml
    auto empty = open_bytes(package({{"mimetype", "application/vnd.oasis.opendocument.spreadsheet"}}));
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().why(), office::error::reason::not_recognized);
    // content.xml with no office:spreadsheet
    auto other = open_bytes(package({{"mimetype", "application/vnd.oasis.opendocument.spreadsheet"},
                                     {"content.xml", std::string("<office:document-content") + Namespaces + "><office:body><office:text/></office:body></office:document-content>"}}));
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().why(), office::error::reason::not_recognized);
    // a cell past the grid; a value type the format does not have
    auto past = open_bytes(ods("", "<table:table table:name=\"S\"><table:table-row><table:table-cell table:number-columns-repeated=\"16384\"/>"
                                   "<table:table-cell office:value-type=\"float\" office:value=\"1\"/></table:table-row></table:table>"));
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().why(), office::error::reason::corrupt);
    auto type = open_bytes(ods("", "<table:table table:name=\"S\"><table:table-row><table:table-cell office:value-type=\"quaternion\"/></table:table-row></table:table>"));
    ASSERT_TRUE(type);
    auto e = first_error(*type);
    EXPECT_EQ(e.why(), office::error::reason::corrupt);
    EXPECT_EQ(e.cell(), "A1");
    EXPECT_EQ(e.part(), "content.xml");
    auto bad_number = open_bytes(ods("", "<table:table table:name=\"S\"><table:table-row><table:table-cell/><table:table-cell office:value-type=\"float\" office:value=\"x\"/></table:table-row></table:table>"));
    ASSERT_TRUE(bad_number);
    EXPECT_EQ(first_error(*bad_number).cell(), "B1");
    // the properties of meta.xml
    std::string meta = std::string("<office:document-meta") + Namespaces + "><office:meta><dc:title>T</dc:title><meta:initial-creator>Ann</meta:initial-creator>"
                     "<dc:creator>Bob</dc:creator><meta:creation-date>2024-01-02T03:04:05</meta:creation-date><meta:keyword>a</meta:keyword><meta:keyword>b</meta:keyword>"
                     "</office:meta></office:document-meta>";
    auto with_meta = open_bytes(ods("", "<table:table table:name=\"S\"/>", {}, {{"meta.xml", meta}}));
    ASSERT_TRUE(with_meta) << with_meta.error().message();
    auto p = with_meta->properties();
    ASSERT_TRUE(p);
    EXPECT_EQ(p->find(sgcl::string("title"))->second, "T");
    EXPECT_EQ(p->find(sgcl::string("creator"))->second, "Ann");
    EXPECT_EQ(p->find(sgcl::string("last_modified_by"))->second, "Bob");
    EXPECT_EQ(p->find(sgcl::string("created"))->second, "2024-01-02T03:04:05");
    EXPECT_EQ(p->find(sgcl::string("keywords"))->second, "a, b");
}

// ODS written: the package's shape (Part 2, 3.3: the mimetype entry first,
// stored, no extra field, its text at byte 38) and every value read back
TEST(OfficeOds, WrittenAndReadBack) {
    sgcl::io::buffer out;
    {
        auto w = office::workbook_writer::create(out, {.format = office::workbook_format::ods});
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("Values", {.column_widths = {20}, .autofilter = true}));
        ASSERT_TRUE(w->write_row({"text", 1.5, 42, true, sgcl::time::date(2024, 2, 29).at(13, 45, 30, sgcl::time::zone::utc())}));
        ASSERT_TRUE(w->write_row({"  two  spaces ", "a\tb\nc", office::formula{sgcl::string("SUM(B1:C1)*2"), 87.0}, office::formula{sgcl::string("'Other sheet'!A1")}}));
        ASSERT_TRUE(w->write_row({}));
        ASSERT_TRUE(w->write_row({office::cell_value(0.125, {.format = sgcl::string("0.00%"), .bold = true}), office::cell_value(1234.5, {.format = sgcl::string("#,##0.00")}),
                                  office::cell_value(sgcl::time::date(2023, 7, 4).at(0, 0, sgcl::time::zone::utc()), {.format = sgcl::string("dd/mm/yyyy")})}));
        ASSERT_TRUE(w->merge(office::cell_range::parse("D4:E5").value()));
        ASSERT_TRUE(w->merge(office::cell_range::parse("A10:B11").value()));   // below the rows written: its first cell's row made
        ASSERT_TRUE(w->add_sheet("Other sheet", {.hidden = true}));
        ASSERT_TRUE(w->write_row({office::cell_value(), 1}));
        ASSERT_TRUE(w->close());
    }
    auto data = out.data();
    std::string bytes_(reinterpret_cast<const char*>(data.data()), data.size());
    ASSERT_GT(bytes_.size(), 100u);
    EXPECT_EQ(bytes_.substr(0, 4), std::string("PK\x03\x04", 4));
    EXPECT_EQ(uint8_t(bytes_[8]) | uint8_t(bytes_[9]) << 8, 0);    // stored
    EXPECT_EQ(uint8_t(bytes_[28]) | uint8_t(bytes_[29]) << 8, 0);  // no extra field
    EXPECT_EQ(bytes_.substr(30, 8), "mimetype");
    EXPECT_EQ(bytes_.substr(38, 46), "application/vnd.oasis.opendocument.spreadsheet");
    auto book = office::workbook::from_bytes(data);
    ASSERT_TRUE(book) << book.error().message();
    ASSERT_EQ(book->sheet_count(), 2u);
    EXPECT_TRUE(book->sheet_at(1)->hidden());
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0][0].text(), "text");
    EXPECT_EQ(rows[0][1].number(), 1.5);
    EXPECT_EQ(rows[0][2].number(), 42);
    EXPECT_TRUE(rows[0][3].boolean());
    EXPECT_EQ(rows[0][4].date()->to_string(), "2024-02-29T13:45:30Z");
    EXPECT_EQ(rows[0][4].format(), "yyyy-mm-dd hh:mm:ss");
    EXPECT_EQ(rows[1][0].text(), "  two  spaces ");
    EXPECT_EQ(rows[1][1].text(), "a\tb\nc");
    EXPECT_EQ(rows[1][2].formula(), "SUM(B1:C1)*2");
    EXPECT_EQ(rows[1][2].number(), 87);
    EXPECT_EQ(rows[1][3].formula(), "'Other sheet'!A1");
    EXPECT_EQ(rows[2][0].row(), 3u);
    EXPECT_EQ(rows[2][0].to_string(), "12.50%");
    EXPECT_EQ(rows[2][1].to_string(), "1,234.50");
    EXPECT_EQ(rows[2][2].to_string(), "04/07/2023");
    auto merged = book->sheet_at(0)->merged();
    ASSERT_TRUE(merged);
    ASSERT_EQ(merged->size(), 2u);
    EXPECT_EQ((*merged)[0].to_string(), "D4:E5");
    EXPECT_EQ((*merged)[1].to_string(), "A10:B11");
    auto other = rows_of(*book, 1);
    ASSERT_EQ(other.size(), 1u);
    EXPECT_EQ(other[0][1].number(), 1);
}

// C0 controls XML cannot hold are dropped before the spaces are placed: a
// space after them is at the paragraph's start (or end) and kept as text:s
// (fuzz, sheet_roundtrip: "\0\0\0 \xc2\x9e" read back without its space)
TEST(OfficeOds, SpacesBesideDroppedControls) {
    sgcl::io::buffer out;
    {
        auto w = office::workbook_writer::create(out, {.format = office::workbook_format::ods});
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        ASSERT_TRUE(w->write_row({sgcl::string(std::string("\0\0\0 \xc2\x9e", 6)), "\x01 a  b \x02", "x \r", "\r\n\x03 y"}));
        ASSERT_TRUE(w->close());
    }
    auto book = office::workbook::from_bytes(out.data());
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0][0].text(), " \xc2\x9e");
    EXPECT_EQ(rows[0][1].text(), " a  b ");
    EXPECT_EQ(rows[0][2].text(), "x ");
    EXPECT_EQ(rows[0][3].text(), "\n y");
}

// Review c1-g14 C2: merges were expanded at open with no budget across the
// tables (a repeated spanned cell is 16 384 ranges from 85 bytes: 1000
// tables in 10.6 KB took 6 GB). Now the workbook's ranges are held to what
// content.xml's bytes can make (a range for each 8 bytes read, over 1024;
// 2^20 at most): such a file is refused, one of many merges written out
// is read whole.
TEST(OfficeOds, MergesHeldToThePartsBytes) {
    std::string table = "<table:table table:name=\"T\">";
    for (int r = 0; r < 16; ++r) {
        table += "<table:table-row><table:table-cell table:number-columns-repeated=\"16384\" table:number-columns-spanned=\"2\"/></table:table-row>";
    }
    table += "</table:table>";
    std::string body;
    for (int t = 0; t < 4; ++t) {
        body += table;
    }
    auto bomb = open_bytes(ods("", body));
    ASSERT_FALSE(bomb);
    EXPECT_EQ(bomb.error().why(), office::error::reason::limit_exceeded);
    // 5000 merges of two cells each, A1:B1, A2:B2, ...: each its own cell
    std::string rows;
    for (int r = 0; r < 5000; ++r) {
        rows += "<table:table-row><table:table-cell table:number-columns-spanned=\"2\" office:value-type=\"float\" office:value=\"1\"/>"
                "<table:covered-table-cell/></table:table-row>";
    }
    auto many = open_bytes(ods("", "<table:table table:name=\"M\">" + rows + "</table:table>"));
    ASSERT_TRUE(many) << many.error().message();
    auto merged = many->sheet_at(0)->merged();
    ASSERT_TRUE(merged);
    ASSERT_EQ(merged->size(), 5000u);
    EXPECT_EQ((*merged)[4999].to_string(), "A5000:B5000");
}

// Review c1-g14 M4: a float shown through a date style read back as a
// number (XLSX gives a date for a number of a date format). Now a date in
// both, read from a package (ODF 1.3 Part 3, 16.27.10 number:date-style)
// and written by either writer
TEST(OfficeOds, AFloatOfADateStyleIsADate) {
    std::string styles =
        "<number:date-style style:name=\"D1\"><number:year number:style=\"long\"/><number:text>-</number:text><number:month number:style=\"long\"/>"
        "<number:text>-</number:text><number:day number:style=\"long\"/><number:text> </number:text><number:hours number:style=\"long\"/>"
        "<number:text>:</number:text><number:minutes number:style=\"long\"/></number:date-style>"
        "<number:number-style style:name=\"N1\"><number:number number:decimal-places=\"2\"/></number:number-style>"
        "<style:style style:name=\"ce1\" style:family=\"table-cell\" style:data-style-name=\"D1\"/>"
        "<style:style style:name=\"ce2\" style:family=\"table-cell\" style:data-style-name=\"N1\"/>";
    std::string body = "<table:table table:name=\"S\"><table:table-row>"
                       "<table:table-cell table:style-name=\"ce1\" office:value-type=\"float\" office:value=\"45000.75\"/>"
                       "<table:table-cell table:style-name=\"ce2\" office:value-type=\"float\" office:value=\"45000.75\"/>"
                       "<table:table-cell table:style-name=\"ce1\" office:value-type=\"percentage\" office:value=\"0.5\"/>"
                       "</table:table-row></table:table>";
    auto book = open_bytes(ods(styles, body));
    ASSERT_TRUE(book) << book.error().message();
    auto rows = rows_of(*book);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0][0].type(), office::cell::kind::date);
    EXPECT_EQ(rows[0][0].format(), "yyyy-mm-dd hh:mm");
    EXPECT_EQ(rows[0][0].date()->to_string(), "2023-03-15T18:00:00Z");   // 45000 days after 1899-12-30, and 0.75 of a day
    EXPECT_EQ(rows[0][0].to_string(), "2023-03-15 18:00");
    EXPECT_EQ(rows[0][1].type(), office::cell::kind::number);
    EXPECT_EQ(rows[0][2].type(), office::cell::kind::number);   // a percentage stays a number
    for (auto f : {office::workbook_format::xlsx, office::workbook_format::ods}) {
        sgcl::io::buffer out;
        {
            auto w = office::workbook_writer::create(out, {.format = f});
            ASSERT_TRUE(w);
            ASSERT_TRUE(w->add_sheet("S"));
            ASSERT_TRUE(w->write_row({office::cell_value(45000.75, {.format = sgcl::string("yyyy-mm-dd hh:mm")}), 45000.75}));
            ASSERT_TRUE(w->close());
        }
        auto back = office::workbook::from_bytes(out.data());
        ASSERT_TRUE(back) << back.error().message();
        auto r = rows_of(*back);
        ASSERT_EQ(r.size(), 1u);
        EXPECT_EQ(r[0][0].type(), office::cell::kind::date) << int(f);
        EXPECT_EQ(r[0][0].date()->to_string(), "2023-03-15T18:00:00Z") << int(f);
        EXPECT_EQ(r[0][1].type(), office::cell::kind::number) << int(f);
    }
}

// Review c1-g14 M2: a cell's column style was searched through every column
// run (16 384 styled columns, 20 rows of 16 384 cells: 1.47 s against 0.2
// without the styles). Now a binary search: n columns and rows of n cells
// cost about 8 times as much at 8n as at n (instructions counted,
// linearity.h; the scan, 64)
TEST(OfficeOds, ColumnStylesFoundInLogTime) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string styles = "<style:style style:name=\"ce1\" style:family=\"table-cell\"/>";
            std::string body = "<table:table table:name=\"S\">";
            for (size_t c = 0; c < n; ++c) {
                body += "<table:table-column table:default-cell-style-name=\"ce1\"/>";
            }
            for (int r = 0; r < 4; ++r) {
                body += "<table:table-row>";
                for (size_t c = 0; c < n; ++c) {
                    body += "<table:table-cell office:value-type=\"float\" office:value=\"1\"/>";
                }
                body += "</table:table-row>";
            }
            return ods(styles, body + "</table:table>");
        },
        [](const std::string& d) {
            size_t cells = 0;
            auto book = office::workbook::from_bytes(bytes(d));
            for (auto& r : book->sheet_at(0)->rows()) {
                cells += r ? r->size() : 0;
            }
            return cells;
        },
        linearity::Options{.n = 2048, .factor = 8, .max_ratio = 12, .max_n = 16384});
}
