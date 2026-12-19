//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XLSX written: what openpyxl reads of our files (values, kinds, number
// formats, fonts, fills, alignment, widths, frozen panes, filters, merges,
// hidden sheets) against what was written, and our own reader on the same
// files; the writer's refusals at its edges.
#include <tests/office/common.h>
#include <tests/common/let_go_plain.h>
#include <src/office/detail/sheet_text.h>   // the library's, DESIGN 571

using namespace office_test;
namespace office = sgcl::office;

namespace {
    using sgcl::vector;

    sgcl::time::datetime utc(int y, int m, int d, int h = 0, int mi = 0, int s = 0) {
        return sgcl::time::date(y, m, d).at(h, mi, s, sgcl::time::zone::utc());
    }

    // The workbook every test writes: values of each kind in both formats
    void write_values(office::workbook_writer& w) {
        ASSERT_TRUE(w.add_sheet("Values", {.column_widths = {12.5, 30}, .freeze_rows = 1, .freeze_columns = 1, .autofilter = true}));
        ASSERT_TRUE(w.write_row({"text", "number", "integer", "flag", "date", "formula"}));
        ASSERT_TRUE(w.write_row({"alpha", 1.5, 42, true, utc(2024, 2, 29), office::formula{sgcl::string("B2*2"), 3.0}}));
        ASSERT_TRUE(w.write_row({"  padded  ", -0.25, int64_t(-9007199254740993), false, utc(1900, 2, 28, 13, 45, 30), office::formula{sgcl::string("=SUM(B2:B3)")}}));
        ASSERT_TRUE(w.write_row({"line\nbreak", 1e300, 0, office::cell_value(), utc(1900, 3, 1)}));
        ASSERT_TRUE(w.write_row({}));
        ASSERT_TRUE(w.write_row({office::cell_value(), "tab\there", "zażółć 漢字 😀", "_x0041_ literal", "ctl\x01"}));
        ASSERT_TRUE(w.write_row({office::cell_value(0.125, {.format = sgcl::string("0.00%"), .bold = true}),
                                 office::cell_value(1234.5, {.format = sgcl::string("#,##0.00"), .italic = true, .fill = 0xFFEE00u}),
                                 office::cell_value("centred", {.wrap = true, .color = 0x0000FFu, .horizontal = office::style::align::center}),
                                 office::cell_value(utc(2023, 7, 4, 6, 30), {.format = sgcl::string("d mmm yyyy h:mm")})}));
        ASSERT_TRUE(w.merge(office::cell_range::parse("A9:C10").value()));
        ASSERT_TRUE(w.add_sheet("Hidden one", {.hidden = true}));
        ASSERT_TRUE(w.write_row({1, 2, 3}));
        ASSERT_TRUE(w.add_sheet("Empty"));
    }

    // What openpyxl dumps of those values (xlsx_oracle.py dump's form): the
    // expected lines written out from the values above, by hand. E6's
    // control character is written _x0001_ (ECMA-376 Part 1, 22.4.2.4);
    // openpyxl leaves that escape undecoded in what it reads (a deviation
    // of the oracle: the clause decodes it, and so does our reader)
    const char* const Expected =
        "Values\tA1\ts\ttext\t\n"
        "Values\tB1\ts\tnumber\t\n"
        "Values\tC1\ts\tinteger\t\n"
        "Values\tD1\ts\tflag\t\n"
        "Values\tE1\ts\tdate\t\n"
        "Values\tF1\ts\tformula\t\n"
        "Values\tA2\ts\talpha\t\n"
        "Values\tB2\tn\t1.5\t\n"
        "Values\tC2\tn\t42\t\n"
        "Values\tD2\tb\t1\t\n"
        "Values\tE2\td\t2024-02-29T00:00:00\tyyyy-mm-dd\n"
        "Values\tF2\tf\tB2*2\t\n"
        "Values\tA3\ts\t  padded  \t\n"
        "Values\tB3\tn\t-0.25\t\n"
        "Values\tC3\tn\t-9007199254740992\t\n"
        "Values\tD3\tb\t0\t\n"
        "Values\tE3\td\t1900-02-28T13:45:30\tyyyy-mm-dd hh:mm:ss\n"
        "Values\tF3\tf\tSUM(B2:B3)\t\n"
        "Values\tA4\ts\tline\\nbreak\t\n"
        "Values\tB4\tn\t1.0000000000000001e+300\t\n"
        "Values\tC4\tn\t0\t\n"
        "Values\tE4\td\t1900-03-01T00:00:00\tyyyy-mm-dd\n"
        "Values\tB6\ts\ttab\\there\t\n"
        "Values\tC6\ts\tzażółć 漢字 😀\t\n"
        "Values\tD6\ts\t_x0041_ literal\t\n"
        "Values\tE6\ts\tctl\x01\t\n"
        "Values\tA7\tn\t0.125\t0.00%\n"
        "Values\tB7\tn\t1234.5\t#,##0.00\n"
        "Values\tC7\ts\tcentred\t\n"
        "Values\tD7\td\t2023-07-04T06:30:00\td mmm yyyy h:mm\n"
        "Hidden one\tA1\tn\t1\t\n"
        "Hidden one\tB1\tn\t2\t\n"
        "Hidden one\tC1\tn\t3\t\n";

    std::string expected_dump(bool openpyxl) {
        std::string e = Expected;
        if (openpyxl) {
            e.replace(e.find("ctl\x01"), 4, "ctl_x0001_");
        }
        return e;
    }


}

TEST(OfficeXlsxWrite, OpenpyxlReadsWhatWasWritten) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-xlsxw");
    auto path = (dir.path() / "ours.xlsx").string();
    {
        auto w = office::workbook_writer::create(sgcl::string(path));
        ASSERT_TRUE(w) << w.error().message();
        write_values(*w);
        auto c = w->close();
        ASSERT_TRUE(c) << c.error().message();
    }
    auto d = py("xlsx_oracle.py", "dump " + q(path));
    ASSERT_EQ(d.code, 0) << d.out;
    EXPECT_EQ(first_difference(d.out, expected_dump(true)), "");
    auto info = py("xlsx_oracle.py", "info " + q(path));
    ASSERT_EQ(info.code, 0) << info.out;
    for (const char* line : {"sheet\tValues\tvisible\n", "sheet\tHidden one\thidden\n", "sheet\tEmpty\tvisible\n", "merge\tValues\tA9:C10\n",
                             "freeze\tValues\tB2\n", "filter\tValues\tA1:F7\n", "width\tValues\tA\t12.5\n", "width\tValues\tB\t30\n",
                             "style\tValues\tA7\t1\t0\t\t\t\t0\n", "style\tValues\tB7\t0\t1\tFFFFEE00\t\t\t0\n", "style\tValues\tC7\t0\t0\t\tFF0000FF\tcenter\t1\n"}) {
        EXPECT_NE(info.out.find(line), std::string::npos) << line << " in\n" << info.out;
    }
}

// The same file read back by our reader: the dump of the oracle's form
TEST(OfficeXlsxWrite, OurReaderReadsItBack) {
    sgcl::io::buffer out;
    {
        auto w = office::workbook_writer::create(out);
        ASSERT_TRUE(w);
        write_values(*w);
        ASSERT_TRUE(w->close());
    }
    auto book = office::workbook::from_bytes(out.data());
    ASSERT_TRUE(book) << book.error().message();
    // our reader keeps a formula's cached value as the cell's value: the
    // formula line stands for it; F3 had none
    EXPECT_EQ(first_difference(dump(*book), expected_dump(false)), "");
    EXPECT_EQ(book->sheet_count(), 3u);
    EXPECT_TRUE(book->sheet_at(1)->hidden());
    EXPECT_EQ(book->sheet_at(0)->merged()->front().to_string(), "A9:C10");
    auto rows = book->sheet_at(0)->read_all();
    ASSERT_TRUE(rows);
    EXPECT_EQ((*rows)[1][5].number(), 3);   // the cached value written with the formula
    EXPECT_EQ((*rows)[6][0].to_string(), "12.50%");
    EXPECT_EQ((*rows)[6][1].to_string(), "1,234.50");
    EXPECT_EQ((*rows)[6][3].to_string(), "4 Jul 2023 6:30");
    // the autofilter's name stays Excel's own: no defined name shown
    EXPECT_TRUE(book->defined_names().empty());
}

// A writer let go of unclosed in the middle of a sheet, 160 rows of ten
// numbers written (under Flush, 64 KiB: none handed to the package yet):
// the sheet's text waits for the writer's sweep in counted plain memory
// (DESIGN 1419), so that a loop of such writers brings the collector's
// cycle by its own growth. Against a control loop of writers with the sheet
// added and no row written (the rows made once for all): the counted bytes a writer
// more are at least 16 bytes a cell, the least a numeric cell's element can
// take (`<c><v>` and `</v></c>` around one digit: 16; the writer's carry a
// reference and the whole number too); the text is one block in each loop,
// and the held bytes a writer more are at most what the two blocks take of
// the heap apart (tests/common/let_go_plain.h: counted_block, the counted
// allocator's head of 16 bytes included in a library with assertions; held
// 65 024 B a writer more without assertions, 81 280 with them, at n 100)
// and the engine's slack, so that a
// member of a few hundred bytes left uncounted shows. Before DESIGN 1419
// the text was on the ordinary allocator: 0 counted bytes a writer
TEST(OfficeXlsxWrite, AWriterLetGoOfMidSheetIsCounted) {
    constexpr int Rows = 160;
    constexpr int Cells = 10;
    sgcl::vector<sgcl::vector<office::cell_value>> rows;   // the same rows for every writer, made once
    for (int r = 0; r < Rows; ++r) {
        sgcl::vector<office::cell_value> row;
        for (int c = 0; c < Cells; ++c) {
            row.push_back(office::cell_value(r * 0.25 + c));
        }
        rows.push_back(std::move(row));
    }
    auto one = [&](size_t, bool write) {
        auto w = office::workbook_writer::create(sgcl::io::discard);
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        for (int r = 0; write && r < Rows; ++r) {
            ASSERT_TRUE(w->write_row(rows[size_t(r)]));
        }
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("sheets_writer_mid_sheet", n, [&](size_t i) { one(i, true); });
        LetGoPlain c = let_go_plain("sheets_writer_none_written", n, [&](size_t i) { one(i, false); });
        EXPECT_GE(r.counted - c.counted, double(Rows * Cells * 16)) << "n=" << n;
        const double blocks = counted_block(size_t(r.counted)) - counted_block(size_t(c.counted));
        EXPECT_LE(r.held - c.held, blocks + engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
    }
}

// A closed writer keeps no text, nor does one left failed (RULES 3.6 e:
// freed at every end of the work; RULES 4 "Errors": a writer whose flush
// failed releases what it gathered). Closed: 160 rows of ten numbers, then
// close(); failed: rows written to a sink that takes the sheet entry's
// head and refuses the rest (failing_sink, 1 KiB) until a piece handed to
// the package fails, the text given back at that error and every later row refused.
// Against a control loop of writers made the same way, the sheet added and
// no row written: the held bytes a writer more are at most the engine's
// slack, and the whole held figure a writer stays under 4 KiB (its own
// small state). Before this test (the review's mutant with the text's swap
// taken out of keep() and close()) a closed writer kept its sheet's text
// until its sweep (64 KiB a writer here) and a failed one the text past
// Flush
TEST(OfficeXlsxWrite, AClosedOrFailedWriterHoldsNoText) {
    constexpr int Rows = 160;
    constexpr int PastFlush = 4000;   // 4000 rows of ten numbers (about 1 MB of XML) pass Flush and the deflater's own buffer: the sink is written to
    sgcl::vector<sgcl::vector<office::cell_value>> rows;   // the same rows for every writer, made once
    for (int r = 0; r < PastFlush; ++r) {
        sgcl::vector<office::cell_value> row;
        for (int c = 0; c < 10; ++c) {
            row.push_back(office::cell_value(r * 0.25 + c));
        }
        rows.push_back(std::move(row));
    }
    auto closed = [&](size_t, bool write) {
        auto w = office::workbook_writer::create(sgcl::io::discard);
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        for (int r = 0; write && r < Rows; ++r) {
            ASSERT_TRUE(w->write_row(rows[size_t(r)]));
        }
        ASSERT_TRUE(w->close());
    };
    auto failed = [&](size_t, bool write) {
        sgcl::tracked_ptr<failing_sink> sink = sgcl::make_tracked<failing_sink>(1024);   // the entry's head, no piece
        auto w = office::workbook_writer::create(sgcl::io::writer(sink));
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        bool refused = false;
        for (int r = 0; write && !refused && r < PastFlush; ++r) {
            refused = !w->write_row(rows[size_t(r)]);
        }
        ASSERT_EQ(refused, write);
        if (write) {
            EXPECT_FALSE(w->write_row(rows[0]));   // failed: every later row refused
        }
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("sheets_writer_closed", n, [&](size_t i) { closed(i, true); });
        LetGoPlain c = let_go_plain("sheets_writer_closed_none_written", n, [&](size_t i) { closed(i, false); });
        EXPECT_LE(r.held - c.held, engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
        EXPECT_LT(r.held, 4096.0) << "n=" << n;
        EXPECT_LT(r.counted, 64.0) << "n=" << n;
        LetGoPlain f = let_go_plain("sheets_writer_failed", n, [&](size_t i) { failed(i, true); });
        LetGoPlain g = let_go_plain("sheets_writer_failed_none_written", n, [&](size_t i) { failed(i, false); });
        EXPECT_LE(f.held - g.held, engine_slack(f, g)) << "n=" << n << " slack " << engine_slack(f, g);
        EXPECT_LT(f.held, 4096.0) << "n=" << n;
        EXPECT_LT(f.counted, 64.0) << "n=" << n;
    }
}

// A row past the text's keep (twice Flush: 128 KiB) gives its room back
// once it is handed to the package: a writer that wrote one row of 16 384
// numbers (about 400 KiB of XML) and goes on with small rows holds no room
// of that row for the rest of its work and, let go of, for its sweep. The
// counted figure a writer is under the keep; against a control loop of
// writers given the small rows alone, the held bytes a writer more are at
// most what its text takes of the heap (counted_block) and the engine's
// slack. Before DESIGN 1419 the
// text kept the room of its largest row until close()
TEST(OfficeXlsxWrite, ALargeRowGivesItsRoomBack) {
    sgcl::vector<office::cell_value> wide;
    for (int c = 0; c < 16384; ++c) {
        wide.push_back(office::cell_value(double(c) + 0.5));
    }
    auto one = [&](bool large) {
        auto w = office::workbook_writer::create(sgcl::io::discard);
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        if (large) {
            ASSERT_TRUE(w->write_row(wide));
        }
        for (int r = 0; r < 10; ++r) {
            ASSERT_TRUE(w->write_row({1, 2, 3}));
        }
    };
    for (size_t n : {size_t(50), size_t(200)}) {
        LetGoPlain r = let_go_plain("sheets_writer_after_a_large_row", n, [&](size_t) { one(true); });
        LetGoPlain c = let_go_plain("sheets_writer_small_rows", n, [&](size_t) { one(false); });
        EXPECT_LT(r.counted, double(128 << 10)) << "n=" << n;
        EXPECT_LE(r.held - c.held, counted_block(size_t(r.counted)) + engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
    }
}

// A workbook of no sheet is one empty sheet, "Sheet1" (a workbook shows one)
TEST(OfficeXlsxWrite, AnEmptyWorkbook) {
    sgcl::io::buffer out;
    auto w = office::workbook_writer::create(out);
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->close());
    auto book = office::workbook::from_bytes(out.data());
    ASSERT_TRUE(book) << book.error().message();
    ASSERT_EQ(book->sheet_count(), 1u);
    EXPECT_EQ(book->sheet_names()[0], "Sheet1");
    EXPECT_TRUE(book->sheet_at(0)->read_all()->empty());
}

// The writer's edges: names Excel refuses, a name given twice in another
// case, overlapping merges, calls out of order, a text past 32 767
// characters; each refused with invalid_argument and kept: what comes after
// is refused too, close() gives it
TEST(OfficeXlsxWrite, TheWritersRefusals) {
    auto fresh = [] {
        sgcl::io::buffer b;
        return office::workbook_writer::create(b).value();
    };
    for (const char* bad : {"", "a[b", "a]b", "a:b", "a*b", "a?b", "a/b", "a\\b", "'quoted", "quoted'", "1234567890123456789012345678901x"}) {
        auto w = fresh();
        auto r = w.add_sheet(sgcl::string(bad));
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().why(), office::error::reason::invalid_argument) << bad;
        EXPECT_FALSE(w.write_row({1}));   // kept
        auto c = w.close();
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error(), r.error());
    }
    {
        auto w = fresh();
        EXPECT_TRUE(w.add_sheet("123456789012345678901234567890x"));   // 31 characters
        EXPECT_TRUE(w.add_sheet("zażółć"));                               // 6 characters, 10 bytes
        auto twice = w.add_sheet("ZAŻółć");
        // Excel compares names without case; here ASCII's letters: ż and Ż differ
        EXPECT_TRUE(twice);
        auto same = w.add_sheet("123456789012345678901234567890X");
        ASSERT_FALSE(same);
        EXPECT_EQ(same.error().why(), office::error::reason::invalid_argument);
    }
    {
        auto w = fresh();
        auto before = w.write_row({1});
        ASSERT_FALSE(before);
        EXPECT_EQ(before.error().why(), office::error::reason::invalid_argument);
    }
    {
        auto w = fresh();
        ASSERT_TRUE(w.add_sheet("S"));
        ASSERT_TRUE(w.merge(office::cell_range::parse("B2:C3").value()));
        auto over = w.merge(office::cell_range::parse("C3:D4").value());
        ASSERT_FALSE(over);
        EXPECT_EQ(over.error().cell(), "C3:D4");
    }
    {
        auto w = fresh();
        ASSERT_TRUE(w.add_sheet("S"));
        auto one = w.merge(office::cell_range::parse("B2").value());
        ASSERT_FALSE(one);
    }
    {
        auto w = fresh();
        ASSERT_TRUE(w.add_sheet("S"));
        std::string longest(32767, 'x');
        EXPECT_TRUE(w.write_row({sgcl::string(longest)}));
        auto past = w.write_row({sgcl::string(longest + "y")});
        ASSERT_FALSE(past);
        EXPECT_EQ(past.error().cell(), "A2");
    }
    {
        auto w = fresh();
        ASSERT_TRUE(w.add_sheet("S", {.hidden = true}));
        auto all_hidden = w.close();
        ASSERT_FALSE(all_hidden);
        EXPECT_EQ(all_hidden.error().why(), office::error::reason::invalid_argument);
    }
    {
        auto w = fresh();
        ASSERT_TRUE(w.add_sheet("S"));
        ASSERT_TRUE(w.close());
        EXPECT_TRUE(w.close());   // a second close: the first's result again
        auto after = w.write_row({1});
        ASSERT_FALSE(after);
        EXPECT_EQ(after.error().why(), office::error::reason::invalid_argument);
        EXPECT_FALSE(w.add_sheet("T"));
        EXPECT_FALSE(w.merge(office::cell_range{}));
    }
    {
        auto w = fresh();
        ASSERT_TRUE(w.add_sheet("S"));
        vector<office::cell_value> wide(16385, office::cell_value(1));
        EXPECT_FALSE(w.write_row(wide));
    }
}

// The format by the extension: .ods makes ODS whatever f says, .xlsx XLSX
TEST(OfficeXlsxWrite, TheFormatByTheExtension) {
    sgcl_test::TempDir dir("office-xlsxw");
    for (auto [name, ods] : {std::pair{"a.ods", true}, std::pair{"b.XLSX", false}, std::pair{"c.xlsm", false}, std::pair{"d.bin", false}}) {
        auto path = (dir.path() / name).string();
        auto w = office::workbook_writer::create(sgcl::string(path));
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        ASSERT_TRUE(w->write_row({1}));
        ASSERT_TRUE(w->close());
        std::string data = slurp(path);
        EXPECT_EQ(data.find("mimetypeapplication/vnd.oasis.opendocument.spreadsheet") == 30, ods) << name;
        auto book = office::workbook::open(sgcl::string(path));
        ASSERT_TRUE(book) << name;
    }
    auto bad = office::workbook_writer::create(sgcl::string((dir.path() / "no/such/dir/x.xlsx").string()));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().why(), office::error::reason::io);
}

// A writer whose stream fails: the error kept, close gives it
TEST(OfficeXlsxWrite, AFailingStream) {
    // a stream of the test's own: it declares the family and is made with
    // make_tracked (a value binds no lvalue of a plain object; DESIGN 763)
    struct Full {
        using families = sgcl::families<sgcl::io::family::writer>;

        size_t room = 3000;
        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const std::byte> d) {
            if (d.size() > room) {
                return sgcl::unexpected<sgcl::io::error>(sgcl::io::error(std::make_error_code(std::errc::no_space_on_device), "write", "full"));
            }
            room -= d.size();
            return d.size();
        }
    };
    sgcl::tracked_ptr<Full> full = sgcl::make_tracked<Full>();
    auto w = office::workbook_writer::create(sgcl::io::writer(full));
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->add_sheet("S"));
    bool failed = false;
    for (int i = 0; i < 20000 && !failed; ++i) {
        failed = !w->write_row({i, "a text that takes room", 1.5 * i});
    }
    auto c = w->close();
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().why(), office::error::reason::io);
}

// An empty writer is refused at the call with the workbook writer's own
// message, with a password and without (DESIGN 782): on afb81e1d0 create
// with a password kept the empty writer and succeeded (close threw later),
// and without one zip::writer refused it under its own name
TEST(OfficeXlsxWrite, AnEmptyWriterIsRefusedAtTheCall) {
    const std::string pw = "pw";
    for (auto f : {office::workbook_format::xlsx, office::workbook_format::ods}) {
        for (bool with_password : {false, true}) {
            office::workbook_write_options o{.format = f};
            if (with_password) {
                o.password = sgcl::crypto::secret_text(std::string_view(pw));
                o.spin_count = 1000;
            }
            try {
                (void)office::workbook_writer::create(sgcl::io::writer{}, o);
                ADD_FAILURE() << "nothing thrown, format " << int(f) << ", password " << with_password;
            } catch (const std::invalid_argument& e) {
                EXPECT_STREQ(e.what(), "sgcl::office::workbook_writer: an empty writer");
            }
        }
    }
    EXPECT_THROW((void)office::workbook_writer::create(sgcl::io::writer{}), std::invalid_argument);
}

// The writer's escaping: the vector run of plain bytes (sixteen at a time)
// against the same text escaped a byte at a time (under sixteen bytes the
// scan is the byte loop): every length to 80, each special byte at every
// place, both forms (an attribute, OOXML's _xHHHH_)
TEST(OfficeXlsxWrite, EscapingRunsAgreeWithBytes) {
    const char specials[] = {'&', '<', '>', '"', '_', '\t', '\n', '\r', '\x01', '\x7f'};
    for (bool attr : {false, true}) {
        for (bool ooxml : {false, true}) {
            for (size_t n = 0; n <= 80; ++n) {
                for (char sp : specials) {
                    for (size_t at = 0; at < n; at += 7) {
                        std::string text(n, 'a');
                        for (size_t i = 0; i < n; ++i) {
                            text[i] = char('a' + i % 26);
                        }
                        text[at] = sp;
                        std::string whole, bytes;
                        sgcl::office::detail::put_xml(whole, text, attr, ooxml);
                        for (char c : text) {
                            sgcl::office::detail::put_xml(bytes, std::string_view(&c, 1), attr, ooxml);
                        }
                        ASSERT_EQ(whole, bytes) << n << " " << int(sp) << " " << at;
                    }
                }
            }
        }
    }
    std::string utf = "zażółć gęślą jaźń & <x> " + std::string(40, 'q') + "\xff";
    std::string out;
    sgcl::office::detail::put_xml(out, utf, false, true);
    EXPECT_EQ(out, "zażółć gęślą jaźń &amp; &lt;x&gt; " + std::string(40, 'q') + "\xEF\xBF\xBD");
}
