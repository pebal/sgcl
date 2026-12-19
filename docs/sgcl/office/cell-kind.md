[sgcl](../README.md) › [office](README.md) › [cell](cell/README.md)

# sgcl::office::cell::kind

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class cell {
    public:
        enum class kind : uint8_t {
            empty,
            number,
            text,
            boolean,
            date,
            error
        };
    };
}
```

The kind of a [cell](cell/README.md)'s value, its [type](cell/type.md).

| Value | Description |
|---|---|
| `empty` | no value: a cell between others of the row, a cell of a style alone, a formula with no value saved |
| `number` | a number ([number](cell/number.md)): XLSX's numbers, ODS's floats, percentages and currencies |
| `text` | a text ([text](cell/text.md)): a shared string, an inline string, a formula's text result, ODS's strings |
| `boolean` | a boolean ([boolean](cell/boolean.md)) |
| `date` | a number whose format shows a date or a time, an ODS date or time value: the serial in [number](cell/number.md), the date by [date](cell/date.md) |
| `error` | an error a formula gave (`#DIV/0!`, `#N/A`): the code in [text](cell/text.md) |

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

    println(row[4].type() == office::cell::kind::date);
    println(row[1].type() == office::cell::kind::empty);
}
```

Output:

```text
true
true
```

## See also

- [type](cell/type.md)
- [sgcl::office::cell](cell/README.md)
