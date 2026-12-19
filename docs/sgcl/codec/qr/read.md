[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::read

```cpp
static expected<qr, error> read(const image& img, const read_options& o = {});
```

Reads the QR code nearest the centre of an image: a photograph, a scan or a symbol drawn by
[to_image](to_image.md). The symbol may be turned to any angle, tilted, bent a little, mirrored, light on dark,
unevenly lit, blurred or noisy (how well under each, against macOS's reader, is in the notes); Model 2 symbols of
every version and Micro QR symbols are read. What comes back is a
[qr](README.md) like one [encode](encode.md) makes: its [version](version.md), [correction](correction.md),
[mask](mask.md) and modules as written (corrected, never the noise of the image), with its message as
[text](text.md) and [data](data.md) and where it was as [corners](corners.md).

The image is read in passes, the next taken only when the last found nothing: the luminance thresholded block by
block (what uneven light needs), then against one threshold for the whole image, then at half size (large modules
under noise); each pass tries both polarities. `o.fast` stops after the first.

## How it works

Everything runs on the calling thread. The image is read once into its luminance, a byte a pixel (an image of
another format than 8-bit gray, gray with alpha, RGB or RGBA is converted first, a copy of it), and each pass makes
a matrix of dark and light of a bit a pixel, the half-size pass its own image of a quarter of the pixels: the
memory of a reading is about one and a half bytes a pixel more than the image, released when it returns. Finder
patterns are found along the rows of the bit matrix and checked across it; each three that can be a symbol's
corners are sampled through the map of the symbol's grid onto the image, its codewords corrected by Reed–Solomon.
Each finder pattern is paired with its nearest ones of a like size, so that a sheet of labels reads code by code,
whatever the number of codes on it.

The work beyond the passes themselves, which are linear in the pixels, is bounded by the image's size: every
candidate a reading tries (a finder pattern's neighbours looked up, a triple of them, a lone one taken for Micro
QR, an alignment pattern looked for, a grid sampled, a symbol found compared with those found before) is counted
against a budget of 16 units a pixel and 2^24 more, a unit about a sample of the image or a candidate compared, and
a reading that spends it stops and returns what it found. The figure keeps every reading of the module's tests and
of its corpus of 840 distorted scenes (a sheet of 80 codes needs more than 8 a pixel); a real
photograph spends a small part of it, and an image made to cost the most (finder patterns tiled edge to edge,
noise) takes up to about 0.4 microseconds a pixel on the machine of the tests.

`read` stops at the first pass that decodes a symbol and returns the one nearest the centre; [read_all](read_all.md)
reads that pass to its end. For a camera's frames, most of which hold no code, `read_options::fast` takes the first
pass alone, which a frame without a code costs in full and no more.

## Parameters

| Parameter | Description |
|---|---|
| `img` | the image, of any [pixel format](../pixel_format.md); a transparent pixel is light |
| `o` | how to look: `fast` for the first pass only ([read_options](../qr-read_options.md)) |

## Return value

The QR code, or the [error](../error/README.md): `errc::not_found` when no QR code is in the image,
`errc::checksum` when one is and its error correction cannot restore it, `errc::unsupported` for a symbol of Hanzi
mode (GB 2312), which the module does not decode yet.

## Complexity

Linear in the pixels of the image, a few times over when a pass finds nothing.

## Exceptions

None.

## Notes

The corners are in the stored image's pixels: an EXIF orientation is not applied, and reading does not need it. Reading
runs on the calling thread; a task reads through [spawn_blocking](../../async/spawn_blocking.md).

The reading is checked against macOS's own reader (Vision) on 144 scenes of QR codes, 12 for each of twelve kinds of
distortion (turned, tilted, small, blurred, noisy, low contrast, uneven light, JPEG, on a cylinder, light on dark,
damaged, among clutter): it reads 135, Vision 141 (2026-10-17), and never a wrong text; the tests hold that and
each kind's count. It is weaker than Vision under blur (8 of 12 against 11) and damage (7 of 12 against 10); a
package for the readers' robustness follows.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image ticket = codec::qr::encode("https://example.com/ticket/42")->to_image(6).rotated(90);
    expected<codec::qr, codec::error> code = codec::qr::read(ticket);
    println("{}", code->text());
    codec::image blank(200, 200, codec::pixel_format::gray8);
    println("{}", codec::qr::read(blank).error().message());
}
```

Output:

```text
https://example.com/ticket/42
offset 0: qr: no QR code in the image
```

## See also

- [read_all](read_all.md): every QR code of an image
- [read_options](../qr-read_options.md)
- [barcode::read](../barcode/read.md): the other symbologies
- [sgcl::codec::qr](README.md)
