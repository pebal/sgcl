[sgcl](../README.md) › [office](README.md)

# sgcl::office::sheet_options

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct sheet_options {
        vector<double> column_widths;
        uint32_t freeze_rows = 0;
        uint32_t freeze_columns = 0;
        bool autofilter = false;
        bool hidden = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::sheet_options` is how a sheet is written: its columns' widths, the rows and columns kept on screen,
a filter over what is written, whether it is hidden. A fields struct given to
[add_sheet](workbook_writer/add_sheet.md): `w.add_sheet("Orders", {.freeze_rows = 1, .autofilter = true})`.

## Member objects

| Object | Description |
|---|---|
| `column_widths` | the widths of the columns from A, in characters of the default font; empty: the default widths |
| `freeze_rows` | the rows kept on screen above the ones scrolled; 0 |
| `freeze_columns` | the columns kept on screen left of the ones scrolled; 0 |
| `autofilter` | a filter over the range written, its first row the headers; `false` |
| `hidden` | the sheet hidden; `false`. A workbook shows one sheet at least: [close](workbook_writer/close.md) refuses one of every sheet hidden |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Orders", {.column_widths = {24, 10}, .freeze_rows = 1, .autofilter = true});
    w.write_row({"item", "amount"});
    w.write_row({"pen", 3});
    println(w.close().has_value());
}
```

Output:

```text
true
```

## See also

- [add_sheet](workbook_writer/add_sheet.md)
- [sgcl::office](README.md)
