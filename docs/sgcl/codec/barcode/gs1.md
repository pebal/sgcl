[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::gs1

```cpp
bool gs1() const noexcept;
```

Whether the symbol holds GS1 data: GS1-128, GS1 DataMatrix ([gs1_datamatrix](gs1_datamatrix.md)), GS1 DataBar, or a
2D symbol whose data begins with FNC1. Its [text](text.md) is then the element strings with their AIs in parentheses,
the form [gs1_128](gs1_128.md) takes, and its [data](data.md) the element strings as a scanner sends them. A symbol
read gives its element strings as it carries them, unchecked. The writers check each AI's format and the check digits
of the SSCC (00) and the GTINs of 01 and 02 only; not the other keys' check digits (03's GTIN, the GLNs of 410 to
417, the GSRNs of 8017 and 8018 and the others), the check character pairs of 8013 and 8014, nor the data
relationships of section 4.13, which [gs1_128](gs1_128.md) lists with what checking them takes.

## Parameters

None.

## Return value

Whether it holds GS1 data.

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
    codec::image label = codec::barcode::gs1_128("(01)09501101530003(10)AB-123")->to_image();
    codec::barcode code = codec::barcode::read(label);
    println("{} {}", code.gs1(), code.text());
}
```

Output:

```text
true (01)09501101530003(10)AB-123
```

## See also

- [gs1_128](gs1_128.md), [gs1_datamatrix](gs1_datamatrix.md), [databar](databar.md)
- [sgcl::codec::barcode](README.md)
