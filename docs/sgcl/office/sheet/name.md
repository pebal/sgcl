[sgcl](../../README.md) › [office](../README.md) › [sheet](README.md)

# sgcl::office::sheet::name

```cpp
const string& name() const;
```

The sheet's name, as the workbook lists it.

## Parameters

None.

## Return value

The name.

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
    w.add_sheet("Prices");
    w.write_row({"item", "price"});
    w.write_row({"pen", 1.5});
    w.write_row({"cup", 4.25});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();

    println(workbook.sheet_at(0)->name());
}
```

Output:

```text
Prices
```

## See also

- [workbook::sheet_names](../workbook/sheet_names.md)
- [sgcl::office::sheet](README.md)
