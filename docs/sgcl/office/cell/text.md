[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::text

```cpp
const string& text() const noexcept;
```

A text cell's text, or an error cell's code (`"#DIV/0!"`, `"#N/A"`). Empty for the other kinds: the text a number
shows is [to_string](to_string.md). XLSX's escapes of characters XML cannot hold (`_x000D_`) are read as the
characters.

## Parameters

None.

## Return value

The text, or an empty string.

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

    println("[{}] [{}]", row[0].text(), row[2].text());
}
```

Output:

```text
[pen] []
```

## See also

- [to_string](to_string.md)
- [sgcl::office::cell](README.md)
