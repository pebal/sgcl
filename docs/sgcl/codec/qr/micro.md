[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::micro

```cpp
bool micro() const noexcept;
```

Whether the symbol is a Micro QR code (ISO/IEC 18004's M1 to M4): one finder pattern, 11, 13, 15 or 17 modules a
side, for a few characters on a small part. Its [version](version.md) is then 1 to 4 (M1 to M4), its
[size](size.md) 9 + 2 · version, its [correction](correction.md) `detection` (M1), `low`, `medium` or `quartile`
(M4 only). [encode](encode.md) makes one when `options.micro` is set; [read](read.md) reads both kinds.

## Parameters

None.

## Return value

Whether it is Micro QR.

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
    codec::image mark = codec::qr::encode("A1-77", {.micro = true})->to_image(6);
    codec::qr code = codec::qr::read(mark);
    println("{} M{} {} {}", code.text(), code.version(), code.micro(), code.size());
}
```

Output:

```text
A1-77 M2 true 13
```

## See also

- [options](../qr-options.md), [level](../qr-level.md)
- [sgcl::codec::qr](README.md)
