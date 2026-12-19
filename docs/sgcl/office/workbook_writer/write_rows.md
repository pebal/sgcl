[sgcl](../../README.md) › [office](../README.md) › [workbook_writer](README.md)

# sgcl::office::workbook_writer::write_rows

```cpp
template<class R>
expected<void, error> write_rows(const R& rows);                             // (1)
template<class R, class T>
expected<void, error> write_rows(const R& rows, const mapper_view<T>& v);    // (2)
```

A row of the names of `T`'s entries, then a row of each value of the range (a vector, a slice, any input range of
`T`), its entries in their order, as [write_row](write_row.md) writes them. Numbers, booleans, texts and dates are
written as themselves, an empty `optional` as an empty cell, and another entry as its text.

1. Through `T`'s own view: its `describe(field_list&)`.
2. Through the [mapper_view](../../core/mapper_view/README.md) given.

An empty range writes nothing, not even the header.

## How it works

A sized random-access range (a vector, a deque, a slice) is walked by index, any other by its iteration. The
program's code the walk runs (a getter, a value form, a text type's `to_text`, the `describe` of a type described
object by object) may change `rows`. After it, before the row is read again, and after each row, the range's size is
read again, with a contiguous range's data, or a random-access range's first row's and open row's places; a change
throws `std::logic_error`, and no destroyed row is read. Rows the range makes as values of its own (a
`std::views::transform` over a vector gives each row as a temporary) have no place in it: nothing of a row is kept,
and the size's check stands alone. What the code changes of a later entry's value is written as
it is then (an optional emptied gives an empty cell); a value whose own value form or `to_text` empties its holder is
written as it gave itself, nothing of it read after.

What the test does not see, so the program's code must not do it:

- Change a range without a size (a generator, a `forward_list`, a filtered view) while it is written: its iteration
  is the program's own and is not read again; collect such rows into a `vector` first.
- Erase, from a range walked by its iteration (a `list`), the row being written and insert another so that the size
  stays: the erased row is read on, a destroyed object, and the behaviour is undefined.
- Erase a row of a random-access range and insert another so that its size, its data or first row and the open row's
  place stay: the row then at that index is written, whole and alive, and no error says so.
- Grow or shrink the container of rows given as a view of it (a `slice`, a `span`): the view shows the container's
  memory as it was when the view was made, and the rows read are then destroyed objects. Rows given as a view are
  written as they are when nobody changes their container during the call.
- Free, from a getter, the memory its object owns through a pointer and return a reference into it.

## Parameters

| Parameter | Description |
|---|---|
| `rows` | the values |
| `v` | the entries' names and how they are read |

## Return value

Nothing, or the first [error](../error/README.md) of [write_row](write_row.md); `type_mismatch` for a `T` with neither
a view nor `describe`.

## Complexity

Linear in the values and their entries.

## Exceptions

- `std::logic_error` when the writer is an empty handle (default-constructed), at the call, given rows or none.
- `std::logic_error` when the program's code the walk runs changes `rows` (see How it works); the rows before the
  changed one are written, and the writer may go on or be closed.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct item {
    string name;
    int count = 0;
    optional<double> price;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("count", count);
        f.add("price", price);
    }
};

int main() {
    vector<item> items = {{"pen", 3, 1.5}, {"cup", 1, nullopt}};
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Items");
    w.write_rows(items);
    if (auto done = w.close(); !done) println("{}", done.error().message());
    for (auto& row : office::workbook::from_bytes(book.data())->sheet_at(0)->rows()) {
        println("{} cell(s): {}", row->size(), (*row)[0].to_string());
    }
}
```

Output:

```text
3 cell(s): name
3 cell(s): pen
2 cell(s): cup
```

## See also

- [write_sheet](../write_sheet.md)
- [sheet::rows_as](../sheet/rows_as.md): the other way
- [sgcl::office::workbook_writer](README.md)
