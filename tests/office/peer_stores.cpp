//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// office: the table of peer stores (package 1270, tests/common/peer_stores.h):
// a row for every store rules_lint G6 lists in office, held to the lint's
// list by tests/tools/peer_stores_test.py. The stores a document's bytes
// fill (an Arrow stream or file, an Avro container's header, a workbook)
// are read at n and at 4n units of the document: the work counted, the
// bytes per unit in Debug, the bound the document's own size or the read
// options give. Each is one document, one reader: no store here is shared
// by clients. The Arrow inputs are pyarrow's (tests/office/oracle/
// arrow_oracle.py, run as a program); without its venv those rows skip.
#include <tests/office/common.h>
#include <tests/common/peer_stores.h>

#include <sgcl/office/arrow.h>
#include <sgcl/office/avro_file.h>
#include <sgcl/office/sheets.h>

#include <cstdio>
#include <map>
#include <string>

namespace {
    using namespace office_test;
    using peer_stores::source;
    namespace office = sgcl::office;
    using sgcl::string;

    // An Arrow input the oracle writes, memoized by its arguments (a
    // measurement makes its inputs again for every call)
    std::string arrow_made(const std::string& mode, const std::string& args) {
        static std::map<std::string, std::string> made;
        const std::string key = mode + " " + args;
        if (auto it = made.find(key); it != made.end()) {
            return it->second;
        }
        static sgcl_test::TempDir dir("office-peer-stores");
        const std::string path = (dir.path() / ("in" + std::to_string(made.size()) + ".arrow")).string();
        auto r = py("arrow_oracle.py", mode + " " + q(path) + " " + args);
        EXPECT_EQ(r.code, 0) << r.out;
        return made[key] = slurp(path);
    }

    // Every batch read and held to the end (a dictionary a batch views stays
    // viewed), their rows counted
    size_t arrow_rows(const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        if (!r) {
            return 0;
        }
        sgcl::vector<office::record_batch> held;
        size_t rows = 0;
        for (auto& b : r->batches()) {
            if (!b) {
                return 0;
            }
            rows += b->rows();
            held.push_back(*b);
        }
        return rows;
    }

    // ---- a union of n branches and 2 000 n rows: the row check finds a
    // row's branch in the schema's map of the union's ids, at once (package
    // 1313; it was a scan of the ids a row, K1: rows x branches)
    std::string union_of(size_t n) {
        return arrow_made("unions", std::to_string(n) + " " + std::to_string(2000 * n));
    }

    // The batch's columns taken: their values checked then (check_values,
    // once a column, O(length) as its comment says)
    size_t union_rows(const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        if (!r) {
            return 0;
        }
        size_t rows = 0;
        for (auto& b : r->batches()) {
            if (!b) {
                return 0;
            }
            for (size_t i = 0; i < b->column_count(); ++i) {
                auto c = b->column(i);
                rows += c ? c->size() : 0;
            }
        }
        return rows;
    }

    void identity_unions(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(union_rows(union_of(8)), 16000u);
        // 127 branches at most here: pyarrow's type codes are int8; the reader takes a schema's ids past that
        peer_stores::work(r, union_of, union_rows, linearity::Options{.n = 4, .max_n = 124});
        // Debug 2026-11-12 (package 1313, fix round 1): 3 305.0 B of peak and 3 377.0 B allocated a unit (n = 16 against
        // 4n, both past UnionScanBranches: a map); the bound those figures times 1.5 (the peak) and 1.25 (allocated),
        // rounded up to 8
        peer_stores::memory(r, union_of, union_rows,
                            memory_linearity::Options{.n = 16, .peak_per_unit = 4960, .allocated_per_unit = 4224});
    }

    // ---- a union of n branches of the ids 1, 3, 5, ... and 2 000 n rows:
    // the schema's map of the union holds n (id, branch) pairs, a row's
    // branch found by a table made once a column check
    std::string odd_union_of(size_t n) {
        return arrow_made("unions", std::to_string(n) + " " + std::to_string(2000 * n) + " odd");
    }

    void odd_unions(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(union_rows(odd_union_of(8)), 16000u);
        // 63 branches at most of odd int8 ids
        peer_stores::work(r, odd_union_of, union_rows, linearity::Options{.n = 4, .max_n = 60});
        // Debug 2026-11-12 (fix round 1): 3 494.2 B of peak and 3 595.6 B allocated a unit (n = 12 against 4n, both
        // past UnionScanBranches); the bound those figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, odd_union_of, union_rows,
                            memory_linearity::Options{.n = 12, .peak_per_unit = 5248, .allocated_per_unit = 4496});
    }

    // one union's ids, both forms of its map (SchemaData::unions and its pairs, union_ids, made once a schema by
    // assigning vectors of their size: no store G6 lists)
    void arrow_unions(const peer_stores::row& r) {
        identity_unions(r);
        odd_unions(r);
    }

    // ---- n union columns of 2 branches and 4 rows each
    std::string unions_of(size_t n) {
        return arrow_made("unioncols", std::to_string(n));
    }

    // ---- n union columns of 9 branches (past UnionScanBranches: a map
    // each) and 4 rows each
    std::string wide_unions_of(size_t n) {
        return arrow_made("unioncols", std::to_string(n) + " 9");
    }

    void wide_union_columns(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(union_rows(wide_unions_of(8)), 32u);
        peer_stores::work(r, wide_unions_of, union_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12 (package 1313, fix round 1): 5 399.3 B of peak and 5 523.3 B allocated a unit (n = 200
        // against 4n); the bound those figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, wide_unions_of, union_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 8104, .allocated_per_unit = 6912});
    }

    void narrow_union_columns(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(union_rows(unions_of(8)), 32u);
        peer_stores::work(r, unions_of, union_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12 (package 1313, fix round 1: a union of 2 branches scans its ids, no map): 2 264.0 B of
        // peak and 2 357.3 B allocated a unit (n = 200 against 4n); the bound those figures times 1.5 (the peak) and
        // 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, unions_of, union_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 3400, .allocated_per_unit = 2952});
    }

    // n unions' ids: narrow ones scanned, wide ones a map each
    void arrow_union_columns(const peer_stores::row& r) {
        narrow_union_columns(r);
        wide_union_columns(r);
    }

    // ---- n struct columns of one child each
    std::string structs_of(size_t n) {
        return arrow_made("structcols", std::to_string(n));
    }

    void arrow_struct_columns(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(structs_of(100)), 1u);
        peer_stores::work(r, structs_of, arrow_rows, linearity::Options{.n = 500, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 1 132.0 B of peak and 1 206.8 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, structs_of, arrow_rows,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 1704, .allocated_per_unit = 1512});
    }

    // ---- n batches of one row of one int64 column, its buffer compressed
    // or not: n batches' nodes, roots and owned buffers
    std::string batches_of(size_t n) {
        return arrow_made("batches", std::to_string(n) + " none");
    }

    std::string compressed_batches_of(size_t n) {
        return arrow_made("batches", std::to_string(n) + " zstd");
    }

    void arrow_batches(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(batches_of(100)), 100u);
        peer_stores::work(r, batches_of, arrow_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12: 702.9 B of peak and 750.3 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, batches_of, arrow_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 1056, .allocated_per_unit = 944});
    }

    void arrow_compressed_batches(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(compressed_batches_of(100)), 100u);
        peer_stores::work(r, compressed_batches_of, arrow_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12 (package 1313): 1 052.2 B of peak and 1 099.5 B allocated a batch (n = 200 against 4n;
        // 328 779.5 B allocated before, K2); the bound those figures times 1.5 (the peak) and 1.25 (allocated),
        // rounded up to 8
        peer_stores::memory(r, compressed_batches_of, arrow_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 1584, .allocated_per_unit = 1376});
    }

    // ---- n utf8_view columns of one row each, a data buffer a column
    std::string view_columns_of(size_t n) {
        return arrow_made("viewcols", std::to_string(n));
    }

    void arrow_view_columns(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(view_columns_of(100)), 1u);
        peer_stores::work(r, view_columns_of, arrow_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12: 747.7 B of peak and 841.0 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, view_columns_of, arrow_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 1128, .allocated_per_unit = 1056});
    }

    // ---- one struct column of n children
    std::string struct_of(size_t n) {
        return arrow_made("structwide", std::to_string(n));
    }

    struct inner {
        int8_t c0 = 0;
        void describe(sgcl::field_list& f) {
            f.add("c0", c0);
        }
    };

    struct outer {
        inner s;
        void describe(sgcl::field_list& f) {
            f.add("s", s);
        }
    };

    // The batch read as the program's rows: the plan matches the record's
    // entries to the columns once a batch, a level a struct node
    size_t typed_rows(const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        if (!r) {
            return 0;
        }
        size_t rows = 0;
        for (auto& b : r->batches()) {
            if (!b) {
                return 0;
            }
            for (auto& v : b->rows_as<outer>()) {
                rows += v ? 1 : 0;
            }
        }
        return rows;
    }

    void arrow_struct(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(struct_of(100)), 1u);
        ASSERT_EQ(typed_rows(struct_of(100)), 1u);
        peer_stores::work(r, struct_of, typed_rows, linearity::Options{.n = 500, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 622.2 B of peak and 749.2 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, struct_of, typed_rows,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 936, .allocated_per_unit = 944});
    }

    // ---- one row of n int8 columns: a node and a root a column
    std::string columns_of(size_t n) {
        return arrow_made("wide", std::to_string(n) + " 4");
    }

    void arrow_columns(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(columns_of(100)), 4u);
        peer_stores::work(r, columns_of, arrow_rows, linearity::Options{.n = 500, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 622.2 B of peak and 697.0 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, columns_of, arrow_rows,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 936, .allocated_per_unit = 872});
    }

    // ---- one row of n int64 columns of nulls, each column's two buffers a
    // Zstandard frame each: two buffers decompressed a column, the
    // decompressor's work the thread's lent scratch (package 1313). It was
    // made for every buffer, K2: Debug measured 328 771 B allocated a column
    // (164 MB for 500 columns, 657 MB for 2 000; the peak 959 B a column),
    // for a column of tens of bytes of the stream
    std::string compressed_of(size_t n) {
        return arrow_made("nulls", std::to_string(n) + " 4 zstd");
    }

    void arrow_owned(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(compressed_of(100)), 4u);
        peer_stores::work(r, compressed_of, arrow_rows, linearity::Options{.n = 500, .max_n = size_t(1) << 14});
        // Debug 2026-11-12 (package 1313): 984.7 B of peak and 1 075.8 B allocated a column (n = 500 against 4n;
        // 328 771.4 B allocated before, K2); the bound those figures times 1.5 (the peak) and 1.25 (allocated),
        // rounded up to 8
        peer_stores::memory(r, compressed_of, arrow_rows,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 1480, .allocated_per_unit = 1352});
    }

    // ---- one row of n dictionary-encoded columns: the schema's indexes of
    // its dictionaries
    std::string dictionaries_of(size_t n) {
        return arrow_made("dictcols", std::to_string(n));
    }

    void arrow_dictionaries(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(dictionaries_of(100)), 1u);
        peer_stores::work(r, dictionaries_of, arrow_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12: 1 468.2 B of peak and 1 602.4 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, dictionaries_of, arrow_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 2208, .allocated_per_unit = 2008});
    }

    // ---- a file of n batches, a delta of its dictionary before each: the
    // file's blocks and the delta store's bitmaps
    std::string deltas_of(size_t n) {
        return arrow_made("deltas", "file " + std::to_string(n));
    }

    void arrow_deltas(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(deltas_of(100)), 100u);
        peer_stores::work(r, deltas_of, arrow_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12: 1 664.2 B of peak and 1 758.9 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, deltas_of, arrow_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 2504, .allocated_per_unit = 2200});
    }

    // ---- a utf8_view column of n rows, each row's bytes a data buffer
    std::string views_of(size_t n) {
        return arrow_made("views", std::to_string(n));
    }

    void arrow_views(const peer_stores::row& r) {
        SKIP_WITHOUT_PYTHON();
        ASSERT_EQ(arrow_rows(views_of(100)), 100u);
        peer_stores::work(r, views_of, arrow_rows, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12: 122.9 B of peak and 122.9 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, views_of, arrow_rows,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 192, .allocated_per_unit = 160});
    }

    // ---- an Avro container whose header holds n metadata entries
    std::string avro_of(size_t n) {
        sgcl::io::buffer out;
        office::avro_write_options o;
        for (size_t i = 0; i < n; ++i) {
            char k[24];
            std::snprintf(k, sizeof k, "k%08zu", n - i);   // given in descending order: the map sorts them
            o.metadata.insert_or_assign(string(k), bytes("v"));
        }
        auto w = office::avro_file_writer::create(out, sgcl::encoding::avro_schema(string("\"string\"")), o);
        EXPECT_TRUE(w);
        EXPECT_TRUE(w && w->close());
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    size_t avro_metadata(const std::string& file) {
        sgcl::io::buffer in(bytes(file));
        auto r = office::avro_file_reader::open(in);
        return r ? r->metadata().size() : 0;
    }

    void avro_header(const peer_stores::row& r) {
        // the bound: the metadata's bytes, avro_options::max_bytes (256 MiB) in all; an entry 2 bytes or more
        ASSERT_EQ(avro_metadata(avro_of(100)), 102u);   // and avro.schema, avro.codec
        peer_stores::work(r, avro_of, avro_metadata, linearity::Options{.n = 1000, .max_n = size_t(1) << 16});
        // Debug 2026-11-12: 244.8 B of peak and 244.8 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, avro_of, avro_metadata,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 368, .allocated_per_unit = 312});
    }

    // ---- an XLSX workbook of n sheets, shared strings, cell formats and
    // defined names
    std::string workbook_of(size_t n) {
        std::vector<std::pair<std::string, std::string>> sheets;
        std::string shared, formats, names = "<definedNames>";
        for (size_t i = 0; i < n; ++i) {
            const std::string k = std::to_string(i);
            sheets.emplace_back("S" + k, "<sheetData/>");
            shared += "<si><t>s" + k + "</t></si>";
            formats += "<numFmt numFmtId=\"" + std::to_string(200 + i) + "\" formatCode=\"0.0" + k + "\"/>";
            names += "<definedName name=\"n" + k + "\">S" + k + "!$A$1</definedName>";
        }
        std::string xfs = "<cellXfs count=\"" + std::to_string(n) + "\">";
        for (size_t i = 0; i < n; ++i) {
            xfs += "<xf numFmtId=\"" + std::to_string(200 + i) + "\"/>";
        }
        const std::string styles = "<numFmts count=\"" + std::to_string(n) + "\">" + formats + "</numFmts>" + xfs + "</cellXfs>";
        return xlsx(sheets, shared, styles, names + "</definedNames>");
    }

    size_t book_open(const std::string& data) {
        auto b = office::workbook::from_bytes(bytes(data));
        return b ? b->sheet_count() + b->defined_names().size() : 0;
    }

    void xlsx_tables(const peer_stores::row& r) {
        // the bound: the parts' bytes (sheet_read_options::max_part_bytes), 65 536 sheets
        ASSERT_EQ(book_open(workbook_of(100)), 200u);
        peer_stores::work(r, workbook_of, book_open, linearity::Options{.n = 200, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 3 048.8 B of peak and 3 814.6 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, workbook_of, book_open,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 4576, .allocated_per_unit = 4776});
    }

    // ---- an ODS workbook of n tables, each a column of a default cell
    // style, a cell style of a data style, and a merged cell
    const char* const OdsNamespaces =
        " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
        " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
        " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
        " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
        " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\"";

    std::string ods_package(const std::string& styles, const std::string& body);

    std::string ods_of(size_t n) {
        std::string styles, body;
        for (size_t i = 0; i < n; ++i) {
            const std::string k = std::to_string(i);
            styles += "<number:number-style style:name=\"N" + k + "\"><number:number number:decimal-places=\"" +
                      std::to_string(i % 4) + "\"/></number:number-style>";
            styles += "<style:style style:name=\"ce" + k + "\" style:family=\"table-cell\" style:data-style-name=\"N" +
                      k + "\"/>";
            body += "<table:table table:name=\"T" + k + "\"><table:table-column table:default-cell-style-name=\"ce" + k +
                    "\"/><table:table-row><table:table-cell table:number-columns-spanned=\"2\" office:value-type=\"float\" "
                    "office:value=\"1\"/><table:covered-table-cell/></table:table-row></table:table>";
        }
        return ods_package(styles, body);
    }

    std::string ods_package(const std::string& styles, const std::string& body) {
        std::vector<std::pair<std::string, std::string>> parts;
        parts.emplace_back("mimetype", "application/vnd.oasis.opendocument.spreadsheet");
        parts.emplace_back("META-INF/manifest.xml",
                           "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\">"
                           "<manifest:file-entry manifest:full-path=\"/\" "
                           "manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/></manifest:manifest>");
        parts.emplace_back("content.xml", std::string("<?xml version=\"1.0\"?><office:document-content") + OdsNamespaces +
                                              "><office:automatic-styles>" + styles +
                                              "</office:automatic-styles><office:body><office:spreadsheet>" + body +
                                              "</office:spreadsheet></office:body></office:document-content>");
        return package(parts);
    }

    size_t ods_open(const std::string& data) {
        auto b = office::workbook::from_bytes(bytes(data));
        if (!b) {
            return 0;
        }
        auto first = b->sheet_at(0);
        auto merged = first ? first->merged() : sgcl::expected<sgcl::vector<office::cell_range>, office::error>();
        return b->sheet_count() + (merged ? merged->size() : 0);
    }

    void ods_tables(const peer_stores::row& r) {
        // the bound: content.xml's bytes (max_part_bytes), 65 536 tables, the merges 1 024 and one an 8 bytes of it
        ASSERT_EQ(ods_open(ods_of(100)), 101u);
        peer_stores::work(r, ods_of, ods_open, linearity::Options{.n = 200, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 1 330.0 B of peak and 1 345.3 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, ods_of, ods_open,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 2000, .allocated_per_unit = 1688});
    }

    // ---- ONE table of n rows, each a merged cell of two columns; and one
    // row of a merged cell repeated k times (k ranges asked for by one cell)
    std::string merged_row() {
        return "<table:table-row><table:table-cell table:number-columns-spanned=\"2\" office:value-type=\"float\" "
               "office:value=\"1\"/><table:covered-table-cell/></table:table-row>";
    }

    std::string ods_merges_of(size_t n) {
        std::string body = "<table:table table:name=\"T\">";
        for (size_t i = 0; i < n; ++i) {
            body += merged_row();
        }
        return ods_package("", body + "</table:table>");
    }

    std::string ods_repeated_merge(size_t k) {
        return ods_package("", "<table:table table:name=\"T\"><table:table-row><table:table-cell "
                               "table:number-columns-repeated=\"" + std::to_string(k) +
                                   "\" table:number-columns-spanned=\"2\" office:value-type=\"float\" "
                                   "office:value=\"1\"/></table:table-row></table:table>");
    }

    void ods_merges(const peer_stores::row& r) {
        // the bound: 1 024 ranges and one a 8 bytes of content.xml read, 2^20 at most (MaxMerges); a cell
        // repeated past what the bytes read so far hold is refused
        ASSERT_EQ(ods_open(ods_merges_of(100)), 101u);   // one table, its 100 merged cells
        EXPECT_EQ(ods_open(ods_repeated_merge(1000)), 1001u);   // within the 1 024 of a short part
        EXPECT_EQ(ods_open(ods_repeated_merge(16384)), 0u);    // 16 384 ranges from tens of bytes: refused
        peer_stores::work(r, ods_merges_of, ods_open, linearity::Options{.n = 1000, .max_n = size_t(1) << 16});
        // Debug 2026-11-12: 202.9 B of peak and 204.1 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, ods_merges_of, ods_open,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 312, .allocated_per_unit = 256});
    }

    const char* const OneDocument = "one document, one reader: the store is the reader's own";

    using peer_stores::grows;

    const peer_stores::row Rows[] = {
        // Arrow: a union's type ids. A schema's vector of ids is taken whole, past the 128 an int8 id can name;
        // the schema maps a union's of more than 8 branches once (SchemaData::unions and union_ids, 127 pairs at
        // most a union, each vector assigned once at its size), a narrower one's are scanned, 8 at most, and a
        // row's id finds its branch at once (src/office/arrow_read.cpp, the union case of a column's check;
        // package 1313, where a scan of all the ids a row was rows times branches). The checks: one union of
        // n branches, ids 0, 1, ... and 1, 3, 5, ...; n union columns of 2 branches and of 9
        {"sgcl::office::arrow_field::type_ids", source::input, grows::both,
         "an id 4 bytes of the schema's message, max_metadata (64 MiB); a row's lookup O(1)", OneDocument,
         {&arrow_unions}, {&arrow_union_columns}},
        // a field node's children, a struct's: one node of n children, or n nodes
        {"sgcl::office::detail::ArrowNode::children", source::input, grows::both,
         "a child a field node of the message, max_metadata (64 MiB)", OneDocument, {&arrow_struct},
         {&arrow_struct_columns}},
        // the typed reader's plan: a level's names are a struct node's columns (the batch's); the levels are the
        // struct entries of the program's record type, which the batch cannot add to
        {"sgcl::office::detail::ArrowRowPlan::Level::names", source::input, grows::one_store,
         "a name a column of the level, the batch's nodes", OneDocument, {&arrow_struct}, {}},
        {"sgcl::office::detail::ArrowRowPlan::levels", source::program, grows::one_store,
         "a level a struct entry of the program's record type, 32 levels deep at most (MaxDepth); the batch adds none",
         "the program's own record type", {}, {}},
        // a batch's owned buffers, nodes and roots: one batch of n columns, or n batches
        {"sgcl::office::detail::BatchData::owned", source::input, grows::both,
         "a buffer the message lists, decompressed within max_ratio and max_body", OneDocument, {&arrow_owned},
         {&arrow_compressed_batches}},
        {"sgcl::office::detail::BatchData::nodes", source::input, grows::both, "a node a field node of the message",
         OneDocument, {&arrow_columns}, {&arrow_batches}},
        {"sgcl::office::detail::BatchData::roots", source::input, grows::both, "a root a column of the schema",
         OneDocument, {&arrow_columns}, {&arrow_batches}},
        // a schema's dictionaries: one schema a reader
        {"sgcl::office::detail::SchemaData::dictionary_fields", source::input, grows::one_store,
         "a field a dictionary-encoded field of the schema, compared where it grows", OneDocument,
         {&arrow_dictionaries}, {}},
        {"sgcl::office::detail::SchemaData::dictionary_ids", source::input, grows::one_store,
         "an id a dictionary-encoded field of the schema", OneDocument, {&arrow_dictionaries}, {}},
        {"sgcl::office::detail::SchemaData::id_index", source::input, grows::one_store,
         "an entry a dictionary-encoded field", OneDocument, {&arrow_dictionaries}, {}},
        {"sgcl::office::detail::SchemaData::field_index", source::input, grows::one_store,
         "an entry a dictionary-encoded field", OneDocument, {&arrow_dictionaries}, {}},
        // a file's blocks and the delta store: one a reader
        {"sgcl::office::detail::ArrowReaderData::blocks", source::input, grows::one_store,
         "a block a record batch the footer lists, each listed once", OneDocument, {&arrow_deltas}, {}},
        {"sgcl::office::detail::DeltaStore::retired", source::input, grows::one_store,
         "the bitmaps copied, 8 x the messages' bytes read + 1 MiB (ArrowReaderData::bits_copied)", OneDocument,
         {&arrow_deltas}, {}},
        // a view column's data buffers: one column of n buffers, or n columns
        {"sgcl::office::detail::ArrowNode::variadic", source::input, grows::both,
         "a buffer a count of the message, the message's buffers", OneDocument, {&arrow_views},
         {&arrow_view_columns}},
        // Arrow written: the program's batches
        {"sgcl::office::detail::ArrowWriterData::dictionary_blocks", source::program, grows::one_store,
         "a block a dictionary the program's batches write", "the program's own writer", {}, {}},
        {"sgcl::office::detail::ArrowWriterData::batch_blocks", source::program, grows::one_store,
         "a block a batch the program writes", "the program's own writer", {}, {}},
        // Avro: a container's header, one a reader
        {"sgcl::office::avro_file_reader::State::metadata", source::input, grows::one_store,
         "the metadata's bytes, avro_options::max_bytes (256 MiB) in all, compared where it grows", OneDocument,
         {&avro_header}, {}},
        // workbooks read: XLSX, one book a reader
        {"sgcl::office::detail::BookData::sheets", source::input, grows::one_store,
         "65 536 sheets, compared where it grows", OneDocument, {&xlsx_tables}, {}},
        {"sgcl::office::detail::BookData::shared", source::input, grows::one_store,
         "a string an <si> of the part, max_shared_strings_bytes (256 MiB)", OneDocument, {&xlsx_tables}, {}},
        {"sgcl::office::detail::BookData::xf_format", source::input, grows::one_store,
         "a format an <xf> of the part, max_part_bytes", OneDocument, {&xlsx_tables}, {}},
        {"sgcl::office::detail::BookData::names", source::input, grows::one_store,
         "a name a <definedName> of the part", OneDocument, {&xlsx_tables}, {}},
        // workbooks read: ODS, one book a reader, the merges a sheet
        {"sgcl::office::detail::BookData::ods_format", source::input, grows::one_store,
         "a format a cell style of content.xml", OneDocument, {&ods_tables}, {}},
        {"sgcl::office::detail::BookData::ods_columns", source::input, grows::one_store,
         "a list a table, 65 536 tables; a run a column", OneDocument, {&ods_tables}, {}},
        {"sgcl::office::detail::SheetEntry::merges", source::input, grows::both,
         "1 024 and one a 8 bytes of content.xml read, 2^20 at most (MaxMerges)", OneDocument, {&ods_merges},
         {&ods_tables}},
        // workbooks written: the program's sheets, strings and styles
        {"sgcl::office::detail::WriterData::Sheet::merges", source::program, grows::both,
         "a range the program merges", "the program's own writer", {}, {}},
        {"sgcl::office::detail::WriterData::sheets", source::program, grows::one_store, "a sheet the program adds",
         "the program's own writer", {}, {}},
        {"sgcl::office::detail::WriterData::strings", source::program, grows::one_store,
         "a distinct string the program writes", "the program's own writer", {}, {}},
        {"sgcl::office::detail::WriterData::string_list", source::program, grows::one_store,
         "a distinct string the program writes", "the program's own writer", {}, {}},
        {"sgcl::office::detail::WriterData::styles", source::program, grows::one_store,
         "a distinct style the program writes", "the program's own writer", {}, {}},
        {"sgcl::office::detail::WriterData::style_index", source::program, grows::one_store,
         "a distinct style the program writes", "the program's own writer", {}, {}},
    };
}

PEER_STORES_TABLE(PeerStores_Office, Rows);
