[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::column

```cpp
uint32_t column() const noexcept;
```

The cell's column, from 0: column 0 is A, 25 is Z, 26 is AA.

## Parameters

None.

## Return value

The column.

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

    println("{} {} {}", row[0].column(), row[2].column(), row[5].column());
}
```

Output:

```text
0 2 5
```

## See also

- [row](row.md)
- [sgcl::office::cell](README.md)
