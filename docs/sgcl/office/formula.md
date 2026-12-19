[sgcl](../README.md) › [office](README.md)

# sgcl::office::formula

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct formula {
        string text;
        optional<double> cached;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::formula` is a formula written into a cell as text, for the program that opens the file to calculate,
with its value when the writing program has one. The library does not calculate formulas: a reader of the file that
does not either (another program's reader, this module's [workbook](workbook/README.md)) sees the `cached` value,
and nothing without it.

## Rules

- The text is written in A1 form as Excel writes it (`"SUM(A1:A9)"`, `"B2*1.23"`), with or without its `=`; ODS gets
  the same text in OpenFormula's form.
- A `cached` value that is not finite is not written.

## Member objects

| Object | Description |
|---|---|
| `text` | the formula, `"SUM(A1:A9)"`, with or without the `=` |
| `cached` | its value as the writer calculated it; none by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    w.write_row({2, 3, office::formula{"=A1*B1", 6}, office::formula{"A1+B1"}});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto row = office::workbook::from_bytes(book.data())->sheet_at(0)->read_all()->front();
    println("{} -> {}", row[2].formula(), row[2].to_string());
    println("{} -> [{}]", row[3].formula(), row[3].to_string());
}
```

Output:

```text
A1*B1 -> 6
A1+B1 -> []
```

## See also

- [cell_value](cell_value/README.md)
- [cell::formula](cell/formula.md): a formula read
- [sgcl::office](README.md)
