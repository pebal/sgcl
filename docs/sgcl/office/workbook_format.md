[sgcl](../README.md) › [office](README.md)

# sgcl::office::workbook_format

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    enum class workbook_format : uint8_t {
        xlsx,
        ods
    };
}
```

The format a [workbook_writer](workbook_writer/README.md) writes, a [workbook_write_options](workbook_write_options.md)'s
`format`. A reading needs none: [workbook::open](workbook/open.md) tells the format by the file's content.

| Value | Description |
|---|---|
| `xlsx` | Office Open XML SpreadsheetML (ECMA-376, transitional): Excel's `.xlsx` |
| `ods` | OpenDocument 1.3 spreadsheet: LibreOffice's `.ods` |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    office::workbook_write_options ods{.format = office::workbook_format::ods};
    auto w = office::workbook_writer::create(book, ods).value();
    w.add_sheet("Sheet1");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println(string(book.data()).substr(38, 46));
}
```

Output:

```text
application/vnd.oasis.opendocument.spreadsheet
```

## See also

- [workbook_write_options](workbook_write_options.md)
- [sgcl::office](README.md)
