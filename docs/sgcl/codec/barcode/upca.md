[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::upca

```cpp
static expected<barcode, error> upca(string_view digits);                        // (1)
static expected<barcode, error> upca(string_view digits, string_view add_on);    // (2)
```

Makes a UPC-A symbol of a GTIN-12: 11 digits and the check digit computed, or 12 whose last is checked; the symbol of EAN-13 with a first digit of 0, 95 modules.

- (2) With an add-on of 2 or 5 digits (EAN-2, EAN-5: a magazine's issue, a book's price) nine modules after
  the symbol, its digits' parities from their value (EAN-2: mod 4) or their checksum (EAN-5); [add_on](add_on.md)
  gives them back.

## Parameters

| Parameter | Description |
|---|---|
| `digits` | 11 or 12 decimal digits |
| `add_on` | (2) 2 or 5 decimal digits |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data the symbology does not hold, as the description says. Here: other than 11 or 12 digits, or a check digit that does not match; (2) an add-on of other than 2 or 5 digits.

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
    codec::barcode code = codec::barcode::upca("03600029145");
    println("{}: {} modules", code.text(), code.width());
}
```

Output:

```text
036000291452: 95 modules
```

## See also

- [upce](upce.md): its short form
- [ean13](ean13.md)
- [sgcl::codec::barcode](README.md)
