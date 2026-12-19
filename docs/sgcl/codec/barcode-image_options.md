[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::image_options

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        struct image_options {
            uint32_t scale = 2;
            optional<uint32_t> border;
            uint32_t bar_height = 0;
        };
    };
}
```

`sgcl::codec::barcode::image_options` is how [to_image](barcode/to_image.md) draws a symbol, a plain struct written
in place: `{.scale = 3}`, `{.border = 2, .bar_height = 20}`. Its fields stand in the order of the positional
`to_image(scale, border, bar_height)`; three numbers in a row read alike without their names, so they are set by
name. A field left out keeps what `to_image()` draws: two pixels a module, the symbology's
[quiet_zone](barcode/quiet_zone.md), the nominal height of the bars; `to_image({})`, every field left out, draws what
`to_image()` draws.

## Member objects

| Member | Description |
|---|---|
| `scale` | the pixels a module takes across and down, 1 or more (0 is `invalid_argument`); 2 unless told |
| `border` | the light margin round the symbol, in modules; unset unless told: the symbology's [quiet_zone](barcode/quiet_zone.md) |
| `bar_height` | a linear symbol's bars, in modules; 0 unless told: the nominal height (EAN-13 69 modules, Code 128 15% of its length and 32 at least). A 2D symbol has no bars and ignores it |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode code = codec::barcode::code128("SGCL-2026");
    for (uint32_t border : {0u, 4u}) {
        codec::image label = code.to_image({.scale = 1, .border = border, .bar_height = 20});
        println("border {}: {}x{}", border, label.width(), label.height());
    }
    codec::image standard = code.to_image();
    println("quiet zone {}: {}x{}", code.quiet_zone(), standard.width(), standard.height());
}
```

Output:

```text
border 0: 123x20
border 4: 131x28
quiet zone 10: 286x104
```

## See also

- [to_image](barcode/to_image.md): what takes the options
- [quiet_zone](barcode/quiet_zone.md)
- [sgcl::codec::barcode](barcode/README.md)
