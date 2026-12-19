//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/office/sheets.h, which the programs see declared only (DESIGN 571
// point 2; hidden by hand: the states are nested in the handles' classes)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/zip.h>
#include <sgcl/io/file.h>
#include <sgcl/core/map.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <src/office/detail/package.h>
#include <src/office/detail/package_crypto.h>
#include <src/office/detail/sheet_text.h>
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace sgcl::inline v1::office::detail {
    enum class Format : uint8_t {
        xlsx,
        ods
    };

    // A sheet as the workbook lists it
    struct SheetEntry {
        string name;
        string part;                     // XLSX: the sheet's part
        vector<cell_range> merges;       // ODS: found when the workbook is opened
        cell_range dimension;
        uint32_t ods_index = 0;          // ODS: the table's place in content.xml
        bool has_dimension = false;
        bool hidden = false;
        bool cells = true;               // a worksheet (a chartsheet or a dialog sheet has none)
    };

    // A column's default cell style in ODS: a run of columns
    struct ColumnStyle {
        uint32_t first = 0;
        uint32_t count = 0;
        string style;
    };

    // An ODS cell style's format: its data style's code, and whether the
    // code shows a date (a float cell of it reads as a date, as XLSX's)
    struct OdsFormat {
        string code;
        bool date = false;
    };

    // What an open workbook holds: the package, its sheets, the tables
    // every sheet's cells index (XLSX's shared strings and cell formats;
    // ODS's styles' formats)
    struct BookData {
        optional<compress::zip::archive> zip;   // set when the workbook is opened
        // rules-lint: ok no secret here: options.password is always empty. book_of (sheets.cpp), the one writer of
        // options, copies the caller's options on its stack without the password; the password reaches the key work
        // as password_of's secret_bytes (plain memory, zeroed on return) and no key is kept (CellAccess::keeps_password, tested)
        sheet_read_options options;
        PartLimits limits;
        Format format = Format::xlsx;
        vector<SheetEntry> sheets;
        vector<string> shared;           // XLSX: the shared strings
        vector<string> xf_format;        // XLSX: each cell format's code, "" for General
        vector<uint8_t> xf_date;         // XLSX: whether that code shows a date (managed, DESIGN 886)
        map<string, OdsFormat> ods_format;   // ODS: a cell style's name → its data style's code
        vector<vector<ColumnStyle>> ods_columns;   // ODS: each table's columns' default cell styles
        sorted_map<string, cell_range> names;
        int32_t ods_null_days = 0;       // ODS: days from 1970-01-01 of the null date (1899-12-30 unless set)
        bool date1904 = false;
        vector<byte> decrypted;          // an encrypted package's plain zip, which `zip` reads
        uint64_t package_bytes = 0;      // the bytes of the package `zip` reads (a file's size, a buffer's)
        vector<OdfDecrypted::Part> odf_parts;   // ODS per entry: the parts decrypted at open, by name
        // A package decrypted with nothing authenticating it (OOXML's standard encryption, agile without
        // dataIntegrity; ODF's whole package under CBC): the one answer of every failure its bytes cause
        optional<error> sealed;
    };

    // What a failure of reading the workbook is answered with: the one
    // answer of a decryption nothing authenticated (b.sealed, or a part the
    // per-entry form decrypted under CBC: odf_wrong_password at it) for a
    // failure its bytes caused (corrupt, not_recognized, unsupported,
    // limit_exceeded: what a change of its ciphertext could tell apart,
    // RULES pitfall 32); else e as it is
    error sealed_failure(const BookData& b, const error& e);

    struct SheetData {
        tracked_ptr<BookData> book;
        size_t index = 0;
    };

    // ---- reading (xlsx_read.cpp, ods_read.cpp)

    expected<void, error> xlsx_open(BookData& b);

    expected<void, error> ods_open(BookData& b);

    // The rows of a sheet one at a time: the next row that is not empty
    // into row (its cells from column A); false at the end or on a failure
    class XlsxRows {
    public:
        XlsxRows(const BookData& b, const SheetEntry& e) noexcept
        : _b(&b), _e(&e) {
        }

        bool next(vector<cell>& row);

        // The bytes of the sheet's part read so far (inflated): what
        // read_all's bound on the cells it holds is taken from
        uint64_t read_bytes() const noexcept {
            return _guard ? _guard->count : 0;
        }

        optional<error> failure;

    private:
        bool _open();
        bool _fail(error::reason why, std::string_view cell, std::string_view words);
        bool _cell(const encoding::xml::token& start, vector<cell>& row, uint32_t row_index, uint32_t& next_column);

        struct Shared {
            std::string text;
            uint32_t row = 0;
            uint32_t column = 0;
        };

        const BookData* _b;
        const SheetEntry* _e;
        optional<encoding::xml::reader> _r;
        tracked_ptr<BoundedReader> _guard;
        std::unordered_map<uint32_t, Shared, sgcl::detail::KeyedHash> _shared;   // a shared formula's master by its si (input keys: keyed, pitfall 23)
        uint64_t _expanded = 0;   // the text shared formulas' followers made
        uint64_t _cells = 0;      // the cells of the rows given, padding included (sheet_read_options::max_cells)
        uint32_t _next_row = 0;
        bool _started = false;
        bool _done = false;
    };

    class OdsRows {
    public:
        OdsRows(const BookData& b, const SheetEntry& e, size_t sheet) noexcept
        : _b(&b), _e(&e), _sheet(sheet) {
        }

        bool next(vector<cell>& row);

        // The bytes of the sheet's part read so far (inflated): what
        // read_all's bound on the cells it holds is taken from
        uint64_t read_bytes() const noexcept {
            return _guard ? _guard->count : 0;
        }

        optional<error> failure;

    private:
        bool _open();
        bool _fail(error::reason why, std::string_view cell, std::string_view words);
        bool _row(const encoding::xml::token& start, vector<cell>& row);

        const BookData* _b;
        const SheetEntry* _e;
        size_t _sheet;
        optional<encoding::xml::reader> _r;
        tracked_ptr<BoundedReader> _guard;
        vector<cell> _repeat;         // a row repeated: its cells, given again
        uint64_t _repeats_left = 0;
        uint32_t _row_index = 0;
        uint64_t _cells = 0;          // cells given, against max_cells
        uint64_t _spaces = 0;         // spaces made by text:s, against the part's bytes
        string _row_style;
        bool _started = false;
        bool _done = false;
    };

    // XLSX's declared dimension, else the rows' extent
    expected<pair<cell_range, bool>, error> xlsx_dimension(const BookData& b, const SheetEntry& e);

    expected<vector<cell_range>, error> xlsx_merged(const BookData& b, const SheetEntry& e);

    expected<sorted_map<string, string>, error> xlsx_properties(const BookData& b);

    expected<sorted_map<string, string>, error> ods_properties(const BookData& b);

    // The text of ODS's text:p elements of a cell, read from the start of
    // the cell's first child to its end tag: paragraphs joined by '\n',
    // text:s, text:tab and text:line-break as what they stand for,
    // annotations left out; the spaces made counted against a budget
    bool ods_cell_text(encoding::xml::reader& r, std::string& out, uint64_t& spaces, uint64_t budget);

    // ---- writing (xlsx_write.cpp, ods_write.cpp)

    // A style's record: its index in the styles the writer has made
    struct StyleKey {
        office::style style;
    };

    struct WriterData {
        optional<compress::zip::writer> zip;    // the package being written
        optional<io::file> file;                // the file create(path) made, closed by close()
        io::writer out;
        workbook_format format = workbook_format::xlsx;
        optional<error> failed;                 // the first error, kept
        bool closed = false;
        bool sheet_open = false;
        // the sheets
        struct Sheet {
            string name;
            sheet_options options;
            vector<cell_range> merges;
            uint32_t rows = 0;
            uint32_t columns = 0;               // the widest row written
        };
        vector<Sheet> sheets;
        // XLSX: the current sheet's entry and its text waiting
        optional<io::writer> entry;
        // The current sheet's text, written out at each row's end past
        // Flush (64 KiB): at most 64 KiB and one row, its room kept to twice
        // Flush between pieces (xlsx_write.cpp, flush) and given back whole
        // at close() and at the first error. Counted plain memory (RULES 3.6
        // e): a writer let go of unclosed is counted by the collector's
        // trigger and goes with its sweep (OfficeXlsxWrite.
        // AWriterLetGoOfMidSheetIsCounted, AClosedOrFailedWriterHoldsNoText;
        // DESIGN 1419)
        sgcl::detail::CountedString pending;
        // shared strings and styles, each value once
        map<string, uint32_t> strings;
        vector<string> string_list;
        uint64_t string_refs = 0;
        vector<office::style> styles;           // [0] is the default
        map<string, uint32_t> style_index;      // a style's key text → its index
        // ODS: the rows of every sheet as a log, deflated, until close
        io::buffer log_buffer;
        optional<compress::flate::writer> log;
        uint64_t log_bytes = 0;
        // a password: the plain package gathered in `sink` (out writes to
        // it) and encrypted at close to final_out with the keys made at create
        tracked_ptr<VectorSink> sink;
        io::writer final_out;
        AgileKeysPtr agile;
        OdfWriteKeysPtr odf_keys;
    };

    expected<void, error> xlsx_begin(WriterData& w);
    expected<void, error> xlsx_add_sheet(WriterData& w, size_t index);
    expected<void, error> xlsx_row(WriterData& w, const vector<cell_value>& values);
    expected<void, error> xlsx_end_sheet(WriterData& w);
    expected<void, error> xlsx_close(WriterData& w);

    expected<void, error> ods_begin(WriterData& w);
    expected<void, error> ods_row(WriterData& w, const vector<cell_value>& values);
    expected<void, error> ods_end_sheet(WriterData& w);
    expected<void, error> ods_close(WriterData& w);

    // The index of a style among the writer's (added when new)
    uint32_t style_of(WriterData& w, const office::style& s);

    // The index of a text among the shared strings (added when new)
    uint32_t string_of(WriterData& w, const string& s);

    // The style a value is written with: its own, and for a date without a
    // format "yyyy-mm-dd" (whole days) or "yyyy-mm-dd hh:mm:ss"
    office::style effective_style(const cell_value& v);
}

namespace sgcl::inline v1::office {
    struct workbook::State : detail::BookData {
    };

    struct sheet::State : detail::SheetData {
    };

    struct workbook_writer::State : detail::WriterData {
    };
}

namespace sgcl::inline v1::office::detail {
    struct CellAccess {
        static void set(cell& c, cell::kind k) noexcept {
            c._kind = k;
        }

        static void place(cell& c, uint32_t row, uint32_t column) noexcept {
            c._row = row;
            c._column = column;
        }

        static void number(cell& c, double v) noexcept {
            c._number = v;
        }

        static void boolean(cell& c, bool v) noexcept {
            c._boolean = v;
        }

        static void text(cell& c, const string& t) noexcept {
            c._text = t;
        }

        static void formula(cell& c, const string& f) noexcept {
            c._formula = f;
        }

        static void format(cell& c, const string& f) noexcept {
            c._format = f;
        }

        static void system(cell& c, DateSystem s) noexcept {
            c._date1904 = s == DateSystem::excel1904;
            c._ods = s == DateSystem::ods;
        }

        static DateSystem system(const cell& c) noexcept {
            return c._ods ? DateSystem::ods : c._date1904 ? DateSystem::excel1904 : DateSystem::excel1900;
        }

        static void ods_null(cell& c, int32_t days) noexcept {
            c._ods_null = days;
        }

        static int32_t ods_null(const cell& c) noexcept {
            return c._ods_null;
        }

        // The handles over their states
        static tracked_ptr<BookData> new_book() {
            tracked_ptr<workbook::State> b = make_tracked<workbook::State>();
            return static_pointer_cast<BookData>(b);
        }

        // The tests' look: whether the workbook's state keeps a password (never: book_of; package 1271)
        static bool keeps_password(const workbook& w) noexcept {
            return w._s && static_cast<const BookData&>(*w._s).options.password.has_value();
        }

        static workbook book_handle(const tracked_ptr<BookData>& b) noexcept {
            workbook w;
            w._s = static_pointer_cast<workbook::State>(b);
            return w;
        }

        static workbook_writer writer_handle(const tracked_ptr<WriterData>& d) noexcept {
            workbook_writer w;
            w._s = static_pointer_cast<workbook_writer::State>(d);
            return w;
        }
    };

}
