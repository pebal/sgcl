[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::code39

```cpp
static expected<barcode, error> code39(string_view text, const code39_options& o = {});
```

Makes a Code 39 symbol (ISO/IEC 16388), the barcode of automotive labels, defence and health care: digits, capitals,
space and `- . $ / + %`, each character nine elements of which three are wide, between the start and stop
character `*`, a narrow space between characters. `o.check` adds the mod 43 check character; `o.full_ascii` takes
any ASCII 0 to 127, the characters outside the set (and `$ / + %`) as Code 39's shift pairs (`+A` for `a`), which a
reader set to full ASCII reads back. A reader cannot tell either from the symbol: [read](read.md) is told the same
options through [read_options](../barcode-read_options.md)`::code39`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the characters |
| `o` | the check character, full ASCII ([code39_options](../barcode-code39_options.md)) |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for no text or a character outside the set
(outside ASCII with `o.full_ascii`); `errc::too_large` past the bound, "barcode: Code 39 holds at most 100 symbol characters (the check and full ASCII's
pairs among them), what barcode::read reads back": a text of more than 100 characters at entry, before any work,
and more than 100 symbol characters once encoded.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Notes

A symbol holds at most 100 symbol characters between its start and stop, the check character and full ASCII's pairs
among them: 100 capitals, 99 with the check, 50 small letters of full ASCII, 49 with the check. Why this figure: it
is the longest symbol [read](read.md) reads back from the default [to_image](to_image.md) kept as PNG under the
default limits, so every symbol the writer makes reads back; the writer's bound and the reader's are one constant.
Lifting it takes readers that find such a symbol, and the two raised together: a reader whose bound was raised to 65 534
characters, given such a symbol drawn with bars of 32 modules, never found it and spent 33 s and 1474 MB a failed
read (measured 2026-11-06).

What a symbol holds, its modules (a byte a module), its text and its data, lies in managed memory, the modules at
their exact count: 2360 bytes at most at the bound (full ASCII with the check; the blocks the managed heap gives,
measured in a Debug build, where the library counts them). The check character is the standard's at every length.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image label = codec::barcode::code39("PART-4711", {.check = true})
        ->to_image(2).rotated(90);
    codec::barcode code = codec::barcode::read(label, {.code39 = {.check = true}});
    println("{}", code.text());
    println("{}", codec::barcode::code39("part").error().message());
    codec::barcode longest = codec::barcode::code39(string(100, 'A'));
    println("{} read back: {}", longest.text().size(),
            codec::barcode::read(longest.to_image())->text() == longest.text());
    println("{}", codec::barcode::code39(string(101, 'A')).error().message());
}
```

Output:

```text
PART-4711
offset 0: barcode: a character Code 39 does not hold (full_ascii holds any ASCII)
100 read back: true
offset 0: barcode: Code 39 holds at most 100 symbol characters (the check and full ASCII's pairs among them), what barcode::read reads back
```

## See also

- [code39_options](../barcode-code39_options.md)
- [code93](code93.md)
- [sgcl::codec::barcode](README.md)
