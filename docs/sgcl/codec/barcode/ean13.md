[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::ean13

```cpp
static expected<barcode, error> ean13(string_view digits);                        // (1)
static expected<barcode, error> ean13(string_view digits, string_view add_on);    // (2)
```

Makes an EAN-13 symbol (ISO/IEC 15420) of a GTIN-13: 12 digits and the check digit computed (from the right, weights 3 and 1, the complement to 10), or 13 digits whose last is checked. The first digit is carried by the parities of the six on the left (sets A and B), the six on the right are in set C, between the guard bars, 95 modules in all.

- (2) With an add-on of 2 or 5 digits (EAN-2, EAN-5: a magazine's issue, a book's price) nine modules after
  the symbol, its digits' parities from their value (EAN-2: mod 4) or their checksum (EAN-5); [add_on](add_on.md)
  gives them back.

## Parameters

| Parameter | Description |
|---|---|
| `digits` | 12 or 13 decimal digits |
| `add_on` | (2) 2 or 5 decimal digits |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data the symbology does not hold, as the description says. Here: other than 12 or 13 digits, or a check digit that does not match; (2) an add-on of other than 2 or 5 digits.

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
    codec::barcode code = codec::barcode::ean13("590123412345");
    codec::image bars = code.to_image({.scale = 1, .border = 0});
    println("{}: {} modules, bars {} tall", code.text(), code.width(), bars.height());
    println("{}", codec::barcode::ean13("5901234123458").error().message());
}
```

Output:

```text
5901234123457: 95 modules, bars 69 tall
offset 0: barcode: a check digit that does not match
```

## See also

- [ean8](ean8.md), [upca](upca.md), [upce](upce.md)
- [text](text.md): the digits with their check
- [sgcl::codec::barcode](README.md)
