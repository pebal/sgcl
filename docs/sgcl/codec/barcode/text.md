[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::text

```cpp
string text() const;
```

What a reader shows of the symbol: the digits with their check digit for EAN, UPC and ITF (an add-on apart, [add_on](add_on.md)), the element strings with their AIs in parentheses for GS1-128, GS1 DataMatrix and GS1 DataBar, the data between the start and stop letters for Codabar, the data as given for Code 128 (a control character as a space), Code 39, Code 93, Data Matrix, Aztec and PDF417. Of a symbol read, the same: a 2D symbol's data as UTF-8 by its ECI (no ECI: UTF-8 where the bytes are, else ISO-8859-1), its bytes as carried in [data](data.md). A segment of Big5, GB2312, EUC-KR, GBK or GB18030 (ECI 28 to 32) in a Data Matrix, Aztec or PDF417 symbol is not decoded yet, as in a [QR code](../qr/text.md): its ASCII bytes stay, every other byte is U+FFFD, and [data](data.md) has them as they are.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", codec::barcode::ean13("400638133393")->text());
    println("{}", codec::barcode::upce("042526")->text());
}
```

Output:

```text
4006381333931
00425261
```

## See also

- [ean13](ean13.md), [upce](upce.md)
- [sgcl::codec::barcode](README.md)
