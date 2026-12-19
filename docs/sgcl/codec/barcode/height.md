[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::height

```cpp
uint32_t height() const noexcept;
```

The rows of modules of the symbol: 1 for a linear symbol, whose bars are one row drawn as tall as [to_image](to_image.md) is told, the rows of a 2D one.

## Parameters

None.

## Return value

The rows.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{} {}", codec::barcode::ean13("590123412345")->height(), codec::barcode::datamatrix("A")->height());
}
```

Output:

```text
1 10
```

## See also

- [width](width.md)
- [linear](linear.md)
- [sgcl::codec::barcode](README.md)
