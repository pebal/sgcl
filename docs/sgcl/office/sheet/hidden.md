[sgcl](../../README.md) › [office](../README.md) › [sheet](README.md)

# sgcl::office::sheet::hidden

```cpp
bool hidden() const;
```

Whether the sheet is hidden: XLSX's `state` hidden or very hidden, an ODS table whose style does not display it. A
hidden sheet is read as any other.

## Parameters

None.

## Return value

`true` when it is hidden.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the sheet is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Report");
    w.add_sheet("Lookup", {.hidden = true});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();
    println("{} {}", workbook.sheet_at(0)->hidden(), workbook.sheet_at(1)->hidden());
}
```

Output:

```text
false true
```

## See also

- [sheet_options](../sheet_options.md)
- [sgcl::office::sheet](README.md)
