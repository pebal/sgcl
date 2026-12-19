//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Rows as values of a type and values as rows: rows_as, write_rows,
// read_sheet, write_sheet through a type's describe() and through views
// and mappers (core/mapper.h); in XLSX and ODS alike, and against
// openpyxl, which reads the header row and the typed cells we write.
#include <tests/office/common.h>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    struct sale {
        sgcl::string region;
        double amount = 0;
        int64_t units = 0;
        bool paid = false;
        sgcl::time::datetime day;
        sgcl::optional<sgcl::string> note;

        void describe(sgcl::field_list& f) {
            f.add("region", region);
            f.add("amount", amount);
            f.add("units", units);
            f.add("paid", paid);
            f.add("day", day);
            f.add("note", note);
        }

        friend bool operator==(const sale& a, const sale& b) {
            return a.region == b.region && a.amount == b.amount && a.units == b.units && a.paid == b.paid && a.day == b.day && a.note == b.note;
        }
    };

    sgcl::vector<sale> sales() {
        sgcl::vector<sale> v;
        v.push_back({sgcl::string("north"), 2.5, 3, true, sgcl::time::date(2024, 2, 29).at(0, 0, sgcl::time::zone::utc()), sgcl::string("first")});
        v.push_back({sgcl::string("south"), -1e-3, -7, false, sgcl::time::date(1999, 12, 31).at(23, 59, 59, sgcl::time::zone::utc()), sgcl::nullopt});
        return v;
    }
}

TEST(OfficeRecords, WriteSheetReadSheetBothFormats) {
    sgcl_test::TempDir dir("office-rec");
    for (const char* name : {"sales.xlsx", "sales.ods"}) {
        auto path = sgcl::string((dir.path() / name).string());
        auto rows = sales();
        auto w = office::write_sheet(path, rows);
        ASSERT_TRUE(w) << name << ": " << w.error().message();
        auto back = office::read_sheet<sale>(path);
        ASSERT_TRUE(back) << name << ": " << back.error().message();
        ASSERT_EQ(back->size(), 2u) << name;
        EXPECT_TRUE((*back)[0] == rows[0]) << name;
        EXPECT_TRUE((*back)[1] == rows[1]) << name;
        // the header row: the names of the type's fields
        auto book = office::workbook::open(path);
        auto all = book->sheet_at(0)->read_all();
        ASSERT_TRUE(all);
        ASSERT_EQ((*all)[0].size(), 6u);
        EXPECT_EQ((*all)[0][0].text(), "region");
        EXPECT_EQ((*all)[0][5].text(), "note");
        EXPECT_EQ((*all)[1][4].type(), office::cell::kind::date);
        EXPECT_EQ((*all)[2].size(), 5u);   // no note: the cell left empty, the row ends before it
    }
}

TEST(OfficeRecords, OpenpyxlReadsTheTypedCells) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-rec");
    auto path = (dir.path() / "sales.xlsx").string();
    ASSERT_TRUE(office::write_sheet(sgcl::string(path), sales()));
    auto d = py("xlsx_oracle.py", "dump " + q(path));
    ASSERT_EQ(d.code, 0) << d.out;
    const char* expected =
        "Sheet1\tA1\ts\tregion\t\nSheet1\tB1\ts\tamount\t\nSheet1\tC1\ts\tunits\t\nSheet1\tD1\ts\tpaid\t\nSheet1\tE1\ts\tday\t\nSheet1\tF1\ts\tnote\t\n"
        "Sheet1\tA2\ts\tnorth\t\nSheet1\tB2\tn\t2.5\t\nSheet1\tC2\tn\t3\t\nSheet1\tD2\tb\t1\t\nSheet1\tE2\td\t2024-02-29T00:00:00\tyyyy-mm-dd\nSheet1\tF2\ts\tfirst\t\n"
        "Sheet1\tA3\ts\tsouth\t\nSheet1\tB3\tn\t-0.001\t\nSheet1\tC3\tn\t-7\t\nSheet1\tD3\tb\t0\t\nSheet1\tE3\td\t1999-12-31T23:59:59\tyyyy-mm-dd hh:mm:ss\n";
    EXPECT_EQ(first_difference(d.out, expected), "");
}

// rows_as: headers matched by name in any order; a column no entry has is
// passed over, an entry no column has keeps its default; a text where a
// number goes is a type_mismatch at its cell
TEST(OfficeRecords, RowsAsMatchesHeadersByName) {
    sgcl::io::buffer out;
    {
        auto w = office::workbook_writer::create(out);
        ASSERT_TRUE(w->add_sheet("S"));
        ASSERT_TRUE(w->write_row({"units", "extra", "region", "paid"}));
        ASSERT_TRUE(w->write_row({4, "ignored", "east", 1}));
        ASSERT_TRUE(w->write_row({"5", sgcl::office::cell_value(), "west", "true"}));
        ASSERT_TRUE(w->write_row({"many", "x", "bad", false}));
        ASSERT_TRUE(w->close());
    }
    auto book = office::workbook::from_bytes(out.data());
    ASSERT_TRUE(book);
    auto s = book->sheet_at(0);
    sgcl::vector<sale> got;
    sgcl::optional<office::error> failed;
    for (auto& r : s->rows_as<sale>()) {
        if (!r) {
            failed = r.error();
            break;
        }
        got.push_back(*r);
    }
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].units, 4);
    EXPECT_EQ(got[0].region, "east");
    EXPECT_TRUE(got[0].paid);              // a number 1 into a bool
    EXPECT_EQ(got[0].amount, 0);           // no column: the default
    EXPECT_EQ(got[1].units, 5);            // a text "5" read as the number it says
    EXPECT_TRUE(got[1].paid);
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->why(), office::error::reason::type_mismatch);
    EXPECT_EQ(failed->cell(), "A4");
    EXPECT_NE(std::string(failed->message().as_string_view()).find("units"), std::string::npos) << failed->message();
}

// A view chooses the columns and their names; a mapper reads them back
TEST(OfficeRecords, ViewsAndMappers) {
    auto view = sgcl::mapper_view<sale>({{"Region", &sale::region}, {"Total", &sale::amount}});
    sgcl::io::buffer out;
    {
        auto w = office::workbook_writer::create(out, {.format = office::workbook_format::ods});
        ASSERT_TRUE(w->add_sheet("S"));
        auto rows = sales();
        ASSERT_TRUE(w->write_rows(rows, view));
        ASSERT_TRUE(w->close());
    }
    auto book = office::workbook::from_bytes(out.data());
    ASSERT_TRUE(book);
    auto all = book->sheet_at(0)->read_all();
    ASSERT_TRUE(all);
    ASSERT_EQ(all->size(), 3u);
    EXPECT_EQ((*all)[0][0].text(), "Region");
    EXPECT_EQ((*all)[0][1].text(), "Total");
    EXPECT_EQ((*all)[0].size(), 2u);
    auto m = sgcl::mapper<sale>({{"Region", &sale::region, &sale::region}, {"Total", &sale::amount, &sale::amount}});
    sgcl::vector<sale> got;
    for (auto& r : book->sheet_at(0)->rows_as(m)) {
        ASSERT_TRUE(r) << r.error().message();
        got.push_back(*r);
    }
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[1].region, "south");
    EXPECT_EQ(got[1].amount, -1e-3);
    // a type with no view and no describe: no columns to match
    struct plain {
        int x = 0;
    };
    std::vector<plain> none = {plain{1}};
    sgcl::io::buffer b2;
    auto w = office::workbook_writer::create(b2);
    ASSERT_TRUE(w->add_sheet("S"));
    auto refused = w->write_rows(none);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().why(), office::error::reason::type_mismatch);
}

// An empty range writes nothing, not even the header; read_sheet of a
// missing file is an io error, of a sheet of headers alone no values
TEST(OfficeRecords, TheEdges) {
    sgcl_test::TempDir dir("office-rec");
    auto path = sgcl::string((dir.path() / "empty.xlsx").string());
    sgcl::vector<sale> none;
    ASSERT_TRUE(office::write_sheet(path, none));
    auto back = office::read_sheet<sale>(path);
    ASSERT_TRUE(back);
    EXPECT_TRUE(back->empty());
    auto missing = office::read_sheet<sale>(sgcl::string((dir.path() / "missing.xlsx").string()));
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().why(), office::error::reason::io);
    auto unwritable = office::write_sheet(sgcl::string((dir.path() / "no/dir/x.ods").string()), none);
    ASSERT_FALSE(unwritable);
    EXPECT_EQ(unwritable.error().why(), office::error::reason::io);
}
