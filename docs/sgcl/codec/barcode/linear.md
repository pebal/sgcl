[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::linear

```cpp
bool linear() const noexcept;
```

Whether the symbol is linear (Code 128, GS1-128, EAN, UPC, ITF, Code 39, Code 93, Codabar, GS1 DataBar in one row):
one row of bars, read across. A linear symbol is as long as its writer allows: each symbology's bound is what
[read](read.md) reads back from the default [to_image](to_image.md), on the writer's page.

## Parameters

None.

## Return value

`true` for a linear symbol, `false` for Data Matrix, Aztec, PDF417 and a stacked DataBar.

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
    println("{} {}", codec::barcode::code128("A")->linear(), codec::barcode::aztec("A")->linear());
}
```

Output:

```text
true false
```

## See also

- [height](height.md)
- [sgcl::codec::barcode](README.md)
