//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/detail/records.h>
#include <sgcl/office/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <ranges>
#include <type_traits>

// Apache Arrow's columnar format and its IPC: the stream format and the
// file format (Feather v2), record batches of columns viewed where their
// buffers lie, dictionaries, body compression (LZ4 frame, Zstandard)
namespace sgcl::inline v1::office {
    // A column's type as the format names it (Schema.fbs); its parameters in the field
    enum class arrow_type : uint8_t {
        null, boolean, int8, int16, int32, int64, uint8, uint16, uint32, uint64, float16, float32, float64,
        decimal128, decimal256, utf8, large_utf8, binary, large_binary, fixed_size_binary, utf8_view, binary_view,
        date32, date64, time32, time64, timestamp, duration, interval, list, large_list, fixed_size_list, list_view,
        struct_, map, dense_union, sparse_union, run_end_encoded, large_list_view
    };

    struct arrow_field {
        string name;
        arrow_type type = arrow_type::int64;
        bool nullable = true;
        int32_t precision = 0;          // decimal
        int32_t scale = 0;              // decimal
        int32_t byte_width = 0;         // fixed_size_binary
        int32_t list_size = 0;          // fixed_size_list
        string unit;                    // time32/64, timestamp, duration: "s", "ms", "us", "ns"; date64 "ms"; interval "year_month",
                                        // "day_time", "month_day_nano"
        string timezone;                // timestamp: "UTC", "Europe/Warsaw"; empty: a wall clock
        bool dictionary = false;        // dictionary-encoded: indices of index_type into a dictionary of the field's type
        arrow_type index_type = arrow_type::int32;
        bool keys_sorted = false;       // map
        vector<int32_t> type_ids;       // a union's branches' ids (empty: 0, 1, ...)
        vector<arrow_field> children;   // list, fixed_size_list, list_view: the item; struct: the fields; map: one struct of key
                                        // and value; union: the branches; run_end_encoded: run ends and values
        sorted_map<string, string> metadata;   // an extension type's name too (ARROW:extension:name)

        SGCL_API friend bool operator==(const arrow_field& a, const arrow_field& b) noexcept;
    };

    class record_batch;
    class arrow_column;

    namespace detail {
        struct ArrowAccess;

        // The value at i of offsets (int32, or int64 when large) into data
        SGCL_INLINE_HOT string_view arrow_value_at(const uint8_t* offsets, const char* data, bool large, uint64_t i) noexcept {
            int64_t a, b;
            if (large) {
                int64_t ab[2];
                std::memcpy(ab, offsets + i * 8, sizeof ab);
                a = ab[0];
                b = ab[1];
            } else {
                int32_t ab[2];
                std::memcpy(ab, offsets + i * 4, sizeof ab);
                a = ab[0];
                b = ab[1];
            }
            return string_view(data + a, size_t(b - a));
        }

        // arrow_texts' and arrow_binaries' iterator: a place in the view,
        // its value made when read (the view's [i], a view), so random
        // access by the C++20 concepts (an input iterator by C++17's, whose
        // reference is a real one). Valid while the view lives, as a
        // container's (a view's place, not a copy of its buffers: so the
        // loop reads as [i] does, its width's test outside it; copied
        // fields measured 2.7 times slower)
        template<class View, class Value>
        class ArrowValueIterator {
        public:
            using iterator_category = std::input_iterator_tag;
            using iterator_concept = std::random_access_iterator_tag;
            using value_type = Value;
            using difference_type = ptrdiff_t;
            using reference = Value;

            ArrowValueIterator() noexcept = default;

            SGCL_INLINE_HOT ArrowValueIterator(const View* v, uint64_t i) noexcept
            : _v(v), _i(i) {
            }

            SGCL_INLINE_HOT Value operator*() const noexcept {
                return (*_v)[_i];
            }

            SGCL_INLINE_HOT Value operator[](difference_type n) const noexcept {
                return (*_v)[uint64_t(int64_t(_i) + n)];
            }

            SGCL_INLINE_HOT ArrowValueIterator& operator++() noexcept {
                ++_i;
                return *this;
            }

            SGCL_INLINE_HOT ArrowValueIterator operator++(int) noexcept {
                ArrowValueIterator t = *this;
                ++_i;
                return t;
            }

            SGCL_INLINE_HOT ArrowValueIterator& operator--() noexcept {
                --_i;
                return *this;
            }

            SGCL_INLINE_HOT ArrowValueIterator operator--(int) noexcept {
                ArrowValueIterator t = *this;
                --_i;
                return t;
            }

            SGCL_INLINE_HOT ArrowValueIterator& operator+=(difference_type n) noexcept {
                _i = uint64_t(int64_t(_i) + n);
                return *this;
            }

            SGCL_INLINE_HOT ArrowValueIterator& operator-=(difference_type n) noexcept {
                _i = uint64_t(int64_t(_i) - n);
                return *this;
            }

            SGCL_INLINE_HOT friend ArrowValueIterator operator+(ArrowValueIterator it, difference_type n) noexcept {
                return it += n;
            }

            SGCL_INLINE_HOT friend ArrowValueIterator operator+(difference_type n, ArrowValueIterator it) noexcept {
                return it += n;
            }

            SGCL_INLINE_HOT friend ArrowValueIterator operator-(ArrowValueIterator it, difference_type n) noexcept {
                return it -= n;
            }

            SGCL_INLINE_HOT friend difference_type operator-(const ArrowValueIterator& a, const ArrowValueIterator& b) noexcept {
                return difference_type(int64_t(a._i) - int64_t(b._i));
            }

            SGCL_INLINE_HOT friend bool operator==(const ArrowValueIterator& a, const ArrowValueIterator& b) noexcept {
                return a._i == b._i;
            }

            SGCL_INLINE_HOT friend auto operator<=>(const ArrowValueIterator& a, const ArrowValueIterator& b) noexcept {
                return a._i <=> b._i;
            }

        private:
            const View* _v = nullptr;
            uint64_t _i = 0;
        };
    }

    // The strings of a utf8 or large_utf8 column at once (arrow_column::
    // texts()): its offsets and its data where they lie, checked whole when
    // taken, so that [i] is a read in place, inline, with no call and no
    // check (i below size()); a range (begin/end: for, std::ranges) of the
    // same values. A value holding the column's batch, as the column does;
    // what [i] gives lives as long as it (or the batch), its iterators as
    // long as it (name it: `auto names = *col.texts(); for (auto s : names)`)
    class arrow_texts {
    public:
        using iterator = detail::ArrowValueIterator<arrow_texts, string_view>;

        SGCL_INLINE_HOT uint64_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT string_view operator[](uint64_t i) const noexcept {
            return detail::arrow_value_at(_offsets, _data, _large, i);
        }

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(this, 0);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(this, _size);
        }

    private:
        friend class arrow_column;

        tracked_ptr<const void> _batch;
        const uint8_t* _offsets = nullptr;
        const char* _data = nullptr;
        uint64_t _size = 0;
        bool _large = false;
    };

    // The same of a binary or large_binary column (arrow_column::binaries())
    class arrow_binaries {
    public:
        using iterator = detail::ArrowValueIterator<arrow_binaries, span<const byte>>;

        SGCL_INLINE_HOT uint64_t size() const noexcept {
            return _texts.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _texts.empty();
        }

        SGCL_INLINE_HOT span<const byte> operator[](uint64_t i) const noexcept {
            auto t = _texts[i];
            return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size());
        }

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(this, 0);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(this, _texts.size());
        }

    private:
        friend class arrow_column;

        arrow_texts _texts;
    };

    // A column of a record batch: its buffers viewed where they lie (a
    // mapped file's pages, a read buffer, decompressed ones the batch
    // owns), never copied. The typed accessors check the type once a call.
    // A handle of one word holding its batch; every operation of an empty
    // one (default-constructed) throws std::logic_error at the call
    class arrow_column {
    public:
        SGCL_API const arrow_field& field() const;

        SGCL_API uint64_t size() const;

        SGCL_API uint64_t null_count() const;

        SGCL_API bool is_null(uint64_t i) const;

        // The values of a column of fixed width, the type's own (int64s of
        // int64, timestamp, time64, duration, date64; int32s of int32, date32,
        // time32; ...); std::invalid_argument for another type
        SGCL_API span<const int8_t> int8s() const;
        SGCL_API span<const int16_t> int16s() const;
        SGCL_API span<const int32_t> int32s() const;
        SGCL_API span<const int64_t> int64s() const;
        SGCL_API span<const uint8_t> uint8s() const;
        SGCL_API span<const uint16_t> uint16s() const;   // uint16, and float16's bits
        SGCL_API span<const uint32_t> uint32s() const;
        SGCL_API span<const uint64_t> uint64s() const;
        SGCL_API span<const float> float32s() const;
        SGCL_API span<const double> float64s() const;

        SGCL_API bool boolean(uint64_t i) const;

        // A value of utf8, large_utf8, utf8_view; of binary, large_binary,
        // binary_view, fixed_size_binary, decimal128/256 (its bytes).
        // std::out_of_range for i past size(); a batch read without
        // arrow_read_options::validate_offsets: a value whose offsets
        // decrease or leave the data is empty (never read past its buffers)
        SGCL_API string_view text(uint64_t i) const;
        SGCL_API span<const byte> bytes(uint64_t i) const;

        // Every value of a utf8 or large_utf8 column (texts), of a binary or
        // large_binary one (binaries), read in place by an inline [i] or a
        // range-for: the offsets were checked when the column was taken
        // (nothing more here); a batch read without validate_offsets has
        // them checked whole here, error::reason::corrupt for offsets that
        // decrease. std::invalid_argument for another type: a view type
        // (utf8_view, binary_view) by text(i)/bytes(i); a dictionary-encoded
        // column by its dictionary's: dictionary().texts()
        SGCL_API expected<arrow_texts, error> texts() const;
        SGCL_API expected<arrow_binaries, error> binaries() const;

        // A nested column's children: a list's items (all of them), a
        // struct's fields, a map's entries (a struct of key and value), a
        // union's branches, a run-end column's run ends and values
        SGCL_API size_t child_count() const;
        SGCL_API arrow_column child(size_t i) const;

        // A list's (map's) row: where its items lie among the child's
        // (std::out_of_range for i past size(); a batch read without
        // validate_offsets: offsets that decrease or leave the child, none)
        SGCL_API pair<uint64_t, uint64_t> range(uint64_t i) const;

        // A dictionary-encoded column's dictionary (its indices are the
        // integer accessors of index_type)
        SGCL_API arrow_column dictionary() const;

        // Any value as json: numbers, texts, booleans, null; binary in base64;
        // a decimal its text; a time as its number of units; lists as arrays,
        // structs and maps as objects. error::reason::limit_exceeded for a
        // value of more parts than 64 a byte its batch holds (4096 at least)
        // or of more text than 64 bytes a byte it holds (its texts, its
        // binaries' base64, its decimals' text, each counted at every
        // reference; 64 KiB at least), of more than 2^26 parts, or a list of
        // more than 2^26 items; std::out_of_range for i past size(). What a
        // batch read from a file holds: its message as stored (metadata and
        // body) and what decompression added, at most 16 times that, and its
        // dictionaries' messages the same, each once; a batch made by
        // record_batch::of, its buffers
        SGCL_API expected<encoding::json, error> to_json(uint64_t i) const;

    private:
        friend class record_batch;
        friend struct detail::ArrowAccess;
        struct State;   // src/office/arrow_state.h (the library's alone)

        SGCL_API expected<arrow_texts, error> _texts() const;

        tracked_ptr<State> _s;
    };

    namespace detail {
        // The typed forms' bodies: a record's entries as columns, columns as a record's entries
        SGCL_API expected<record_batch, error> arrow_batch_of(const RowsHeld& rows, size_t stride, const sgcl::detail::ValueOps* ops, sgcl::detail::CallView view,
                                                              const void* probe);
        // A record's entries matched to a batch's columns by name, once a batch (src/office/arrow_typed.cpp)
        struct ArrowRowPlan;
        // A batch's columns' values checked (record_batch::column's check, every column): once, before its rows are
        // filled; the plan its rows are filled by
        SGCL_API expected<tracked_ptr<ArrowRowPlan>, error> arrow_check_rows(const record_batch& b);
        // A row filled (the batch checked by arrow_check_rows, which gave the plan)
        SGCL_API expected<void, error> arrow_fill_row(const record_batch& b, uint64_t row, void* object, const sgcl::detail::ValueOps* ops, sgcl::detail::CallView view,
                                                      const tracked_ptr<ArrowRowPlan>& plan);
    }

    // Rows of columns of one schema. A handle of one word; every operation
    // of an empty one (default-constructed) throws std::logic_error at the call
    class record_batch {
    public:
        SGCL_API const vector<arrow_field>& schema() const;

        SGCL_API uint64_t rows() const;

        SGCL_API size_t column_count() const;

        // A column: its values are checked the first time it is taken (the
        // batch's read checked their buffers' sizes): error::reason::corrupt
        // for one whose offsets, dictionary indices, type ids, runs or views
        // leave its data, every time it is taken; std::out_of_range for an
        // index past column_count() (the caller's)
        SGCL_API expected<arrow_column, error> column(size_t i) const;

        // The column of a name, the first of it, taken as column(i);
        // error::reason::invalid_argument when the batch has none
        SGCL_API expected<arrow_column, error> column(string_view name) const;

        // The rows as values of T: its entries filled from the columns of their names. The program's code the
        // filling runs (a setter, a from_text, a key's from_text, a per-object describe) that empties an optional
        // whose value, or whose container, is being filled ends the rows with std::logic_error (DESIGN 1514).
        // Not seen, so the program's code must not do it: a text type's from_text emptying the optional holding
        // the value it fills (core sets the value after from_text returns); a sequence type of the program's own
        // whose operations (clear, insert, size, its iterator) change the value (they are not told from the
        // library's without core's mark, package 1511). An object a pointer leads to is filled where it was made
        template<class T>
        generator<expected<T, error>> rows_as(const mapper<T>& m = mapper<T>()) const {
            (void)sgcl::io::detail::held(_s, "office::record_batch");   // an empty batch's logic_error at the call, not at the first row
            return _rows_as<T>(*this, m);
        }

        // Values of T (a vector, a slice, any range) as a batch: a column an
        // entry of T's view (numbers, booleans, texts, datetimes as
        // timestamps of microseconds in UTC, bytes, optionals as nullable,
        // vectors as lists, records as structs, maps as maps). The program's
        // code the walk runs (a getter and its value's destructor, a text
        // type's to_text, a key's to_text, a per-object describe) that moves
        // the rows, a container whose element is open or empties an optional
        // whose value is open throws std::logic_error (DESIGN 1514). Not seen,
        // so the program's code must not do it: an erase and an insert that
        // keep a container's count and data; the open element of a list, a
        // set or a map erased; a getter's reference into memory freed through
        // a pointer; the container of rows given as a view (a slice, a span)
        // grown or shrunk; a sequence type of the program's own whose size,
        // begin or iterator change the value (package 1511)
        template<class R>
        requires std::ranges::contiguous_range<const R&>
        static expected<record_batch, error> of(const R& rows) {
            using T = std::remove_cvref_t<std::ranges::range_reference_t<const R&>>;
            return _of<T>(rows, sgcl::detail::CallView{sgcl::detail::value_ops<T>(), nullptr});
        }

        template<class R, class T>
        requires std::ranges::contiguous_range<const R&>
        static expected<record_batch, error> of(const R& rows, const mapper_view<T>& v) {
            return _of<T>(rows, sgcl::detail::MapperAccess::call(v));
        }

    private:
        friend class arrow_column;
        friend struct detail::ArrowAccess;
        struct State;   // src/office/arrow_state.h (the library's alone)

        template<class T, class R>
        static expected<record_batch, error> _of(const R& rows, sgcl::detail::CallView view) {
            static_assert(std::is_default_constructible_v<T>, "record_batch::of<T>: T needs a default constructor (its view is read from one)");
            T probe{};
            const detail::RowsHeld held(rows, "office::record_batch::of");
            return detail::arrow_batch_of(held, sizeof(T), sgcl::detail::value_ops<T>(), view, std::addressof(probe));
        }

        template<class T>
        static generator<expected<T, error>> _rows_as(record_batch b, mapper<T> m) {
            static_assert(std::is_default_constructible_v<T>, "record_batch::rows_as<T>: T needs a default constructor");
            // the columns' values checked, and the entries matched to the columns, once a batch, not a row
            auto plan = detail::arrow_check_rows(b);
            if (!plan) {
                co_yield unexpected<error>(plan.error());
                co_return;
            }
            for (uint64_t i = 0; i < b.rows(); ++i) {
                T value{};
                if (auto r = detail::arrow_fill_row(b, i, std::addressof(value), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(m), *plan); !r) {
                    co_yield unexpected<error>(r.error());
                    co_return;
                }
                co_yield std::move(value);
            }
        }

        tracked_ptr<State> _s;
    };

    struct arrow_read_options {
        uint64_t max_metadata = uint64_t(64) << 20;   // a message's metadata (its FlatBuffer)
        uint64_t max_body = uint64_t(1) << 34;        // a message's body; its buffers decompressed, all together (2^31 values,
                                                       // the length the format asks every reader to take, of 8 bytes)
        uint32_t max_ratio = uint32_t(1) << 15;        // a message's buffers decompressed, all together / its bytes, 64 KiB a
                                                       // message at least (2^15: what a Zstandard frame makes of its bytes at most,
                                                       // pyarrow's batches of zeros or nulls come close; LZ4 ~255)
        uint32_t max_depth = 64;                       // nested types
        bool validate_offsets = true;                  // a column's offsets checked never decreasing when it is taken (false: not;
                                                       // texts()/binaries() check them, text(i)/bytes(i)/range(i) give a value
                                                       // whose offsets decrease empty); their first and last always
    };

    // Arrow IPC read: a file (mapped; its batches by index, zero copy), a
    // stream, or bytes in memory. A handle of one word; every operation of an
    // empty one (default-constructed) throws std::logic_error at the call
    class arrow_reader {
    public:
        [[nodiscard]] SGCL_API static expected<arrow_reader, error> open(const string& path, const arrow_read_options& o = {});

        // std::invalid_argument when in is empty, before anything is made
        SGCL_API static expected<arrow_reader, error> stream(const io::reader& in, const arrow_read_options& o = {});

        // The file format or the stream format, told by the magic; a buffer of
        // unmanaged memory is the caller's to keep while the batches are used
        SGCL_API static expected<arrow_reader, error> from_bytes(const slice<const byte>& data, const arrow_read_options& o = {});

        SGCL_API const vector<arrow_field>& schema() const;

        SGCL_API sorted_map<string, string> metadata() const;

        // The file format's batches; 0 for a stream
        SGCL_API size_t batch_count() const;

        SGCL_API expected<record_batch, error> batch(size_t i) const;

        // Every batch in order, either format (a stream's read as they come)
        SGCL_API generator<expected<record_batch, error>> batches() const;

    private:
        struct State;   // src/office/arrow_state.h (the library's alone)
        SGCL_API static generator<expected<record_batch, error>> _batches(tracked_ptr<State> s);

        tracked_ptr<State> _s;
    };

    enum class arrow_compression : uint8_t {
        none,
        lz4_frame,
        zstd
    };

    struct arrow_write_options {
        bool file = true;                              // the file format (Feather v2); false: the stream format
        arrow_compression compression = arrow_compression::none;
        sorted_map<string, string> metadata;           // the schema's custom metadata
    };

    // Arrow IPC written batch by batch. A handle of one word; every operation
    // of an empty one (default-constructed) throws std::logic_error at the
    // call, and so does write of an empty batch
    class arrow_writer {
    public:
        SGCL_API static expected<arrow_writer, error> create(const string& path, const vector<arrow_field>& schema, const arrow_write_options& o = {});

        // std::invalid_argument when out is empty, before anything is made
        SGCL_API static expected<arrow_writer, error> create(const io::writer& out, const vector<arrow_field>& schema, const arrow_write_options& o = {});

        // A batch of the writer's schema (its dictionaries first, when they change)
        SGCL_API expected<void, error> write(const record_batch& b) const;

        // The end of the stream; for a file the footer
        SGCL_API expected<void, error> close() const;

    private:
        struct State;   // src/office/arrow_state.h (the library's alone)

        tracked_ptr<State> _s;
    };
}
