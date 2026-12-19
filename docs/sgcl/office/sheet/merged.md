[sgcl](../../README.md) › [office](../README.md) › [sheet](README.md)

# sgcl::office::sheet::merged

```cpp
expected<vector<cell_range>, error> merged() const;
```

The sheet's merged ranges, in the file's order. A merged range's value is its first cell's; the other cells of it
are read as the file has them (empty, as a writer leaves them).

## Parameters

None.

## Return value

The ranges, or the [error](../error/README.md) of reading the sheet's part (XLSX: `corrupt` for a merged range that
is no range); of an encrypted workbook whose bytes nothing authenticates, `wrong_password` with the one message of
[workbook::open](../workbook/open.md#how-it-works).

## Complexity

ODS: linear in the ranges (they were found when the workbook was opened). XLSX: linear in the bytes of the sheet's
part, read through to its merged cells.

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
    w.add_sheet("Sheet1");
    w.write_row({"Quarter 1", office::cell_value(), "Quarter 2"});
    w.merge(office::cell_range::parse("A1:B1").value());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto sheet = office::workbook::from_bytes(book.data())->sheet_at(0).value();
    auto merged = sheet.merged().value();
    for (const auto& r : merged) {
        println(r.to_string());
    }
}
```

Output:

```text
A1:B1
```

## See also

- [workbook_writer::merge](../workbook_writer/merge.md)
- [sgcl::office::sheet](README.md)
