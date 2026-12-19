//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of csv::reader, a
// handle of one word over it (DESIGN 866, 870); csv::parse keeps a state
// on its stack
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/text_buffer.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding {
    namespace detail {
        // What read<T> keeps from record to record: the list of a type
        // described object by object (describe(field_list&), whose inline
        // lists make it 2 KB) and the column of each field of the type read
        // last. Made at a reader's first read<T>, so that a reader of rows
        // carries none of it: the state a handle makes stays small
        struct CsvTypedColumns {
            field_list fields;
            const ValueOps* of = nullptr;
            const MapperTable* table = nullptr;
            // plain: a column a field of the type, never the input's (the
            // first 16 inline, past them a block of 4 B a field); a managed
            // vector here put a tracked word in the object, which made it
            // zeroed and scanned: csv::reader::read<T> on a one-record text
            // 868 -> 836 ns, the process's CPU 1085 -> 1050 ns (DESIGN 879)
            detail::SmallList<uint32_t, 16> columns;
        };

        class CsvReaderState final {
        public:
            using row = csv::row;
            using options = csv::options;
            using error = csv::error;

            SGCL_INLINE_HOT explicit CsvReaderState(const string& text) noexcept
            : CsvReaderState(text, options()) {
            }

            SGCL_INLINE_HOT CsvReaderState(const string& text, const options& o)
            : _text(text), _options(o), _eof(true) {
                _check(o);
                _owner = text.as_slice().owner();
                _d = text.data();
                _n = text.size();
            }

            // A text read where it lies, held by the caller for the state's
            // whole life: csv::parse's state on its stack, never a reader's
            // (a view kept in a managed state would outlive it)
            struct Viewed {};
            static constexpr Viewed viewed{};

            SGCL_INLINE_HOT CsvReaderState(Viewed, std::string_view text, const options& o)
            : _options(o), _eof(true) {
                _check(o);
                _d = text.data() ? text.data() : "";   // an empty view may have no address
                _n = text.size();
            }

            SGCL_INLINE_HOT explicit CsvReaderState(const io::reader& in)
            : CsvReaderState(in, options()) {
            }

            SGCL_INLINE_HOT CsvReaderState(const io::reader& in, const options& o)
            : _in(io::detail::kept(in, "encoding::csv::reader", "reader")), _options(o), _stream(true) {
                _check(o);
            }

            CsvReaderState(const CsvReaderState&) = delete;
            CsvReaderState& operator=(const CsvReaderState&) = delete;

            // The record's working blocks (its text, its fields' ends) in
            // counted plain memory from here on: a state the collector
            // destroys — a handle's, made with make_tracked — before the
            // first record (DESIGN 1418). A state a synchronous parse keeps
            // on its stack keeps them on the ordinary allocator (RULES 3.6 d)
            SGCL_INLINE_HOT void make_counted() noexcept {
                _text_out.make_counted();
                _meta.make_counted();
            }

            // The next record, which becomes the header: its fields are the
            // names of the columns, which the rows after it are asked by
            // (row[name]) and read<T> fills its fields by
            SGCL_INLINE_HOT optional<row> read_header() {
                auto r = next();
                _take_header(r);
                return r;
            }

            // The next record; nullopt at the end of the input or at an error
            optional<row> next();

            // The tasks of csv::reader's async_ forms: `keep` holds the state
            // for the task (a handle's; null for a state in the caller's frame)
            async::task<optional<row>> co_next(tracked_ptr<CsvReaderState> keep) noexcept;

            async::task<optional<row>> co_read_header(tracked_ptr<CsvReaderState> keep) noexcept;

            SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
                return _error;
            }

            // The header read, empty when none was
            SGCL_INLINE_HOT slice<const string> header() const noexcept {
                if (!_header) {
                    return {};
                }
                return _header->names;   // the buffer's: the names live as long as the slice
            }

            // The line the reader is at: after a record, the line after it.
            // Empty lines and comments before the next record are counted as
            // that record is read, so this is not always the line it starts on
            // (row::line() is)
            SGCL_INLINE_HOT uint32_t line() const noexcept {
                return _line;
            }

        public:
            enum class Step : uint8_t {
                record,
                more,
                end,
                failed
            };

            enum class State : uint8_t {
                line_start,     // a record's first byte: a comment, an empty line, or a field
                field_start,    // a field's first byte (after the separator)
                unquoted,
                quoted,
                quote,          // a quote in a quoted field: "" or its end
                after_cr,       // a '\r' outside quotes: a line ending when '\n' follows
                quoted_cr,      // a '\r' inside quotes
                comment         // a comment line, to its end
            };

            SGCL_INLINE_HOT static void _check(const options& o) {
                csv_check(o);
            }

            void _take_header(const optional<row>& r) noexcept;

            // --- the record, a byte at a time through the states, the runs of
            // plain bytes found by the search of text_scan.h ---

            SGCL_INLINE_HOT void _begin_field() noexcept {
                _field_column = _column;
            }

            // A field's end and its column; its line is the record's and the
            // line breaks of the fields before it (_place)
            SGCL_INLINE_HOT void _end_field() noexcept {
                _meta.push_back(uint32_t(_text_out.size()));
                _meta.push_back(_field_column);
            }

            // The line and the column of the record's field c
            pair<uint32_t, uint32_t> _place(size_t c) const noexcept;

            // consumes [_pos, q) of the data, counting the columns
            SGCL_INLINE_HOT void _advance(size_t q) noexcept {
                if (q != _pos) {
                    _ended_line = false;
                }
                _column += code_points(_d + _pos, _d + q);
                _pos = q;
            }

            // A line ending consumed: the column past it kept, for the place
            // of a quoted field the input ends in
            SGCL_INLINE_HOT void _newline() noexcept {
                _last_line_end = _column;
                ++_line;
                _column = 1;
                _ended_line = true;
            }

            // The error at the byte the reader is at, or `back` bytes before
            // it on the same line
            Step _fail(errc code, std::string detail, uint32_t back = 0) noexcept;

            Step _step() noexcept;

            // The end of the input: the record it cuts ends there, a quoted
            // field is not closed
            Step _at_end() noexcept;

            // The record read has the count of fields the first one had
            bool _counted() noexcept;

            // A record of a stream within options.max_record_size: checked for
            // every record, also one that came whole in one block (_room checks
            // the part gathered when it asks for more, to bound the memory)
            SGCL_INLINE_HOT bool _bounded() noexcept {
                if (_stream && _held() > _options.max_record_size) {
                    _error = _too_long();
                    _error->set_position(_record_line, 1);
                    return false;
                }
                return true;
            }

            // The record gathered as options.max_record_size weighs it: its
            // fields' text and 12 bytes a field (the place it is held in is 8,
            // its end and its column), so that a stream of separators, empty
            // fields, is bounded too
            SGCL_INLINE_HOT size_t _held() const noexcept {
                return _text_out.size() + _meta.size() / 2 * 12;
            }

            error _too_long() const noexcept {
                return error(errc::out_of_range, _base + _pos, string("a record longer than options.max_record_size (" + std::to_string(_options.max_record_size) + " bytes)"));
            }

            // A record whose fields' ends fit the 32 bits a row and a typed read
            // keep them in: one of 4 GiB or more (a text in memory, which
            // max_record_size does not bound) refused, its ends cut to 32 bits
            // never used
            SGCL_INLINE_HOT bool _fits() noexcept {
                if (_held() > UINT32_MAX) [[unlikely]] {
                    _error = error(errc::out_of_range, _base + _pos, string("a record of 4 GiB or more"));
                    _error->set_position(_record_line, 1);
                    return false;
                }
                return true;
            }

            optional<row> _result(Step s);

            // The reader's work ended (its input read out, or its error):
            // the record's working blocks given back (RULES 3.6 e)
            SGCL_INLINE_HOT void _let_go_room() noexcept {
                _text_out.clear_keeping(0);
                _meta.clear_keeping(0);
            }

            // --- the input ---

            slice<byte> _room() noexcept;

            void _received(const expected<size_t, io::error>& r) noexcept;

            SGCL_INLINE_HOT void _refresh() noexcept {
                _owner = _block.owner();
                _d = _block.data();
                _n = _block.size();
                _scan_at = NoScan;
            }

            // The first separator, quote or line ending at or after _pos (an
            // unquoted field's end), from the mask of the 64 bytes at _scan_at
            // while _pos is in them (csv.cpp)
            const char* _next_stop(char sep) noexcept;

            // _advance(q) for a q the mask of _scan_at found: the columns from
            // its bits when [_pos, q) lies in that block
            void _advance_scanned(size_t q) noexcept;

            // A record as a value at `value` of the type `type` (read<T>), from
            // the fields of the record just read (no row is made): the columns
            // of the type's fields found once for the type and kept. A failure
            // is the reader's error, its work ended: the record's room given
            // back (RULES 3.6 e)
            bool _typed(void* value, const ValueOps* type, CallView view);
            bool _typed_into(void* value, const ValueOps* type, CallView view);

            string _text;
            io::reader _in;
            TextBuffer _block;
            tracked_ptr<const void> _owner;
            const char* _d = nullptr;
            size_t _n = 0;
            size_t _pos = 0;
            uint64_t _base = 0;
            // the separators, quotes and line endings of the 64 bytes of _d from
            // _scan_at, one bit a byte, and the bytes there that continue a
            // UTF-8 sequence: the fields of a block are found, and their
            // columns counted, from one pass over it, not a search and a count
            // each (NoScan: none held)
            static constexpr size_t NoScan = SIZE_MAX;
            size_t _scan_at = NoScan;
            uint64_t _scan_mask = 0;
            uint64_t _scan_continuations = 0;
            options _options;
            bool _eof = false;
            bool _stream = false;          // max_record_size holds: a stream's, not a text's in memory
            bool _past_bom = false;        // the input's first bytes looked at for a byte order mark
            // the record being read
            State _state = State::line_start;
            // the record's text, and a field's end and its column: in the
            // state's mode (make_counted), their room past BufferKeep (64
            // KiB) given back at the next record and all of it where the
            // work ends; at most max_record_size and 12 bytes a field for a
            // stream (_held), a text's record for a text in memory
            // (EncodingCountedHolders.ACsvReadersRecordIsCounted,
            // ACsvReaderReadToItsEndGivesItsRecordBack,
            // ACsvParseLeavesTheCountWhereItWas)
            ElementBlock<char> _text_out;
            ElementBlock<uint32_t> _meta;
            uint32_t _line = 1;
            uint32_t _column = 1;
            uint32_t _last_line_end = 1;   // the column past the last line ending
            bool _ended_line = false;      // nothing consumed since the last line ending
            uint32_t _record_line = 1;
            uint32_t _field_column = 1;
            size_t _fields = 0;
            tracked_ptr<const CsvHeader> _header;
            // read<T>: the column of each field of the type read last, and its
            // fields; null until the first. A parse's state on a stack points
            // _typed_on_stack at its own, beside it on the same stack (csv::parse<T>
            // and load<T> make nothing for it)
            tracked_ptr<CsvTypedColumns> _typed_columns;
            CsvTypedColumns* _typed_on_stack = nullptr;
            optional<error> _error;
        };
    }
}
