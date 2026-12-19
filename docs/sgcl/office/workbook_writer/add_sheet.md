[sgcl](../../README.md) › [office](../README.md) › [workbook_writer](README.md)

# sgcl::office::workbook_writer::add_sheet

```cpp
expected<void, error> add_sheet(const string& name, const sheet_options& o = {});
```

A new sheet, after the ones before it; the rows written after it are its rows, from row 1. The sheet before it is
finished: no more rows or merges go to it. A name is 1 to 31 characters, none of `[ ] : * ? / \` or a control
character, not starting or ending with `'`, and not the name of a sheet before it as Excel compares names (case
alike).

## Parameters

| Parameter | Description |
|---|---|
| `name` | the sheet's name |
| `o` | how it is written ([sheet_options](../sheet_options.md)) |

## Return value

Nothing, or the [error](../error/README.md): `invalid_argument` for a name refused, a name given twice, more than
65 535 sheets, a call after [close](close.md); a failure of the stream (`io`); an error kept from before.

## Complexity

Constant, and linear in the sheets for the comparison of the name.

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    println(w.add_sheet("Plan").has_value());
    println(w.add_sheet("PLAN").error().message());
    println(w.add_sheet("Fact").error().message());
}
```

Output:

```text
true
a sheet name given twice: "PLAN"
a sheet name given twice: "PLAN"
```

## See also

- [sheet_options](../sheet_options.md)
- [write_row](write_row.md)
- [sgcl::office::workbook_writer](README.md)
