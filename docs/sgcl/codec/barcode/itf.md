[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::itf

```cpp
static expected<barcode, error> itf(string_view digits);
```

Makes an Interleaved 2 of 5 symbol (ISO/IEC 16390) of an even number of digits: each pair of digits five bars and the five spaces between them, two of the five wide (3 modules) and three narrow, between the start (four narrow elements) and the stop (a wide bar, a narrow space, a narrow bar). No check digit is added: an ITF-14 is its 14 digits, its own check among them.

## Parameters

| Parameter | Description |
|---|---|
| `digits` | an even number of decimal digits |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for data the symbology does not hold, as the description says. Here: no digits, an odd number of them, or a character that is not a digit. `errc::too_large` for more than 82 digits, before any work: "barcode: ITF holds at most 82 digits, what barcode::read reads back".

## Complexity

Linear in the digits.

## Exceptions

None.

## Notes

A symbol holds at most 82 digits, 41 pairs: an even count, so 82 is the most ITF takes; 83 digits are refused as too
large before their oddness is looked at. Why this figure: it is the longest symbol [read](read.md) reads back from
the default [to_image](to_image.md) kept as PNG under the default limits, so every symbol the writer makes reads
back; the writer's bound and the reader's are one constant. Lifting it takes readers that find such a symbol,
and the two raised together: a reader whose bound was raised to 65 534 characters, given such a symbol drawn with bars of 32 modules,
never found it and spent 16.5 s and 777 MB a failed read (measured 2026-11-06).

What a symbol holds, its modules (a byte a module), its text and its data, lies in managed memory, the modules at
their exact count: 1052 bytes at most at the bound (82 digits; the blocks the managed heap gives, measured in a Debug
build, where the library counts them).

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode carton = codec::barcode::itf("15400141288763");
    println("{}: {} modules", carton.text(), carton.width());
    codec::barcode longest = codec::barcode::itf(string(82, '1'));
    println("{} digits read back: {}", longest.text().size(),
            codec::barcode::read(longest.to_image())->text() == longest.text());
    println("{}", codec::barcode::itf(string(84, '1')).error().message());
}
```

Output:

```text
15400141288763: 135 modules
82 digits read back: true
offset 0: barcode: ITF holds at most 82 digits, what barcode::read reads back
```

## See also

- [code128](code128.md)
- [sgcl::codec::barcode](README.md)
