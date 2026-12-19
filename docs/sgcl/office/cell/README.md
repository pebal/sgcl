[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::cell

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class cell;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::cell` is one cell of a sheet as the file stores it: its [kind](../cell-kind.md) — empty, a number, a
text, a boolean, a date, an error — its value, its formula's text, its number format's code and where it is. A
formula is not calculated: its value is the one the program that saved the file calculated, and its text is
[formula](formula.md). A date is a number whose format shows a date or a time, or a cell of a date or a time
value (ODS): its serial is [number](number.md), and [date](date.md) reads it through the workbook's date
system. [to_string](to_string.md) shows the value as its format would, for the common formats.

A row of a [sheet](../sheet/README.md) is a `vector<cell>` from column A to the row's last cell, the cells between
empty.

## Rules

- A value: copied (its strings shared, not copied) and compared.
- The cell keeps its place ([row](row.md), [column](column.md), from 0) and the date system of its workbook, so
  [date](date.md) needs nothing else.
- A default-constructed cell is empty, at A1.

## Member types

| Type | Definition |
|---|---|
| [kind](../cell-kind.md) | `empty`, `number`, `text`, `boolean`, `date`, `error` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cell.md) | an empty cell |

#### Observers

| Function | Description |
|---|---|
| [type](type.md) | the [kind](../cell-kind.md) of its value |
| [number](number.md) | a number's value, a date's serial |
| [text](text.md) | a text, an error's code |
| [boolean](boolean.md) | a boolean's value |
| [date](date.md) | a date's serial as a [datetime](../../time/datetime/README.md) |
| [formula](formula.md) | the formula's text without its `=` |
| [format](format.md) | the number format's code |
| [row](row.md) | its row, from 0 |
| [column](column.md) | its column, from 0 |
| [to_string](to_string.md) | the value as its format shows it |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | the same kind, value, formula and format |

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
        println("{}{}: [{}]", char('A' + c.column()), c.row() + 1, c.to_string());
    }
}
```

Output:

```text
A1: [pen]
B1: []
C1: [12.5%]
D1: [TRUE]
E1: [2026-03-14 09:30:00]
F1: [0.25]
```

## See also

- [cell_value](../cell_value/README.md): a value written
- [sheet::rows](../sheet/rows.md), [sheet::read_all](../sheet/read_all.md)
- [sgcl::office](../README.md)
