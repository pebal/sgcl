[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::read_options

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        struct read_options {
            vector<kind> kinds;
            bool fast = false;
            code39_options code39;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::codec::barcode::read_options` is how [read](barcode/read.md) and [read_all](barcode/read_all.md) look, a
plain struct written in place: `{.kinds = {codec::barcode::kind::ean13}}`, `{.fast = true}`.

## Member objects

| Member | Description |
|---|---|
| `kinds` | the [kinds](barcode-kind.md) looked for; empty (unless told): every one. Fewer kinds read faster and keep a weakly checked symbology (ITF, Codabar) out of a program that expects one other. A value outside the kinds is refused with `invalid_argument` |
| `fast` | the first pass only: the luminance thresholded block by block, at full size, both polarities; for a camera's frames. False unless told |
| `code39` | how a Code 39 symbol is read, the [code39_options](barcode-code39_options.md) it was written with: `check` verifies the last character and leaves it out, `full_ascii` reads shift pairs as the ASCII they stand for; neither unless told (every character as printed) |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image box = codec::barcode::ean13("400638133393")->to_image(2);
    codec::barcode::read_options o = {.kinds = {codec::barcode::kind::code128}};
    println("{}", codec::barcode::read(box, o).error().message());
    println("{}", codec::barcode::read(box, {.kinds = {codec::barcode::kind::ean13}})->text());
}
```

Output:

```text
offset 0: barcode: no barcode in the image
4006381333931
```

## See also

- [read](barcode/read.md), [read_all](barcode/read_all.md)
- [sgcl::codec::barcode](barcode/README.md)
