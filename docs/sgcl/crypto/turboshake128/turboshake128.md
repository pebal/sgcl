[sgcl](../../README.md) › [crypto](../README.md) › [turboshake128](README.md)

# sgcl::crypto::turboshake128::turboshake128

```cpp
explicit turboshake128(uint8_t domain = 0x1f);
```

Makes a sponge of 12 rounds with its input open, of the domain byte `domain`: the first byte of the padding, which
separates the uses of TurboSHAKE (RFC 9861 §2.2).

## Parameters

| Parameter | Description |
|---|---|
| `domain` | a byte of 0x01 to 0x7F; 0x1F by default |

## Complexity

Constant.

## Exceptions

`invalid_argument` when `domain` is 0 or above 0x7F.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::turboshake128 x(0x0b);
    x.update(string("leaf").as_span());
    println("{}", x.read(16) == crypto::turboshake128::of(string("leaf").as_span(), 16, 0x0b));
    try {
        crypto::turboshake128 wrong(0x80);
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true
sgcl::crypto::turboshake: a domain byte outside 0x01..0x7f
```

## See also

- [update](update.md): absorbs bytes
- [reset](reset.md): back to what the constructor made
- [sgcl::crypto::turboshake128](README.md)
