[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::ean8

```cpp
static expected<barcode, error> ean8(string_view digits);
```

Makes an EAN-8 symbol of a GTIN-8: 7 digits and the check digit computed, or 8 whose last is checked; four digits in set A on the left and four in set C on the right, 67 modules.

## Parameters

| Parameter | Description |
|---|---|
| `digits` | 7 or 8 decimal digits |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data the symbology does not hold, as the description says. Here: other than 7 or 8 digits, or a check digit that does not match.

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
    codec::barcode code = codec::barcode::ean8("9638507");
    println("{}: {} modules", code.text(), code.width());
}
```

Output:

```text
96385074: 67 modules
```

## See also

- [ean13](ean13.md)
- [sgcl::codec::barcode](README.md)
