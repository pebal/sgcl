[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::sheet_at

```cpp
expected<sheet, error> sheet_at(size_t index) const;
```

The sheet of an index, from 0, in the workbook's order. An XLSX sheet whose part declares no dimension has its rows
read once here for its [dimension](../sheet/dimension.md), and its errors (`limit_exceeded` past `max_cells`) are
this call's.

## Parameters

| Parameter | Description |
|---|---|
| `index` | the sheet's index, from 0 |

## Return value

The [sheet](../sheet/README.md), or the [error](../error/README.md): `invalid_argument` for an index past the
sheets, the errors of reading an XLSX sheet's part for its dimension (of an encrypted workbook whose bytes nothing
authenticates, `wrong_password` with the one message of [open](open.md#how-it-works)).

## Complexity

Constant; linear in the sheet's part when it declares no dimension.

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

    println(workbook.sheet_at(0)->name());
    println(workbook.sheet_at(1).error().message());
}
```

Output:

```text
Prices
no sheet 1 (the workbook has 1)
```

## See also

- [sheet_named](sheet_named.md)
- [sgcl::office::workbook](README.md)
