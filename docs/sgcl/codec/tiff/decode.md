[sgcl](../../README.md) › [codec](../README.md) › [tiff](README.md)

# sgcl::codec::tiff::decode

```cpp
static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;    // (1)
static expected<image, error> decode(const io::reader& in, const decode_options& o = {});              // (2)
```

Decodes the first page of a TIFF file: the header, the first directory (IFD), its strips or tiles decompressed,
the predictor undone and the samples put in their pixels.

1. Reads the file in memory, in place.
2. Reads the stream to its end, then the file as (1): a TIFF's directories and strips lie anywhere in it.

Without `o.want` the image is the page's own format:

- bilevel and gray of 1 to 8 bits become `gray8` (scaled to 8 bits, WhiteIsZero inverted), of 16 `gray16`;
- with an alpha sample `gray_alpha8` or `gray_alpha16`;
- RGB becomes `rgb8` or `rgb16`, with alpha `rgba8` or `rgba16`; associated (premultiplied) alpha is divided out;
- a palette, of 1 to 8 bits, becomes `rgb8`, its 16-bit color map taken to 8;
- CMYK becomes `cmyk8`, as ink (0 none) as JPEG's Adobe CMYK, 16 bits narrowed to 8;
- JPEG pages (compression 7) come as [jpeg::decode](../jpeg/decode.md) gives them, the page's JPEGTables in front.

With `o.want` the image is converted to that format. The orientation tag becomes the image's
[orientation](../image/orientation.md) and the ICC profile its [icc](../image/icc.md); the pixels are not turned. The
image's [exif](../image/exif.md) stays empty: a TIFF's EXIF is the file itself, which
[metadata::read](../metadata/read.md) reads.
16-bit samples of either byte order come in the byte order of the machine.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted, the limits and whether to keep the metadata; the default is the file's own format, 100 million pixels and the metadata kept |

## Return value

The image, or the error: `errc::invalid_argument` for a `want` outside the list; `errc::corrupt` for a header other
than `II` or `MM` and 42, no page, a chain of directories that loops, fields, strips or tiles outside the file, a tile
whose sides are not multiples of 16 or that has more pixels than its page (its sides rounded up to 16, or 4096 × 4096
pixels when that is more), JPEGTables past 64 KB, a palette page without its color map, compressed data that does not
decompress; `errc::unsupported` for BigTIFF, a compression other than none, PackBits, LZW, Deflate and JPEG, samples
other than unsigned integers, a photometric interpretation or a depth the module does not read, a predictor other than
horizontal, the horizontal predictor over samples under 8 bits (as libtiff); `errc::unexpected_end` for data that ends
in a directory or strips shorter than their rows (found before the image is made when their bytes cannot make the page's
samples); `errc::too_large` for a page of more pixels than
`o.limits.max_pixels`, tiles that together cover more than eight times their page (its sides rounded up to 16) and
more than 4096 × 4096 pixels and that limit, a JPEG strip or tile whose JPEG is larger than the strip or the tile with
its sides rounded up to 16, strips or tiles whose bytes come to more than twice the file and the page's decoded size
(strips that point at the same bytes), and (2) a stream longer than eight bytes a pixel of that limit and 64 MB, or
`errc::io` when the stream fails.

## Complexity

Linear in the size of the page and in its pixels; a directory is read in time linear in its entries, its arrays
(offsets, counts, the color map) only as far as the page needs them.

## Exceptions

- (1) None.
- (2) What the stream's `read` throws: `in` calls the `read` of the object it is bound to.

## Notes

The memory is the image and, for a compressed page, a strip or a tile decompressed, with a copy of each strip or tile
that other strips or tiles point at; strips of 8 or 16 bits of gray or RGB, the common case, are decompressed straight
into the image. (2) holds the whole file while it decodes.
(2) asks a stream with only `async_read` at most 32 KB a read, since each read of it takes a managed block of the
request's size ([bounce](../../io/reader/read.md#how-it-works)): a block of 32 KB at most for each piece the stream
gives, about 8 bytes of block a byte of a stream that gives 4 KB a read, so the blocks grow with the file and not with
the file times what is read ahead.

A field the decoder reads that a directory repeats is taken from its first entry, the later ones ignored, as libtiff
does; the entries of other tags are not read. A tile of more pixels than its page is refused rather than allocated:
tiles of 2^20 × 2^20 pixels, a few bytes of fields, would ask for terabytes. The overviews of a cloud-optimized GeoTIFF,
pages smaller than the tiles of the full image they keep, are read up to tiles of 4096 × 4096. Tiles laid across the
short side of a thin page, each within that bound, cover the page many times over (4096 tiles of 16 × 2^20 pixels over a
page of 65536 × 1): tiles that cover more than eight times the page are refused once they also cover more than 4096 ×
4096 pixels and `max_pixels`, what a file may make the decoder decode, so that the overviews of long images, under tiles
many times their height, are read. Each JPEG strip or tile is decoded with a limit of its own size, so strips that all
point at one large JPEG cost no more than the page with each strip padded to 16 rows. Strips or tiles that point at the
same bytes (the same offset and byte count, as writers that deduplicate tiles write them) are decoded once and copied,
and counted once against the bound of twice the file and the page. Before the image of a page is made, its strips or
tiles must be able to hold its samples: each decodes to its rows in full, so the most its bytes can make in the page's
compression (as they are; PackBits 128 bytes a run of two; LZW, whose k-th code is at most k bytes, m(m + 1) / 2
for m codes of 9 bits; Deflate 1032 to one), at
most its rows, summed over the strips (a repeated one counted each time, as the file says) and 64 KB of slack, must reach
the page's samples, or the page fails as `errc::unexpected_end` with nothing set aside: a strip of one byte cannot
claim 4000 × 4000 pixels. JPEG strips, which may be smaller than their strip, are not held to it.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image picture(300, 200, codec::pixel_format::rgba8);
    picture.set_orientation(6);
    vector<byte> file = codec::tiff::encode(picture);

    codec::image back = codec::tiff::decode(file);
    println("{}x{}, rgba8 {}, orientation {}", back.width(), back.height(),
            back.format() == codec::pixel_format::rgba8, back.orientation());

    io::buffer in(file);
    expected<codec::image, codec::error> gray = codec::tiff::decode(in,
            {.want = codec::pixel_format::gray8});
    println("from a stream: {} bytes a row", gray->stride());
}
```

Output:

```text
300x200, rgba8 true, orientation 6
from a stream: 300 bytes a row
```

## See also

- [decode_all](decode_all.md): every page
- [encode](encode.md): a TIFF of one image or several
- [codec::decode](../decode.md): any format, told by its signature
- [decode_options](../decode_options.md), [limits](../limits.md), [pixel_format](../pixel_format.md)
- [sgcl::codec::tiff](README.md)
