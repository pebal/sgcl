[sgcl](../../README.md) › [office](../README.md) › [cell_range](README.md)

# sgcl::office::cell_range::parse

```cpp
static expected<cell_range, error> parse(string_view a1) noexcept;
```

A range of its A1 text: `"B2:D9"`, `"A1"` for one cell, `"$A$1:$B$2"` (the `$` of an absolute reference read and
dropped), the letters in either case. Corners given the other way round (`"D9:B2"`) make the same range. A sheet's
name before the range is not read: `"Sheet1!A1"` is refused.

## Parameters

| Parameter | Description |
|---|---|
| `a1` | the text |

## Return value

The range, or an [error](../error/README.md) `corrupt` for a text that is no range or a reference past the grid
(row 1 048 576, column XFD).

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    println(office::cell_range::parse("$C$3:a1")->to_string());
    println(office::cell_range::parse("XFD1048576")->to_string());
    println(office::cell_range::parse("XFE1").error().message());
}
```

Output:

```text
A1:C3
XFD1048576
not a range of cells: "XFE1"
```

## See also

- [to_string](to_string.md)
- [sgcl::office::cell_range](README.md)
