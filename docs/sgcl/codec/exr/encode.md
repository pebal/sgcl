[sgcl](../../README.md) › [codec](../README.md) › [exr](README.md)

# sgcl::codec::exr::encode

```cpp
static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept;    // (1)
static expected<void, error> encode(const image& im, const io::writer& out,                      // (2)
                                    const options& o = {});
```

Encodes an image as an OpenEXR file of one part, in the [compression](../exr-compression.md) `o.compression` names,
in scanlines or, with `o.tiled`, in tiles of `o.tile_size` × `o.tile_size` of one level.

1. Returns the file as bytes.
2. Writes the file into a stream, in one write.

The channels are `A`, `B`, `G` and `R`, in the order the format sorts them, `A` only for an image with alpha; they
are `HALF` for an image of half floats or of integers and `FLOAT` for one of floats. An integer image is written as
its light: its values through the sRGB curve to linear light and rounded to half floats
([transfer](../transfer.md)), which keeps every 8-bit and 16-bit value apart from its neighbours' for 8 bits and
most of them for 16. The data window and the display window are the image, `(0, 0)` to its sides less one; the lines
go top to bottom. A block that does not get smaller in the compression is stored as it is, as the reference library
does, so that NONE and a block of noise cost the same; so is a block whose Huffman code in PIZ or DWA would take
more than the 2^32 − 1 bits the format counts. DWAA and DWAB code `R`, `G` and `B` through a DCT with the
loss `o.dwa_level` and `A` without loss, writing the rules of the reference library's encoder into each block.

## Parameters

| Parameter | Description |
|---|---|
| `im` | the image to encode |
| `out` | the stream the file is written into |
| `o` | the compression, tiles or scanlines and the loss of DWA; the default is ZIP in scanlines, the reference library's own |

## Return value

1. The bytes of the file, or the [error](../error/README.md): `errc::invalid_argument` for a compression outside
   the list, a `dwa_level` below 0 or not finite, a tile size of 0, a side past 2^31 − 1 pixels, more blocks than
   2^31 − 1, or a block whose data, compressed or raw as it is written, passes the 2^31 − 1 bytes OpenEXR reads of
   it (a very wide image in blocks of many lines, a large tile of floats).
2. Nothing, or the error: as (1), before anything is written; `errc::io` when the stream fails.

## Complexity

Linear in the pixels of the image.

## Exceptions

- (1) None.
- (2) What the stream's `write` throws: `out` calls the `write` of the object it is bound to.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image picture(256, 128, codec::pixel_format::rgba_f16);
    for (codec::exr::compression c : {codec::exr::compression::none, codec::exr::compression::zip,
                                      codec::exr::compression::piz, codec::exr::compression::b44,
                                      codec::exr::compression::dwab}) {
        vector<byte> file = codec::exr::encode(picture, {.compression = c});
        vector<byte> tiled = codec::exr::encode(picture, {.compression = c, .tiled = true});
        println("{} bytes, {} tiled", file.size(), tiled.size());
    }
}
```

Output:

```text
264575 bytes, 262776 tiled
935 bytes, 1056 tiled
1207 bytes, 1512 tiled
115135 bytes, 115320 tiled
577 bytes, 1872 tiled
```

## See also

- [decode](decode.md): the image of an OpenEXR file
- [options](../exr-options.md), [compression](../exr-compression.md)
- [save](../save.md): `.exr` by the extension
- [sgcl::codec::exr](README.md)
