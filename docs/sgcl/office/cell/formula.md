[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::formula

```cpp
const string& formula() const noexcept;
```

The cell's formula without its `=` (`"SUM(A1:A9)"`); empty when the cell has none, or when the sheet was read with
[sheet_read_options](../sheet_read_options.md)`::formulas` false. An ODS formula is given in the same A1 form
(`of:=[.B1]*2` reads as `"B1*2"`). The formula is not calculated: the cell's value is the one saved with it.

## Parameters

None.

## Return value

The formula, or an empty string.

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

    println("{} = {}", row[5].formula(), row[5].number());
}
```

Output:

```text
C1*2 = 0.25
```

## See also

- [formula](../formula.md): a formula written
- [sgcl::office::cell](README.md)
