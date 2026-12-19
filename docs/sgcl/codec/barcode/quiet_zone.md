[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::quiet_zone

```cpp
uint32_t quiet_zone() const noexcept;
```

The light margin the symbology asks for round the symbol, in modules: 10 for Code 128, GS1-128 and ITF, 11 for EAN-13 (its left one; the right one is 7), 7 for EAN-8, 9 for UPC-A and UPC-E, 1 for Data Matrix and Aztec. [to_image](to_image.md) and [to_svg](to_svg.md) leave it unless told another border.

## Parameters

None.

## Return value

The modules of the quiet zone.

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
    println("{} {}", codec::barcode::code128("A")->quiet_zone(), codec::barcode::datamatrix("A")->quiet_zone());
}
```

Output:

```text
10 1
```

## See also

- [to_image](to_image.md)
- [sgcl::codec::barcode](README.md)
