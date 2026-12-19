[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::kind

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        enum class kind : uint8_t {
            code128, gs1_128, ean13, ean8, upca, upce, itf, datamatrix, aztec, pdf417,
            code39, code93, codabar, databar, databar_expanded
        };
    };
}
```

The symbologies a [barcode](barcode/README.md) is of, as its [type](barcode/type.md) says; each has the static
function of its name that makes it, and [read_options](barcode-read_options.md)`::kinds` names those
[read](barcode/read.md) looks for. Values are only ever added at the end. GS1 DataMatrix is `datamatrix` with
[gs1](barcode/gs1.md); a DataBar layout (Truncated, Stacked) is `databar`, Expanded Stacked `databar_expanded`.
GS1 DataBar Limited is neither made nor read: it is deferred until the text of ISO/IEC 24724 is at hand.

| Value | Description |
|---|---|
| `code128` | Code 128 of ASCII text (ISO/IEC 15417) |
| `gs1_128` | Code 128 of GS1's element strings, FNC1 first |
| `ean13` | EAN-13, a GTIN-13 (ISO/IEC 15420) |
| `ean8` | EAN-8, a GTIN-8 |
| `upca` | UPC-A, a GTIN-12 |
| `upce` | UPC-E, a UPC-A of its zeros left out |
| `itf` | Interleaved 2 of 5 (ISO/IEC 16390), ITF-14 among them |
| `datamatrix` | Data Matrix ECC 200 (ISO/IEC 16022) |
| `aztec` | Aztec Code (ISO/IEC 24778) |
| `pdf417` | PDF417 (ISO/IEC 15438) |
| `code39` | Code 39 (ISO/IEC 16388), with full ASCII and its mod 43 check |
| `code93` | Code 93 (AIM USS-93) |
| `codabar` | Codabar (EN 798) |
| `databar` | GS1 DataBar Omnidirectional, Truncated, Stacked and Stacked Omnidirectional (ISO/IEC 24724) |
| `databar_expanded` | GS1 DataBar Expanded and Expanded Stacked |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode code = codec::barcode::upca("03600029145");
    println("{} {}", code.type() == codec::barcode::kind::upca, code.linear());
}
```

Output:

```text
true true
```

## See also

- [type](barcode/type.md): a barcode's
- [sgcl::codec::barcode](barcode/README.md)
