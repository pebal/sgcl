[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::sheet_named

```cpp
expected<sheet, error> sheet_named(string_view name) const;
```

The sheet of a name, the name compared as it is written (case counts), taken as [sheet_at](sheet_at.md) takes it.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the sheet's name |

## Return value

The [sheet](../sheet/README.md), or the [error](../error/README.md): `invalid_argument` when the workbook has no
sheet of the name, and the errors of [sheet_at](sheet_at.md).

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
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Prices");
    w.write_row({"item", "price"});
    w.write_row({"pen", 1.5});
    w.write_row({"cup", 4.25});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();

    println(workbook.sheet_named("Prices")->dimension().to_string());
    println(workbook.sheet_named("prices").error().message());
}
```

Output:

```text
A1:B3
no sheet named "prices"
```

## See also

- [sheet_at](sheet_at.md)
- [sheet_names](sheet_names.md)
- [sgcl::office::workbook](README.md)
