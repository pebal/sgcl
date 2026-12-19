[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::cell_range

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct cell_range {
        uint32_t first_row = 0;
        uint32_t first_column = 0;
        uint32_t last_row = 0;
        uint32_t last_column = 0;
    };
}
```

`sgcl::office::cell_range` is a rectangle of cells, its rows and columns from 0 (A1 is row 0, column 0), its last row
and column inside it: a sheet's [dimension](../sheet/dimension.md), a [merged](../sheet/merged.md) range, a
[defined name](../workbook/defined_names.md)'s range, a range to [merge](../workbook_writer/merge.md). It reads and
writes the A1 notation.

## Rules

- Plain data: it holds no pointer and lives anywhere.
- The grid is Excel's: rows 0 to 1 048 575, columns 0 to 16 383 (A to XFD).

## Member objects

| Object | Description |
|---|---|
| `first_row` | the first row, from 0; 0 |
| `first_column` | the first column, from 0; 0 |
| `last_row` | the last row, inside the range; 0 |
| `last_column` | the last column, inside the range; 0 |

## Member functions

| Function | Description |
|---|---|
| [parse](parse.md) | a range of its A1 text (static) |
| [to_string](to_string.md) | its A1 text |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | the same four bounds |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    auto r = office::cell_range::parse("B2:D9").value();
    println("rows {} to {}", r.first_row, r.last_row);
    println("columns {} to {}", r.first_column, r.last_column);
    println(office::cell_range{0, 0, 0, 27}.to_string());
}
```

Output:

```text
rows 1 to 8
columns 1 to 3
A1:AB1
```

## See also

- [sheet::merged](../sheet/merged.md), [workbook_writer::merge](../workbook_writer/merge.md)
- [sgcl::office](../README.md)
