[sgcl](../../README.md) › [office](../README.md) › [workbook_writer](README.md)

# sgcl::office::workbook_writer::merge

```cpp
expected<void, error> merge(const cell_range& r);
```

The cells of the range in the current sheet merged into one, which shows the range's top-left value; the other
cells of it are left as they are written (empty, as they should be). The rows of the range need not be written yet:
a merge may be given before, between or after them.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range, two cells or more |

## Return value

Nothing, or the [error](../error/README.md): `invalid_argument` for a range of one cell, outside the grid or turned
around, one that overlaps a range merged before in the sheet (the cell named), more than 1 048 576 merges in a
sheet, a call before [add_sheet](add_sheet.md) or after [close](close.md); an error kept from before.

## Complexity

Linear in the sheet's merges before it.

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    w.write_row({"2026", office::cell_value(), office::cell_value(), "2027"});
    println(w.merge(office::cell_range::parse("A1:C1").value()).has_value());
    println(w.merge(office::cell_range::parse("C1:D1").value()).error().message());
}
```

Output:

```text
true
C1:D1: a merged range over one merged before: A1:C1
```

## See also

- [sheet::merged](../sheet/merged.md)
- [cell_range](../cell_range/README.md)
- [sgcl::office::workbook_writer](README.md)
