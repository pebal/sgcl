[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::aztec_options

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        struct aztec_options {
            int correction = 23;
            bool compact = true;
        };
    };
}
```

`sgcl::codec::barcode::aztec_options` is what [aztec](barcode/aztec.md) is told, a plain struct written in place:
`{.correction = 50}`, `{.compact = false}`. The correction is the share of the symbol's codewords kept for
Reed–Solomon's check words, in percent, and three more always, as the standard recommends at its default of 23: more
survives a worse print or a torn ticket, in a larger symbol.

## Member objects

| Member | Description |
|---|---|
| `correction` | the percent of the codewords for error correction, 5 to 95; 23 unless told |
| `compact` | whether a compact symbol (1 to 4 layers, its bullseye of two rings) may be made when the data fit one; `true` unless told |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (int correction : {10, 23, 50, 80}) {
        codec::barcode code = codec::barcode::aztec("BOARDING PASS 0042", {.correction = correction});
        println("{}%: {} modules a side", correction, code.width());
    }
}
```

Output:

```text
10%: 19 modules a side
23%: 19 modules a side
50%: 19 modules a side
80%: 27 modules a side
```

## See also

- [aztec](barcode/aztec.md): what takes the options
- [sgcl::codec::barcode](barcode/README.md)
