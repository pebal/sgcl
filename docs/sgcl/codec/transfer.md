[sgcl](../README.md) › [codec](README.md)

# sgcl::codec::transfer

```cpp
#include <sgcl/codec/pixels.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    enum class transfer : uint8_t {
        srgb,
        linear
    };
}
```

How the values of the integer [pixel formats](pixel_format.md) relate to the light of the float ones when
[image::convert](image/convert.md) goes from one kind to the other. A PNG, a JPEG or a GIF holds its colors
sRGB-encoded, so that equal steps of a value look like equal steps of brightness; OpenEXR and Radiance HDR hold the
light itself, which adds up as light does and may pass the white of a display. The default, `srgb`, takes the integer
values as sRGB and applies the curve of IEC 61966-2-1 between them and the floats, which is what a decoder does with
[decode_options](decode_options.md)`.want`. `linear` takes the integer values as linear too, for data that is not a
picture: a normal map, a depth map, a mask. Alpha is linear under both, and a conversion between two integer formats
or between two float formats does not look at the transfer.

| Value | Description |
|---|---|
| `srgb` | integer channels sRGB-encoded, float channels linear light: the sRGB curve between them; the default |
| `linear` | integer channels linear: a plain scaling, `v` / 255 or `v` / 65535 and back |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>
#include <cstring>

using namespace sgcl;

int main() {
    codec::image half_gray(1, 1, codec::pixel_format::gray8);
    half_gray.pixels()[0] = byte(128);
    float light[3], value[3];
    codec::image srgb = half_gray.convert(codec::pixel_format::rgb_f32);
    codec::image data = half_gray.convert(codec::pixel_format::rgb_f32, codec::transfer::linear);
    std::memcpy(light, srgb.pixels().data(), sizeof light);
    std::memcpy(value, data.pixels().data(), sizeof value);
    println("sRGB 128 is {:.4f} of white's light, a linear 128 is {:.4f}", light[0], value[0]);
}
```

Output:

```text
sRGB 128 is 0.2159 of white's light, a linear 128 is 0.5020
```

## See also

- [pixel_format](pixel_format.md): the integer and the float formats
- [image::convert](image/convert.md): where the transfer is chosen
- [codec](README.md)
