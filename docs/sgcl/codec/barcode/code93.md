[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::code93

```cpp
static expected<barcode, error> code93(string_view text);
```

Makes a Code 93 symbol (AIM USS-93): any ASCII 0 to 127, the 43 characters of Code 39 directly and the others as a
shift character of its own and a letter, each character nine modules of three bars and three spaces, between
start and stop, with its two check characters C and K, which a reader verifies and does not show.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the characters, ASCII |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for no text or a byte past 127;
`errc::too_large` past the bound, "barcode: Code 93 holds at most 118 values of data (full ASCII's pairs among
them), what barcode::read reads back": a text of more than 118 characters at entry, before any work, and more than
118 values once encoded.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Notes

A symbol holds at most 118 values of data, 120 with the check characters C and K: 118 capitals or digits, 59
characters outside Code 39's set, each a shift and a letter. Why this figure: it is the longest symbol
[read](read.md) reads back from the default [to_image](to_image.md) kept as PNG under the default limits, so every
symbol the writer makes reads back; the writer's bound and the reader's are one constant. Lifting it takes
readers that find such a symbol, and the two raised together: a reader whose bound was raised to 65 534 characters,
given such a symbol drawn with bars of 32 modules, never found it and spent 19 s and 619 MB a failed read (measured
2026-11-06).

What a symbol holds, its modules (a byte a module), its text and its data, lies in managed memory, the modules at
their exact count: 1688 bytes at most at the bound (full ASCII; the blocks the managed heap gives, measured in a
Debug build, where the library counts them). The check characters are the standard's at every length.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image tag = codec::barcode::code93("Serial 0042")->to_image(2);
    println("{}", codec::barcode::read(tag)->text());
    codec::barcode longest = codec::barcode::code93(string(118, 'A'));
    println("{} read back: {}", longest.text().size(),
            codec::barcode::read(longest.to_image())->text() == longest.text());
    println("{}", codec::barcode::code93(string(119, 'A')).error().message());
}
```

Output:

```text
Serial 0042
118 read back: true
offset 0: barcode: Code 93 holds at most 118 values of data (full ASCII's pairs among them), what barcode::read reads back
```

## See also

- [code39](code39.md)
- [sgcl::codec::barcode](README.md)
