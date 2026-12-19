[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::code39_options

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        struct code39_options {
            bool check = false;
            bool full_ascii = false;
        };
    };
}
```

`sgcl::codec::barcode::code39_options` is how a Code 39 symbol is written by [code39](barcode/code39.md) and read by
[read](barcode/read.md) (as [read_options](barcode-read_options.md)`::code39`): the symbol does not say whether
its last character is a check or whether `+A` stands for `a`, so the reader is told what the writer did.

## Member objects

| Member | Description |
|---|---|
| `check` | the mod 43 check character after the data: written, or verified and left out of the text; false unless told |
| `full_ascii` | ASCII 0 to 127 as Code 39's shift pairs: written, or read back to the ASCII; false unless told |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image label = codec::barcode::code39("Lot 7", {.full_ascii = true})->to_image(2);
    println("{}", codec::barcode::read(label)->text());
    println("{}", codec::barcode::read(label, {.code39 = {.full_ascii = true}})->text());
}
```

Output:

```text
L+O+T 7
Lot 7
```

## See also

- [code39](barcode/code39.md), [read_options](barcode-read_options.md)
- [sgcl::codec::barcode](barcode/README.md)
