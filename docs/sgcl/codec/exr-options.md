[sgcl](../README.md) › [codec](README.md) › [exr](exr/README.md)

# sgcl::codec::exr::options

```cpp
#include <sgcl/codec/exr.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class exr {
    public:
        struct options {
            exr::compression compression = exr::compression::zip;
            bool tiled = false;
            uint32_t tile_size = 64;
            float dwa_level = 45.0f;
        };
    };
}
```

`sgcl::codec::exr::options` is what [encode](exr/encode.md) is told: the [compression](exr-compression.md) of the
blocks, whether the picture goes in scanlines or in tiles and how much DWAA and DWAB may lose, a plain struct
written in place as `{.compression = codec::exr::compression::piz, .tiled = true}`. Scanlines are what a renderer writes and every
reader reads at its best; tiles are for a reader that takes a part of a large picture, a texture's or a viewer's.
[save](save.md) writes `.exr` with the defaults.

## Member objects

| Member | Description |
|---|---|
| `compression` | the compression of the blocks; `compression::zip` unless told |
| `tiled` | tiles of `tile_size` × `tile_size`, one level, rather than scanlines; false unless told |
| `tile_size` | the side of a tile, 1 or more; 64 unless told; read only when `tiled` |
| `dwa_level` | the loss of DWAA and DWAB, OpenEXR's `dwaCompressionLevel`: 0 or more, larger is smaller and coarser; 45 unless told, the reference library's default; read only for those two |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image texture(300, 200, codec::pixel_format::rgb_f16);
    vector<byte> file = codec::exr::encode(texture, {.tiled = true, .tile_size = 128});
    println("{} bytes; read back {}x{}", file.size(), codec::exr::decode(file)->width(),
            codec::exr::decode(file)->height());
}
```

Output:

```text
1042 bytes; read back 300x200
```

## See also

- [compression](exr-compression.md): the compressions
- [encode](exr/encode.md): what takes the options
- [sgcl::codec::exr](exr/README.md)
