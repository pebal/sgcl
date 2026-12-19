[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::gs1_datamatrix

```cpp
static expected<barcode, error> gs1_datamatrix(string_view text);
```

Makes a GS1 DataMatrix: Data Matrix ECC 200 whose first codeword is FNC1, its data GS1's element strings written as
[gs1_128](gs1_128.md) takes them, `(01)09506000134352(17)271231(10)A1B2(21)7Q9X`, FNC1 after each of a variable
length but the last; the smallest square symbol. Each element string is checked against the GS1 General
Specifications, Release 26.0, as [gs1_128](gs1_128.md) says: an AI they assign, its data of that AI's format, the
check digit of an SSCC or of a GTIN of 01 or 02. The mark of medicine packs under the EU's Falsified Medicines
Directive and of parts and devices (UDI). Its [text](text.md) is the element strings as given, [gs1](gs1.md) true.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the element strings, each AI in parentheses |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data not in parentheses, an AI of other
than two to four digits or without data, an AI the specifications do not assign, data outside its AI's format, an
SSCC (00) or a GTIN of 01 or 02 whose check digit does not match (as [gs1_128](gs1_128.md) says); `errc::too_large` past
144 × 144, and for a text of more than 5193 characters before any work: an element string's text has two parentheses
beside at least three characters of data, so a longer text holds more than the 3116 digits the largest symbol takes
([datamatrix](datamatrix.md)).

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Notes

Not checked, as [gs1_128](gs1_128.md) lists: the check digits of the keys other than the SSCC (00) and the GTINs of
01 and 02 (the Made-to-Order GTIN of 03, the GLNs of 410 to 417, the GSRNs of 8017 and 8018 and the others), the
check character pairs of the GMN (8013) and the HIDRI (8014), what a value means beyond its characters (a date's
month), and the data relationships of section 4.13: `(01)09501101530003(02)09501101530003`, a pair Table 4-4
forbids, is made. An AI the specifications assign after Release 26.0 is refused until the library's table is made
from that release.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode pack =
        codec::barcode::gs1_datamatrix("(01)09506000134352(17)271231(10)A1B2(21)7Q9X");
    println("{}x{} {}", pack.width(), pack.height(), pack.gs1());
    println("{}", codec::barcode::read(pack.to_image(4))->text());
    println("{}", codec::barcode::gs1_datamatrix("(10)A#B$C@D").error().message());
}
```

Output:

```text
22x22 true
(01)09506000134352(17)271231(10)A1B2(21)7Q9X
offset 0: barcode: GS1 data of a character outside its AI's character set
```

## See also

- [datamatrix](datamatrix.md), [gs1_128](gs1_128.md)
- [sgcl::codec::barcode](README.md)
