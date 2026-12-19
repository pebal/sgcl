[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::operator== (sgcl::office::cell)

```cpp
friend bool operator==(const cell& a, const cell& b) noexcept;
```

Whether the two cells hold the same value: the same kind, number, boolean, text, formula and format. Where they are
is not compared. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the cells |

## Return value

`true` when they are equal.

## Complexity

Linear in the lengths of the strings.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    office::style percent{.format = "0.0%"};
    auto day = time::date(2026, 3, 14).at(9, 30, time::zone::utc());
    w.write_row({"pen", office::cell_value(), office::cell_value(0.125, percent), true, day,
                 office::formula{"C1*2", 0.25}});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto row = office::workbook::from_bytes(book.data())->sheet_at(0)->read_all()->front();

    println("{} {}", row[0] == row[0], row[0] == row[2]);
}
```

Output:

```text
true false
```

## See also

- [sgcl::office::cell](README.md)
