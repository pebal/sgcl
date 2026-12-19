[sgcl](../README.md) › [office](README.md)

# sgcl::office::style

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct style {
        enum class align : uint8_t;

        string format;
        bool bold = false;
        bool italic = false;
        bool wrap = false;
        optional<uint32_t> fill;
        optional<uint32_t> color;
        align horizontal = align::general;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::style` is how a written cell looks: its number format, bold, italic, wrapped, its background and its
text's color, its horizontal alignment. A fields struct given with a value to a
[cell_value](cell_value/README.md)`(value, style)`. Equal styles share one record of the file, so a style given to
every cell of a column costs the file one record.

## Rules

- A value, compared with `==`.
- The default style is no style: a cell of it is written with none.
- A date written with no `format` gets `yyyy-mm-dd`, or `yyyy-mm-dd hh:mm:ss` when it has a time of day.

## Member types

| Type | Definition |
|---|---|
| [align](style-align.md) | `general`, `left`, `center`, `right` |

## Member objects

| Object | Description |
|---|---|
| `format` | a number format's code (`"0.00"`, `"#,##0"`, `"0.0%"`, `"yyyy-mm-dd"`); empty: General |
| `bold` | bold text; `false` |
| `italic` | italic text; `false` |
| `wrap` | the text wrapped to the column's width; `false` |
| `fill` | the background, `0xRRGGBB`; none by default |
| `color` | the text's color, `0xRRGGBB`; the default color by default |
| `horizontal` | the horizontal alignment ([style::align](style-align.md)); `general`, numbers right and texts left |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    office::style money{.format = "#,##0.00", .bold = true, .fill = 0xFFF2CC};
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    w.write_row({"total", office::cell_value(1234567.891, money)});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto row = office::workbook::from_bytes(book.data())->sheet_at(0)->read_all()->front();
    println("{} {}", row[1].format(), row[1].to_string());
}
```

Output:

```text
#,##0.00 1,234,567.89
```

## See also

- [cell_value](cell_value/README.md)
- [sgcl::office](README.md)
