[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::row

```cpp
uint32_t row() const noexcept;
```

The cell's row, from 0: row 0 is the sheet's row 1.

## Parameters

None.

## Return value

The row.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    office::style percent{.format = "0.0%"};
    auto day = time::date(2026, 3, 14).at(9, 30, time::zone::utc());
    w.write_row({"pen", office::cell_value(), office::cell_value(0.125, percent), true, day,
                 office::formula{"C1*2", 0.25}});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto row = office::workbook::from_bytes(book.data())->sheet_at(0)->read_all()->front();

    println("{} {}", row[0].row(), row[5].row());
}
```

Output:

```text
0 0
```

## See also

- [column](column.md)
- [sgcl::office::cell](README.md)
