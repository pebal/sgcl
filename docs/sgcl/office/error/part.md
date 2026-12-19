[sgcl](../../README.md) › [office](../README.md) › [error](README.md)

# sgcl::office::error::part

```cpp
const string& part() const noexcept;
```

Where in the file the error was found: the part of the package (`"xl/worksheets/sheet2.xml"`, `"content.xml"`,
`"mimetype"`), the block of an Avro container (`"block 3"`), the message of an Arrow file or stream. Empty for an
error that is not the data's: a file that does not open, a mistake of the calls to a writer.

## Parameters

None.

## Return value

The part, or an empty string.

## Complexity

Constant.

## Exceptions

None.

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
    w.write_row({1, 2});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    office::sheet_read_options small{.max_cells = 1};
    auto all = office::workbook::from_bytes(book.data(), small)->sheet_at(0)->read_all();
    println("[{}]", all.error().part());
    println(all.error().message());
}
```

Output:

```text
[content.xml]
content.xml: the rows repeated past sheet_read_options::max_cells
```

## See also

- [cell](cell.md)
- [message](message.md)
- [sgcl::office::error](README.md)
