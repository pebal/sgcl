[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::upce

```cpp
static expected<barcode, error> upce(string_view digits);                        // (1)
static expected<barcode, error> upce(string_view digits, string_view add_on);    // (2)
```

Makes a UPC-E symbol: six digits that stand for a UPC-A number whose zeros they leave out (the last of the six says where), its number system 0 or 1 and its check digit carried by the parities of the six. Six digits are of number system 0; seven begin with the number system; eight end with the check digit, which is checked. The check digit is the UPC-A number's; 51 modules.

- (2) With an add-on of 2 or 5 digits (EAN-2, EAN-5: a magazine's issue, a book's price) nine modules after
  the symbol, its digits' parities from their value (EAN-2: mod 4) or their checksum (EAN-5); [add_on](add_on.md)
  gives them back.

## Parameters

| Parameter | Description |
|---|---|
| `digits` | 6, 7 or 8 decimal digits |
| `add_on` | (2) 2 or 5 decimal digits |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data the symbology does not hold, as the description says. Here: other than 6 to 8 digits, a number system other than 0 or 1, or a check digit that does not match; (2) an add-on of other than 2 or 5 digits.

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
    codec::barcode code = codec::barcode::upce("0425261");
    println("{}: {} modules", code.text(), code.width());
}
```

Output:

```text
04252614: 51 modules
```

## See also

- [upca](upca.md): the long form
- [sgcl::codec::barcode](README.md)
