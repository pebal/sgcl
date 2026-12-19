[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::cell_value

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class cell_value;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::cell_value` is a value of a row written by a [workbook_writer](../workbook_writer/README.md): nothing,
a number, an integer, a text, a boolean, a date or a [formula](../formula.md), any of them with a
[style](../style.md). Every one converts by itself, so a row is written as a braced list:
`w.write_row({"pen", 3, 1.5, true, day})`.

## Rules

- A value: copied (its strings shared) and moved.
- An integer is written as the format writes a whole number; one of an unsigned type past `INT64_MAX` as a
  `double`. `bool` is a boolean, `char` is not a value (a text is a string).
- A date is written as a serial of the 1900 date system in a date format; a number that is not finite (NaN, an
  infinity), which neither format holds, as `#NUM!` (XLSX's error, ODS's text).

## Member types

| Type | Definition |
|---|---|
| [kind](../cell_value-kind.md) | `empty`, `number`, `integer`, `text`, `boolean`, `date`, `formula` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cell_value.md) | a value of any kind, with a style or none |

#### Observers

| Function | Description |
|---|---|
| [type](type.md) | the [kind](../cell_value-kind.md) |
| [number](number.md) | a number's value |
| [integer](integer.md) | an integer's value |
| [text](text.md) | a text's, a formula's text |
| [boolean](boolean.md) | a boolean's value |
| [date](date.md) | a date's value |
| [cached](cached.md) | a formula's value |
| [style](style.md) | its style, when it has one |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto day = time::date(2026, 1, 31).at(0, 0, time::zone::utc());
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    w.write_row({"pen", 3, 1.5, true, day, office::formula{"B1*C1", 4.5}});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto row = office::workbook::from_bytes(book.data())->sheet_at(0)->read_all()->front();
    for (const auto& c : row) {
        println(c.to_string());
    }
}
```

Output:

```text
pen
3
1.5
TRUE
2026-01-31
4.5
```

## See also

- [workbook_writer::write_row](../workbook_writer/write_row.md)
- [cell](../cell/README.md): a value read
- [sgcl::office](../README.md)
