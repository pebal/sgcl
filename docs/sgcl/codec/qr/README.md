[sgcl](../../README.md) › [codec](../README.md)

# sgcl::codec::qr

```cpp
#include <sgcl/codec/qr.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class qr {
    public:
        using families = sgcl::families<family::symbol>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::codec::qr` makes and reads QR codes as ISO/IEC 18004:2015 has them (Model 2, versions 1 to 40, the four levels
of error correction, and Micro QR, M1 to M4): `codec::qr::encode("https://example.com")->to_image().save("qr.png")`,
`codec::qr::read(codec::load("ticket.jpg"))->text()`. [encode](encode.md) cuts the text into segments of the four
modes — numeric, alphanumeric, byte and Kanji — for the fewest bits, takes the smallest version that holds them at
the [level](../qr-level.md) asked and the mask of least penalty; the modules come as [dark](dark.md), as an
[image](to_image.md) or as [SVG](to_svg.md). [read](read.md) and [read_all](read_all.md) find QR codes in an image —
a photograph, a scan, a screen — and give each as a `qr` like one made, its message as [text](text.md) and
[data](data.md), where it was as [corners](corners.md). Go's standard library makes and reads none; the symbols are
CoreImage's module for module where CoreImage makes the same segments, and read back by macOS's own readers (Vision,
CoreImage) in the tests. On distorted images the module reads a little less than Vision (135 of 144 scenes against
141, never a wrong text), weakest under blur and damage: [read](read.md)'s notes give the figures; a package for the
readers' robustness follows.

## Rules

- **Reading takes any image.** Any [pixel format](../pixel_format.md), a transparent pixel light; the symbol turned
  to any angle, tilted, bent a little, mirrored, light on dark, unevenly lit, blurred, noisy, small (two pixels a
  module) or large, within the limits [read](read.md) states. Passes are tried until one finds something: the luminance thresholded block by block, then
  against one threshold, then at half size, each in both polarities; [read_options](../qr-read_options.md)`::fast`
  takes the first alone.
- **A symbol read is a symbol as written.** Its modules are rebuilt from its corrected codewords, never the noise
  of the image; its version, level and mask are the ones it was written with. Nothing found is `errc::not_found`, a
  symbol past its correction `errc::checksum`; [read_all](read_all.md) leaves those out.
- **The message.** [text](text.md) is UTF-8 by each segment's ECI (no ECI: UTF-8 where the bytes are, else
  ISO-8859-1), Kanji as its characters, GS1 data (FNC1 first, [gs1](gs1.md)) in parentheses; [data](data.md) the
  bytes as carried. Structured append is [part](part.md); a program joins a sequence. Hanzi mode is not decoded yet
  (`errc::unsupported`).
- **The writer** writes no structured append and no FNC1.
- **The text is UTF-8.** Characters of Shift JIS's Kanji ranges (JIS X 0208) may take Kanji mode, 13 bits each,
  where a byte segment would take 24; a byte segment that holds what is not ASCII gets an ECI of UTF-8 (26) in
  front, as the standard asks for a character set other than its default, so that readers do not take the bytes as
  ISO-8859-1. Both are [options](../qr-options.md). Bytes that are not a text are encoded as they are, in one byte
  segment.
- **Errors are values** for data: `errc::too_large` when the largest version allowed does not hold it. Options
  outside their ranges are a contract of the program, `invalid_argument`.
- **A copy shares** the modules, which never change once made; it is a handle of one tracked word.

## Member types

| Type | Definition |
|---|---|
| [level](../qr-level.md) | the four levels of error correction |
| [options](../qr-options.md) | the level, the versions, the mask, Kanji mode, ECI, Micro QR |
| [read_options](../qr-read_options.md) | how read looks: `fast` |

## Member functions

| Function | Description |
|---|---|
| [encode](encode.md) | a QR code of a text or of bytes (static) |

#### The symbol

| Function | Description |
|---|---|
| [correction](correction.md) | the level of error correction written |
| [dark](dark.md) | whether a module is dark |
| [mask](mask.md) | the mask pattern, 0 to 7 |
| [micro](micro.md) | whether it is Micro QR |
| [size](size.md) | modules a side |
| [version](version.md) | the version, 1 to 40 |

#### Reading

| Function | Description |
|---|---|
| [corners](corners.md) | where the symbol is in the image |
| [data](data.md) | the message's bytes as carried |
| [gs1](gs1.md) | whether it holds GS1 data |
| [part](part.md) | its place in a structured append |
| [read](read.md) | the QR code nearest an image's centre (static) |
| [read_all](read_all.md) | every QR code of an image (static) |
| [text](text.md) | the message as UTF-8 |

#### Output

| Function | Description |
|---|---|
| [to_image](to_image.md) | the symbol as a gray image with its quiet zone |
| [to_svg](to_svg.md) | the symbol as SVG |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::qr code = codec::qr::encode("https://example.com/sgcl");
    println("version {}, {} modules a side, mask {}", code.version(), code.size(), code.mask());
    for (uint32_t y : range(7)) {
        for (uint32_t x : range(code.size())) {
            print("{}", code.dark(x, y) ? '#' : '.');
        }
        println("");
    }
}
```

Output:

```text
version 2, 25 modules a side, mask 2
#######..#####..#.#######
#.....#...#..####.#.....#
#.###.#.#.#...#...#.###.#
#.###.#.#.#.####..#.###.#
#.###.#.#..#.#..#.#.###.#
#.....#.#.#.#.##..#.....#
#######.#.#.#.#.#.#######
```

## See also

- [options](../qr-options.md), [level](../qr-level.md)
- [family::symbol](../family/symbol.md): the family it declares
- [image](../image/README.md), [save](../save.md): the symbol written as PNG or any format
