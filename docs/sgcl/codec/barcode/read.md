[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::read

```cpp
static expected<barcode, error> read(const image& img, const read_options& o = {});
```

Reads the barcode nearest the centre of an image: a photograph, a scan or a symbol drawn by
[to_image](to_image.md), of every [kind](../barcode-kind.md) the options name (all of them when they name none). The
symbol may be turned to any angle, tilted, light on dark, unevenly lit, blurred or noisy (how well under each,
against macOS's reader, is in the notes). What comes back is a
[barcode](README.md) like one the static functions make: its [type](type.md), its modules as written (corrected,
never the noise of the image), with its message as [text](text.md) and [data](data.md) and where it was as
[corners](corners.md).

Data Matrix is found by its solid L and its clock tracks, Aztec by its bullseye, PDF417 by its start and stop
patterns, the linear symbologies along lines across their bars, their widths taken from the gray of the image (so
that blur does not merge a narrow space into its bars) and each character decoded by the distances of its similar
edges, which the spread of ink does not change. The image is read in passes, the next taken only when the last
found nothing (the luminance thresholded block by block, then against one threshold, then at half size, each in
both polarities); `o.fast` stops after the first. QR codes are [qr::read](../qr/read.md)'s.

## How it works

Everything runs on the calling thread. The image is read once into its luminance, a byte a pixel (an image of
another format than 8-bit gray, gray with alpha, RGB or RGBA is converted first, a copy of it); each pass makes a
matrix of dark and light of a bit a pixel for the 2D symbologies, the half-size pass its own image of a quarter of
the pixels, and the linear symbologies and PDF417 read the luminance along lines: across the regions whose
gradients all point one way (bars) and along rows and columns of the whole image. The memory of a reading is about
one and a half bytes a pixel more than the image and its lines' profiles, released when it returns; a bit matrix's
dark components, for Data Matrix, take up to a few bytes for each run of dark pixels.

The work beyond the passes themselves, which are linear in the pixels, is bounded by the image's size: every
candidate a reading tries (a component taken for Data Matrix, a bullseye, a group of PDF417's start patterns and
its lines, the agreeing lines of a linear symbol, DataBar's halves and rows, a symbol found compared with those
found before) is counted against a budget of 16 units a pixel and 2^24 more, a unit about a sample of the image or
a candidate compared, and a reading that spends it stops and returns what it found. The figure keeps every reading
of the module's tests and of its corpus of 840 distorted scenes (2^23 more lost 43 of a test's sheet of 1024 Aztec
runes); a real image spends a small part of it, and an image made to cost the most (a checkerboard of one-pixel
squares, whose every pixel looks like a bullseye's) takes about 0.3 microseconds a pixel on the machine of the
tests.

Each kind left out of `read_options::kinds` is work not done: a program that expects EAN-13 alone names it. For a
camera's frames, most of which hold no code, `read_options::fast` takes the first pass alone.

## Parameters

| Parameter | Description |
|---|---|
| `img` | the image, of any [pixel format](../pixel_format.md); a transparent pixel is light |
| `o` | the kinds looked for, `fast`, how Code 39 is read ([read_options](../barcode-read_options.md)) |

## Return value

The barcode, or the [error](../error/README.md): `errc::not_found` when none is in the image, `errc::checksum` when
a 2D symbol is and its error correction cannot restore it.

## Complexity

Linear in the pixels of the image, a few times over when a pass finds nothing.

## Exceptions

`invalid_argument` when `o.kinds` names a value outside [kind](../barcode-kind.md)'s (a cast from a number past the
last kind); nothing is read.

## Notes

The linear symbologies whose check is weak or missing — EAN-8, UPC-E, ITF, Code 39, Codabar — count only when two
lines across the bars read the same, so that text and textures do not read as barcodes; for the same reason an ITF
symbol of fewer than 6 digits and a Codabar symbol of fewer than 4 characters between its start and stop letters are
not read (the writers make them). Reading runs on the calling thread; a task reads through
[spawn_blocking](../../async/spawn_blocking.md).

The reading is checked against macOS's own reader (Vision) on 696 scenes, 12 for each symbology and kind of
distortion (turned, tilted, small, blurred, noisy, low contrast, uneven light, JPEG, on a cylinder, light on dark,
damaged for the 2D symbologies, among clutter), and never reads a wrong text; the tests hold that and each kind's
count. On 2026-10-17 it read (of the scenes, against Vision): Data Matrix 109 of 144 (133), Aztec 127 of 144 (127),
PDF417 83 of 144 (128), Code 128 90 of 132 (128), EAN-13 126 of 132 (132). It is weaker than Vision under blur
(every symbology: Code 128 none of 12), for PDF417 turned or tilted (1 of 24) and among clutter (none of 12), for
Code 128 on a cylinder (none of 12), turned or tilted (14 of 24), for Data Matrix turned, tilted or unevenly lit,
and for damaged Aztec and PDF417 (3 of 12 each); a package for the readers' robustness follows.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image box = codec::barcode::ean13("590123412345")->to_image(3).rotated(90);
    expected<codec::barcode, codec::error> code = codec::barcode::read(box);
    println("{} {}", code->text(), code->type() == codec::barcode::kind::ean13);
    codec::image label = codec::barcode::datamatrix("LOT 4711")->to_image(5);
    println("{}", codec::barcode::read(label, {.kinds = {codec::barcode::kind::datamatrix}})->text());
}
```

Output:

```text
5901234123457 true
LOT 4711
```

## See also

- [read_all](read_all.md): every barcode of an image
- [read_options](../barcode-read_options.md)
- [qr::read](../qr/read.md): QR codes
- [sgcl::codec::barcode](README.md)
