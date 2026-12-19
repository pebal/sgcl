[sgcl](../README.md) › [codec](README.md)

# sgcl::codec::limits

```cpp
#include <sgcl/codec/options.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    struct limits {
        uint64_t max_pixels = 100'000'000;
        size_t max_metadata = 64u << 20;
        uint64_t max_total_pixels = 1'000'000'000;
    };
}
```

`sgcl::codec::limits` is what a decoder accepts before it allocates: the pixels a file may claim and the bytes of
metadata it may carry. A small file can claim a huge image, a pixel bomb: every decoder checks the size a file
declares against `max_pixels` before it allocates anything, and the EXIF and ICC it reads against `max_metadata` as
it reads them; a call that returns several images at once counts them together against `max_total_pixels`, never
less than `max_pixels`. Past any of them, the decoding is `errc::too_large`, with nothing allocated for the image. A
file that claims a side of zero is `errc::corrupt`. Pillow warns from about 89 million pixels and refuses from about
179 million; Go has no limit.

The limits are the field `limits` of [decode_options](decode_options.md), and every decoder of the module takes
them: [decode](decode.md), [load](load.md), [decode_frames](decode_frames.md) and each format's own `decode`. A
plain struct, filled by designated initializers: `{.limits = {.max_pixels = 20'000'000}}`.

## Member objects

| Member | Description |
|---|---|
| `max_pixels` | the most pixels a file may claim, its width times its height (an animation's canvas); 100 million by default. Past about 2^59 pixels, more than an image of 16 bytes a pixel can address, a file is `errc::too_large` whatever this says. It also bounds a stream that a decoder reads whole before decoding (TIFF, ICO, OpenEXR, APNG, HEIF, AVIF, JPEG XL and [metadata::read](metadata/read.md)): eight bytes a pixel of it and 64 MB (four and 64 KB, at least 1 MB, for ICO; sixteen and 64 MB for OpenEXR); `UINT64_MAX` bounds none. An OpenEXR block of all its channels may hold at most sixteen bytes a pixel of it, and the blocks of a file together that or 2048 times the file, whichever is more; the tiles of a TIFF page together cover at most eight times the page, 4096 × 4096 pixels or it, whichever is more |
| `max_metadata` | the most bytes of one block of EXIF or of the ICC profile; 64 MB by default; `SIZE_MAX` leaves them unbounded (the header of a Radiance HDR file stays at most 64 MB) |
| `max_total_pixels` | the most pixels of all the images one call returns at once, together: the pages of [tiff::decode_all](tiff/decode_all.md) (a tiled page counted at the pixels its tiles cover) and the entries of [ico::decode_all](ico/decode_all.md); one billion by default, about 4 GB at `rgba8`, ten times the default `max_pixels`. It is never less than `max_pixels`: the bound is the larger of the two, so one image that `max_pixels` allows is never refused by the total alone, and raising `max_pixels` alone lets `decode_all` read any one image that `decode` reads. Past it, `errc::too_large` at the page or entry that would pass it, with nothing allocated for that image; `UINT64_MAX` bounds none. The frames of an animation ([frames](frames/README.md)) are not counted: [next](frames/next.md) gives them one at a time, and the program decides how many it keeps |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image picture(2000, 1000, codec::pixel_format::gray8);
    vector<byte> png = codec::png::encode(picture);
    println("{}", codec::decode(png).has_value());
    println(codec::decode(png, {.limits = {.max_pixels = 1'000'000}}).error().message());

    vector<byte> jpeg = io::read_file("tests/codec/fuzz/seeds/jpeg_decode/exif_9x7.jpg");
    println(codec::decode(jpeg, {.limits = {.max_metadata = 16}}).error().message());
}
```

Output:

```text
true
offset 8: size limit exceeded
offset 2: jpeg: EXIF past limits.max_metadata
```

## See also

- [decode_options](decode_options.md): what holds them
- [errc](errc.md): `too_large`
- [codec](README.md)
