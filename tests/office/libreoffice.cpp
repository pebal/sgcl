//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// LibreOffice as the ODS oracle (headless soffice, run as a program from
// ~/Programming/oracles/libreoffice; skipped without it): what sgcl writes
// in ODS opens there and comes back the same through XLSX, and an XLSX sgcl
// writes, made ODS by LibreOffice, reads back the same, cell by cell
// (kind, value, formula). Review c1-g14 C9: LibreOffice refused the ODS
// packages sgcl wrote ("source file could not be loaded"), whose stored
// mimetype had a data descriptor (ODF 1.3 Part 2, 3.3). LibreOffice's own
// departures are kept out of the values: Excel serials below 60 (it has no
// 1900-02-29), a text's leading spaces (it writes them raw inside text:p,
// which Part 3, 6.1.2 collapses), the TRUE()/FALSE() formulas it gives
// booleans.
#include <tests/office/common.h>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    std::string soffice() {
        const char* home = std::getenv("HOME");
        if (!home) {
            return {};
        }
        std::string p = std::string(home) + "/Programming/oracles/libreoffice/LibreOffice.app/Contents/MacOS/soffice";
        return fs::exists(p) ? p : std::string();
    }

#define SKIP_WITHOUT_LIBREOFFICE()                                                    \
    if (soffice().empty())                                                            \
    GTEST_SKIP() << "no ~/Programming/oracles/libreoffice (soffice)"

    // The file converted by LibreOffice to ext (a profile of its own in
    // dir, so that no other soffice shares it): the new file, "" when
    // LibreOffice did not make it (its words in log)
    std::string convert(const fs::path& file, const std::string& ext, const fs::path& dir, std::string& log) {
        auto out = dir / ("to-" + ext);
        fs::create_directories(out);
        auto r = run(q(soffice()) + " --headless --norestore -env:UserInstallation=" + q("file://" + (dir / "profile").string()) + " --convert-to " + ext +
                     " --outdir " + q(out.string()) + " " + q(file.string()));
        log = r.out;
        auto made = out / (file.stem().string() + "." + ext);
        return fs::exists(made) ? made.string() : std::string();
    }

    // The workbook both directions write: every kind of value, numbers
    // through formats (a number of a date format is a date in both
    // formats), a formula with its cached value, merges, a hidden sheet
    void write_book(office::workbook_writer& w) {
        auto at = sgcl::time::zone::utc();
        ASSERT_TRUE(w.add_sheet("Values"));
        ASSERT_TRUE(w.write_row({"text", 1.5, 42, true, sgcl::time::date(2024, 2, 29).at(13, 45, 30, at)}));
        ASSERT_TRUE(w.write_row({"a b", -0.25, office::formula{sgcl::string("SUM(B1:C1)*2"), 87.0}, false, "x\ny"}));
        ASSERT_TRUE(w.write_row({office::cell_value(45000.75, {.format = sgcl::string("yyyy-mm-dd hh:mm")}), office::cell_value(0.125, {.format = sgcl::string("0.00%")}),
                                 office::cell_value(1234.5, {.format = sgcl::string("#,##0.00")}),
                                 office::cell_value(sgcl::time::date(2023, 7, 4).at(0, 0, at), {.format = sgcl::string("dd/mm/yyyy")})}));
        ASSERT_TRUE(w.write_row({}));
        ASSERT_TRUE(w.write_row({"merged", office::cell_value(), 7}));
        ASSERT_TRUE(w.merge(office::cell_range::parse("A5:B6").value()));
        ASSERT_TRUE(w.add_sheet("Other sheet", {.hidden = true}));
        ASSERT_TRUE(w.write_row({office::cell_value(), 1}));
    }

    std::string write_file(const fs::path& path, office::workbook_format f) {
        sgcl::io::buffer out;
        {
            auto w = office::workbook_writer::create(out, {.format = f});
            EXPECT_TRUE(w);
            if (!w) {
                return {};
            }
            write_book(*w);
            EXPECT_TRUE(w->close());
        }
        auto d = out.data();
        put(path, std::string(reinterpret_cast<const char*>(d.data()), d.size()));
        return path.string();
    }

    // The cells without their formats' codes (LibreOffice writes a code its
    // own way: "YYYY-MM-DD HH:MM", "0.00%"), a boolean's TRUE()/FALSE()
    // formula left out; then each sheet's hidden flag and merged ranges
    std::string cells(const office::workbook& w) {
        std::string out;
        for (size_t i = 0; i < w.sheet_count(); ++i) {
            auto s = w.sheet_at(i);
            if (!s) {
                return "error: " + std::string(s.error().message().as_string_view());
            }
            out += std::string(s->name().as_string_view()) + (s->hidden() ? " hidden" : "") + " merged";
            if (auto m = s->merged()) {
                for (auto& r : *m) {
                    out += " " + std::string(r.to_string().as_string_view());
                }
            }
            out += "\n";
            for (auto& r : s->rows()) {
                if (!r) {
                    return out + "error: " + std::string(r.error().message().as_string_view());
                }
                for (auto& c : *r) {
                    office::cell v = c;
                    std::string k;
                    if (v.type() == office::cell::kind::boolean && (v.formula() == "TRUE()" || v.formula() == "FALSE()")) {
                        k = v.boolean() ? "b\t1" : "b\t0";
                    } else {
                        k = canonical(v);
                    }
                    if (k.empty()) {
                        continue;
                    }
                    out += std::string(office::cell_range{c.row(), c.column(), c.row(), c.column()}.to_string().as_string_view()) + "\t" + k + "\n";
                }
            }
        }
        return out;
    }

    std::string cells_of(const std::string& path) {
        auto book = office::workbook::open(sgcl::string(path));
        if (!book) {
            return "error: " + std::string(book.error().message().as_string_view());
        }
        return cells(*book);
    }
}

// ODS sgcl writes → LibreOffice → XLSX → sgcl: the same cells as sgcl
// reads from its own ODS. Failed before the fix: LibreOffice did not load
// the package.
TEST(OfficeLibreOffice, OpensTheOdsWeWrite) {
    SKIP_WITHOUT_LIBREOFFICE();
    sgcl_test::TempDir dir("office-lo");
    auto ods = write_file(dir.path() / "ours.ods", office::workbook_format::ods);
    std::string log;
    auto xlsx = convert(ods, "xlsx", dir.path(), log);
    ASSERT_NE(xlsx, "") << "LibreOffice did not load our ODS: " << log;
    auto ours = cells_of(ods);
    EXPECT_EQ(ours.find("error"), std::string::npos) << ours;
    EXPECT_NE(ours.find("A3\td\t2023-03-15T18:00:00"), std::string::npos) << ours;   // 45000.75 of a date format: a date
    EXPECT_EQ(first_difference(ours, cells_of(xlsx)), "");
}

// XLSX sgcl writes → LibreOffice → ODS → sgcl: the same cells as sgcl reads
// from its own XLSX (a number of a date format a date in both)
TEST(OfficeLibreOffice, ItsOdsOfOurXlsx) {
    SKIP_WITHOUT_LIBREOFFICE();
    sgcl_test::TempDir dir("office-lo");
    auto xlsx = write_file(dir.path() / "ours.xlsx", office::workbook_format::xlsx);
    std::string log;
    auto ods = convert(xlsx, "ods", dir.path(), log);
    ASSERT_NE(ods, "") << "LibreOffice did not load our XLSX: " << log;
    auto ours = cells_of(xlsx);
    EXPECT_EQ(ours.find("error"), std::string::npos) << ours;
    EXPECT_EQ(first_difference(ours, cells_of(ods)), "");
}
