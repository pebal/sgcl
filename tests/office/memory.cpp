//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory of the spreadsheets as their inputs grow (DESIGN 554, 566;
// tests/common/memory_meter.h): reading rows holds one row at a time (the
// peak does not grow with the rows), shared strings cost their bytes and a
// few words each, writing XLSX holds one row, writing ODS keeps its rows
// deflated. Managed memory is counted in Debug builds only; the unmanaged
// part is checked in every build.
#include <tests/office/common.h>
#include <tests/common/memory_meter.h>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    // A workbook of n rows of ten numbers
    std::string numbers(size_t n) {
        std::string rows;
        for (size_t r = 1; r <= n; ++r) {
            rows += "<row r=\"" + std::to_string(r) + "\">";
            for (int c = 0; c < 10; ++c) {
                rows += "<c><v>" + std::to_string(r * 10 + c) + ".5</v></c>";
            }
            rows += "</row>";
        }
        return xlsx({{"S", "<sheetData>" + rows + "</sheetData>"}});
    }

    // A workbook of n shared strings of 32 bytes, one sheet citing none
    std::string strings(size_t n) {
        std::string sst;
        for (size_t i = 0; i < n; ++i) {
            char buf[40];
            std::snprintf(buf, sizeof(buf), "%032zu", i);
            sst += std::string("<si><t>") + buf + "</t></si>";
        }
        return xlsx({{"S", "<sheetData/>"}}, sst);
    }

    // A sink of the test's own: it declares the family (membership is
    // nominal) and is made with make_tracked, as a value binds no lvalue of
    // a plain object (DESIGN 763)
    struct Discard {
        using families = sgcl::families<sgcl::io::family::writer>;

        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const std::byte> d) {
            return d.size();
        }
    };

    size_t read_rows(const std::string& data) {
        auto book = office::workbook::from_bytes(bytes(data));
        size_t cells = 0;
        for (auto& r : book->sheet_at(0)->rows()) {
            cells += r->size();
        }
        return cells;
    }

    size_t write_rows(size_t n, office::workbook_format f) {
        sgcl::tracked_ptr<Discard> sink = sgcl::make_tracked<Discard>();
        auto w = office::workbook_writer::create(sgcl::io::writer(sink), {.format = f});
        (void)w->add_sheet("S");
        for (size_t r = 0; r < n; ++r) {
            (void)w->write_row({double(r), double(r) * 2, int64_t(r), r % 2 == 0, 0.5});
        }
        return w->close().has_value();
    }
}

// Reading: a row of ten cells and its tokens at a time; nothing unmanaged
// is kept per row read (its peak per row is the meter's resolution's, bound
// 64; allocations about 0.3 KB a row, bound 8 KB). Managed memory is freed
// only when the collector runs, so its peak is its total (memory_meter.h):
// a row's vector of cells (10 x 48 B) and the reader's tokens' strings,
// 1923 B a row measured in Debug, bound 2400
TEST(OfficeMemory, ReadingRowsHoldsOneRow) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return numbers(n); }, [](const std::string& d) { return read_rows(d); },
                         memory_linearity::Options{.n = 500, .peak_per_unit = 64, .allocated_per_unit = 8192, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return numbers(n); }, [](const std::string& d) { return read_rows(d); },
                         memory_linearity::Options{.n = 500, .peak_per_unit = 2400, .allocated_per_unit = 2400});
}

// The shared strings, read when the workbook opens: a string's 32 bytes, its
// managed object (header, length, the size class's rounding) and its word
// in the table, which grows by doubling (the sketch's 1 + c a byte):
// 105.7 B a string of 32 measured in Debug, bound 128
TEST(OfficeMemory, SharedStringsCostTheirBytes) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return strings(n); }, [](const std::string& d) { return office::workbook::from_bytes(bytes(d)).has_value(); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 128, .allocated_per_unit = 512, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return strings(n); }, [](const std::string& d) { return office::workbook::from_bytes(bytes(d)).has_value(); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 128, .allocated_per_unit = 512});
}

// Writing XLSX: a row's XML is written out as it comes (a flush every 64 KB);
// no string is shared here, so the unmanaged peak per row is the meter's
// resolution's (bound 64), its allocations the XML's pieces (bound 4 KB).
// ODS keeps every row in its deflated log until close: a row of five values
// is about 30 bytes of log before deflating, a few after (bound 64 a row).
// Managed: the caller's row of five values made per call (its vector and
// values, 768 B measured in Debug, the collector not run), nothing of the
// writer's per row (XLSX 768.0 B, ODS 778.9 B measured): bound 1024
TEST(OfficeMemory, WritingRows) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, [](size_t n) { return write_rows(n, office::workbook_format::xlsx); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 64, .allocated_per_unit = 4096, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, [](size_t n) { return write_rows(n, office::workbook_format::ods); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 64, .allocated_per_unit = 4096, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, [](size_t n) { return write_rows(n, office::workbook_format::xlsx); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 1024, .allocated_per_unit = 4096});
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, [](size_t n) { return write_rows(n, office::workbook_format::ods); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 1024, .allocated_per_unit = 4096});
}

namespace {
    // An ODS package of one content.xml: the automatic styles and the body
    std::string ods_of(const std::string& styles, const std::string& body) {
        const char* ns =
            " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
            " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
            " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\"";
        return package({{"mimetype", "application/vnd.oasis.opendocument.spreadsheet"},
                        {"content.xml", std::string("<office:document-content") + ns + "><office:automatic-styles>" + styles +
                                            "</office:automatic-styles><office:body><office:spreadsheet>" + body +
                                            "</office:spreadsheet></office:body></office:document-content>"}});
    }

    bool opens(const std::string& d) {
        return office::workbook::from_bytes(bytes(d)).has_value();
    }
}

// Review c1-g14 C3: a style element was read whole into a tree, children it
// has no use for included (4 M <a/> in a cell style, a 16 KB file: 416 MB).
// Now it is read as a stream, its children passed over one token at a
// time: nothing kept a child (measured in Debug: 0.0 B a child, managed and
// unmanaged; bounds 16 peak, 64 allocated, where a tree node would show)
TEST(OfficeMemory, OdsStylesReadAsAStream) {
    auto gen = [](size_t n) {
        std::string children;
        for (size_t i = 0; i < n; ++i) {
            children += "<a/>";
        }
        return ods_of("<style:style style:name=\"ce1\" style:family=\"table-cell\">" + children + "</style:style>"
                      "<number:number-style style:name=\"N1\">" + children + "<number:number number:decimal-places=\"2\"/></number:number-style>",
                      "<table:table table:name=\"S\"/>");
    };
    EXPECT_MEMORY_LINEAR(gen, opens, memory_linearity::Options{.n = 20000, .peak_per_unit = 16, .allocated_per_unit = 64, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR(gen, opens, memory_linearity::Options{.n = 20000, .peak_per_unit = 16, .allocated_per_unit = 64});
}

// Review c1-g14 C2: a repeated spanned cell was 16 384 merged ranges (16 B
// each) from 85 bytes, a table's 262 144 at most and no limit across the
// tables. Now the workbook's ranges are held to content.xml's bytes / 8
// (over 1024), refused past it: n tables of such a cell cost nothing per
// table (the first is refused: 0.0 B a table measured, bound 256); merges
// written out cost their range (16 B, the list doubling) and the cell's
// tokens: 120.8 B a merged cell measured in Debug, bound 160
TEST(OfficeMemory, OdsMergesCostTheirBytes) {
    auto repeated = [](size_t n) {
        std::string body;
        for (size_t t = 0; t < n; ++t) {
            body += "<table:table table:name=\"T\"><table:table-row><table:table-cell table:number-columns-repeated=\"16384\" table:number-columns-spanned=\"2\"/>"
                    "</table:table-row></table:table>";
        }
        return ods_of("", body);
    };
    EXPECT_MEMORY_LINEAR(repeated, opens, memory_linearity::Options{.n = 16, .peak_per_unit = 256, .allocated_per_unit = 256});
    auto written = [](size_t n) {
        std::string rows;
        for (size_t r = 0; r < n; ++r) {
            rows += "<table:table-row><table:table-cell table:number-columns-spanned=\"2\"/><table:covered-table-cell/></table:table-row>";
        }
        return ods_of("", "<table:table table:name=\"M\">" + rows + "</table:table>");
    };
    EXPECT_MEMORY_LINEAR(written, opens, memory_linearity::Options{.n = 2000, .peak_per_unit = 160, .allocated_per_unit = 160});
}
