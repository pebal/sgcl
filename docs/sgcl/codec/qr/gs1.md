[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::gs1

```cpp
bool gs1() const noexcept;
```

Whether the symbol holds GS1 data: FNC1 in the first position (GS1 QR Code). Its [text](text.md) is then the element
strings with their AIs in parentheses, `(01)09501101530003(17)250101`, and its [data](data.md) the element strings
as a scanner sends them, GS (0x1D) after each of a variable length. [encode](encode.md) writes no FNC1, so a symbol
made is never GS1.

## Parameters

None.

## Return value

Whether FNC1 stands first.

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
    codec::qr code = codec::qr::read(codec::qr::encode("(01)09501101530003")->to_image());
    println("{} {}", code.gs1(), code.text());
}
```

Output:

```text
false (01)09501101530003
```

## See also

- [barcode::gs1](../barcode/gs1.md)
- [sgcl::codec::qr](README.md)
