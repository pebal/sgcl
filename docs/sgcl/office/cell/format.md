[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::format

```cpp
const string& format() const noexcept;
```

The code of the cell's number format, as the file gives it (`"0.00%"`, `"yyyy-mm-dd"`, `"#,##0"`); empty for
General. A date cell written without a format has the one the writer chose (`"yyyy-mm-dd"`, or
`"yyyy-mm-dd hh:mm:ss"` with a time of day).

## Parameters

None.

## Return value

The code, or an empty string.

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

    println("[{}] [{}] [{}]", row[0].format(), row[2].format(), row[4].format());
}
```

Output:

```text
[] [0.0%] [yyyy-mm-dd hh:mm:ss]
```

## See also

- [to_string](to_string.md)
- [style](../style.md): a format written
- [sgcl::office::cell](README.md)
