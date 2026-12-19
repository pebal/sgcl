[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::number

```cpp
double number() const noexcept;
```

A number's value, or a date's serial: the days since the date system's start, the time of day the fraction (in the
1900 system 1 is 1 January 1900; in the 1904 system 0 is 1 January 1904). 0 for the other kinds. A formula's
number is the value saved with it.

## Parameters

None.

## Return value

The number, or 0.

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

    println("{} {} {}", row[2].number(), row[4].number(), row[5].number());
}
```

Output:

```text
0.125 46095.395833333336 0.25
```

## See also

- [date](date.md)
- [to_string](to_string.md)
- [sgcl::office::cell](README.md)
