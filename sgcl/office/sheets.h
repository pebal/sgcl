//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/family.h>
#include <sgcl/core/field_list.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/detail/records.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/detail/bool_class.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/time/datetime.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <type_traits>
#include <utility>

// Spreadsheets: XLSX (ECMA-376 SpreadsheetML, transitional and strict;
// XLSM read the same, its macros never run) and ODS (OpenDocument 1.3),
// read a row at a time and written a row at a time
namespace sgcl::inline v1::office {
    // A cell's value as the file stores it. A formula is not calculated:
    // its last value as saved is the value, and its text is formula()
    class cell {
    public:
        enum class kind : uint8_t {
            empty,
            number,
            text,
            boolean,
            date,    // a number whose format is a date or a time (the serial in number())
            error    // "#DIV/0!", "#N/A": the code in text()
        };

        cell() noexcept = default;

        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        // A number's or a date's serial; 0 otherwise
        SGCL_INLINE_HOT double number() const noexcept {
            return _number;
        }

        // A text, an error's code; empty otherwise
        SGCL_INLINE_HOT const string& text() const noexcept {
            return _text;
        }

        SGCL_INLINE_HOT bool boolean() const noexcept {
            return _boolean;
        }

        // The serial through the workbook's date system (1900, with its
        // 29 February 1900 that never was: nullopt for it; 1904), as a
        // wall clock in UTC; nullopt for a cell that is no date
        SGCL_API optional<time::datetime> date() const;

        // The formula without its "=" ("SUM(A1:A9)"; an ODS formula as the
        // same A1 text); empty when none
        SGCL_INLINE_HOT const string& formula() const noexcept {
            return _formula;
        }

        // The number format's code ("0.00%", "yyyy-mm-dd"); empty: General
        SGCL_INLINE_HOT const string& format() const noexcept {
            return _format;
        }

        // Where the cell is, from 0: row 0, column 0 is A1
        SGCL_INLINE_HOT uint32_t row() const noexcept {
            return _row;
        }

        SGCL_INLINE_HOT uint32_t column() const noexcept {
            return _column;
        }

        // The value as its format shows it, for the common formats (General,
        // 0, 0.00, #,##0, percentages, scientific, dates and times); the
        // plain value for the others
        SGCL_API string to_string() const;

        SGCL_INLINE_HOT friend bool operator==(const cell& a, const cell& b) noexcept {
            return a._kind == b._kind && a._number == b._number && a._boolean == b._boolean && a._text == b._text && a._formula == b._formula
                && a._format == b._format;
        }

    private:
        friend struct detail::CellAccess;

        string _text;
        string _formula;
        string _format;
        double _number = 0;
        uint32_t _row = 0;
        uint32_t _column = 0;
        int32_t _ods_null = 0;   // ODS: the null date's days from 1970-01-01
        kind _kind = kind::empty;
        bool _boolean = false;
        bool _date1904 = false;
        bool _ods = false;
    };

    // A rectangle of cells, from 0 (A1 is row 0, column 0), its last row
    // and column inside it
    struct cell_range {
        uint32_t first_row = 0;
        uint32_t first_column = 0;
        uint32_t last_row = 0;
        uint32_t last_column = 0;

        // "B2:D9", "A1" (one cell), "$A$1:$B$2"; within the grid of
        // 1 048 576 rows and 16 384 columns
        SGCL_API static expected<cell_range, error> parse(string_view a1) noexcept;

        // "B2:D9", "A1" for one cell
        SGCL_API string to_string() const;

        friend bool operator==(const cell_range&, const cell_range&) = default;
    };

    // The most work a password may cost one call (an open, a
    // decrypt_package), checked against the file's own parameters before any
    // of it is done (limit_exceeded past one). OOXML has one hash chain a
    // file; its default is the format's maximum, so every valid file opens
    // (about 1.5 s of SHA-512 at 10^7 rounds). ODF derives a key for each
    // entry it decrypts (an open: content.xml, styles.xml, meta.xml;
    // decrypt_package: every entry) and has no maximum of its own: one budget
    // a call over all its entries, a derivation of equal parameters and salt
    // counted once. PBKDF2's rounds together: max_iterations when set, else
    // 16 a byte of the encrypted entries the call decrypts, at least
    // 1 000 000, so that ordinary documents read (LibreOffice's 100 000
    // rounds an entry; a document of 50 images needs ~8 a byte). The work is
    // linear in the input: ~0.15 us of HMAC-SHA-1 a round, ~2.3 us a byte at
    // the default (Apple M-series): at most ~0.15 s for a hostile file of 10
    // KB and ~2.5 s for one of 1 MB. A server decrypting untrusted packages
    // lowers max_iterations (e.g. 1 000 000: ~0.15 s a call).
    // refuse_unauthenticated: a package of a kind nothing authenticates (an
    // ODF entry under AES-CBC, OOXML standard encryption, agile without
    // dataIntegrity) is unsupported_encryption, told from the description
    // before any key is derived; for decrypt_package, and for
    // workbook::open and from_bytes through sheet_read_options::kdf
    struct password_limits {
        uint32_t max_spin_count = 10'000'000;          // OOXML (agile): the hash's rounds ([MS-OFFCRYPTO] 2.3.4.10's maximum)
        uint32_t max_iterations = 0;                   // ODF: PBKDF2's rounds of a call, its entries together; 0: 16 a byte of them, at least 10^6
        uint32_t max_argon2_memory_kib = 1u << 17;     // ODF: Argon2id's memory of one derivation, 128 MiB
        uint32_t max_argon2_passes = 10;
        uint32_t max_argon2_lanes = 8;
        uint32_t max_argon2_runs = 4;                  // ODF: Argon2id derivations of a call
        bool refuse_unauthenticated = false;           // refuse the kinds no tag or HMAC authenticates (above)
    };

    // What reading accepts
    struct sheet_read_options {
        uint64_t max_cells = uint64_t(1) << 26;                // a sheet's cells, rows() and read_all: the empty ones before a cell and ODS's repeats counted
        uint64_t max_shared_strings_bytes = uint64_t(256) << 20;
        uint64_t max_part_bytes = uint64_t(2) << 30;           // one part of the package, decompressed (an encrypted package's bytes too)
        uint32_t max_ratio = 1000;                             // a zip entry's decompressed / compressed bytes (a zip bomb)
        bool formulas = true;                                  // keep the formulas' texts
        optional<crypto::secret_text> password;                // UTF-8, at most 255 characters; copied at the call into memory
                                                               // zeroed after use: the caller's secret need not live after it
        password_limits kdf;
    };

    class workbook;

    // One sheet of an open workbook, read when asked: a large sheet is
    // never held whole unless read_all is called. A handle of one word
    class sheet {
    public:
        // Every operation of an empty sheet (default-constructed) throws
        // std::logic_error at the call; a moved-from sheet is the same sheet
        SGCL_API const string& name() const;

        SGCL_API bool hidden() const;

        // The cells the sheet uses, as the file declares it (XLSX's
        // dimension), else as its rows hold them
        SGCL_API cell_range dimension() const;

        // The merged ranges
        SGCL_API expected<vector<cell_range>, error> merged() const;

        // Row by row in the file's order, empty rows left out, each row's
        // cells from column A to its last cell (the empty ones between
        // as cell::kind::empty); a failure is the last element
        SGCL_API generator<expected<vector<cell>, error>> rows() const;

        // Every row from row 1 to the last, empty rows as empty vectors;
        // limit_exceeded past sheet_read_options::max_cells, or past 16
        // cells (the empty ones a row is padded with and ODS's repeats
        // counted) a byte of the sheet's part beyond the first 65 536:
        // rows() reads such a sheet row by row
        SGCL_API expected<vector<vector<cell>>, error> read_all() const;

        // The rows as values of T: the first row holds the headers, matched
        // to the mapper's names; each row after it is a T (a cell for no
        // entry is passed over, an entry with no cell keeps its default)
        template<class T>
        generator<expected<T, error>> rows_as(const mapper<T>& m = mapper<T>()) const {
            (void)sgcl::io::detail::held(_s, "office::sheet");   // an empty sheet's logic_error at the call, not at the first row
            return _rows_as<T>(*this, m);
        }

    private:
        friend class workbook;
        friend struct detail::CellAccess;
        struct State;   // src/office/sheets_state.h (the library's alone)

        template<class T>
        static generator<expected<T, error>> _rows_as(sheet s, mapper<T> m) {
            static_assert(std::is_default_constructible_v<T>, "office::sheet::rows_as<T>: T needs a default constructor");
            detail::RecordColumns columns;
            bool header = true;
            for (auto& r : s.rows()) {
                if (!r) {
                    co_yield unexpected<error>(r.error());
                    co_return;
                }
                T value{};
                field_list scratch;
                const sgcl::detail::MapperTable* t = detail::table_of(value, sgcl::detail::MapperAccess::call(m), scratch);
                if (!t) {
                    co_yield unexpected<error>(detail::no_table_error());
                    co_return;
                }
                if (header) {
                    detail::record_columns(*t, *r, columns);
                    header = false;
                    continue;
                }
                if (auto f = detail::fill_record(*t, std::addressof(value), *r, columns); !f) {
                    co_yield unexpected<error>(f.error());
                    co_return;
                }
                co_yield std::move(value);
            }
        }

        tracked_ptr<State> _s;
    };

    // A workbook opened for reading: XLSX (XLSM the same) or ODS, told by
    // its content, not its name. A handle of one word; the sheets read
    // from it are read when asked. Encrypted with a password where nothing
    // authenticates the decrypted bytes (an ODF entry under AES-CBC, OOXML
    // standard encryption, agile without dataIntegrity), every failure of
    // those bytes, the open's and every later read's, is wrong_password
    // with one message: a damaged workbook of that kind, or one past a
    // limit, reads as a wrong password
    class workbook {
    public:
        [[nodiscard]] SGCL_API static expected<workbook, error> open(const string& path, const sheet_read_options& o = {});

        [[nodiscard]] SGCL_API static expected<workbook, error> open(const io::fs& tree, const string& name, const sheet_read_options& o = {});

        // A workbook in memory: a buffer of unmanaged memory is the caller's to keep while the workbook is used
        SGCL_API static expected<workbook, error> from_bytes(const slice<const byte>& data, const sheet_read_options& o = {});

        // Every operation but open and from_bytes of an empty workbook
        // (default-constructed) throws std::logic_error at the call; a
        // moved-from workbook is the same workbook
        SGCL_API size_t sheet_count() const;

        SGCL_API expected<sheet, error> sheet_at(size_t index) const;

        SGCL_API expected<sheet, error> sheet_named(string_view name) const;

        SGCL_API vector<string> sheet_names() const;

        // Whether its dates count from 1904 (XLSX's date1904); false for ODS
        SGCL_API bool date1904() const;

        // The document's properties: title, subject, creator, description,
        // keywords, last_modified_by, created, modified (docProps/core.xml,
        // meta.xml), those it has
        SGCL_API expected<sorted_map<string, string>, error> properties() const;

        // The names that stand for one range of cells; a name of one sheet
        // only is "Sheet1!name"
        SGCL_API sorted_map<string, cell_range> defined_names() const;

    private:
        friend class sheet;
        friend struct detail::CellAccess;
        struct State;   // src/office/sheets_state.h (the library's alone)

        tracked_ptr<State> _s;
    };

    // How a cell is written: a fields struct; equal styles share one record of the file
    struct style {
        enum class align : uint8_t {
            general,
            left,
            center,
            right
        };

        string format;                  // a number format's code ("0.00", "yyyy-mm-dd"); empty: General
        bool bold = false;
        bool italic = false;
        bool wrap = false;
        optional<uint32_t> fill;        // the background, 0xRRGGBB
        optional<uint32_t> color;       // the text's, 0xRRGGBB
        align horizontal = align::general;

        friend bool operator==(const style&, const style&) = default;
    };

    // A formula written as text (the program that opens the file
    // calculates it), with its value when the program has one
    struct formula {
        string text;                    // "SUM(A1:A9)", with or without the "="
        optional<double> cached;
    };

    // A value of a row written: nothing, a number, a text, a boolean, a
    // date (written as a serial of the date system, in a date format), a
    // formula; any of them with a style
    class cell_value {
    public:
        enum class kind : uint8_t {
            empty,
            number,
            integer,
            text,
            boolean,
            date,
            formula
        };

        cell_value() noexcept = default;

        SGCL_INLINE_HOT cell_value(double v) noexcept
        : _number(v), _kind(kind::number) {
        }

        template<class I>
        requires std::integral<I> && (!std::same_as<I, bool>) && (!std::same_as<I, char>)
        cell_value(I v) noexcept {
            if constexpr (std::is_unsigned_v<I> && sizeof(I) >= sizeof(int64_t)) {
                if (v > uint64_t(INT64_MAX)) {
                    _number = double(v);
                    _kind = kind::number;
                    return;
                }
            }
            _integer = int64_t(v);
            _kind = kind::integer;
        }

        // A bool alone: a pointer converts to bool, so a cell of u8"text"
        // or &n would be TRUE (DESIGN 1456)
        template<class B>
        requires std::same_as<B, bool>
        SGCL_INLINE_HOT cell_value(B v) noexcept
        : _integer(v), _kind(kind::boolean) {
        }

        // A class whose implicit conversion picks bool
        // (std::vector<bool>::reference, std::atomic<bool>, an operator
        // bool however qualified) is refused, and so is one converting to
        // double that a choice between bool and double does not take as a
        // double (an integer, an enumeration, long double): neither is
        // taken for a number through the double, the program writes
        // bool(x), int64_t(x) or double(x) (DESIGN 1456)
        template<class B>
        requires (encoding::detail::BoolClass<B> || encoding::detail::DoubleTieClass<B, cell_value>)
              && (!std::derived_from<std::remove_cvref_t<B>, cell_value>)
              && (!req::declares<std::remove_cvref_t<B>, sgcl::family::text>)
        cell_value(B&&) = delete;

        SGCL_INLINE_HOT cell_value(const string& v) noexcept
        : _text(v), _kind(kind::text) {
        }

        SGCL_INLINE_HOT cell_value(const char* v)
        : _text(string(v)), _kind(kind::text) {
        }

        SGCL_INLINE_HOT cell_value(const time::datetime& v) noexcept
        : _date(v), _kind(kind::date) {
        }

        SGCL_INLINE_HOT cell_value(const office::formula& f) noexcept
        : _text(f.text), _cached(f.cached), _kind(kind::formula) {
        }

        // The value with a style
        SGCL_INLINE_HOT cell_value(const cell_value& v, const office::style& s)
        : cell_value(v) {
            _style = s;
        }

        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        SGCL_INLINE_HOT double number() const noexcept {
            return _number;
        }

        SGCL_INLINE_HOT int64_t integer() const noexcept {
            return _integer;
        }

        SGCL_INLINE_HOT bool boolean() const noexcept {
            return _kind == kind::boolean && _integer != 0;
        }

        // A text's, a formula's
        SGCL_INLINE_HOT const string& text() const noexcept {
            return _text;
        }

        SGCL_INLINE_HOT const time::datetime& date() const noexcept {
            return _date;
        }

        // A formula's value
        SGCL_INLINE_HOT const optional<double>& cached() const noexcept {
            return _cached;
        }

        SGCL_INLINE_HOT const optional<office::style>& style() const noexcept {
            return _style;
        }

    private:
        string _text;
        time::datetime _date;
        optional<office::style> _style;
        optional<double> _cached;
        double _number = 0;
        int64_t _integer = 0;
        kind _kind = kind::empty;
    };

    // How a sheet is written: a fields struct
    struct sheet_options {
        vector<double> column_widths;   // in characters, from column A; empty: the default
        uint32_t freeze_rows = 0;       // rows kept on screen above the scrolled ones
        uint32_t freeze_columns = 0;
        bool autofilter = false;        // a filter over the written range, its first row the headers
        bool hidden = false;
    };

    enum class workbook_format : uint8_t {
        xlsx,
        ods
    };

    // How an encrypted OpenDocument package is written. per_entry, the
    // default: each part deflated and encrypted alone (ODF 1.3 and 1.4 Part
    // 2, 3.4: AES-256-CBC, PBKDF2-HMAC-SHA-1 from a SHA-256 start key, a
    // SHA-256 checksum of each part's first 1 KiB); every ODF reader since
    // 1.2 opens it; the parts' names and sizes stay visible and only the
    // checksum detects a change. whole_package: LibreOffice's "1.4 extended"
    // form (LibreOffice 24.8 and later reads it; the ODF 1.4 text does not
    // define it): the whole package deflated and encrypted as one entry,
    // AES-256-GCM (authenticated, names and sizes hidden), its key by
    // Argon2id under LibreOffice's own identifier, and without the
    // manifest:checksum the ODF 1.4 schema requires
    enum class odf_encryption : uint8_t {
        per_entry,
        whole_package
    };

    struct workbook_write_options {
        workbook_format format = workbook_format::xlsx;   // create(path, ...): the path's extension decides when it is
                                                          // .xlsx, .xlsm or .ods
        optional<crypto::secret_text> password;           // UTF-8, 1 to 255 characters: the package encrypted (XLSX: agile,
                                                          // AES-256 and SHA-512; ODS: as odf says); copied at the call
        uint32_t spin_count = 100'000;                    // XLSX: the hash's rounds; ODS per entry: PBKDF2's rounds (1 to 10 000 000)
        odf_encryption odf = odf_encryption::per_entry;
    };

    // A workbook written sheet after sheet and row after row. XLSX streams
    // each row out as it comes (memory: one row, the shared strings and the
    // styles); ODS keeps the rows compressed until close. Every error is
    // kept: the writer goes on refusing after it, and close gives it too.
    // A handle of one word; every operation of an empty one (default-
    // constructed) throws std::logic_error at the call
    class workbook_writer {
    public:
        // The format by the path's extension when it is .xlsx, .xlsm or .ods, else o.format
        SGCL_API static expected<workbook_writer, error> create(const string& path, const workbook_write_options& o = {});

        // std::invalid_argument when out is empty, before anything is made
        SGCL_API static expected<workbook_writer, error> create(const io::writer& out, const workbook_write_options& o = {});

        // A new sheet; the rows written after it are its rows, in order.
        // A name of 1 to 31 characters, none of []:*?/\, not twice (as
        // Excel compares names: case and width alike)
        SGCL_API expected<void, error> add_sheet(const string& name, const sheet_options& o = {});

        // The next row of the current sheet, from column A
        SGCL_API expected<void, error> write_row(const vector<cell_value>& values);

        // A row of the names of T's view, then a row of each value of the
        // range (a vector, a slice, any range of T). The program's code the
        // walk runs (a getter and its value's destructor, a value form, a
        // to_text, a per-object describe) that changes the size of a sized
        // range, a contiguous one's data or a random-access one's first or
        // open row throws std::logic_error (DESIGN 1514); rows the range makes
        // as values of its own (a transform view's) keep their size's check
        // alone. Not seen, so the
        // program's code must not do it: change a range without a size; erase
        // a list's open row and insert another (the erased row is read on:
        // undefined behaviour, package 1511); erase and insert keeping a
        // random-access range's size and places; grow or shrink the container
        // of rows given as a view (a slice, a span); free, from a getter, the
        // memory its reference points into
        template<class R>
        requires std::ranges::input_range<const R&>
        expected<void, error> write_rows(const R& rows) {
            (void)sgcl::io::detail::held(_s, "office::workbook_writer");   // an empty writer's logic_error at the call, rows or none
            using T = std::remove_cvref_t<std::ranges::range_reference_t<const R&>>;
            return _write_rows(rows, sgcl::detail::CallView{sgcl::detail::value_ops<T>(), nullptr});
        }

        template<class R, class T>
        requires std::ranges::input_range<const R&> && std::same_as<std::remove_cvref_t<std::ranges::range_reference_t<const R&>>, T>
        expected<void, error> write_rows(const R& rows, const mapper_view<T>& v) {
            (void)sgcl::io::detail::held(_s, "office::workbook_writer");
            return _write_rows(rows, sgcl::detail::MapperAccess::call(v));
        }

        // Cells of the current sheet merged into one (its top-left value
        // kept); refused when it overlaps a range merged before
        SGCL_API expected<void, error> merge(const cell_range& r);

        // The package's remaining parts written; a writer not closed leaves
        // no valid file. The kept error, if any
        SGCL_API expected<void, error> close();

    private:
        friend struct detail::CellAccess;
        struct State;   // src/office/sheets_state.h (the library's alone)

        // The rows walked as the open container (DESIGN 1514, 1520): a sized range's size, a contiguous one's
        // data, a random-access one's first and open rows' places (rows that are places of the range, not its
        // temporaries), read again after the program's code and after each row, a change std::logic_error; a
        // random-access range by index, any other by its iteration (its open row erased with another inserted is
        // not seen: detail::RowsHeld)
        template<class R>
        expected<void, error> _write_rows(const R& rows, sgcl::detail::CallView view) {
            detail::RowsHeld held(rows, "office::workbook_writer::write_rows");
            vector<cell_value> values;
            field_list scratch;
            bool header = true;
            auto one = [&](const auto& row) -> expected<void, error> {
                const sgcl::detail::MapperTable* t = detail::table_of(row, view, scratch);
                if (!t) {
                    return unexpected<error>(detail::no_table_error());
                }
                held.check();   // a describe of the row, the program's code
                if (header) {
                    detail::record_header(*t, values);
                    if (auto w = write_row(values); !w) {
                        return w;
                    }
                    header = false;
                }
                if (auto c = detail::record_cells(*t, std::addressof(row), values, held); !c) {
                    return c;
                }
                held.check();
                return write_row(values);
            };
            if constexpr (std::ranges::random_access_range<const R&> && std::ranges::sized_range<const R&>) {
                for (size_t i = 0; i < held.size; ++i) {
                    held.open_row(i);
                    if (auto r = one(std::ranges::begin(rows)[std::ranges::range_difference_t<const R&>(i)]); !r) {
                        return r;
                    }
                }
            } else {
                for (const auto& row : rows) {
                    if (auto r = one(row); !r) {
                        return r;
                    }
                }
            }
            return {};
        }

        tracked_ptr<State> _s;
    };

    // The first sheet's rows as values of T (its first row the headers)
    template<class T>
    expected<vector<T>, error> read_sheet(const string& path, const mapper<T>& m = mapper<T>()) {
        auto w = workbook::open(path);
        if (!w) {
            return unexpected<error>(w.error());
        }
        auto s = w->sheet_at(0);
        if (!s) {
            return unexpected<error>(s.error());
        }
        vector<T> out;
        for (auto& r : s->rows_as(m)) {
            if (!r) {
                return unexpected<error>(r.error());
            }
            out.push_back(std::move(*r));
        }
        return out;
    }

    // Values of T (a vector, a slice, any range of them) as a workbook of
    // one sheet, "Sheet1": the names of T's view, then a row each; what the
    // program's code may change while it is written, and what is not seen,
    // as workbook_writer::write_rows says
    template<class R>
    requires std::ranges::input_range<const R&>
    expected<void, error> write_sheet(const string& path, const R& rows) {
        auto w = workbook_writer::create(path);
        if (!w) {
            return unexpected<error>(w.error());
        }
        if (auto a = w->add_sheet(string("Sheet1")); !a) {
            return a;
        }
        if (auto r = w->write_rows(rows); !r) {
            return r;
        }
        return w->close();
    }

    template<class R, class T>
    requires std::ranges::input_range<const R&>
    expected<void, error> write_sheet(const string& path, const R& rows, const mapper_view<T>& v) {
        auto w = workbook_writer::create(path);
        if (!w) {
            return unexpected<error>(w.error());
        }
        if (auto a = w->add_sheet(string("Sheet1")); !a) {
            return a;
        }
        if (auto r = w->write_rows(rows, v); !r) {
            return r;
        }
        return w->close();
    }

    namespace detail {
        // decrypt_package and encrypt_package over a package with its owner
        SGCL_API expected<vector<byte>, error> decrypt_package(const slice<const byte>& file, const crypto::secret_text& password,
                                                               const password_limits& l);
        SGCL_API expected<vector<byte>, error> encrypt_package(const slice<const byte>& package, const crypto::secret_text& password,
                                                               const workbook_write_options& o);
    }

    // An encrypted OOXML package (XLSX, DOCX, PPTX: the compound file of
    // [MS-OFFCRYPTO] agile or standard encryption) or OpenDocument package
    // (either form) to its plain package's bytes; the password as
    // sheet_read_options takes it. A plain package is invalid_argument; a
    // plain package past 2 GiB limit_exceeded. An OpenDocument package's
    // entries are each read within the bound of a workbook's part under
    // sheet_read_options' defaults: 1000 times its stored bytes, 1 KiB at
    // least, 2 GiB at most; past it limit_exceeded. An OpenDocument entry
    // nothing authenticates (AES-CBC) is inflated exactly as it is
    // decrypted, in the manifest's order: every failure of its bytes is
    // wrong_password with one message naming it, the call ending there,
    // its work the same whatever its padding byte.
    // What it does not catch: for the kinds nothing authenticates (an ODF
    // entry under AES-CBC, OOXML standard encryption, agile without
    // dataIntegrity) the plain package comes back unread past that, so the
    // answers of the program's second read (a zip's, an XML parser's, with
    // their offsets) tell whoever submitted the file the structure of a
    // changed ciphertext's plaintext, a padding oracle one call later.
    // password_limits::refuse_unauthenticated refuses those kinds
    // (unsupported_encryption, the kind or the ODF entry named, no key
    // derived: a refused file costs the container's parse alone), so that
    // every decrypted byte was checked by a tag or an HMAC: the whole
    // package as a whole under agile with dataIntegrity (its HMAC) and the
    // whole package form (its tag); per entry under ODF's AES-GCM entries,
    // each decrypted entry by its own tag, while the entries the package
    // keeps plain, the manifest and which entries it encrypts are not
    // authenticated. EncryptionInfo and the manifest are not authenticated
    // themselves: dataIntegrity stripped from an agile file is refused
    // under the option, which is its point. Without it (the default), a
    // program reading files from others answers every failure of its
    // second read as one answer, or reads a workbook through workbook::open
    // or from_bytes with the password, which do. Under the option the bytes
    // that pass are still unread past the call's checks: a package that
    // does not read is answered by the program's second read, and no
    // decrypted byte of it can be changed without failing its tag or HMAC
    // first (no oracle)
    // The package is read where it lies when an object of the bytes family
    // holds it with its owner (a slice, a string), and copied once into a
    // managed vector when it comes as a span: the parsers of the compound
    // file and of zip keep their input
    SGCL_API expected<vector<byte>, error> decrypt_package(span<const byte> file, const crypto::secret_text& password,
                                                           const password_limits& l = {});

    template<class B>
    requires req::declares<B, family::bytes>
    expected<vector<byte>, error> decrypt_package(const B& file, const crypto::secret_text& password, const password_limits& l = {}) {
        return detail::decrypt_package(slice<const byte>(file), password, l);
    }

    // An expected of such an object, passed whole
    // (decrypt_package(io::read_file(p), pw)), is taken as its value: read as
    // the object is; without a value, bad_expected_access<E> with the error's
    // message, as decrypt_package(*e, pw) throws (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, family::bytes>
    expected<vector<byte>, error> decrypt_package(const expected<B, E>& file, const crypto::secret_text& password, const password_limits& l = {}) {
        return office::decrypt_package(file.value(), password, l);
    }

    // A plain package encrypted, told by its content: OOXML (a zip with
    // [Content_Types].xml) into agile encryption's compound file, OpenDocument
    // (a mimetype entry) as o.odf says; o.format is not read
    SGCL_API expected<vector<byte>, error> encrypt_package(span<const byte> package, const crypto::secret_text& password,
                                                           const workbook_write_options& o = {});

    template<class B>
    requires req::declares<B, family::bytes>
    expected<vector<byte>, error> encrypt_package(const B& package, const crypto::secret_text& password, const workbook_write_options& o = {}) {
        return detail::encrypt_package(slice<const byte>(package), password, o);
    }

    // An expected of such an object, passed whole
    // (encrypt_package(io::read_file(p), pw)), is taken as its value: read as
    // the object is; without a value, bad_expected_access<E> with the error's
    // message, as encrypt_package(*e, pw) throws (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, family::bytes>
    expected<vector<byte>, error> encrypt_package(const expected<B, E>& package, const crypto::secret_text& password, const workbook_write_options& o = {}) {
        return office::encrypt_package(package.value(), password, o);
    }
}
