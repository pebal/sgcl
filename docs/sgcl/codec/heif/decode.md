[sgcl](../../README.md) › [codec](../README.md) › [heif](README.md)

# sgcl::codec::heif::decode

```cpp
static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;    // (1)
static expected<image, error> decode(const io::reader& in, const decode_options& o = {});              // (2)
```

Decodes the first image of a HEIC, HEIF or AVIF file through the system's codec, ImageIO on macOS; on other systems
it is `errc::unsupported`.

1. Reads the file in memory, in place.
2. Reads the stream to its end first, then the file: the items of a HEIF file lie wherever its `iloc` box says, and
   ImageIO reads them so. The stream may hold at most eight bytes a pixel of `o.limits.max_pixels` and 64 MB more.

[decode_options](../decode_options.md) are taken as by every format: `o.limits` against the size the file gives,
before anything is decoded, `o.want` for the pixel format (`{.want = codec::pixel_format::rgba8}` for 8 bits),
`o.metadata` and `o.max_size`, which the notes describe. The defaults are the file's own pixel format, at most 100
million pixels and 64 MB of profile, the metadata read.

Without `o.want` the pixel format is gray or RGB as the file has it, with alpha when it has any, 16 bits a channel
when its components have more than 8. A 10-bit HDR photo comes as `rgb16` or `rgba16`, its values scaled to 16 bits,
its profile (PQ, HLG, Display P3…) in `icc()`, and no tone mapping. A color model other than gray and RGB comes in
sRGB.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted, the limits, whether to keep the metadata and the size of a thumbnail that will do; the default is the file's own format, 100 million pixels, the metadata kept and the image whole |

## Return value

The image, or the error: `errc::unsupported` on a system without the codec, `errc::invalid_argument` for an
`o.want` outside the list, the errors of the checks the notes list, and (2) `errc::too_large` for a stream longer than
eight bytes a pixel of `o.limits.max_pixels` and 64 MB (867,108,864 bytes with the defaults), refused as it is read,
before ImageIO sees it, or `errc::io` when the stream fails.

## Complexity

Linear in the size of the file and in the pixels of the image, as the system's decoder is.

## Exceptions

- (1) None.
- (2) What the stream's `read` throws: `in` calls the `read` of the object it is bound to.

## Notes

With [decode_options](../decode_options.md)`::max_size`, the thumbnail the file holds (a HEIF thumbnail item, as the
system's codec gives it) comes in place of the image when its longer side is that size or more and its shape is the
image's; otherwise the image whole.

What decoding checks: the size is checked against `o.limits.max_pixels` from the file's properties before a pixel is
decoded, and the profile against `o.limits.max_metadata` (`errc::too_large`). A file ImageIO does not read in full is
`errc::unexpected_end`, one it refuses or takes for another format is `errc::corrupt`, and a kind it does not know is
`errc::unsupported`.

What is refused before ImageIO sees the file (macOS only), as `errc::corrupt` at the offset of the slice's NAL unit
(0 for an item whose data lie in several extents): an HEVC slice whose entry points lie at or past the end of its
data; an I slice whose QP lies outside -6 × `bit_depth_luma_minus8` .. 51; a slice segment with entry points, but
fewer substreams than the tiles and CTB rows its coding tree blocks reach. VideoToolbox, which decodes ImageIO's
HEVC, never finishes such a slice (seen on macOS 26.5: it waits on the first kind and spins a core on the other
two), so a decoding would never return; the module reads the file's boxes and the slices' headers first, in time
linear in the file and with no thread of its own. A slice whose header breaks its syntax where the module must read
it, and one whose unit is cut short by the end of its item, are `errc::corrupt` there too. A P or B slice, a slice
of a parameter set the item lacks or the module does not read, and a segment with no entry points at all, which
ImageIO decodes, are left to ImageIO; the [rules of heif](README.md) say more. Items whose data overlap past four
times the file's size, which no encoder writes, are `errc::unsupported`.

Alpha comes straight, not premultiplied, as every image of the module. ImageIO gives some files' alpha
premultiplied; the module divides it back out, which cannot restore what premultiplying rounded away in faint pixels.

The metadata: [icc](../image/icc.md) is the profile of the pixels' color space. [orientation](../image/orientation.md)
is ImageIO's reading of the file's rotation and mirror (`irot`, `imir`); the image is not turned, as with every
format ([oriented](../image/oriented.md)). [exif](../image/exif.md) is empty: ImageIO gives the tags, not the block,
and the module does not parse the container itself.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image picture(64, 48, codec::pixel_format::rgba16);
    vector<byte> file = codec::heif::encode(picture);

    codec::image photo = codec::heif::decode(file);
    println("{}x{}, rgba16: {}", photo.width(), photo.height(),
            photo.format() == codec::pixel_format::rgba16);
    println("a profile: {}, EXIF: {}, orientation {}", !photo.icc().empty(), !photo.exif().empty(),
            photo.orientation());

    io::buffer in(file);
    codec::image streamed = codec::heif::decode(in, {.want = codec::pixel_format::rgba8});
    println("from a stream: {}x{}, rgba8: {}", streamed.width(), streamed.height(),
            streamed.format() == codec::pixel_format::rgba8);
    auto small = codec::heif::decode(file, {.limits = {.max_pixels = 1000}});
    println("over the limit: {}", !small && small.error().code() == codec::errc::too_large);
}
```

Output:

```text
64x48, rgba16: true
a profile: true, EXIF: false, orientation 1
from a stream: 64x48, rgba8: true
over the limit: true
```

## See also

- [encode](encode.md): the image as HEIC
- [codec::decode](../decode.md): any format, told by its signature
- [decode_options](../decode_options.md)
- [sgcl::codec::heif](README.md)
