[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::to_string

```cpp
string to_string() const;
```

The value as its format shows it: General (the shortest text that reads back as the number), `0`, `0.00`, `#,##0`
and its kin, percentages, scientific, fractions (`# ?/?`, `# ??/??`, a fixed denominator `# ?/8`), dates and times
with their codes (`yyyy`, `mm`, `dd`, `hh`, `ss`, `AM/PM`, month names); a code of another kind gives the plain
value. A section's color and condition are left out. A boolean is `TRUE` or `FALSE`, an error its code, an empty
cell an empty string, a date without a format `yyyy-mm-dd hh:mm:ss`.

## How it works

A fraction whose denominator has n places (`?`, `#` or `0`) is the nearest to the value with a denominator up to
10^n - 1, n taken as 18 past 18 places; a larger denominator is chosen only when it is nearer by more than 10^-12.
It is found from the convergents of the value's continued fraction, in steps logarithmic in that bound, never by a
search through the denominators. A value, a fixed denominator or a numerator past 2^63 shows the plain
number.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the length of the format's code.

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

    for (const auto& c : row) {
        println("[{}]", c.to_string());
    }
}
```

Output:

```text
[pen]
[]
[12.5%]
[TRUE]
[2026-03-14 09:30:00]
[0.25]
```

## See also

- [format](format.md)
- [number](number.md)
- [sgcl::office::cell](README.md)
