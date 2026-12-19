[sgcl](../../README.md) › [codec](../README.md) › [hdr](README.md)

# sgcl::codec::hdr::decode

```cpp
static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;    // (1)
static expected<image, error> decode(const io::reader& in, const decode_options& o = {});              // (2)
```

Decodes a Radiance file: the line `#?` and the name of the program that wrote it, the header's lines up to an empty
one (`FORMAT=32-bit_rle_rgbe` or `32-bit_rle_xyze`, the others read past), the resolution line, then the scanlines,
each in the run-length form (the bytes 2 2 and the width, then each of the four channels in runs) or flat, with the
old runs (1 1 1 and a count).

1. Reads the file in memory, in place.
2. Reads the file from a stream, a block at a time.

Without `o.want` the image is `rgb_f32`, the light of each pixel; with `o.want` each row is converted to that format
as it is decoded, by [convert](../image/convert.md)'s rules. The resolution line may put the scanlines in any of
eight orientations (`-Y h +X w`, rows from the top and left to right, is what every writer writes); the image comes
upright whichever it is. An XYZE file is converted to RGB with Radiance's standard primaries.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted, the limits and whether to keep the metadata; the default is `rgb_f32`, 100 million pixels; the header's bytes count against `o.limits.max_metadata` |

## Return value

The image, or the error: `errc::invalid_argument` for a `want` outside the list, `errc::corrupt` for a first line
that is not `#?`, a resolution line that is not one, a side of zero, a run or a literal past its scanline or a
run-length scanline of another width, `errc::unsupported` for a `FORMAT` other than the two, `errc::unexpected_end`
for data that ends before the last pixel, `errc::too_large` for an image of more pixels than `o.limits.max_pixels` or
a header past `o.limits.max_metadata`, and (2) `errc::io` when the stream fails.

## Complexity

Linear in the size of the file and the pixels of the image.

## Exceptions

- (1) None.
- (2) What the stream's `read` throws: `in` calls the `read` of the object it is bound to.

## Notes

The memory is the image and a scanline; a picture whose scanlines are columns (`+X w -Y h` and its kin) is written
into the image a column at a time. (2) adds one block of the stream, not the file.
(2) asks a stream with only `async_read` at most 32 KB a read, since each read of it takes a managed block of the
request's size ([bounce](../../io/reader/read.md#how-it-works)): a block of 32 KB at most for each piece the stream
gives, about 8 bytes of block a byte of a stream that gives 4 KB a read, so the blocks grow with the file and not with
the file times what is read ahead.

The image is made from the scanlines that come, not from the resolution line: until a sixteenth of them are decoded
their pixels wait as RGBE (4 bytes a pixel, a quarter of an `rgb_f32` row's 12, in a buffer that doubles), then the
image is made and they go into it, so a file that claims more than it holds costs what it held. The old runs keep a
scanline of any length in a few bytes (a pixel, then runs of 255, 255 × 256, ...), as Radiance writes and reads them:
one such line may make a large image, and `o.limits.max_pixels` bounds it.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image sky(64, 16, codec::pixel_format::rgb_f32);
    vector<byte> file = codec::hdr::encode(sky);

    codec::image light = codec::hdr::decode(file);
    codec::image shown = codec::hdr::decode(file, {.want = codec::pixel_format::rgb8});
    println("{} and {} bytes a row", light.stride(), shown.stride());

    io::buffer in(file);
    expected<codec::image, codec::error> streamed = codec::hdr::decode(in);
    println("from a stream: {}x{}", streamed->width(), streamed->height());

    file.resize(60);
    println("{}", codec::hdr::decode(file).error().message());
}
```

Output:

```text
768 and 192 bytes a row
from a stream: 64x16
offset 60: hdr: the data ends before the last pixel
```

## See also

- [encode](encode.md): a Radiance file of an image
- [codec::decode](../decode.md): any format, told by its signature
- [decode_options](../decode_options.md), [limits](../limits.md), [pixel_format](../pixel_format.md)
- [sgcl::codec::hdr](README.md)
