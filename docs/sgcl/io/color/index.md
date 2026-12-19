[sgcl](../../README.md) › [io](../README.md) › [color](README.md)

# sgcl::io::color::index

```cpp
static constexpr color index(uint8_t n) noexcept;
```

Returns a colour of xterm's palette: 0–7 the basic colours, 8–15 their bright forms (the same as the named ones), 16–231
a cube of 6 × 6 × 6, 232–255 grays from dark to light.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the index |

## Return value

The colour.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::color::index(1) == io::color::red);
    println("{}", io::styled("o", io::color::index(208), io::color_support::palette).replace("\x1b", "^["));
}
```

Output:

```text
true
^[[38;5;208mo^[[0m
```

## See also

- [rgb](rgb.md)
- [sgcl::io::color](README.md)
