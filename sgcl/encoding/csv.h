//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/field_list.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/family.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/detail/task_value.h>
#include <sgcl/encoding/detail/text_buffer.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/stream.h>

#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;

        template<class T>
        struct CsvRecordWriter;

        class CsvReaderState;
        struct CsvWriterCore;
    }

    // CSV (RFC 4180, with Go's extensions): records of fields, a record a
    // line, a field in quotes when it holds the separator, a quote or a
    // line ending, "" for a quote inside. csv::reader reads the records
    // (csv::row), by index or by the name of the header's column, and a
    // record as a type of the program (core/field_list.h); csv::writer writes them.
    // What Go's encoding/csv is, with the header and the types on top.
    class csv {
    public:
        using error = encoding::error;

        struct options {
            char separator = ',';
            char comment = 0;                  // 0: none; '#': a line starting with it is skipped
            bool trim_leading_space = false;   // the white space at a field's start dropped
            bool lazy_quotes = false;          // a quote in an unquoted field kept, as Go's LazyQuotes
            bool same_field_count = true;      // every record as long as the first (Go: FieldsPerRecord 0)
            size_t max_record_size = size_t(16) << 20;   // the longest record of a stream, the text of its fields and 12 bytes
                                                         // of each field's place: errc::out_of_range past it
        };

        class row;
        class reader;
        class writer;

        // --- text: one line each, what json and xml have ---

        // Every record of the text, the first among them (no header is
        // taken): Go's ReadAll; the reader's error, the records before it
        // dropped. With options, invalid_argument for options a reader
        // refuses
        SGCL_API static expected<vector<row>, error> parse(string_view text) noexcept;
        SGCL_API static expected<vector<row>, error> parse(string_view text, const options& o);

        // The records of the text as values of T, the first line the
        // header whose names the fields are found by, as load<T> reads a
        // file: csv::parse<visit>(text)
        template<class T>
        static expected<vector<T>, error> parse(string_view text);
        template<class T>
        static expected<vector<T>, error> parse(string_view text, const options& o);

        // The records as values of T through a mapper: the columns are the
        // mapper's writable entries, by their names
        template<class T>
        static expected<vector<T>, error> parse(string_view text, const mapper<T>& m);
        template<class T>
        static expected<vector<T>, error> parse(string_view text, const mapper<T>& m, const options& o);

        // The text of the records, as save writes a file: values of a type
        // with describe() a header of the fields' names and a record each,
        // rows and ranges of texts a record each. The writer's mistake (a
        // field of a kind CSV has no text for) is errc::unsupported_value
        // with the field's path, no text given
        template<class R>
        static expected<string, error> stringify(const R& records);
        template<class R>
        static expected<string, error> stringify(const R& records, const options& o);

        // The records through a view of their type: a header of the view's
        // readable names, a record of their values each
        template<class R, class T>
        static expected<string, error> stringify(const R& records, const mapper_view<T>& view);
        template<class R, class T>
        static expected<string, error> stringify(const R& records, const mapper_view<T>& view, const options& o);

        // --- files: one line each (DESIGN 285) ---

        // The records of a file as values of T, the first line the header
        // whose names the fields are found by (reader::read<T>):
        // csv::load<visit>("visits.csv"); a file that does not open is
        // errc::io, a record that does not read the reader's error
        template<class T>
        static expected<vector<T>, error> load(string_view path);
        template<class T>
        static async::task<expected<vector<T>, error>> async_load(string path) noexcept;
        template<class T>
        static expected<vector<T>, error> load(string_view path, const mapper<T>& m);
        template<class T>
        static async::task<expected<vector<T>, error>> async_load(string path, mapper<T> m) noexcept;

        // The values into a file, made or written over: a header of the
        // fields' names, then a record for each (writer::write<T>):
        // csv::save("visits.csv", visits). A task's records are made owned
        // before it starts (DESIGN 677): records that view memory (a span,
        // a view of std::views) copied into a vector, a slice of records
        // kept as it is (it holds its owner), rows of texts other than
        // strings (string_view, const char*, a text slice) into a vector of
        // strings each; the view form's records are values of T, never rows
        template<class R>
        static expected<void, error> save(const string& path, const R& records);
        template<class R>
        static async::task<expected<void, error>> async_save(string path, R records) noexcept(_nothrow_task_records<R>());
        template<class R, class T>
        static expected<void, error> save(const string& path, const R& records, const mapper_view<T>& view);
        template<class R, class T>
        static async::task<expected<void, error>> async_save(string path, R records, mapper_view<T> view) noexcept(detail::nothrow_task_range<R>());

    private:
        // The records a task's save keeps (DESIGN 677)
        template<class R>
        static consteval bool _nothrow_task_records() noexcept;
        template<class R>
        static auto _task_records(R& records) noexcept(_nothrow_task_records<R>());

        // The records written through write(writer, record): the text, or
        // the writer's mistake as an error without a place
        template<class R, class F>
        static expected<string, error> _stringify(const R& records, const options& o, F&& write);

        csv() = delete;
    };

    namespace detail {
        // The options a reader and a writer take alike: a separator and a
        // comment character that can be told from the rest of a text
        SGCL_INLINE_HOT void csv_check(const csv::options& o) {
            char s = o.separator;
            if (s == '"' || s == '\r' || s == '\n' || s == 0 || uint8_t(s) >= 0x80) {
                throw invalid_argument("sgcl::encoding::csv: the separator is a quote, a line ending, NUL or not ASCII");
            }
            if (o.comment == s || o.comment == '"' || o.comment == '\r' || o.comment == '\n' || uint8_t(o.comment) >= 0x80) {
                throw invalid_argument("sgcl::encoding::csv: the comment character is the separator, a quote, a line ending or not ASCII");
            }
        }

        // The names of a header's columns, shared by its rows; the names'
        // vector's buffer taken over, the names dying with it: a slice
        // header() gave outlives the header and the reader
        // (detail::VectorRelease, DESIGN 1069)
        struct CsvHeader {
            slice<const string> names;
            sgcl::map<string, uint32_t> index;
        };
    }

    // A record: its fields as text, their places in the input, and the
    // header's names when the reader read one. The fields are slices of
    // one string of the row's own, so a row kept is valid on its own,
    // after the reader has gone on.
    class csv::row {
    public:
        row() noexcept = default;

        SGCL_INLINE_HOT size_t size() const noexcept {
            return (_text.size() - _text_size) / (2 * sizeof(uint32_t));
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return size() == 0;
        }

        // The field; index < size(), as a vector's operator[] asks (a debug
        // build asserts it); at() is the form that checks and throws
        SGCL_INLINE_HOT string_slice operator[](size_t index) const noexcept {
            assert(index < size() && "csv::row: the index past the fields; at() checks");
            uint32_t from = index ? _meta((index - 1) * 2) : 0;
            uint32_t to = _meta(index * 2);
            // rules-lint: ok E5: index < size() is the caller's, asserted as vector's operator[]; within it the reader's places lie in the text
            return _text.as_slice(from, to - from);
        }

        // The field, or out_of_range past the fields
        SGCL_INLINE_HOT string_slice at(size_t index) const {
            if (index >= size()) {
                throw out_of_range("sgcl::encoding::csv::row::at");
            }
            return (*this)[index];
        }

        // The field of the header's column; nullopt when there is no such
        // column (or no header) or the row is shorter
        SGCL_INLINE_HOT optional<string_slice> operator[](string_view column) const noexcept {
            if (!_header) {
                return nullopt;
            }
            auto it = _header->index.find(column);
            if (it == _header->index.end() || it->second >= size()) {
                return nullopt;
            }
            return (*this)[it->second];
        }

        // No column of a null pointer, which a view takes (C++20): a
        // column's name is text (a literal 0 is the index)
        template<class N>
        requires std::same_as<N, std::nullptr_t>
        optional<string_slice> operator[](N) const = delete;

        // The field of the column as a string of its own (a copy of the
        // slice operator[] gives, which shares the row's string), or
        // fallback when there is no such column or the row is shorter:
        // row.get("city", "?")
        SGCL_INLINE_HOT string get(string_view column, const string& fallback) const noexcept {
            auto f = (*this)[column];
            return f ? string(*f) : fallback;
        }
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        string get(std::same_as<std::nullptr_t> auto, const string&) const = delete;

        // The line the record starts on (a quoted field may span several)
        SGCL_INLINE_HOT uint32_t line() const noexcept {
            return size() == 0 ? 0 : _line;
        }

        // The line and the column (in code points) where the field starts
        // (Go's FieldPos). The line is the record's and the line breaks of
        // the fields before it (a quoted field's, each one '\n' of its text),
        // kept for each field only in a row that has any; O(1)
        SGCL_API pair<uint32_t, uint32_t> position(size_t index) const noexcept;

        // The fields in order: for (auto field : r)
        class iterator {
        public:
            using value_type = string_slice;
            using difference_type = ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            iterator() noexcept = default;

            SGCL_INLINE_HOT string_slice operator*() const noexcept {
                return (*_row)[_i];
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                ++_i;
                return *this;
            }

            SGCL_INLINE_HOT iterator operator++(int) noexcept {
                auto t = *this;
                ++_i;
                return t;
            }

            SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a._i == b._i;
            }

        private:
            friend class row;

            SGCL_INLINE_HOT iterator(const row* r, size_t i) noexcept
            : _row(r), _i(i) {
            }

            const row* _row = nullptr;
            size_t _i = 0;
        };

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(this, 0);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(this, size());
        }

    private:
        friend class detail::CsvReaderState;

        // The k-th number of the places, which follow the fields in
        // _text: for each field its end in _text and its column (its line
        // the record's and the line breaks before it: position(); in a row
        // with line breaks their counts lie between the fields and these).
        // Read a byte at a time, since nothing aligns them.
        SGCL_INLINE_HOT uint32_t _meta(size_t k) const noexcept {
            uint32_t v;
            std::memcpy(&v, _text.data() + _text_size + k * sizeof(uint32_t), sizeof v);
            return v;
        }

        // The fields one after another, and after them their places: one
        // managed object for the whole row. The places were a vector of
        // their own, a second managed object for every row (the audit of
        // 2026-09-26); in plain memory they were a malloc and a free per
        // row, which made a read of ten kilobytes 14 per cent slower.
        string _text;
        uint32_t _text_size = 0;     // where the places begin (the fields end there, or the line breaks before each)
        uint32_t _line = 0;          // the line the record starts on
        tracked_ptr<const detail::CsvHeader> _header;
    };

    namespace detail {
        // A byte of white space that trim_leading_space drops at a field's
        // start, as Go's unicode.IsSpace: the ASCII ones here, the others
        // (U+0085, U+00A0, U+1680, U+2000...) by their UTF-8 below
        SGCL_INLINE_HOT bool csv_ascii_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\v' || c == '\f';
        }

        // The length of a Unicode space other than ASCII's at p, 0 when
        // there is none, -1 when the data ends inside one that may be
        SGCL_API int csv_unicode_space(const char* p, const char* end) noexcept;

        // The code points of [p, end): the bytes that do not continue a
        // UTF-8 sequence, eight at a time
        SGCL_API uint32_t code_points(const char* p, const char* end) noexcept;
    }

    namespace detail {
        // The records of csv::parse<T> and csv::load<T>, each made where it
        // stays: a T default-made at the end of the vector<T> at `out`, read
        // into, and taken back when its record fails (csv_sink<T>, below)
        struct CsvSink {
            void* (*emplace)(void* out);
            void (*drop)(void* out);
            void* out;
            const ValueOps* type;
            CallView view;
        };

        struct BlockReport;   // element_block.h: a holder's blocks as its tests read them

        // What the typed reads of csv::reader (templates, in this header)
        // ask of its state (src/encoding/csv_state.h), which they cannot
        // see: the header, the steps to a record without input, the refill,
        // and the record read into a value. The plain forms and the parses
        // run whole in the library; the task's form steps here and awaits
        // the stream between the steps
        struct CsvReaderAccess {
            // The state's working blocks into a report: 2 counted (the
            // record's text and its fields' ends) in a handle's state, 0 on
            // a synchronous parse's stack
            SGCL_API static void report(const CsvReaderState& s, BlockReport& r) noexcept;

            enum class Typed : uint8_t {
                ready,   // a record is read: typed() makes the value of it
                more,    // the block ends first: room(), the stream's read, received()
                stop     // the end of the input, or an error
            };

            // read<T>(): the header when none was read, the steps and the
            // refills to the next record; false at the end or an error
            SGCL_API static bool record(CsvReaderState& s);

            // No header yet: the first record is taken for it
            SGCL_API static bool needs_header(const CsvReaderState& s) noexcept;

            SGCL_API static async::task<optional<csv::row>> async_header(const tracked_ptr<CsvReaderState>& s);

            SGCL_API static Typed step(CsvReaderState& s) noexcept;

            SGCL_API static slice<byte> room(CsvReaderState& s) noexcept;

            SGCL_API static void received(CsvReaderState& s, const expected<size_t, io::error>& r) noexcept;

            SGCL_API static const io::reader& source(const CsvReaderState& s) noexcept;

            // The record just read as the value at `value`, of the type
            // `type`; false at a failure, which the reader keeps
            SGCL_API static bool typed(CsvReaderState& s, void* value, const ValueOps* type, CallView view);

            // csv::parse<T> and csv::load<T>: a reader's state on the stack
            // (no handle made), each record made into the sink; the error
            // that stopped it, if any
            SGCL_API static optional<csv::error> parse_typed(string_view text, const csv::options& o, const CsvSink& sink);

            SGCL_API static optional<csv::error> parse_typed(const io::reader& in, const csv::options& o, const CsvSink& sink);
        };
    }

    // CSV read a record at a time from a text or a stream. A record ends
    // at a line ending ('\n', or "\r\n", whose '\r' is dropped); a field
    // in quotes may hold the separator, "" for a quote, and line endings
    // (a "\r\n" inside is read as '\n', as Go reads it). An empty line is
    // skipped, and with options.comment a line starting with it. The
    // first mistake stops the reader: next() returns nullopt, and
    // last_error() says what and where — a quote in an unquoted field, a
    // character after a closing quote, a quoted field not closed, a record
    // of another length than the first — with its line and column (in
    // code points). A record cut by the end of a block goes on where it
    // stopped: its fields gathered so far are kept, nothing is read twice.
    //
    // Each method reads on the thread that calls it; a task uses the
    // async_ forms: `co_await r.async_next()`.
    //
    // A handle of one word (DESIGN 866, 870): the position, the block, the
    // header and the error are a state in managed memory, and a copy is the
    // same reader (a read through one advances every copy); a reader moved
    // from is the same reader too. A task's form writes the state, never
    // the handle, so `r.async_next().wait()` is right wherever r lies. A
    // reader made by its default constructor is empty: operator bool is
    // false, == compares, every other operation throws std::logic_error.
    class csv::reader {
    public:
        using families = sgcl::families<encoding::family::token_reader>;

        reader() noexcept = default;

        SGCL_API explicit reader(const string& text) noexcept;

        // std::invalid_argument for options a reader refuses
        SGCL_API reader(const string& text, const options& o);

        // std::invalid_argument for an empty in
        SGCL_API explicit reader(const io::reader& in);

        SGCL_API reader(const io::reader& in, const options& o);

        // The next record, which becomes the header: its fields are the
        // names of the columns, which the rows after it are asked by
        // (row[name]) and read<T> fills its fields by
        SGCL_API optional<row> read_header() const;

        // The next record; nullopt at the end of the input or at an error
        SGCL_API optional<row> next() const;

        // The records to the end, in a range-for: for (auto r : reader.rows())
        SGCL_API generator<row> rows() const;

        // The next record as a T: the fields of T by the header's column
        // names (the first record is taken for the header when
        // read_header was not called); a field whose column is not there
        // keeps its value (required(): missing_field), a column no field
        // has is skipped. The fields are what one text holds — a number,
        // a boolean, a string, an enum with names, a type with to_text,
        // an optional of one (an empty field is nullopt).
        template<class T>
        optional<T> read() const;

        // In a task: `co_await r.async_next()`
        SGCL_API async::task<optional<row>> async_next() const;

        SGCL_API async::task<optional<row>> async_read_header() const;

        template<class T>
        async::task<optional<T>> async_read() const;

        // The next record as a T through a mapper: its writable entries by
        // the header's column names, through their setters
        template<class T>
        optional<T> read(const mapper<T>& m) const;

        template<class T>
        async::task<optional<T>> async_read(mapper<T> m) const;

        SGCL_API const optional<error>& last_error() const;

        // The header read, empty when none was
        SGCL_API slice<const string> header() const;

        // The line the reader is at: after a record, the line after it.
        // Empty lines and comments before the next record are counted as
        // that record is read, so this is not always the line it starts on
        // (row::line() is)
        SGCL_API uint32_t line() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        SGCL_INLINE_HOT friend bool operator==(const reader& a, const reader& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<detail::CsvReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::CsvReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::CsvReaderState>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or std::logic_error for an empty reader
        SGCL_INLINE_HOT const tracked_ptr<detail::CsvReaderState>& _held() const {
            return io::detail::held(_s, "encoding::csv::reader");
        }

        template<class T>
        optional<T> _read(detail::CallView view) const;

        // The task of a typed read: over the state's word, never the
        // handle, which may be gone before the task ends; m the mapper the
        // task keeps, or nullptr
        template<class T, class M>
        static async::task<optional<T>> _co_read(tracked_ptr<detail::CsvReaderState> s, M m);

        tracked_ptr<detail::CsvReaderState> _s;
    };

    namespace detail {
        // What csv::writer's inline writes touch: the text gathered, the
        // options, the record being written and the first mistake. The base
        // of the writer's state, whose rest — the stream and the stage of a
        // task's write — is the library's (src/encoding/csv_state.h); the
        // handle's word holds the state at this base, so that a record of
        // the program's type is written inline, as it was
        struct CsvWriterCore {
            csv::options options;
            // the text gathered: counted plain memory (CharBuffer; RULES
            // 3.6 e, DESIGN 1418), so that a writer let go of brings its
            // cycle with what it gathered; a flush gives back the room past
            // an io block (8 KiB), a failed write all of it
            // (EncodingCountedHolders.ACsvWritersTextIsCounted,
            // ACsvWriterLetGoOfFlushedKeepsAnIoBlock)
            CharBuffer text;
            optional<io::error> error;
            bool crlf = false;
            bool header_written = false;
            size_t fields = 0;          // written of the record so far
            size_t record_start = 0;    // where its text begins

            SGCL_INLINE_HOT explicit CsvWriterCore(const csv::options& o) noexcept
            : options(o) {
            }

            SGCL_API bool needs_quotes(std::string_view f) const noexcept;

            SGCL_API void field(std::string_view f, bool first) noexcept;

            // A record of one empty field is written "" and not as an empty
            // line, which every reader (Go's too) passes over: the record
            // would be lost between the writing and the reading. Go writes the
            // empty line; RFC 4180 allows the quotes, and Python writes them
            SGCL_INLINE_HOT void end_record() noexcept {
                if (fields == 1 && text.size() == record_start) {
                    text += "\"\"";
                }
                fields = 0;
                text += crlf ? "\r\n" : "\n";
            }
        };
    }

    // CSV written a record at a time: the fields quoted where they must be
    // (they hold the separator, a quote, a line ending, or start with a
    // space; a field `\.` too, as Go quotes it for Postgres; a record of
    // one empty field, which Go writes as an empty line), a quote
    // doubled, each record ended with '\n' (use_crlf: "\r\n", which RFC 4180
    // wants). The text gathers in the writer, flush() hands it to the
    // stream. A record written as a type of the program (core/field_list.h) writes
    // the header of its field names first.
    //
    // A handle of one word (DESIGN 866, 870): the text, the stream and the
    // error are a state in managed memory, a copy is the same writer (what
    // one writes, every copy flushes), a writer moved from is the same
    // writer, and `w.async_flush().wait()` is right wherever w lies. A
    // writer made by its default constructor is empty: operator bool is
    // false, == compares, every other operation throws std::logic_error.
    class csv::writer {
    public:
        using families = sgcl::families<encoding::family::token_writer>;

        writer() noexcept = default;

        // std::invalid_argument for an empty out, or options a writer refuses
        SGCL_API explicit writer(const io::writer& out);

        SGCL_API writer(const io::writer& out, const options& o);

        SGCL_INLINE_HOT const writer& use_crlf() const {
            _core().crlf = true;
            return *this;
        }

        SGCL_API const writer& write(std::initializer_list<string> fields) const;

        SGCL_API const writer& write(const row& r) const;

        // Any range of texts (string, slice, std::string, const char*)
        template<class R>
        requires std::ranges::input_range<const R&> && (std::is_convertible_v<std::ranges::range_reference_t<const R&>, std::string_view> || std::is_convertible_v<std::ranges::range_reference_t<const R&>, string> || std::is_same_v<std::remove_cvref_t<std::ranges::range_reference_t<const R&>>, string_slice>)
        const writer& write(const R& fields) const {
            detail::CsvWriterCore& c = _core();
            if (c.error) {
                return *this;
            }
            bool first = true;
            for (auto&& f : fields) {
                if constexpr (std::is_same_v<std::remove_cvref_t<decltype(f)>, string> || std::is_same_v<std::remove_cvref_t<decltype(f)>, string_slice>) {
                    c.field(f.as_string_view(), first);
                } else {
                    c.field(std::string_view(f), first);
                }
                first = false;
            }
            c.end_record();
            return *this;
        }

        // A record of a type of the program: its fields as the columns, the
        // header of their names written before the first
        template<class T>
        requires detail::HasDescribe<T> || detail::HasFreeDescribe<T>
        const writer& write(const T& record) const;

        // A record through a view of its type: the view's readable entries
        // as the columns, the header of their names before the first
        template<class T>
        const writer& write(const T& record, const mapper_view<T>& view) const;

        // The text so far to the stream; the first mistake (a field of a
        // kind CSV has no text for) or the stream's failure
        SGCL_API expected<void, io::error> flush() const;

        SGCL_API async::task<expected<void, io::error>> async_flush() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct sgcl::detail::HandleWord;
        friend class csv;   // stringify: the text taken as it is, never written to a stream

        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::CsvWriterCore>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::CsvWriterCore>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::CsvWriterCore>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or std::logic_error for an empty writer: one plain
        // load of the handle's own word and its test, all a write pays for
        // the handle (held() and the dereference were two atomic loads of
        // the word, which the compiler keeps apart; DESIGN 870)
        SGCL_INLINE_HOT detail::CsvWriterCore& _core() const {
            auto* core = sgcl::detail::load_plain(_s);
            if (!core) [[unlikely]] {
                io::detail::used_empty("encoding::csv::writer");
            }
            return *core;
        }

        tracked_ptr<detail::CsvWriterCore> _s;
    };

    // --- records as types ---

    namespace detail {
        // The text of a field for a CSV field (core's text rules: a number's
        // shortest digits, NaN, +Inf, -Inf, an enum's name...), or false
        // when CSV has none for its kind (a container, a record without a
        // value form): unsupported_value
        SGCL_INLINE_HOT bool csv_field_text(const void* p, const ValueOps* ops, const MapperTable& t, const MapperEntry& f, std::string& out, const MapperTable* view) {
            return value_text(p, ops, &t, &f, out, false, view) == TextDone;
        }

        // A field set from a CSV field: 0 done, 1 not a value of the
        // field's type, 2 out of its range, 3 a kind CSV has no text for
        SGCL_INLINE_HOT int csv_set_field(void* p, const ValueOps* ops, const MapperTable& t, const MapperEntry& f, std::string_view text, const MapperTable* view) {
            return set_value_text(p, ops, &t, &f, text, view);
        }

        // The view a record's field of a record type is written by: its
        // entry's, else the call's when it is of that type
        SGCL_INLINE_HOT const MapperTable* csv_cell_view(const MapperTable& t, const MapperEntry& f, CallView call) noexcept {
            if (f.flags & Viewed) {
                return t.accessors[f.accessor - 1].view;
            }
            return call.table;
        }

        template<class T>
        struct CsvRecordWriter {
            static void write(CsvWriterCore& w, const T& record, CallView call = {}) {
                if (w.error) {
                    return;
                }
                field_list fields;
                const MapperTable* t = call.table;
                if (!t) {
                    t = value_ops<T>()->default_view ? value_ops<T>()->default_view(const_cast<T*>(std::addressof(record)), &fields) : nullptr;
                }
                if (!t) {
                    w.error = io::error(make_error_code(errc::unsupported_value), string("csv: " + no_view_message(value_ops<T>())));
                    w.text.clear_keeping(0);
                    return;
                }
                const MapperTable& list = *t;
                if (!w.header_written) {
                    w.header_written = true;
                    bool first = true;
                    for (auto& f : list) {
                        if (f.flags & NoGet) {
                            continue;
                        }
                        w.field(f.name, first);
                        first = false;
                    }
                    w.end_record();
                }
                std::string text;
                bool first = true;
                for (auto& f : list) {
                    if (f.flags & NoGet) {
                        continue;
                    }
                    bool ok = false;
                    const MapperTable* view = csv_cell_view(list, f, call);
                    auto emit = [&](const void* v, const ValueOps* o) -> bool {
                        ok = csv_field_text(v, o, list, f, text, view);
                        return ok;
                    };
                    emit_entry(list, f, std::addressof(record), emit);
                    if (!ok) {
                        w.error = io::error(make_error_code(errc::unsupported_value), string("csv: /" + std::string(f.name) + ": a value CSV has no text for"));
                        w.text.clear_keeping(0);   // never written now: let go
                        return;
                    }
                    w.field(text, first);
                    first = false;
                }
                w.end_record();
            }
        };
    }

    template<class T>
    requires detail::HasDescribe<T> || detail::HasFreeDescribe<T>
    SGCL_INLINE_HOT const csv::writer& csv::writer::write(const T& record) const {
        detail::CsvRecordWriter<T>::write(_core(), record);
        return *this;
    }

    template<class T>
    SGCL_INLINE_HOT const csv::writer& csv::writer::write(const T& record, const mapper_view<T>& view) const {
        detail::CsvRecordWriter<T>::write(_core(), record, detail::MapperAccess::call(view));
        return *this;
    }

    namespace detail {
        template<class T>
        void* csv_emplace(void* out) {
            return std::addressof(static_cast<vector<T>*>(out)->emplace_back());
        }

        template<class T>
        void csv_drop(void* out) {
            static_cast<vector<T>*>(out)->pop_back();
        }

        // The sink of a parse into out: its records values of T
        template<class T>
        SGCL_INLINE_HOT CsvSink csv_sink(vector<T>& out, CallView view) noexcept {
            static_assert(std::is_default_constructible_v<T>, "csv::parse<T>: T needs a default constructor");
            return CsvSink{&csv_emplace<T>, &csv_drop<T>, std::addressof(out), value_ops<T>(), view};
        }
    }

    template<class T>
    optional<T> csv::reader::_read(detail::CallView view) const {
        static_assert(std::is_default_constructible_v<T>, "csv::reader::read<T>: T needs a default constructor");
        auto& s = *_held();
        if (!detail::CsvReaderAccess::record(s)) {
            return nullopt;
        }
        optional<T> out(std::in_place);   // the record made where it is returned: no move of its strings
        if (!detail::CsvReaderAccess::typed(s, std::addressof(*out), detail::value_ops<T>(), view)) {
            return nullopt;
        }
        return out;
    }

    template<class T, class M>
    async::task<optional<T>> csv::reader::_co_read(tracked_ptr<detail::CsvReaderState> w, M m) {
        static_assert(std::is_default_constructible_v<T>, "csv::reader::read<T>: T needs a default constructor");
        using Access = detail::CsvReaderAccess;
        detail::CallView view;
        if constexpr (!std::is_same_v<M, std::nullptr_t>) {
            view = detail::MapperAccess::call(m);
        }
        auto& s = *w;   // w, in this frame, holds the state
        if (Access::needs_header(s)) {
            co_await Access::async_header(w);
            if (Access::needs_header(s)) {
                co_return nullopt;
            }
        }
        for (;;) {
            auto step = Access::step(s);
            if (step == Access::Typed::more) {
                auto room = Access::room(s);
                Access::received(s, co_await Access::source(s).async_read(room));
                continue;
            }
            if (step == Access::Typed::stop) {
                co_return nullopt;
            }
            break;
        }
        optional<T> out(std::in_place);
        if (!Access::typed(s, std::addressof(*out), detail::value_ops<T>(), view)) {
            co_return nullopt;
        }
        co_return out;
    }

    template<class T>
    SGCL_INLINE_HOT optional<T> csv::reader::read() const {
        return _read<T>({});
    }

    template<class T>
    SGCL_INLINE_HOT async::task<optional<T>> csv::reader::async_read() const {
        return _co_read<T>(_held(), nullptr);
    }

    template<class T>
    SGCL_INLINE_HOT optional<T> csv::reader::read(const mapper<T>& m) const {
        return _read<T>(detail::MapperAccess::call(m));
    }

    template<class T>
    SGCL_INLINE_HOT async::task<optional<T>> csv::reader::async_read(mapper<T> m) const {
        return _co_read<T>(_held(), std::move(m));
    }
}

// The files of csv: io's open and create under the reader and the writer
#include <sgcl/encoding/detail/files.h>

namespace sgcl::inline v1::encoding {
    template<class T>
    expected<vector<T>, csv::error> csv::load(string_view path) {
        return detail::with_file(string(path), [](const io::reader& in) -> expected<vector<T>, error> {
            vector<T> out;
            if (auto e = detail::CsvReaderAccess::parse_typed(in, options(), detail::csv_sink<T>(out, {}))) {
                return unexpected(std::move(*e));
            }
            return out;
        });
    }

    template<class T>
    async::task<expected<vector<T>, csv::error>> csv::async_load(string path) noexcept {
        co_return co_await async::spawn_blocking([path] { return csv::load<T>(path); });
    }

    template<class T>
    expected<vector<T>, csv::error> csv::load(string_view path, const mapper<T>& m) {
        return detail::with_file(string(path), [&m](const io::reader& in) -> expected<vector<T>, error> {
            vector<T> out;
            if (auto e = detail::CsvReaderAccess::parse_typed(in, options(), detail::csv_sink<T>(out, detail::MapperAccess::call(m)))) {
                return unexpected(std::move(*e));
            }
            return out;
        });
    }

    template<class T>
    async::task<expected<vector<T>, csv::error>> csv::async_load(string path, mapper<T> m) noexcept {
        co_return co_await async::spawn_blocking([path, m] { return csv::load(path, m); });
    }

    template<class R, class T>
    expected<void, csv::error> csv::save(const string& path, const R& records, const mapper_view<T>& view) {
        auto file = io::create(path);
        if (!file) {
            return unexpected(detail::file_error(file.error()));
        }
        expected<void, error> r;
        {
            csv::writer w{io::writer(*file)};
            for (const auto& record : records) {
                w.write(record, view);
            }
            if (auto f = w.flush(); !f) {
                r = unexpected(detail::file_error(f.error()));
            }
        }
        if (auto c = file->close(); r && !c) {
            r = unexpected(detail::file_error(c.error()));
        }
        if (!r) {
            (void)io::remove(path);
        }
        return r;
    }

    namespace detail {
        // A record the writer writes as a row of texts: what
        // writer::write(const R& fields) takes (its requires); every other
        // record is a value of the program, written by describe or a view
        template<class Rec>
        concept CsvTextRow = !std::is_same_v<Rec, csv::row> && std::ranges::input_range<const Rec&>
            && (std::is_convertible_v<std::ranges::range_reference_t<const Rec&>, std::string_view> || std::is_convertible_v<std::ranges::range_reference_t<const Rec&>, string> || std::is_same_v<std::remove_cvref_t<std::ranges::range_reference_t<const Rec&>>, string_slice>);

        // A row of texts a task keeps as it is: one that owns its texts
        // (strings, std::strings) and is not itself a view
        template<class Rec>
        concept CsvOwnedTextRow = CsvTextRow<Rec> && !ViewsOthers<Rec> && !IsSlice<Rec>
            && (std::is_same_v<std::remove_cvref_t<std::ranges::range_reference_t<const Rec&>>, string> || std::is_same_v<std::remove_cvref_t<std::ranges::range_reference_t<const Rec&>>, std::string>);

        // A record a task keeps as it is: a value of the program (with
        // describe, or written through a view), a row of a reader, a row
        // that owns its texts
        template<class Rec>
        concept CsvOwnedRecord = !CsvTextRow<Rec> || CsvOwnedTextRow<Rec>;

        template<class R>
        using CsvRecord = std::remove_cv_t<std::ranges::range_value_t<R>>;

        // A field of a row that views its text, as a string of its own
        template<class F>
        SGCL_INLINE_HOT string csv_owned_text(const F& f) {
            if constexpr (std::is_same_v<F, string> || std::is_same_v<F, string_slice> || std::is_same_v<F, std::string>) {
                return string(f);
            } else {
                return string(std::string_view(f));
            }
        }

        // The save on the pool, of records owned already
        template<class R>
        async::task<expected<void, csv::error>> csv_save_task(string path, R records) noexcept(std::is_nothrow_move_constructible_v<R>) {
            co_return co_await async::spawn_blocking([path = std::move(path), records = std::move(records)] { return csv::save(path, records); });
        }

        template<class R, class T>
        async::task<expected<void, csv::error>> csv_save_task(string path, R records, mapper_view<T> view) noexcept(std::is_nothrow_move_constructible_v<R>) {
            co_return co_await async::spawn_blocking([path = std::move(path), records = std::move(records), view = std::move(view)] { return csv::save(path, records, view); });
        }
    }

    template<class R>
    consteval bool csv::_nothrow_task_records() noexcept {
        if constexpr (detail::CsvOwnedRecord<detail::CsvRecord<R>>) {
            return detail::nothrow_task_range<R>();
        } else {
            // strings made of texts (a refused allocation ends the program)
            // out of contiguous memory: no adaptor's function run
            return std::ranges::contiguous_range<R> && std::ranges::contiguous_range<detail::CsvRecord<R>>;
        }
    }

    template<class R>
    auto csv::_task_records(R& records) noexcept(_nothrow_task_records<R>()) {
        if constexpr (detail::CsvOwnedRecord<detail::CsvRecord<R>>) {
            return detail::task_range(records);
        } else {
            auto texts = [](const auto& rec) {
                return vector<string>(from_range, rec | std::views::transform([](const auto& f) { return detail::csv_owned_text(f); }));
            };
            return vector<vector<string>>(from_range, std::as_const(records) | std::views::transform(texts));
        }
    }

    // The view's records are values of T, never rows of texts (DESIGN 677)
    template<class R, class T>
    async::task<expected<void, csv::error>> csv::async_save(string path, R records, mapper_view<T> view) noexcept(detail::nothrow_task_range<R>()) {
        return detail::csv_save_task(std::move(path), detail::task_range(records), std::move(view));
    }

    template<class R>
    expected<void, csv::error> csv::save(const string& path, const R& records) {
        auto file = io::create(path);
        if (!file) {
            return unexpected(detail::file_error(file.error()));
        }
        expected<void, error> r;
        {
            csv::writer w{io::writer(*file)};
            for (const auto& record : records) {
                w.write(record);
            }
            if (auto f = w.flush(); !f) {
                r = unexpected(detail::file_error(f.error()));
            }
        }
        if (auto c = file->close(); r && !c) {
            r = unexpected(detail::file_error(c.error()));
        }
        if (!r) {
            (void)io::remove(path);
        }
        return r;
    }

    template<class R>
    async::task<expected<void, csv::error>> csv::async_save(string path, R records) noexcept(_nothrow_task_records<R>()) {
        return detail::csv_save_task(std::move(path), _task_records(records));
    }

    template<class T>
    SGCL_INLINE_HOT expected<vector<T>, csv::error> csv::parse(string_view text) {
        return parse<T>(text, options());
    }

    template<class T>
    expected<vector<T>, csv::error> csv::parse(string_view text, const options& o) {
        vector<T> out;
        if (auto e = detail::CsvReaderAccess::parse_typed(text, o, detail::csv_sink<T>(out, {}))) {
            return unexpected(std::move(*e));
        }
        return out;
    }

    template<class T>
    SGCL_INLINE_HOT expected<vector<T>, csv::error> csv::parse(string_view text, const mapper<T>& m) {
        return parse(text, m, options());
    }

    template<class T>
    expected<vector<T>, csv::error> csv::parse(string_view text, const mapper<T>& m, const options& o) {
        vector<T> out;
        if (auto e = detail::CsvReaderAccess::parse_typed(text, o, detail::csv_sink<T>(out, detail::MapperAccess::call(m)))) {
            return unexpected(std::move(*e));
        }
        return out;
    }

    template<class R>
    SGCL_INLINE_HOT expected<string, csv::error> csv::stringify(const R& records) {
        return stringify(records, options());
    }

    template<class R, class T>
    SGCL_INLINE_HOT expected<string, csv::error> csv::stringify(const R& records, const mapper_view<T>& view) {
        return stringify(records, view, options());
    }

    // The writer over no stream: its text taken whole, never flushed. A
    // mistake is an io::error of the encoding's category whose operation
    // reads "csv: /name: words": the path and the words of an error
    // without a place, as json's stringify gives one
    template<class R>
    expected<string, csv::error> csv::stringify(const R& records, const options& o) {
        return _stringify(records, o, [](const csv::writer& w, const auto& record) { w.write(record); });
    }

    template<class R, class T>
    expected<string, csv::error> csv::stringify(const R& records, const mapper_view<T>& view, const options& o) {
        return _stringify(records, o, [&view](const csv::writer& w, const auto& record) { w.write(record, view); });
    }

    template<class R, class F>
    expected<string, csv::error> csv::_stringify(const R& records, const options& o, F&& write) {
        const csv::writer w(io::writer(io::discard), o);   // never written to: the text is taken as it is (an empty writer is refused, DESIGN 782)
        detail::CsvWriterCore& c = w._core();
        for (const auto& record : records) {
            write(w, record);
            if (c.error) {
                c.text.clear_keeping(0);   // the text given back now, not with the state at its sweep
                std::string_view op = c.error->op().as_string_view();
                if (op.starts_with("csv: ")) {
                    op.remove_prefix(5);
                }
                size_t colon = op.find(": ");
                error e(errc(c.error->code().value()), 0, string(colon == op.npos ? op : op.substr(colon + 2)));
                if (colon != op.npos) {
                    e.set_path(string(op.substr(0, colon)));
                }
                return unexpected(std::move(detail::ErrorAccess::without_place(e)));
            }
            if (c.text.size() > string::max_size()) {
                throw length_error("sgcl::encoding::csv::stringify");
            }
        }
        string text(c.text.view());
        c.text.clear_keeping(0);   // copied: its block given back now, not with the state at its sweep (DESIGN 879)
        return text;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::csv::reader) == 8);
    static_assert(alignof(sgcl::encoding::csv::reader) == 8);
    static_assert(sizeof(sgcl::encoding::csv::row) == 24);
    static_assert(alignof(sgcl::encoding::csv::row) == 8);
    static_assert(sizeof(sgcl::encoding::csv::writer) == 8);
    static_assert(alignof(sgcl::encoding::csv::writer) == 8);
    static_assert(sizeof(sgcl::encoding::detail::CsvWriterCore) == 104);
    static_assert(alignof(sgcl::encoding::detail::CsvWriterCore) == 8);
    static_assert(offsetof(sgcl::encoding::detail::CsvWriterCore, options) == 0);
    static_assert(offsetof(sgcl::encoding::detail::CsvWriterCore, text) == 16);
    static_assert(offsetof(sgcl::encoding::detail::CsvWriterCore, error) == 40);
    static_assert(offsetof(sgcl::encoding::detail::CsvWriterCore, crlf) == 80);
    static_assert(offsetof(sgcl::encoding::detail::CsvWriterCore, header_written) == 81);
    static_assert(offsetof(sgcl::encoding::detail::CsvWriterCore, fields) == 88);
    static_assert(offsetof(sgcl::encoding::detail::CsvWriterCore, record_start) == 96);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
