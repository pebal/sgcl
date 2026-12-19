[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::datamatrix

```cpp
static expected<barcode, error> datamatrix(string_view text);         // (1)
static expected<barcode, error> datamatrix(span<const byte> data);    // (2)
```

Makes a Data Matrix symbol, ECC 200 (ISO/IEC 16022), the smallest square one that holds the data: its codewords in ASCII encodation (a pair of digits a codeword, a byte from 128 behind an upper shift), padded, followed by the Reed–Solomon check words of the symbol's blocks, placed in the symbol's data regions in the standard's order, each region inside its finder pattern (a solid L on the left and below, a clock track above and on the right). Sizes from 10 × 10 to 144 × 144.

1. A text, its bytes as they are. The text is only read, so it is taken as a
   [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
   `std::string_view`, a literal, a `char*`, a `const char*` or an array of `char`, each up to its NUL, as
   `std::string_view` reads them (a null pointer and an array without a NUL are not texts here), and a class of the
   program's that declares [family::text](../../core/family/text.md) over characters it keeps (an
   `as_string_view()` or an `as_slice()` of its own). A text built per call, a document's node, gives its
   `.as_string()` at the call.
2. Bytes as they are, read where they lie: a `vector<byte>`, an [array](../../core/array/README.md)`<byte, N>`, a
   `slice<const byte>`, a `span`, a `std::vector<byte>`.

- (1–2) No argument converts to both forms: a text goes to (1) and bytes to (2).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the data |
| `data` | the data as bytes |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for no data, `errc::too_large` for more
than a 144 × 144 symbol holds (1558 codewords). A text or bytes of more than 3116 are refused so at entry, before the
data is copied or a codeword made: 3116 digits, two a codeword, are the most the largest symbol holds.

## Complexity

Linear in the data and in the modules of the symbol.

## Exceptions

None.

## Notes

Only ASCII encodation is written; a text C40 or Text encodation would pack tighter (long runs of capitals) may take a size more than the smallest a reader could take, and every reader reads it.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode tag = codec::barcode::datamatrix("SGCL 1.0.0");
    println("{}x{} modules", tag.width(), tag.height());
    codec::barcode digits = codec::barcode::datamatrix("123456789012345678");
    println("18 digits: {}x{}", digits.width(), digits.height());
}
```

Output:

```text
16x16 modules
18 digits: 16x16
```

## See also

- [aztec](aztec.md)
- [to_image](to_image.md), [to_svg](to_svg.md)
- [sgcl::codec::barcode](README.md)
