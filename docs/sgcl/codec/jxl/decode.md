[sgcl](../../README.md) › [codec](../README.md) › [jxl](README.md)

# sgcl::codec::jxl::decode

```cpp
static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;    // (1)
static expected<image, error> decode(const io::reader& in, const decode_options& o = {});              // (2)
```

Decodes the first frame of a JPEG XL file through the system's codec, ImageIO on macOS; on other systems it is
`errc::unsupported`.

1. Reads the file in memory, in place.
2. Reads the stream to its end first, then the file, as ImageIO reads one whole. The stream may hold at most eight
   bytes a pixel of `o.limits.max_pixels` and 64 MB more.

[decode_options](../decode_options.md) are taken as by every format, as [heif::decode](../heif/decode.md) takes them:
`o.limits` against the size the file gives, before anything is decoded, `o.want` for the pixel format
(`{.want = codec::pixel_format::rgba8}` for 8 bits), `o.metadata`, and `o.max_size` for a thumbnail the system's codec
gives. The defaults are the file's own pixel format, at most 100 million pixels and 64 MB of profile, the metadata
read.

Without `o.want` the pixel format is gray or RGB as the file has it, with alpha when it has any, 16 bits a channel
when its samples have more than 8; the orientation of the file's header comes as the image's
[orientation](../image/orientation.md), the pixels not turned, and its color profile as [icc](../image/icc.md). A
JPEG recompressed without loss decodes to the pixels libjxl reconstructs, which differ from a JPEG decoder's by the
rounding of two inverse DCTs.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted, the limits, whether to keep the metadata and the size of a thumbnail that will do; the default is the file's own format, 100 million pixels, the metadata kept and the image whole |

## Return value

The image, or the error: `errc::unsupported` on a system without the codec, for gray with alpha where the system
decodes it wrong, and for a kind of file the system does not read; `errc::invalid_argument` for an `o.want` outside
the list; `errc::corrupt` for a file the system refuses or takes for another format; `errc::unexpected_end` for one
that ends before its image; `errc::too_large` for an image of more pixels than `o.limits.max_pixels`, checked from
the file's properties before a pixel is decoded, or a profile past `o.limits.max_metadata`; and (2) `errc::too_large`
for a stream longer than eight bytes a pixel of `o.limits.max_pixels` and 64 MB (867,108,864 bytes with the
defaults), refused as it is read, before ImageIO sees it, or `errc::io` when the stream fails.

## Complexity

Linear in the size of the file and in the pixels of the image, as the system's decoder is.

## Exceptions

- (1) None.
- (2) What the stream's `read` throws: `in` calls the `read` of the object it is bound to.

## Notes

The time is the system's: the module converts ImageIO's pixels into the image with vImage, in the image's own color
space, and adds nothing measurable to ImageIO's own decoding. libjxl run directly over all the cores, as `djxl` runs
it, decodes faster than ImageIO does ([benchmarks](../benchmarks.md)).

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> file = io::read_file("tests/codec/fuzz/seeds/jxl_decode/photo.jxl");
    expected<codec::image, codec::error> photo = codec::jxl::decode(file);
    if (photo) {
        println("{}x{}, orientation {}", photo->width(), photo->height(), photo->orientation());
    }
    io::buffer in(file);
    expected<codec::image, codec::error> streamed = codec::jxl::decode(in);
    println("from a stream: {}", streamed.has_value() == photo.has_value());
    auto small = codec::jxl::decode(file, {.limits = {.max_pixels = 1000}});
    println("over the limit: {}", !small && small.error().code() == codec::errc::too_large);
    file.resize(20);
    println("cut: {}", codec::jxl::decode(file).has_value());
}
```

Output:

```text
48x32, orientation 6
from a stream: true
over the limit: true
cut: false
```

## See also

- [codec::decode](../decode.md): any format, told by its signature
- [decode_options](../decode_options.md)
- [metadata::read](../metadata/read.md): the file's EXIF and XMP
- [heif::decode](../heif/decode.md): HEIF through the same codec
- [sgcl::codec::jxl](README.md)
