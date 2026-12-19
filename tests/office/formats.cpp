//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Number formats (ECMA-376 Part 1, 18.8.31 numFmts and its rules for the
// format code: sections by sign, 0 # ? digits, the thousands separator and
// scaling, %, E+, fractions, literals in quotes, \ and _, the date and time
// codes) shown by cell::to_string, and the date systems (18.17.4.1: the
// 1900 system's serial 1 is 1900-01-01 and 60 its 29 February that never
// was; the 1904 system's 0 is 1904-01-01). Each expected text is worked out
// from those rules by hand, in the table beside its case.
#include <tests/office/common.h>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    struct Case {
        double value;
        const char* code;
        const char* shown;
    };

    // One cell a case, each with a format of its own (custom ids from 164)
    std::vector<std::string> shown(const std::vector<Case>& cases, bool date1904 = false) {
        std::string formats, xfs = "<xf numFmtId=\"0\"/>", row = "<row r=\"1\">";
        for (size_t i = 0; i < cases.size(); ++i) {
            std::string code;
            for (const char* p = cases[i].code; *p; ++p) {
                code += *p == '"' ? "&quot;" : *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : std::string(1, *p);
            }
            formats += "<numFmt numFmtId=\"" + std::to_string(164 + i) + "\" formatCode=\"" + code + "\"/>";
            xfs += "<xf numFmtId=\"" + std::to_string(164 + i) + "\"/>";
            char v[64];
            std::snprintf(v, sizeof(v), "%.17g", cases[i].value);
            row += "<c s=\"" + std::to_string(i + 1) + "\"><v>" + v + "</v></c>";
        }
        row += "</row>";
        std::string styles = "<numFmts>" + formats + "</numFmts><cellXfs>" + xfs + "</cellXfs>";
        std::string extra = date1904 ? "<workbookPr date1904=\"1\"/>" : "";
        std::string data = xlsx({{"S", "<sheetData>" + row + "</sheetData>"}}, {}, styles, extra);
        sgcl::vector<std::byte> bytes_ = bytes(data);
        auto book = office::workbook::from_bytes(bytes_);
        std::vector<std::string> out;
        EXPECT_TRUE(book) << book.error().message();
        if (!book) {
            return out;
        }
        for (auto& r : book->sheet_at(0)->rows()) {
            EXPECT_TRUE(r);
            if (!r) {
                break;
            }
            for (auto& c : *r) {
                out.push_back(std::string(c.to_string().as_string_view()));
            }
        }
        return out;
    }
}

TEST(OfficeFormats, Numbers) {
    std::vector<Case> cases = {
        {1234.5678, "0", "1235"},
        {1234.5678, "0.00", "1234.57"},
        {1234.5678, "#,##0", "1,235"},
        {1234.5678, "#,##0.00", "1,234.57"},
        {-1234.5678, "#,##0.00", "-1,234.57"},                     // one section: the sign written
        {-1234.5678, "#,##0.00;(#,##0.00)", "(1,234.57)"},         // the second section for negatives, no sign of its own
        {0, "0.00;-0.00;\"zero\"", "zero"},                        // the third for zero
        {0.5, "0%", "50%"},                                        // % multiplies by 100
        {0.1234, "0.00%", "12.34%"},
        {12345.678, "0.00E+00", "1.23E+04"},
        {0.00012, "0.00E+00", "1.20E-04"},
        {12345, "##0.0E+0", "12.3E+3"},                            // engineering: the exponent a multiple of the integer places
        {1234.5, "#,##0,\"K\"", "1K"},                             // a comma after the digits scales by 1000
        {1234567, "#,##0,,", "1"},
        {5, "\"$\"0.00", "$5.00"},
        {5, "[$€-407] #,##0.00", "€ 5.00"},                        // [$symbol-locale]
        {-5, "0.00_);(0.00)", "(5.00)"},
        {5, "0.00_);(0.00)", "5.00 "},                             // _ leaves the width of the next character: a space
        {42, "000000", "000042"},
        {5551234, "000-0000", "555-1234"},                         // literals between the digit places
        {0.5, "#.##", ".5"},                                       // # shows no insignificant zero
        {3, "#.##", "3."},
        {1.5, "# ?/?", "1 1/2"},
        {0.3, "?/8", "2/8"},                                       // a fixed denominator: 0.3 x 8 rounds to 2
        {7, "0 \"items\"", "7 items"},
        {2.5, "\\$0.0", "$2.5"},                                   // \ shows the next character
        {0.1, "General", "0.1"},
        {123456789012, "General", "123456789012"},
        {-1.5, "General", "-1.5"},
    };
    auto got = shown(cases);
    ASSERT_EQ(got.size(), cases.size());
    for (size_t i = 0; i < cases.size(); ++i) {
        EXPECT_EQ(got[i], cases[i].shown) << cases[i].value << " in " << cases[i].code;
    }
}

// Merge-prep check c1-g14, the office sweep (undefined behaviour): a
// fraction's denominator of n '?' was searched up to 10^n - 1 in an
// int64_t made by n products of 10 (signed overflow from 19 digits on) and
// by trying every denominator (10^18 steps for 18 digits); a fixed
// denominator was read by atoll (undefined past 2^63); the whole part and
// a numerator were converted to int64_t from any double. Now the search
// takes up to 18 digits through the continued fraction's convergents (the
// fraction nearest the value: 1/2 and 3/10 its own, 1/3 the double's), and a
// value, fixed denominator or numerator past 2^63 is shown as the plain
// number (General: 0.5, 3, 1e+19). On the old number_format.cpp, each
// case alone through format_number (a scratch driver, arm64, 15 s each):
// the 18 and 10 digits do not end (10^18 and 10^10 steps); the 40 trap
// compiled with -ftrapv (the 19th product); 0.5 and 3 show
// 4611686018427387904/9223372036854775807 and
// 9223372036854775807/9000000000000000000 (atoll and llround past 2^63);
// 1e19 traps with -ftrapv (the whole part adds to a conversion saturated at
// 2^63 - 1) and shows "-8446744073709551617 " without it. This test on the
// old code (-ftrapv) does not end in 30 s
TEST(OfficeFormats, FractionsOfAnyDenominatorAndValue) {
    const std::string q18 = "# ?/" + std::string(18, '?'), q10 = "?/" + std::string(10, '?'), q40 = "?/" + std::string(40, '?');
    std::vector<Case> cases = {
        {1.5, q18.c_str(), "1 1/2"},
        {1.0 / 3, q10.c_str(), "1/3"},
        {0.3, q40.c_str(), "3/10"},
        {0.5, "?/99999999999999999999", "0.5"},   // a fixed denominator past 2^63
        {3, "?/\"9000000000000000000\"", "3"},  // a quoted denominator: it fits, 3 x it does not
        {1e19, "# ?/?", "1e+19"},                 // a whole part past 2^63
    };
    auto got = shown(cases);
    ASSERT_EQ(got.size(), cases.size());
    for (size_t i = 0; i < cases.size(); ++i) {
        EXPECT_EQ(got[i], cases[i].shown) << cases[i].value << " in " << cases[i].code;
    }
}

TEST(OfficeFormats, DatesAndTimes) {
    std::vector<Case> cases = {
        {45351, "yyyy-mm-dd", "2024-02-29"},
        {45351, "d/m/yy", "29/2/24"},
        {45351, "dddd, mmmm d, yyyy", "Thursday, February 29, 2024"},
        {45351, "ddd mmm", "Thu Feb"},
        {45351, "mmmmm", "F"},                                     // five m: the month's first letter
        {45351.75, "h:mm AM/PM", "6:00 PM"},
        {45351.75, "hh:mm:ss", "18:00:00"},
        {45351.75, "yyyy-mm-dd hh:mm", "2024-02-29 18:00"},        // mm after hh: minutes
        {45351.75, "m/d/yyyy h:mm", "2/29/2024 18:00"},            // m before d: the month
        {1.5, "[h]:mm", "36:00"},                                  // elapsed hours past a day
        {60.5 / 86400, "mm:ss.0", "01:00.5"},
        {1, "yyyy-mm-dd", "1900-01-01"},
        {59, "yyyy-mm-dd", "1900-02-28"},
        {60, "yyyy-mm-dd", "1900-02-29"},                          // Excel's day that never was
        {61, "yyyy-mm-dd", "1900-03-01"},
        {0, "yyyy-mm-dd", "1900-01-00"},
        {1, "dddd", "Sunday"},                                     // Excel's calendar: serial 1 a Sunday
        {60, "dddd", "Wednesday"},
        {61, "dddd", "Thursday"},                                  // from here the real calendar's weekdays
    };
    auto got = shown(cases);
    ASSERT_EQ(got.size(), cases.size());
    for (size_t i = 0; i < cases.size(); ++i) {
        EXPECT_EQ(got[i], cases[i].shown) << cases[i].value << " in " << cases[i].code;
    }
    auto mac = shown({{0, "yyyy-mm-dd", "1904-01-01"}, {1461, "yyyy-mm-dd", "1908-01-01"}}, true);   // 366 + 3 x 365 days
    ASSERT_EQ(mac.size(), 2u);
    EXPECT_EQ(mac[0], "1904-01-01");
    EXPECT_EQ(mac[1], "1908-01-01");
}

// cell::date: the serial through the workbook's system; 60 of the 1900
// system is no day (nullopt), and a number cell is no date
TEST(OfficeFormats, CellDates) {
    std::string styles = "<cellXfs><xf numFmtId=\"0\"/><xf numFmtId=\"14\"/></cellXfs>";
    std::string row = "<row r=\"1\"><c s=\"1\"><v>59</v></c><c s=\"1\"><v>60</v></c><c s=\"1\"><v>61</v></c><c s=\"1\"><v>61.25</v></c>"
                      "<c><v>61</v></c><c s=\"1\"><v>2958465.9999</v></c></row>";
    for (bool mac : {false, true}) {
        std::string data = xlsx({{"S", "<sheetData>" + row + "</sheetData>"}}, {}, styles, mac ? "<workbookPr date1904=\"true\"/>" : "");
        sgcl::vector<std::byte> v = bytes(data);
        auto book = office::workbook::from_bytes(v);
        ASSERT_TRUE(book);
        EXPECT_EQ(book->date1904(), mac);
        auto rows = book->sheet_at(0)->read_all();
        ASSERT_TRUE(rows);
        auto& r = (*rows)[0];
        if (!mac) {
            EXPECT_EQ(r[0].date()->to_string(), "1900-02-28T00:00:00Z");
            EXPECT_FALSE(r[1].date());
            EXPECT_EQ(r[2].date()->to_string(), "1900-03-01T00:00:00Z");
            EXPECT_EQ(r[3].date()->to_string(), "1900-03-01T06:00:00Z");
            EXPECT_FALSE(r[5].date());   // 9999-12-31: past what a datetime holds (2262-04-11)
            EXPECT_EQ(r[5].to_string(), "12-31-99");     // shown all the same, by format 14 (mm-dd-yy)
        } else {
            EXPECT_EQ(r[0].date()->to_string(), "1904-02-29T00:00:00Z");   // 59 days after 1904-01-01
            EXPECT_EQ(r[1].date()->to_string(), "1904-03-01T00:00:00Z");
            EXPECT_FALSE(r[5].date());                                    // past 9999-12-31 in this system
        }
        EXPECT_EQ(r[4].type(), office::cell::kind::number);
        EXPECT_FALSE(r[4].date());
    }
}

// A text through a format's text section (@): its literals around the text
TEST(OfficeFormats, TextSections) {
    std::string styles = "<numFmts><numFmt numFmtId=\"164\" formatCode=\"0;-0;0;&quot;[&quot; @ &quot;]&quot;\"/>"
                         "<numFmt numFmtId=\"165\" formatCode=\"&quot;id-&quot;@\"/></numFmts><cellXfs><xf numFmtId=\"0\"/><xf numFmtId=\"164\"/><xf numFmtId=\"165\"/></cellXfs>";
    std::string row = "<row r=\"1\"><c s=\"1\" t=\"inlineStr\"><is><t>abc</t></is></c><c s=\"2\" t=\"inlineStr\"><is><t>7</t></is></c>"
                      "<c t=\"b\"><v>0</v></c><c t=\"e\"><v>#N/A</v></c></row>";
    std::string data = xlsx({{"S", "<sheetData>" + row + "</sheetData>"}}, {}, styles);
    sgcl::vector<std::byte> v = bytes(data);
    auto book = office::workbook::from_bytes(v);
    ASSERT_TRUE(book);
    auto rows = book->sheet_at(0)->read_all();
    ASSERT_TRUE(rows);
    EXPECT_EQ((*rows)[0][0].to_string(), "[ abc ]");
    EXPECT_EQ((*rows)[0][1].to_string(), "id-7");
    EXPECT_EQ((*rows)[0][2].to_string(), "FALSE");
    EXPECT_EQ((*rows)[0][3].to_string(), "#N/A");
    office::cell empty;
    EXPECT_EQ(empty.to_string(), "");
    EXPECT_EQ(empty.type(), office::cell::kind::empty);
    EXPECT_FALSE(empty.date());
}
