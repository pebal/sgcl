[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::sheet_names

```cpp
vector<string> sheet_names() const;
```

The sheets' names, in the workbook's order, hidden ones included.

## Parameters

None.

## Return value

The names.

## Complexity

Linear in the sheets.

## Exceptions

`std::logic_error` when the workbook is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    office::workbook_write_options ods{.format = office::workbook_format::ods};
    auto w = office::workbook_writer::create(book, ods).value();
    w.add_sheet("2025");
    w.add_sheet("2026");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    for (const auto& name : office::workbook::from_bytes(book.data())->sheet_names()) {
        println(name);
    }
}
```

Output:

```text
2025
2026
```

## See also

- [sheet_named](sheet_named.md)
- [sgcl::office::workbook](README.md)
