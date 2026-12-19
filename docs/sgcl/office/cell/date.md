[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::date

```cpp
optional<time::datetime> date() const;
```

A date cell's serial as a wall clock in UTC, through the workbook's date system: in the 1900 system (Excel's on
Windows, ODS's by default) serial 1 is 1 January 1900, and serial 60, the 29 February 1900 that never was (Lotus
1-2-3's leap year, which Excel kept), is `nullopt`; in the 1904 system serial 0 is 1 January 1904; an ODS
workbook's null date is its own. The time of day is the fraction, to the millisecond. `nullopt` for a cell that is
no date.

## Parameters

None.

## Return value

The date and time, or `nullopt`.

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

    println("{}", *row[4].date());
    println(row[2].date().has_value());
}
```

Output:

```text
2026-03-14T09:30:00Z
false
```

## See also

- [number](number.md)
- [workbook::date1904](../workbook/date1904.md)
- [time::datetime](../../time/datetime/README.md)
- [sgcl::office::cell](README.md)
