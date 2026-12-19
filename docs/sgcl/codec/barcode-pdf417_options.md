[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::pdf417_options

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        struct pdf417_options {
            int level = -1;
            uint32_t columns = 0;
            bool compact = false;
        };
    };
}
```

`sgcl::codec::barcode::pdf417_options` is what [pdf417](barcode/pdf417.md) is told, a plain struct written in place:
`{.level = 5}`, `{.columns = 6, .compact = true}`. The level is PDF417's error correction, 2^(level + 1) check
codewords; unless told it is the standard's recommendation for the size of the data (2 up to 40 data codewords, 3 up
to 160, 4 up to 320, 5 above), lowered where the symbol would not hold it. The columns are the data codewords of a
row; unless told they are chosen for a symbol about three times as wide as tall. A compact symbol is narrower by
the right row indicator and the stop pattern, for a label with little room and a clean print.

## Member objects

| Member | Description |
|---|---|
| `level` | the error correction, 0 to 8, or −1 for the recommendation; −1 unless told |
| `columns` | the data columns, 1 to 30, or 0 to choose; 0 unless told |
| `compact` | a compact (truncated) symbol; `false` unless told |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (int level : {0, 2, 5, 8}) {
        codec::barcode code = codec::barcode::pdf417("SHIPMENT 2026-10-09 PALLET 17", {.level = level});
        println("level {}: {}x{}", level, code.width(), code.height());
    }
    codec::barcode compact = codec::barcode::pdf417("SHIPMENT", {.columns = 3, .compact = true});
    println("compact: {}x{}", compact.width(), compact.height());
}
```

Output:

```text
level 0: 103x30
level 2: 103x39
level 5: 154x51
level 8: 324x108
compact: 86x15
```

## See also

- [pdf417](barcode/pdf417.md): what takes the options
- [sgcl::codec::barcode](barcode/README.md)
