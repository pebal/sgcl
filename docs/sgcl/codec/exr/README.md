[sgcl](../../README.md) › [codec](../README.md)

# sgcl::codec::exr

```cpp
#include <sgcl/codec/exr.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class exr {
    public:
        using families = sgcl::families<family::image_format>;
    };
}
```

`sgcl::codec::exr` reads and writes OpenEXR, the format of film rendering and visual effects: high dynamic range as
half floats or floats of linear light, in scanlines or tiles, each block of them compressed on its own.
[decode](decode.md) gives the image of a file, [encode](encode.md) writes any [image](../image/README.md) in the
[compression](../exr-compression.md) its [options](../exr-options.md) ask. Every member is static.
[codec::decode](../decode.md) reads it too, told by its magic number `76 2F 31 01`, and [save](../save.md) writes it
for a path ending in `.exr`. Go and Python have no reader of it; in C++ it is the reference library's, and the
module's coder is written from the file layout of OpenEXR, held to the reference library's own tools (exrmetrics,
exrmaketiled, exrmultipart) both ways, to ffmpeg and to ImageIO.

## Rules

- **The picture of a file.** Its data window, the display window not applied; level 0 of a mipmapped or ripmapped
  file; the first image part of a multi-part one. The channels `R`, `G`, `B` and `A`, else a layer's (`diffuse.R`
  and its kin), else `Y` as gray; a color channel missing is 0. All of them `HALF` give `rgb_f16` or `rgba_f16`,
  anything else `rgb_f32` or `rgba_f32` (a `UINT` channel as its value), or the format of
  [decode_options](../decode_options.md)`::want`.
- **The compressions.** NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A, DWAA and DWAB both ways, as the reference
  library reads them, the lossy ones too: the lossless and B44 to the bit, DWA within the rounding of its last
  step (a half's last bit, rarely two, the DCT's floats summed in another order). A DWA block of the format's first
  version (OpenEXR 2.0 and 2.1, before 2014) is `errc::unsupported`, as are deep data and luminance and chroma
  channels of a lower sampling.
- **Encoding** writes one part: the channels `A`, `B`, `G`, `R` (or no `A`), `HALF` for an image of half floats or
  of integers (their light, through the sRGB curve: [transfer](../transfer.md)) and `FLOAT` for one of floats. A
  block that does not get smaller is stored as it is, as the reference library stores it.
- **A stream** is read to its end first: the offset table points anywhere in the file. A file is made in memory and
  written at once.
- **Errors are values**: an [expected](../../core/expected/README.md) with an [error](../error/README.md).

## Member types

| Type | Definition |
|---|---|
| [compression](../exr-compression.md) | how `encode` compresses the blocks |
| [options](../exr-options.md) | the compression, tiles or scanlines, the loss of DWA |

## Member functions

| Function | Description |
|---|---|
| [decode](decode.md) | the image of an OpenEXR file, from its bytes or a stream (static) |
| [encode](encode.md) | an OpenEXR file of an image, as bytes or into a stream (static) |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image picture(64, 32, codec::pixel_format::rgb8);
    for (int y : range(32)) {
        for (int x : range(64)) {
            picture.row(y)[3 * x] = byte(x * 4);
        }
    }
    vector<byte> file = codec::exr::encode(picture);
    codec::image light = codec::exr::decode(file);
    codec::image back = light.convert(codec::pixel_format::rgb8);
    println("{} bytes, {} bytes a pixel, the same pixels: {}", file.size(),
            light.stride() / light.width(), back.pixels() == picture.pixels());
}
```

Output:

```text
767 bytes, 6 bytes a pixel, the same pixels: true
```

## See also

- [hdr](../hdr/README.md): Radiance HDR, the other format of light
- [pixel_format](../pixel_format.md): the float formats
- [decode](../decode.md), [save](../save.md): any format, told by the signature or by the extension
- [family::image_format](../family/image_format.md): the family it declares
- [image](../image/README.md), [error](../error/README.md)
