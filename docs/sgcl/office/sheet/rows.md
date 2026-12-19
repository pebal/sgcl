[sgcl](../../README.md) › [office](../README.md) › [sheet](README.md)

# sgcl::office::sheet::rows

```cpp
generator<expected<vector<cell>, error>> rows() const;
```

The sheet's rows one at a time, in the file's order: each a `vector<cell>` from column A to the row's last cell,
the cells between as `cell::kind::empty`, each cell with its place ([cell::row](../cell/row.md)). Rows with no cell
are left out; a row's number is its cells'. A failure is the generator's last element.

## How it works

The generator reads the sheet's part from the zip entry as it inflates, through the XML reader: it holds one row, the
inflater's window and the reader's buffer, and makes no copy of the part. A row's cells are padded to their columns,
so a cell of column XFD costs 16 384 cells and counts as many against `max_cells`, as the empty cells of an ODS row
repeated a thousand times count a thousand times (ODS's repeats are spread only up to the row's last cell with
something in it). Each generator reads the part again from its start. Holding one row, it has no bound by the part's
bytes: a sheet [read_all](read_all.md) refuses for holding more than 16 cells a byte of its part (rows padded to a far
column, an ODS row of values repeated many times) is read here, a row at a time, within `max_cells`.

## Parameters

None.

## Return value

A generator of rows; its last element the [error](../error/README.md) when the reading failed: `corrupt` for XML or
a value the format does not allow, `limit_exceeded` past [sheet_read_options](../sheet_read_options.md)'s
`max_cells` (the cells given counted, the empty ones before a cell included) or a part's bounds. Of an encrypted
workbook whose bytes nothing authenticates, each of these is `wrong_password` with the one message of
[workbook::open](../workbook/open.md#how-it-works).

## Complexity

Linear in the bytes of the sheet's part and in the cells given.

## Exceptions

`std::logic_error` when the sheet is an empty handle (default-constructed), at the call: no generator is made.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Prices");
    w.write_row({"item", "price"});
    w.write_row({"pen", 1.5});
    w.write_row({"cup", 4.25});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();

    double total = 0;
    for (auto& row : workbook.sheet_at(0)->rows()) {
        if (!row) {
            println(row.error().message());
            return 1;
        }
        if ((*row)[0].row() > 0) {
            total += (*row)[1].number();
        }
    }
    println(total);
}
```

Output:

```text
5.75
```

## See also

- [read_all](read_all.md)
- [rows_as](rows_as.md)
- [sgcl::office::sheet](README.md)
