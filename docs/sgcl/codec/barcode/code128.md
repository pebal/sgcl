[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::code128

```cpp
static expected<barcode, error> code128(string_view text);
```

Makes a Code 128 symbol (ISO/IEC 15417) of ASCII text, its characters 0 to 127. The text goes in the code sets A (capitals, digits and the control characters), B (capitals, small letters and digits) and C (pairs of digits), chosen for the fewest symbol characters by a shortest path over the text: a switch or a shift where it saves characters, set C for a run of digits. The symbol is the start character, the data, the checksum (the start's value and each character's value times its place, modulo 103) and the stop character, 11 modules a character and 13 for the stop.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the data, ASCII 0 to 127; a control character is shown as a space in [text](text.md) |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data the symbology does not hold, as the description says. Here: a character past 127, or no text. `errc::too_large` past the bound, "barcode: Code 128 holds at most 199 data symbol characters (199 letters, 398 digits), what barcode::read reads back": a text of more than 398 characters at entry, before any work, and one of more than 199 data symbol characters once encoded.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Notes

A symbol holds at most 199 data symbol characters, 200 with the checksum: 199 letters, 398 digits in set C, 133
characters of a text that shifts at each, fewer where the code set changes, since a switch or a shift is a symbol
character too. Why this figure: it is the longest symbol [read](read.md) reads back from the default
[to_image](to_image.md) kept as PNG under the default limits, so every symbol the writer makes reads back; the
writer's bound and the reader's are one constant. Lifting it takes readers that find such a
symbol, and the two raised together: a reader whose bound was raised to 65 534 characters, given such a symbol drawn with bars of 32 modules, never found
it and spent 21 s and 682 MB a failed read (measured 2026-11-06).

What a symbol holds, its modules (a byte a module), its text and its data, lies in managed memory, the modules at
their exact count: 3328 bytes at most at the bound (199 letters, 2224 modules; the blocks the managed heap gives,
measured in a Debug build, where the library counts them). The checksum is the standard's at every length.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode label = codec::barcode::code128("SGCL-2026-0001");
    println("{} modules, quiet zone {}, {}", label.width(), label.quiet_zone(), label.text());
    codec::barcode digits = codec::barcode::code128("123456789012");
    println("12 digits in set C: {} modules", digits.width());
    codec::barcode longest = codec::barcode::code128(string(398, '7'));
    println("{} digits read back: {}", longest.text().size(),
            codec::barcode::read(longest.to_image())->text() == longest.text());
    println("{}", codec::barcode::code128(string(399, '7')).error().message());
}
```

Output:

```text
178 modules, quiet zone 10, SGCL-2026-0001
12 digits in set C: 101 modules
398 digits read back: true
offset 0: barcode: Code 128 holds at most 199 data symbol characters (199 letters, 398 digits), what barcode::read reads back
```

## See also

- [gs1_128](gs1_128.md): Code 128 of GS1's element strings
- [to_image](to_image.md), [to_svg](to_svg.md)
- [sgcl::codec::barcode](README.md)
