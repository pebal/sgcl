[sgcl](../README.md) › [office](README.md) › [style](style.md)

# sgcl::office::style::align

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct style {
        enum class align : uint8_t {
            general,
            left,
            center,
            right
        };
    };
}
```

The horizontal alignment of a written cell, a [style](style.md)'s `horizontal`.

| Value | Description |
|---|---|
| `general` | as the program that opens the file aligns a value: numbers and dates right, texts left |
| `left` | to the cell's left edge |
| `center` | centered |
| `right` | to the cell's right edge |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    office::style title{.bold = true, .horizontal = office::style::align::center};
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    w.write_row({office::cell_value("Report", title)});
    println(w.close().has_value());
}
```

Output:

```text
true
```

## See also

- [style](style.md)
