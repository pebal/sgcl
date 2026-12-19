[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::dark

```cpp
bool dark(uint32_t x, uint32_t y) const;
```

Whether the module at column `x`, row `y` is dark, (0, 0) the top left, the quiet zone not counted; a linear symbol's bars are row 0.

## Parameters

| Parameter | Description |
|---|---|
| `x` | the column, 0 to `width() − 1` |
| `y` | the row, 0 to `height() − 1` |

## Return value

`true` for a dark module.

## Complexity

Constant.

## Exceptions

`out_of_range` for a module past the symbol.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode code = codec::barcode::ean8("9638507");
    for (uint32_t x : range(11)) {
        print("{}", code.dark(x, 0) ? '#' : '.');
    }
    println("");
}
```

Output:

```text
#.#...#.##.
```

## See also

- [width](width.md), [height](height.md)
- [to_image](to_image.md)
- [sgcl::codec::barcode](README.md)
