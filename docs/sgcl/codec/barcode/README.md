[sgcl](../../README.md) › [codec](../README.md)

# sgcl::codec::barcode

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        using families = sgcl::families<family::symbol>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::codec::barcode` makes and reads the barcodes of shops, logistics and tickets: the linear symbologies Code 128
and GS1-128, EAN-13, EAN-8, UPC-A and UPC-E (with their 2- and 5-digit add-ons), Interleaved 2 of 5, Code 39, Code
93, Codabar and GS1 DataBar, and the 2D ones Data Matrix (ECC 200, GS1 DataMatrix among them), Aztec and PDF417:
`codec::barcode::ean13("590123412345")->to_image(3).save("ean.png")`,
`codec::barcode::read(codec::load("box.jpg"))->text()`. Each symbology has a static function that makes its symbol
from the data; the symbol comes as [dark](dark.md) modules, as an [image](to_image.md) with its quiet zone or as
[SVG](to_svg.md), with the [text](text.md) a reader shows. [read](read.md) and [read_all](read_all.md) find barcodes
in an image and give each as a `barcode` like one made, with its [data](data.md) and its [corners](corners.md). QR
codes are [qr](../qr/README.md)'s. Go's standard library makes and reads none of them; the symbols are written from
the symbologies' standards and read back by the system's barcode reader (Vision) and against zint's symbols in the
tests. On distorted images the module reads less than Vision (670 of 840 scenes against 789, never a wrong text),
weakest under blur, for PDF417 turned or tilted, for Code 128 on a cylinder and for damaged Aztec and PDF417:
[read](read.md)'s notes give the figures; a package for the readers' robustness follows.

## Rules

- **Reading takes any image.** Any [pixel format](../pixel_format.md), a transparent pixel light; the symbol turned
  to any angle, tilted, light on dark, unevenly lit, blurred or noisy, within the limits [read](read.md) states. Passes are tried until one finds something
  (the luminance thresholded block by block, then against one threshold, then at half size, each in both
  polarities); [read_options](../barcode-read_options.md) names the [kinds](../barcode-kind.md) looked for (all of
  them unless told) and `fast` takes the first pass alone. Nothing found is `errc::not_found`, a 2D symbol past its
  correction `errc::checksum`.
- **A symbol read is a symbol as written.** Its modules are rebuilt by its symbology's writer from what was read and
  corrected, never the noise of the image. The linear symbologies of a weak or no check (EAN-8, UPC-E, ITF, Code 39,
  Codabar) count only when two lines across them agree. Code 39's check and full ASCII are not in the symbol: the
  reader is told them, as [code39_options](../barcode-code39_options.md). A 2D symbol's [text](text.md) is UTF-8 by
  its ECI, its [data](data.md) the bytes as carried; GS1 data ([gs1](gs1.md)) reads in parentheses; a structured
  append is [part](part.md).
- **Errors are values** for data: `errc::invalid_argument` for data a symbology does not hold (a letter in EAN, a
  wrong check digit, an odd ITF, a byte past 127 in Code 128, a GS1 element string outside the GS1 General
  Specifications: an AI they do not assign, data outside its AI's format, [gs1_128](gs1_128.md) says which),
  `errc::too_large` past the largest symbol, past GS1-128's 48 data characters, and past a linear symbology's bound:
  what [read](read.md) reads back from the default [to_image](to_image.md), one bound shared by the writer and the
  reader (Code 128 199 data symbol characters, Code 39 100 symbol characters, Code 93 118 values of data, Codabar 101
  characters, ITF 82 digits; each writer's page says what they hold), a text that cannot fit refused at entry, before
  any work, the rest once encoded. A scale of 0, an Aztec correction
  outside 5 to 95 and a PDF417 level or columns outside theirs are a contract of the program, `invalid_argument`.
- **Check digits** are added where the symbology has them and the data leaves them out, and checked where it gives
  them; [text](text.md) shows them.
- **A copy shares** the modules, which never change once made; it is a handle of one tracked word.

## Member types

| Type | Definition |
|---|---|
| [aztec_options](../barcode-aztec_options.md) | an Aztec symbol's error correction and form |
| [code39_options](../barcode-code39_options.md) | Code 39's check character and full ASCII, written and read |
| [databar_expanded_options](../barcode-databar_expanded_options.md) | a DataBar Expanded symbol's rows |
| [databar_options](../barcode-databar_options.md) | a DataBar symbol's layout |
| [image_options](../barcode-image_options.md) | the scale, the border and the bars' height of to_image |
| [kind](../barcode-kind.md) | the symbologies |
| [pdf417_options](../barcode-pdf417_options.md) | a PDF417 symbol's error correction, columns and form |
| [read_options](../barcode-read_options.md) | how read looks: the kinds, `fast`, Code 39's options |

## Member functions

| Function | Description |
|---|---|
| [aztec](aztec.md) | an Aztec symbol of a text or of bytes (static) |
| [codabar](codabar.md) | a Codabar symbol (static) |
| [code128](code128.md) | a Code 128 symbol of ASCII text (static) |
| [code39](code39.md) | a Code 39 symbol, with its check and full ASCII (static) |
| [code93](code93.md) | a Code 93 symbol of ASCII text (static) |
| [databar](databar.md) | a GS1 DataBar Omnidirectional symbol of a GTIN, in its layouts (static) |
| [databar_expanded](databar_expanded.md) | a GS1 DataBar Expanded symbol of element strings (static) |
| [datamatrix](datamatrix.md) | a Data Matrix ECC 200 symbol of a text or of bytes (static) |
| [ean13](ean13.md) | an EAN-13 symbol of 12 or 13 digits, with an add-on (static) |
| [ean8](ean8.md) | an EAN-8 symbol of 7 or 8 digits (static) |
| [gs1_128](gs1_128.md) | a GS1-128 symbol of element strings (static) |
| [gs1_datamatrix](gs1_datamatrix.md) | a GS1 DataMatrix of element strings (static) |
| [itf](itf.md) | an Interleaved 2 of 5 symbol of an even number of digits (static) |
| [pdf417](pdf417.md) | a PDF417 symbol of a text or of bytes (static) |
| [upca](upca.md) | a UPC-A symbol of 11 or 12 digits, with an add-on (static) |
| [upce](upce.md) | a UPC-E symbol of 6, 7 or 8 digits, with an add-on (static) |

#### The symbol

| Function | Description |
|---|---|
| [add_on](add_on.md) | an EAN or UPC symbol's add-on |
| [dark](dark.md) | whether a module is dark |
| [height](height.md) | rows of modules, 1 for a linear symbol |
| [linear](linear.md) | whether the symbol is linear |
| [quiet_zone](quiet_zone.md) | the light margin the symbology asks for |
| [text](text.md) | what a reader shows |
| [type](type.md) | the symbology |
| [width](width.md) | modules across |

#### Reading

| Function | Description |
|---|---|
| [corners](corners.md) | where the symbol is in the image |
| [data](data.md) | the bytes the symbol carries |
| [gs1](gs1.md) | whether it holds GS1 data |
| [part](part.md) | its place in a structured append |
| [read](read.md) | the barcode nearest an image's centre (static) |
| [read_all](read_all.md) | every barcode of an image (static) |

#### Output

| Function | Description |
|---|---|
| [to_image](to_image.md) | the symbol as a gray image with its quiet zone |
| [to_svg](to_svg.md) | the symbol as SVG |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode product = codec::barcode::ean13("590123412345");
    codec::barcode label = codec::barcode::datamatrix("SGCL");
    println("{}x{} modules, {}", product.width(), product.height(), product.text());
    println("{}x{} modules, {}", label.width(), label.height(), label.text());
}
```

Output:

```text
95x1 modules, 5901234123457
12x12 modules, SGCL
```

## See also

- [qr](../qr/README.md): QR codes
- [family::symbol](../family/symbol.md): the family it declares
- [image](../image/README.md), [save](../save.md)
