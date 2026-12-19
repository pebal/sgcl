[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::read_all

```cpp
static vector<barcode> read_all(const image& img, const read_options& o = {});
```

Reads every barcode of an image of the kinds asked, as [read](read.md) reads one, in reading order: top to bottom in
rows (a row takes the symbols whose centres lie within half the symbols' median size below its highest), each row left
to right. The passes stop at the first that finds any symbol; a 2D symbol
past its error correction is left out.

## How it works

As [read](read.md) (the same luminance, passes and budget, on the calling thread), with the pass that finds a symbol
read to its end, the symbols found twice (by two lines, two candidates or two passes) kept once. The result is one
allocation of the vector and the symbols' own states.

## Parameters

| Parameter | Description |
|---|---|
| `img` | the image |
| `o` | the kinds looked for, `fast`, how Code 39 is read ([read_options](../barcode-read_options.md)) |

## Return value

The barcodes; empty when there is none.

## Complexity

Linear in the pixels of the image.

## Exceptions

`invalid_argument` when `o.kinds` names a value outside [kind](../barcode-kind.md)'s (a cast from a number past the
last kind); nothing is read.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image label(400, 400, codec::pixel_format::gray8);
    for (uint32_t y : range(label.height())) {
        for (byte& b : label.row(y)) {
            b = byte(255);
        }
    }
    codec::image top = codec::barcode::code128("PALLET-17")->to_image(2);
    codec::image bottom = codec::barcode::ean13("400638133393")->to_image(2);
    uint32_t y0 = 0;
    for (const codec::image& part : {top, bottom}) {
        for (uint32_t y : range(part.height())) {
            for (uint32_t x : range(part.width())) {
                label.row(y0 + y)[x] = part.row(y)[x];
            }
        }
        y0 += 160;
    }
    for (const codec::barcode& code : codec::barcode::read_all(label)) {
        println("{}", code.text());
    }
}
```

Output:

```text
PALLET-17
4006381333931
```

## See also

- [read](read.md): the one nearest the centre
- [sgcl::codec::barcode](README.md)
