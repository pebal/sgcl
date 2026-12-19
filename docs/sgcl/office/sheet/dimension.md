[sgcl](../../README.md) › [office](../README.md) › [sheet](README.md)

# sgcl::office::sheet::dimension

```cpp
cell_range dimension() const;
```

The cells the sheet uses: what the file declares (XLSX's `dimension`), else the extent of the cells its rows hold, a
cell with a formula and no value included. An empty sheet's is A1.

## Parameters

None.

## Return value

The range.

## Complexity

Constant: the range was found when the sheet was taken.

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

    println(workbook.sheet_at(0)->dimension().to_string());
}
```

Output:

```text
A1:B3
```

## See also

- [cell_range](../cell_range/README.md)
- [sgcl::office::sheet](README.md)
