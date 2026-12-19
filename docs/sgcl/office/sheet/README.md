[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::sheet

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class sheet;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::sheet` is one sheet of an open [workbook](../workbook/README.md), read when asked: its name, whether
it is hidden, its [dimension](dimension.md) and [merged](merged.md) ranges, and its cells a row at a time
([rows](rows.md)), all at once ([read_all](read_all.md)) or as values of a program's type
([rows_as](rows_as.md)). A large sheet is never held whole unless [read_all](read_all.md) is called.

## Rules

- A handle of one word: a copy shares the sheet. It holds its workbook, which lives as long as one of its sheets
  does.
- A sheet is got from [workbook::sheet_at](../workbook/sheet_at.md) or [sheet_named](../workbook/sheet_named.md).
- **The empty handle.** A default-constructed sheet holds none: every operation throws `std::logic_error`
  ("sgcl::office::sheet: an operation on an empty handle (default-constructed)") at the call, [rows](rows.md) and
  [rows_as](rows_as.md) too, before they give a row. A moved-from sheet is the same sheet, a move of the word being a
  copy; a sheet is given to an empty one by an assignment.
- Reading never changes the sheet: any number of [rows](rows.md) generators may read it at once, from any threads,
  each with its own place in the file.

## How it works

A sheet is a part of the package: XLSX's `xl/worksheets/sheetN.xml`, or ODS's table inside `content.xml`. Its rows are
read from the zip entry as it is inflated, through the XML reader, a token at a time: a generator of [rows](rows.md)
holds one row, the inflater's window and the reader's buffer, whatever the sheet's length, and a reading that stops
early stops reading the file. Every row read again (a second generator, [read_all](read_all.md), [merged](merged.md)
of XLSX) reads the part again; nothing of it is cached. [read_all](read_all.md) holds at most 16 cells a byte of the
part it read, beyond the first 65 536: a sheet of padded or repeated rows past it is read by [rows](rows.md), which
holds one row. ODS's merged ranges, the extent of its tables and its column styles are found when the workbook is
opened, in one pass over `content.xml`; XLSX's dimension is the part's own declaration, read when the sheet is taken,
or, where the part has none, the extent of its rows, which takes one pass over them.

## Member functions

#### Observers

| Function | Description |
|---|---|
| [name](name.md) | the sheet's name |
| [hidden](hidden.md) | whether it is hidden |
| [dimension](dimension.md) | the cells it uses |
| [merged](merged.md) | its merged ranges |

#### Reading

| Function | Description |
|---|---|
| [rows](rows.md) | its rows one at a time, a generator |
| [read_all](read_all.md) | every row at once |
| [rows_as](rows_as.md) | its rows as values of a type, the first row the headers |

## Complexity

[rows](rows.md) and [read_all](read_all.md) are linear in the bytes of the sheet's part and the cells they give; the
others constant, but [merged](merged.md) of an XLSX sheet, linear in its part.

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

    auto sheet = workbook.sheet_at(0).value();
    println("{} {}", sheet.name(), sheet.dimension().to_string());
    for (auto& row : sheet.rows()) {
        println("{} | {}", (*row)[0].to_string(), (*row)[1].to_string());
    }
}
```

Output:

```text
Prices A1:B3
item | price
pen | 1.5
cup | 4.25
```

## See also

- [workbook](../workbook/README.md)
- [cell](../cell/README.md)
- [sgcl::office](../README.md)
