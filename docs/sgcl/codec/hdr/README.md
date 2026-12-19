[sgcl](../../README.md) › [codec](../README.md)

# sgcl::codec::hdr

```cpp
#include <sgcl/codec/hdr.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class hdr {
    public:
        using families = sgcl::families<family::image_format>;
    };
}
```

`sgcl::codec::hdr` reads and writes Radiance HDR (RGBE, `.hdr` and `.pic`), the format of Greg Ward's Radiance:
high dynamic range in 4 bytes a pixel, a mantissa of 8 bits for each of red, green and blue and one exponent shared
by the three, so that a pixel may be a million times brighter than white or hold the faint light of a shadow with
the same precision. Environment maps, light probes and the merged brackets of HDR photography come in it.
[decode](decode.md) gives the light of a file as `rgb_f32`, [encode](encode.md) writes any
[image](../image/README.md). Every member is static. [codec::decode](../decode.md) reads it too, told by its
signature `#?RADIANCE` or `#?RGBE`, and [save](../save.md) writes it for a path ending in `.hdr` or `.pic`. Go has
no reader of it; the module's is written from Radiance's description of the format.

## Rules

- **Light, not values.** A pixel decodes to linear light, each mantissa times 2 to its exponent less 136, as
  ImageIO, ffmpeg and stb read it; another [pixel format](../pixel_format.md) asked by
  [decode_options](../decode_options.md)`::want` comes through the sRGB curve and is clamped to white
  ([transfer](../transfer.md)). An integer image is written as its light by the same curve.
- **Every form read.** Run-length scanlines and flat ones with the old runs, the eight orientations of the resolution
  line, XYZE converted to RGB with Radiance's primaries. The header's `EXPOSURE` and the other variables are read
  past, and the values given as the file stores them, as the other readers do.
- **The run-length form written** for a width of 8 to 32767, what the form holds, flat scanlines for any other; alpha
  is left out, a negative or NaN channel written as 0.
- **Errors are values**: an [expected](../../core/expected/README.md) with an [error](../error/README.md).

## Member functions

| Function | Description |
|---|---|
| [decode](decode.md) | the image of a Radiance file, from its bytes or a stream (static) |
| [encode](encode.md) | a Radiance file of an image, as bytes or into a stream (static) |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>
#include <cstring>

using namespace sgcl;

int main() {
    codec::image sky(2, 1, codec::pixel_format::rgb_f32);
    const float light[6] = {0.25f, 0.5f, 1.0f, 3000.0f, 2800.0f, 2500.0f};   // a blue and the sun
    std::memcpy(sky.pixels().data(), light, sizeof light);
    vector<byte> file = codec::hdr::encode(sky);
    codec::image back = codec::hdr::decode(file);
    float read[6];
    std::memcpy(read, back.pixels().data(), sizeof read);
    println("{} bytes; {} {} {}, {} {} {}", file.size(), read[0], read[1], read[2],
            read[3], read[4], read[5]);
}
```

The sun's channels share its exponent: 3000 comes back as 3008, the nearest step of 16 at that brightness.

Output:

```text
53 bytes; 0.25 0.5 1, 3008 2800 2496
```

## See also

- [pixel_format](../pixel_format.md): the float formats
- [transfer](../transfer.md): light and the integer formats
- [decode](../decode.md), [save](../save.md): any format, told by the signature or by the extension
- [family::image_format](../family/image_format.md): the family it declares
- [image](../image/README.md), [error](../error/README.md)
