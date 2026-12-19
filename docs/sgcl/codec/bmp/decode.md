[sgcl](../../README.md) › [codec](../README.md) › [bmp](README.md)

# sgcl::codec::bmp::decode

```cpp
static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;    // (1)
static expected<image, error> decode(const io::reader& in, const decode_options& o = {});              // (2)
```

Decodes a BMP file: the file header, the DIB header of any of its sizes (12, 40, 52, 56, 64, 108 or 124 bytes), the
masks and the palette, then the rows from the offset the file header gives, bottom-up or top-down by the sign of
the height.

1. Reads the file in memory, in place.
2. Reads the file from a stream, a block at a time.

Without `o.want` the image is `gray8` for a palette of grays, `rgba8` where there is alpha (its masks, a V4 or V5
header at 32 bits, RLE) and `rgb8` otherwise; with `o.want` each row is converted to that format as it is decoded.

- **Palettes.** 1, 2, 4 and 8 bits, of entries of 3 bytes (BITMAPCOREHEADER) or 4; a palette shorter than its
  colors claim is taken as far as the pixels' offset lets it, and an index past it takes its first entry.
- **Bit fields.** 16 and 32 bits with masks (BI_BITFIELDS, BI_ALPHABITFIELDS, or the masks of a V2 header and
  later); 16 bits without masks are 5-5-5, 32 bits without them 8-8-8 with the high byte alpha only under a V4 or
  V5 header. A channel of fewer than 8 bits is widened by repeating its bits.
- **RLE.** RLE8 at 8 bits and RLE4 at 4: runs, literal runs, end of line, end of bitmap and delta, a pixel the
  stream skips left transparent black; codes end at an end of bitmap, an end of line after the last row or a delta
  past it; codes cut before that fail with `errc::unexpected_end` and make no image.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted, the limits and whether to keep the metadata; the default is the file's own format, 100 million pixels and the metadata kept |

## Return value

The image, or the error: `errc::invalid_argument` for a `want` outside the list, `errc::corrupt` for a header the
format does not allow (a signature other than `BM`, planes other than 1, a side of zero, a depth outside 1, 2, 4, 8,
16, 24 and 32, a compression its depth does not take, top-down RLE, the pixels' offset inside the headers),
`errc::unsupported` for a DIB header of another size or JPEG and PNG inside, `errc::unexpected_end` for data that
ends before the last pixel, `errc::too_large` for an image of more pixels than `o.limits.max_pixels` or RLE codes
that write fewer than 1/64 of its pixels or take more than 4 bytes a pixel and 2 a row, and (2) `errc::io` when
the stream fails.

## Complexity

Linear in the size of the file and in the pixels of the image.

## Exceptions

- (1) None.
- (2) What the stream's `read` throws: `in` calls the `read` of the object it is bound to.

## Notes

The memory is the image and a row; a bottom-up file is read in the order of its rows, each put in its place,
with no second pass. The image of rows stored as they are is made only once the data left holds them all: a header
that claims more than the file holds costs nothing. (2) adds one block of the stream, not the file, and before the
image reads ahead a sixteenth of the bytes the rows take, the buffer kept for the decode: a stream that ends after
that and before its last row fails as it is read, the image made. A stream is read forward only, the bytes between
the headers and the pixels skipped.
(2) asks a stream with only `async_read` at most 32 KB a read, since each read of it takes a managed block of the
request's size ([bounce](../../io/reader/read.md#how-it-works)): a block of 32 KB at most for each piece the stream
gives, about 8 bytes of block a byte of a stream that gives 4 KB a read, so the blocks grow with the file and not with
the file times what is read ahead.

An RLE image is made only once its codes are read whole and their runs and literal runs write at least 1/64 of
its pixels (a pixel a delta, an end of line or an end of bitmap skips counts none), so a header that claims a large
image over a few codes costs nothing; (1) reads the codes in place, (2) holds them, at most 4 bytes a pixel and 2
a row of the image.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image gray(10, 4, codec::pixel_format::gray8);
    vector<byte> file = codec::bmp::encode(gray);
    codec::image back = codec::bmp::decode(file);
    println("gray8 again: {}", back.format() == codec::pixel_format::gray8);

    io::buffer in(file);
    expected<codec::image, codec::error> streamed = codec::bmp::decode(in,
            {.want = codec::pixel_format::rgba8});
    println("from a stream: {}x{}, {} bytes a row", streamed->width(), streamed->height(),
            streamed->stride());

    file[0] = byte('X');
    println("{}", codec::bmp::decode(file).error().message());
}
```

Output:

```text
gray8 again: true
from a stream: 10x4, 40 bytes a row
offset 0: bmp: not a BMP signature
```

## See also

- [encode](encode.md): a BMP of an image
- [codec::decode](../decode.md): any format, told by its signature
- [decode_options](../decode_options.md), [limits](../limits.md), [pixel_format](../pixel_format.md)
- [sgcl::codec::bmp](README.md)
