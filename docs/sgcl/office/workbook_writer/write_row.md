[sgcl](../../README.md) › [office](../README.md) › [workbook_writer](README.md)

# sgcl::office::workbook_writer::write_row

```cpp
expected<void, error> write_row(const vector<cell_value>& values);
```

The next row of the current sheet, its values from column A. An empty value writes no cell (a styled one an empty
cell of the style); an empty vector writes an empty row. A row is the row after the one before it: rows are never
skipped but by empty ones.

## How it works

XLSX puts the row into XML and deflates it into the sheet's zip entry as it comes, so a row costs no memory after
the call; each different text is kept once for the shared strings until [close](close.md), and each different style
once. ODS deflates the row into the writer's log, kept until close.

## Parameters

| Parameter | Description |
|---|---|
| `values` | the row's values ([cell_value](../cell_value/README.md)) |

## Return value

Nothing, or the [error](../error/README.md): `invalid_argument` before [add_sheet](add_sheet.md) or after
[close](close.md), for more than 16 384 values or a row past 1 048 576, an XLSX text past 32 767 characters (the
cell named); a failure of the stream (`io`); an error kept from before.

## Complexity

Linear in the values and the lengths of their texts.

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Log");
    auto at = time::date(2026, 5, 4).at(8, 15, time::zone::utc());
    println(w.write_row({at, "started", office::cell_value(), 17}).has_value());
    println(w.write_row({at, string(40000, 'x')}).error().message());
    println(w.close().error().message());
}
```

Output:

```text
true
B2: a text past XLSX's 32 767 characters in a cell
B2: a text past XLSX's 32 767 characters in a cell
```

## See also

- [cell_value](../cell_value/README.md)
- [write_rows](write_rows.md)
- [sgcl::office::workbook_writer](README.md)
