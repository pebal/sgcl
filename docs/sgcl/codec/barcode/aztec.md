[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::aztec

```cpp
static expected<barcode, error> aztec(string_view text, const aztec_options& o = {});         // (1)
static expected<barcode, error> aztec(span<const byte> data, const aztec_options& o = {});    // (2)
```

Makes an Aztec symbol (ISO/IEC 24778), the smallest that holds the data with the error correction asked: compact (1 to 4 layers, 15 to 27 modules a side) where allowed and enough, full (1 to 32 layers, to 151) otherwise. The data are coded in the five modes of the standard (capitals, small letters, the mixed and punctuation characters, digits) with their latches and shifts, and a byte no mode holds behind a binary shift; the bits are cut into codewords of the symbol's size with the standard's stuffing, the check words are Reed–Solomon's, and the codewords go round the bullseye layer by layer, the mode message (the layers and the data words, with check words of its own) in the ring at the bullseye's edge.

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
| `o` | the correction and whether a compact symbol may be made ([aztec_options](../barcode-aztec_options.md)); 23 percent and compact allowed unless told |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for no data, `errc::too_large` for more than 32 layers hold at the correction asked.

## Complexity

Linear in the data and in the modules of the symbol.

## Exceptions

`invalid_argument` for `o.correction` outside 5 to 95.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode ticket = codec::barcode::aztec("TICKET 0042 WARSAW-KRAKOW 2026-10-06");
    println("{}x{} modules", ticket.width(), ticket.height());
    codec::barcode full = codec::barcode::aztec("TICKET 0042", {.compact = false});
    println("full: {}x{}", full.width(), full.height());
}
```

Output:

```text
23x23 modules
full: 19x19
```

## See also

- [aztec_options](../barcode-aztec_options.md)
- [datamatrix](datamatrix.md), [pdf417](pdf417.md)
- [sgcl::codec::barcode](README.md)
