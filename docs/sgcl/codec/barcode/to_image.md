[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::to_image

```cpp
image to_image(std::integral auto scale) const;                                    // (1)
image to_image(const image_options& o = {}) const;                                 // (2)
image to_image(uint32_t scale, uint32_t border, uint32_t bar_height = 0) const;    // (3)
```

The symbol as a `gray8` [image](../image/README.md), each module `scale` × `scale` pixels, dark 0 and light 255, a light border round it.

1. The border the symbology's [quiet_zone](quiet_zone.md), a linear symbol's bars of its nominal height: 69 modules for EAN-13, UPC-A and UPC-E (22.85 mm at the nominal 0.33 mm), 55 for EAN-8, 15% of the length and 32 at least for Code 128 and ITF. The scale an integer of any type, taken as `uint32_t`; a number that is no integer does not compile.
2. The scale, the border and the height named in an [image_options](../barcode-image_options.md), each left out at its default: `to_image({.scale = 3, .bar_height = 20})`. `to_image()` is a scale of 2, the quiet zone and the nominal height, and so is `to_image({})`: empty braces are the options at their defaults, never a scale of 0. (1) takes an integer of any type, not `uint32_t` alone, for that: braces have no type to give it, so they reach (2). Three numbers in a row read alike without their names; swapped, the image is another one and nothing says so.
3. The border `border` modules, and a linear symbol's bars `bar_height` modules tall (0: the nominal height).

## Parameters

| Parameter | Description |
|---|---|
| `scale` | the pixels a module takes across and down, 1 or more; 2 unless told |
| `border` | the light margin, in modules |
| `bar_height` | a linear symbol's bars, in modules; 0 for the nominal height |
| `o` | the three by name |

## Return value

The image.

## Complexity

Linear in the pixels of the image.

## Exceptions

`invalid_argument` for a scale of 0, `length_error` for an image past 2^31 − 1 pixels a side or past what an address
holds.

## Notes

The largest drawing at the defaults of a linear symbol the module writes is a Code 128 at its bound, 199 letters:
4488 × 706 pixels, 3 168 528 bytes of `gray8`. Each linear symbology's bound is the longest symbol [read](read.md)
reads back from this drawing, so every linear symbol made reads back from its default drawing.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode code = codec::barcode::ean13("590123412345");
    codec::image picture = code.to_image(3);
    println("{}x{}", picture.width(), picture.height());
    codec::image strip = code.to_image({.scale = 1, .border = 0, .bar_height = 10});
    println("{}x{}", strip.width(), strip.height());
    codec::image tall = code.to_image({.bar_height = 100});
    println("{}x{}", tall.width(), tall.height());
    codec::image standard = code.to_image({});
    println("{}x{}", standard.width(), standard.height());
}
```

Output:

```text
351x273
95x10
234x244
234x182
```

The border and the height given in order (3):

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode code = codec::barcode::ean13("590123412345");
    codec::image strip = code.to_image(1, 0, 10);
    println("{}x{}", strip.width(), strip.height());
}
```

Output:

```text
95x10
```

## See also

- [image_options](../barcode-image_options.md)
- [to_svg](to_svg.md)
- [quiet_zone](quiet_zone.md)
- [image::save](../image/save.md)
- [sgcl::codec::barcode](README.md)
