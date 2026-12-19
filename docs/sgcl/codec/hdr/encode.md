[sgcl](../../README.md) › [codec](../README.md) › [hdr](README.md)

# sgcl::codec::hdr::encode

```cpp
static expected<vector<byte>, error> encode(const image& im) noexcept;          // (1)
static expected<void, error> encode(const image& im, const io::writer& out);    // (2)
```

Writes the image as a Radiance file: `#?RADIANCE`, `FORMAT=32-bit_rle_rgbe`, the resolution line `-Y h +X w`, then
each row as a scanline of RGBE pixels, in the run-length form for a width of 8 to 32767 and flat for any other.
Each pixel takes the exponent of its brightest channel, and each mantissa is rounded to the nearest, so that a pixel
read from a Radiance file is written as it was.

1. Returns the file as bytes.
2. Writes the file into a stream, a scanline at a time.

The image may be of any [pixel format](../pixel_format.md): a float one is written as its light, an integer one
first converted to light through the sRGB curve ([convert](../image/convert.md)'s rules); alpha is left out. A
channel below 0 or NaN is written as 0, one past the largest RGBE (255 · 2^119) as the largest.

## Parameters

| Parameter | Description |
|---|---|
| `im` | the image |
| `out` | the stream the file is written into |

## Return value

1. The bytes of the file; every image encodes.
2. Nothing, or `errc::io` when the stream fails, at the offset of the bytes written before.

## Complexity

Linear in the pixels of the image.

## Exceptions

- (1) None.
- (2) What the stream's `write` throws: `out` calls the `write` of the object it is bound to.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image picture(100, 50, codec::pixel_format::rgb8);
    for (int y : range(50)) {
        for (int x : range(100)) {
            picture.row(y)[3 * x] = byte(x * 2);
        }
    }
    vector<byte> file = codec::hdr::encode(picture);
    codec::image back = codec::hdr::decode(file, {.want = codec::pixel_format::rgb8});
    println("{} bytes, the same pixels: {}", file.size(), back.pixels() == picture.pixels());
}
```

Output:

```text
6698 bytes, the same pixels: true
```

## See also

- [decode](decode.md): the image of a Radiance file
- [save](../save.md): `.hdr` and `.pic` by the extension
- [sgcl::codec::hdr](README.md)
