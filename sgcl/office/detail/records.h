//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/office/error.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <ranges>
#include <type_traits>
#include <vector>

// The cells of a row as the fields of a record and back, through a view's
// table (sgcl/core/mapper.h): what rows_as, write_rows, read_sheet and
// write_sheet do for a type, compiled once in the library
namespace sgcl::inline v1::office {
    class cell;
    class cell_value;
}

namespace sgcl::inline v1::office::detail {
    struct CellAccess;

    // The program's range a walk writes rows from (record_batch::of,
    // workbook_writer::write_rows): its data (a contiguous range's) or its
    // first element's place (a random-access one's) and its size as they were
    // when the walk began, and the open row's place (open_row), read again
    // after the program's code (a getter, a value form, a text type's to_text,
    // a per-object describe). A change is the program's code changing the
    // range while it is walked: check throws std::logic_error (DESIGN 1514,
    // 1520). A range with no size (a generator, a forward_list) is not read
    // again; one walked by its own iteration (a list) is read for its size
    // alone, so a row erased with another inserted is not seen (the node
    // containers' limit of DESIGN 1514). A random-access range whose rows are
    // values of its own (a transform view's temporaries) keeps no place of a
    // row: its size alone is read again. A view (a slice, a span) shows the
    // memory of its container as it was when the view was made: a container
    // the program's code grows or shrinks is not seen through it
    struct RowsHeld {
        const void* range = nullptr;
        void (*read)(const void* range, const void** data, size_t* size) = nullptr;
        const void* (*row_at)(const void* range, size_t i) = nullptr;   // a random-access range's row
        const char* walk = "";
        const void* data = nullptr;
        size_t size = 0;
        const void* open = nullptr;   // the open row's place (row_at), or none
        size_t open_at = 0;

        template<class R>
        RowsHeld(const R& rows, const char* w) : range(std::addressof(rows)), walk(w) {
            if constexpr (std::ranges::sized_range<const R&>) {
                read = &_read<R>;
                if constexpr (_placed<R>) {
                    row_at = &_row_at<R>;
                }
                read(range, &data, &size);
            }
        }

        // The row i opened: its place read again by check
        SGCL_INLINE_HOT void open_row(size_t i) {
            if (row_at) {
                open = row_at(range, i);
                open_at = i;
            }
        }

        SGCL_INLINE_HOT void check() const {
            if (read) _check();
        }

        SGCL_API void _check() const;

        // A random-access range walked by index whose rows have places: its
        // reference an lvalue reference, never a temporary of the range's own
        template<class R>
        static constexpr bool _placed = !std::ranges::contiguous_range<const R&> &&
            std::ranges::random_access_range<const R&> &&
            std::is_lvalue_reference_v<std::ranges::range_reference_t<const R&>>;

        template<class R>
        static void _read(const void* r, const void** d, size_t* n) {
            const R& rows = *static_cast<const R*>(r);
            *n = size_t(std::ranges::size(rows));
            if constexpr (std::ranges::contiguous_range<const R&>) {
                *d = std::ranges::data(rows);
            } else if constexpr (_placed<R>) {
                *d = *n ? static_cast<const void*>(std::addressof(std::ranges::begin(rows)[0])) : nullptr;
            }
        }

        template<class R>
        static const void* _row_at(const void* r, size_t i) {
            const R& rows = *static_cast<const R*>(r);
            return std::addressof(std::ranges::begin(rows)[std::ranges::range_difference_t<const R&>(i)]);
        }
    };

    // The entry each column of the header row fills: its index in the
    // table, or UINT32_MAX for a column no entry is named by
    struct RecordColumns {
        std::vector<uint32_t> entries;
    };

    // The table of a record of T in a call: the call's view, else the
    // type's default view (nullptr: T has none)
    template<class T>
    SGCL_INLINE_HOT const sgcl::detail::MapperTable* table_of(const T& value, sgcl::detail::CallView view, field_list& scratch) {
        if (view.table) {
            return view.table;
        }
        const sgcl::detail::ValueOps* ops = sgcl::detail::value_ops<T>();
        return ops->default_view ? ops->default_view(const_cast<T*>(std::addressof(value)), &scratch) : nullptr;
    }

    // type_mismatch: a type with neither a view nor describe()
    SGCL_API error no_table_error();

    // The header row's texts matched to the table's writable entries
    SGCL_API void record_columns(const sgcl::detail::MapperTable& t, const vector<cell>& header, RecordColumns& out);

    // The record's entries set from the cells of a row: a number, a
    // boolean and a date as the entry's type takes them, a text by the
    // rules of a value's text (core's mapper); type_mismatch with the cell
    SGCL_API expected<void, error> fill_record(const sgcl::detail::MapperTable& t, void* object, const vector<cell>& row, const RecordColumns& c);

    // The readable entries' names as a row
    SGCL_API void record_header(const sgcl::detail::MapperTable& t, vector<cell_value>& out);

    // The readable entries' values as a row: a number, a boolean, a
    // time::datetime as themselves, an optional's value or nothing, any
    // other as its text; type_mismatch for a value with no text (a container).
    // object is an element of rows: the range is read again (RowsHeld::check)
    // before an entry after the program's code ran (a getter, a value form,
    // a text type's to_text)
    SGCL_API expected<void, error> record_cells(const sgcl::detail::MapperTable& t, const void* object, vector<cell_value>& out, const RowsHeld& rows);
}
