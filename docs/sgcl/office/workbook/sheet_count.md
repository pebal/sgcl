[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::sheet_count

```cpp
size_t sheet_count() const;
```

How many sheets the workbook has, hidden ones included.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the workbook is an empty handle (default-constructed).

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

    println(workbook.sheet_count());
}
```

Output:

```text
1
```

## See also

- [sheet_at](sheet_at.md)
- [sgcl::office::workbook](README.md)
