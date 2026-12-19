[sgcl](../../README.md) › [office](../README.md) › [error](README.md)

# sgcl::office::error::cell

```cpp
const string& cell() const noexcept;
```

The cell the error is about, in A1 notation (`"B17"`), when it is one cell's: a value of the wrong type for the
field it fills, a shared string's index past the table, a text too long for a cell of the format. Empty otherwise.

## Parameters

None.

## Return value

The cell, or an empty string.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct order {
    string item;
    double amount = 0;

    void describe(field_list& f) {
        f.add("item", item);
        f.add("amount", amount);
    }
};

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Orders");
    w.write_row({"item", "amount"});
    w.write_row({"pen", 1.5});
    w.write_row({"cup", "two"});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto sheet = office::workbook::from_bytes(book.data())->sheet_at(0).value();
    for (auto& o : sheet.rows_as<order>()) {
        if (!o) {
            println(o.error().cell());
            println(o.error().message());
        }
    }
}
```

Output:

```text
B3
B3: amount: a cell of another type than the field's
```

## See also

- [part](part.md)
- [message](message.md)
- [sgcl::office::error](README.md)
