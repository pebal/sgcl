[sgcl](../../README.md) › [codec](../README.md) › [exr](README.md)

# sgcl::codec::exr::decode

```cpp
static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;    // (1)
static expected<image, error> decode(const io::reader& in, const decode_options& o = {});              // (2)
```

Decodes an OpenEXR file: the magic number and the version, the header (its attributes up to a null byte; each part's
in a multi-part file), the offset table, then each block of scanlines or each tile of level 0 at its offset,
decompressed into the layout of the file's samples, and the chosen channels put into the image.

1. Reads the file in memory, in place.
2. Reads the file from a stream, to its end first: the offset table points anywhere in it.

The image is the data window, its sides the window's; the display window and the other attributes (the
chromaticities, the exposure) are not applied. The channels read are `R`, `G`, `B` and `A`; a file without any of
`R`, `G` and `B` gives the first layer that has one (`diffuse.R`, `diffuse.G`, …), and one without those its `Y` as
gray (three equal channels). A color channel the file lacks is 0. When all the channels read are `HALF` the image
is `rgb_f16` or `rgba_f16`, with `A` or without; otherwise `rgb_f32` or `rgba_f32`, a `HALF` widened and a `UINT`
taken as its value. With `o.want` each block's rows are converted to that format as they are made.

The compressions read are NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A, DWAA and DWAB, the lossy ones to the values
the reference library gives (DWA within a half's last bit, rarely two: the DCT's sums rounded in another order); a
block whose size is the uncompressed one is read as it is, as the library writes it. A DWA block follows the rules
it carries, whatever its channels are named: the color sets as Y'CbCr, the lone DCT channels, the run-length ones
and the rest as they are. A
tiled file gives level 0, the full resolution, of its mipmaps or ripmaps; a multi-part file its first image part.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted, the limits and whether to keep the metadata; the default is the file's own format and 100 million pixels; the header's bytes count against `o.limits.max_metadata` |

## Return value

The image, or the error: `errc::invalid_argument` for a `want` outside the list; `errc::corrupt` for a magic number
other than OpenEXR's, a header without its channels, compression or data window, an empty data window, an offset or a
block outside the file, a chunk of another part, a tile off level 0 or a block that does not decompress to its size;
`errc::unsupported` for a version other than 2, deep data, a compression of a number past DWAB, a DWA block of the
format's first version, no `R`, `G`, `B` or `Y` channel, a color channel of a lower sampling and B44 of a channel marked
perceptually linear; `errc::unexpected_end` for data that ends before its last block or whose bytes after the offset
table cannot hold the data window's samples (more than 2048 to one; every compression but DWA); `errc::too_large` for an image of
more pixels than `o.limits.max_pixels`, a block whose channels' samples come to more than 16 bytes a pixel of that limit
(1.6 GB with the defaults; every channel counts, the ones not read too), blocks that together come to more than that and
2048 times the file, entries of the offset table whose chunks come to more than twice the file (entries that point at
the same chunk), a DWA block whose AC words would take more than 16 bytes a pixel of that limit, a header past
`o.limits.max_metadata`, and (2) a stream longer than 16 bytes a pixel of `o.limits.max_pixels` and 64 MB, or `errc::io`
when the stream fails.

## Complexity

Linear in the size of the file and the pixels of the image: the blocks together decompress to at most 16 bytes a pixel
of `o.limits.max_pixels` or 2048 times the file.

## Exceptions

- (1) None.
- (2) What the stream's `read` throws: `in` calls the `read` of the object it is bound to.

## Notes

The memory is the image, a block decompressed (twice for RLE, ZIP, ZIPS and PXR24, which decompress and then reorder;
for DWA its AC words besides, at most 16 bytes a pixel of `max_pixels`) and a row; (2) holds the file whole besides, as
TIFF does. The largest block, its lines (1 to 256, by the compression) across the data window or its tile, of every
channel's samples, is checked against no more than 16 bytes a pixel of `max_pixels` (1.6 GB with the defaults) before
the first block is read: a header of 4096 channels cannot make a chunk of a few bytes ask for more than that. A render
of many passes stays well inside it: a block of 16 lines of an 8K frame (7680 wide) holds 492 KB a FLOAT channel, 256
lines of DWAB 7.9 MB. The blocks together are checked too, before the first is read: each entry of the offset table
decodes one block, so the entries count against 16 bytes a pixel of `max_pixels` or 2048 times the file, whichever is
more, and a file whose entries all point at one small chunk cannot make the decoder decompress terabytes; the chunks the
entries point at may come to at most twice the file, so that a few chunks cannot be decoded over and over. A file whose
blocks are its own is inside it whatever its passes unless its blocks compress more than 2048 to 1, which zlib cannot
(1032 at most) and DWA of a flat picture can: such a file past 16 bytes a pixel of `max_pixels` needs a larger limit.
The image itself is made only when the bytes after the offset table can hold the data window's samples, at 2048 to one
(twice zlib's most; PXR24 packs about 1376, PIZ 453, RLE 64): a table of zeros claiming a large window over no blocks
fails before any memory is set aside for it. DWA, whose DC words are zlib of one word for 64 pixels, keeps the bounds
above.

(2) asks a stream with only `async_read` at most 32 KB a read, since each read of it takes a managed block of the
request's size ([bounce](../../io/reader/read.md#how-it-works)): a block of 32 KB at most for each piece the stream
gives, about 8 bytes of block a byte of a stream that gives 4 KB a read, so the blocks grow with the file and not with
the file times what is read ahead.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image render(48, 40, codec::pixel_format::rgba_f32);
    vector<byte> file = codec::exr::encode(render, {.compression = codec::exr::compression::piz});

    codec::image light = codec::exr::decode(file);
    codec::image shown = codec::exr::decode(file, {.want = codec::pixel_format::rgba8});
    println("{} and {} bytes a row", light.stride(), shown.stride());

    io::buffer in(file);
    expected<codec::image, codec::error> streamed = codec::exr::decode(in);
    println("from a stream: {}x{}", streamed->width(), streamed->height());

    file.resize(file.size() - 10);
    println("{}", codec::exr::decode(file).error().message());
}
```

Output:

```text
768 and 192 bytes a row
from a stream: 48x40
offset 540: exr: the data ends before the last chunk
```

## See also

- [encode](encode.md): an OpenEXR file of an image
- [codec::decode](../decode.md): any format, told by its signature
- [decode_options](../decode_options.md), [limits](../limits.md), [pixel_format](../pixel_format.md)
- [sgcl::codec::exr](README.md)
