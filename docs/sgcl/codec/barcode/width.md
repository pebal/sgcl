[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::width

```cpp
uint32_t width() const noexcept;
```

The modules across the symbol, the quiet zone not counted: the narrowest bar's width times the bars and spaces of a linear symbol, the columns of a 2D one.

## Parameters

None.

## Return value

The modules across.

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
    println("{} {}", codec::barcode::ean13("590123412345")->width(), codec::barcode::datamatrix("A")->width());
}
```

Output:

```text
95 10
```

## See also

- [height](height.md)
- [dark](dark.md)
- [sgcl::codec::barcode](README.md)
