[sgcl](../../README.md) › [codec](../README.md) › [png](README.md)

# sgcl::codec::png::encode

```cpp
static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept;    // (1)
static expected<void, error> encode(const image& im, const io::writer& out,                      // (2)
                                    const options& o = {});
static expected<vector<byte>, error> encode(span<const frame> animation,                         // (3)
                                            const options& o = {}) noexcept;
static expected<void, error> encode(span<const frame> animation, const io::writer& out,          // (4)
                                    const options& o = {});
```

Encodes an image as a PNG file, or an animation as an APNG.

- (1, 3) Return the file as bytes.
- (2, 4) Write the file into a stream.
- (3–4) An animation of whole canvases, as [frames](frames.md) gives them, each [frame](../frame.md) shown for its
  delay, the whole played `o.loop_count` times (0 forever).

Any image is written as the PNG type that holds its format, at 8 or 16 bits a channel: gray, gray with alpha,
truecolor or truecolor with alpha, `cmyk8` as truecolor through [convert](../image/convert.md)'s conversion, a
float format at 16 bits through the sRGB curve ([transfer](../transfer.md)).
Nothing is interlaced.

- **A palette** (1–2), when `o.colors` is 2 to 256: color type 3 of the fewest bits that hold the entries (1, 2, 4
  or 8), PLTE and, for the entries with alpha, tRNS, the rows unfiltered. An image of no more colors than `o.colors`
  (its pixels' RGBA, through `rgba8`) gets exactly its colors, every alpha kept: lossless. Any other is quantized
  as [gif::encode](../gif/encode.md) quantizes, median cut and, unless `o.dither` is false, Floyd–Steinberg, a pixel of
  alpha below 128 transparent and the others opaque.
- **An animation** (3–4) is one PNG type for every frame: gray when every frame is, with alpha when one has it, 16
  bits when one has more than 8. The first frame is the default image, which a reader of no APNG shows (its EXIF and
  ICC written); each later one is the rectangle of the pixels that changed since the frame before (one pixel when
  none did), replacing them. A delay is written in milliseconds up to 65.535 s, in hundredths of a second up to
  655.35 s and in whole seconds past.

- **Filters.** Each row gets the one of the five filters whose output has the smallest sum of absolute values, its
  bytes taken as signed, as libpng chooses: the same filter as libpng on every row. At level 0 every row is left
  unfiltered.
- **Compression.** The rows go through one zlib stream with DEFLATE's filtered strategy at `o.level`, 7 unless
  asked: the first of DEFLATE's chain levels, which the filtered strategy is for; levels 1 to 6 are a faster
  encoder that gains nothing from it ([level](../../compress/level/README.md)). At the default level the rows of
  a photograph on one small image take 26 to 52 % longer than before DEFLATE's chain levels were rewritten
  (DESIGN 1172), their output 0.7 to 1.2 % smaller; drawn images take 20 to 50 % less time and come out up to 8.6 %
  smaller. The stream is cut into IDAT chunks of 64 KB.
- **Metadata.** The image's EXIF and ICC profile become eXIf and iCCP. A chunk holds at most 2^31 − 1 bytes: an EXIF
  block, or a compressed profile with its name, past that is left out and the image written without it, as
  [jpeg::encode](../jpeg/encode.md) leaves out what a segment does not hold. A profile whose header names a color
  space other than the pixels written is left out too, as the specification asks (a gray profile with gray pixels,
  an RGB one with color and palette pixels): a `cmyk8` image's CMYK profile, a gray image's profile when
  `o.colors` makes it a palette.

## Parameters

| Parameter | Description |
|---|---|
| `im` | the image to encode |
| `out` | the stream the file is written into |
| `animation` | the frames, each the whole canvas, all of one size |
| `o` | the DEFLATE level, the palette and the plays of an animation; the default is level 7, the image's own type, forever |

## Return value

- (1, 3) The bytes of the file, or the [error](../error/README.md) `errc::invalid_argument` for an image with a side
  past 2^31 − 1 pixels, which PNG's IHDR cannot hold, or `o.colors` other than 0 and 2 to 256; (3) also for no
  frame, a frame of another size than the first, or `o.colors` set, which an animation does not take.
- (2, 4) Nothing, or the error: `errc::invalid_argument` as (1, 3), before anything is written; `errc::io` when the
  stream fails, at the offset of the bytes written before, the stream's own error in [io_error](../error/io_error.md).

## Complexity

Linear in the pixels of the image, of every frame for an animation.

## Exceptions

- (1, 3) None.
- (2, 4) What the stream's `write` throws: `out` calls the `write` of the object it is bound to.

## Notes

The memory is the compressor's state, five rows and a block of output, made once and none per row; (1) adds the
file, (2) does not hold it; a palette adds an index a pixel. The sides are checked before any pixel is read or any
byte written.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image deep(16, 16, codec::pixel_format::rgb16);
    vector<byte> file = codec::png::encode(deep);

    io::buffer out;
    expected<void, codec::error> written = codec::png::encode(deep, out, {.level = 9});
    println("{} bytes; into the stream {}, {} bytes", file.size(), written.has_value(), out.size());

    codec::image back = codec::png::decode(file);
    println("rgb16 again: {}", back.format() == codec::pixel_format::rgb16);

    codec::image ink(16, 16, codec::pixel_format::cmyk8);
    codec::image truecolor = codec::png::decode(codec::png::encode(ink));
    println("cmyk8 as rgb8: {}", truecolor.format() == codec::pixel_format::rgb8);
}
```

Output:

```text
77 bytes; into the stream true, 77 bytes
rgb16 again: true
cmyk8 as rgb8: true
```

A palette and an animation:

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

#include <chrono>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    codec::image icon(64, 64, codec::pixel_format::rgba8);
    for (int y : range(64)) {
        for (int x : range(64)) {
            icon.row(y)[4 * x] = byte((x / 16) * 80);
            icon.row(y)[4 * x + 3] = byte(y < 32 ? 255 : 128);
        }
    }
    vector<byte> truecolor = codec::png::encode(icon);
    vector<byte> indexed = codec::png::encode(icon, {.colors = 256});
    println("{} bytes, with a palette {}; the same pixels: {}", truecolor.size(), indexed.size(),
            codec::png::decode(indexed)->pixels() == icon.pixels());

    vector<codec::frame> clip;
    for (int i : range(4)) {
        codec::image canvas = icon.clone();
        canvas.row(i * 8)[0] = byte(255);
        clip.push_back({canvas, 100ms});
    }
    vector<byte> apng = codec::png::encode(clip);
    println("{} bytes, plays {} (0: forever)", apng.size(), codec::png::frames(apng)->loop_count());
}
```

Output:

```text
171 bytes, with a palette 155; the same pixels: true
453 bytes, plays 0 (0: forever)
```

## See also

- [decode](decode.md): the image of a PNG file
- [options](../png-options.md): the DEFLATE level, the palette, the plays
- [frames](frames.md): the frames of an APNG
- [save](../save.md): an image into a file, in the format its extension names
- [sgcl::codec::png](README.md)
