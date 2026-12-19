[sgcl](../../README.md) › [office](../README.md) › [sheet](README.md)

# sgcl::office::sheet::read_all

```cpp
expected<vector<vector<cell>>, error> read_all() const;
```

Every row of the sheet at once, from row 1 to its last: `result[r]` is row r + 1, an empty vector for a row with no
cell. Each row is as [rows](rows.md) gives it.

## How it works

The rows are read as [rows](rows.md) reads them, from the sheet's part as it inflates, and held. What is held is
bounded by what was read: at most 16 cells a byte of the sheet's part read so far (its XML, inflated), beyond the
first 65 536 cells, checked as each row is added. A cell counts whether the file holds it or not: the empty cells a
row is padded with from column A, and the rows and cells an ODS repeat stands for. Past it the call is
`limit_exceeded`, `"<part>: read_all: the sheet's cells past 16 a byte of its part (rows() reads it row by row)"`, and
what was gathered is let go; [rows](rows.md) reads such a sheet a row at a time, holding one. Why 16: a cell of an
XLSX sheet takes 4 bytes of its part at least (`<c/>`), 15 and more with a value, an ODS cell about 19, so 16 a byte
is 64 times the densest sheet; what the bound refuses is padding and repeats, cells without bytes behind them — one
cell at column XFD a row, about 40 bytes of XML, would be 16 384 cells held. The cost: an ODS whose rows of values
repeat (`table:number-rows-repeated` over a row with values) past 16 cells a byte is refused here whole and read by
[rows](rows.md). It is a form made by hand or by another writer: LibreOffice 26.8, measured on 2026-11-06 from a CSV
of 100 000 and of 1 000 000 equal rows, writes every row in full, which read_all reads whole (whether its fill-down
writes repeats was not tried); the library's own [workbook_writer](../workbook_writer/README.md) repeats only empty
rows, and what it writes reads whole. No option changes the figure;
[sheet_read_options](../sheet_read_options.md)`::max_cells` stays the bound of both calls. An encrypted workbook whose
bytes nothing authenticates answers the bound passed as every failure of them, `wrong_password`
([workbook::open](../workbook/open.md#how-it-works)).

## Parameters

None.

## Return value

The rows, or the [error](../error/README.md): `limit_exceeded` past [sheet_read_options](../sheet_read_options.md)'s
`max_cells` or past 16 cells a byte of the sheet's part beyond the first 65 536, the errors of [rows](rows.md).

## Complexity

Linear in the bytes of the sheet's part and in its rows and cells.

## Exceptions

`std::logic_error` when the sheet is an empty handle (default-constructed).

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

    auto rows = workbook.sheet_at(0)->read_all().value();
    println("{} rows, {} costs {}", rows.size(), rows[2][0].text(), rows[2][1].number());
}
```

Output:

```text
3 rows, cup costs 4.25
```

## See also

- [rows](rows.md)
- [sgcl::office::sheet](README.md)
