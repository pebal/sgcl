[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::databar_expanded

```cpp
static expected<barcode, error> databar_expanded(string_view text,
                                                 const databar_expanded_options& o = {});
```

Makes a GS1 DataBar Expanded symbol of element strings as [gs1_128](gs1_128.md) takes them: up to 74 digits or 41
letters in up to 22 characters, the GTIN's (01) compressed (its 13 digits in 44 bits, the check digit left for the
reader), the rest in GS1's general-purpose fields of digit pairs, letters and ISO 646; each pair of characters around
a finder pattern of the sequence its count names. `o.segments` (2 to 20, even) cuts it into rows of that many
characters (Expanded Stacked). The barcode of variable-measure fresh food: weight, price, sell-by date.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the element strings, each AI in parentheses |
| `o` | the segments a row ([databar_expanded_options](../barcode-databar_expanded_options.md)) |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data GS1 does not take (as
[gs1_128](gs1_128.md) says: an AI the GS1 General Specifications, Release 26.0, do not assign, data outside its AI's
format, a character outside its set (`#`, `$`, `@` outside set 82), an SSCC (00) or a GTIN of 01 or 02 whose check
digit does not match; the symbol does not carry (01)'s check digit, a reader computes it, and a wrong one would read
as another GTIN), or segments outside 2 to 20 or odd; `errc::too_large`, "barcode: more data than DataBar Expanded
holds (22 characters)", past 22 symbol characters, and for a text of more than 125 characters at entry, before any
work.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Notes

A text of more than 125 characters cannot fit and is refused before it is read. The symbol's 21 data characters hold
252 bits (the other is the check character, the symbol's first). (01) and its fourteen digits, 18 characters of
text, take 48 of them; every other character of data takes at least 3.5 (two digits in 7), and an element string's
text has two parentheses beside at least three characters of data, 5 / 3 of them: at most 114 characters with the
GTIN first, 116 without it.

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
    codec::image label =
        codec::barcode::databar_expanded("(01)98898765432106(3202)012345(15)991231")->to_image(2);
    codec::barcode code = codec::barcode::read(label);
    println("{} {}", code.text(), code.gs1());
}
```

Output:

```text
(01)98898765432106(3202)012345(15)991231 true
```

## See also

- [databar_expanded_options](../barcode-databar_expanded_options.md)
- [databar](databar.md)
- [sgcl::codec::barcode](README.md)
