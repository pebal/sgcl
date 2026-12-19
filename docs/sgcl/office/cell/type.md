[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::type

```cpp
kind type() const noexcept;
```

The kind of the cell's value: `empty`, `number`, `text`, `boolean`, `date` or `error`
([cell::kind](../cell-kind.md)). An integer written is read as a `number`.

## Parameters

None.

## Return value

The kind.

## Complexity

Constant.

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

    using k = office::cell::kind;
    for (const auto& c : row) {
        auto t = c.type();
        println(t == k::number ? "number" : t == k::text ? "text" : t == k::boolean ? "boolean"
                : t == k::date ? "date" : t == k::error ? "error" : "empty");
    }
}
```

Output:

```text
text
empty
number
boolean
date
number
```

## See also

- [cell::kind](../cell-kind.md)
- [sgcl::office::cell](README.md)
