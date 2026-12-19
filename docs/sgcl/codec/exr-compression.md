[sgcl](../README.md) › [codec](README.md) › [exr](exr/README.md)

# sgcl::codec::exr::compression

```cpp
#include <sgcl/codec/exr.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class exr {
    public:
        enum class compression : uint8_t { none, rle, zips, zip, piz, pxr24, b44, b44a, dwaa, dwab };
    };
}
```

`sgcl::codec::exr::compression` names the compression of an OpenEXR file's blocks, the file's own numbers in its
order: what [encode](exr/encode.md) writes, in its [options](exr-options.md), and every one of them
[decode](exr/decode.md) reads. The lossless ones keep every bit; PXR24 keeps 24 of a float's 32 (half floats and
integers whole), B44 and B44A keep about 10 of a half float's 16 bits (floats and integers whole). DWAA and DWAB, the
compressions of VFX pipelines, code the color as JPEG codes it — a DCT of 8 × 8 blocks in a perceptual space, `R`,
`G` and `B` as Y'CbCr — and keep alpha whole; their loss is `options::dwa_level`, OpenEXR's `dwaCompressionLevel`.

| Value | Description |
|---|---|
| `none` | the samples as they are, a line a block |
| `rle` | runs of equal bytes after a predictor, a line a block; fast, small only for flat pictures |
| `zips` | zlib after the predictor, a line a block |
| `zip` | zlib after the predictor, 16 lines a block; the default, the reference library's own |
| `piz` | a wavelet and a Huffman code, 32 lines a block: the smallest of the lossless for a grainy picture |
| `pxr24` | lossy for floats (rounded to 24 bits), then zlib, 16 lines a block |
| `b44` | lossy for half floats: each 4 × 4 block in 14 bytes, 32 lines a block; fast to read |
| `b44a` | B44 with a block of one value in 3 bytes |
| `dwaa` | lossy for the color: a DCT, 32 lines a block; alpha lossless; far smaller than the lossless ones for a photograph |
| `dwab` | the same in blocks of 256 lines: a little smaller, for a reader that takes the whole picture |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image flat(128, 128, codec::pixel_format::rgba_f16);
    for (codec::exr::compression c : {codec::exr::compression::none, codec::exr::compression::rle,
                                      codec::exr::compression::zip, codec::exr::compression::b44a,
                                      codec::exr::compression::dwaa}) {
        println("{} bytes", codec::exr::encode(flat, {.compression = c})->size());
    }
}
```

Output:

```text
133503 bytes
4735 bytes
823 bytes
12735 bytes
1067 bytes
```

## See also

- [options](exr-options.md): what holds the compression
- [encode](exr/encode.md): what writes it
- [sgcl::codec::exr](exr/README.md)
