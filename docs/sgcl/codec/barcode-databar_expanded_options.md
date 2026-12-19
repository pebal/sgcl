[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::databar_expanded_options

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        struct databar_expanded_options {
            uint32_t segments = 0;
        };
    };
}
```

`sgcl::codec::barcode::databar_expanded_options` is the layout of a GS1 DataBar Expanded symbol made by
[databar_expanded](barcode/databar_expanded.md).

## Member objects

| Member | Description |
|---|---|
| `segments` | the characters a row, 2 to 20 and even: Expanded Stacked, rows apart by a separator; 0 (unless told): one row |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode one = codec::barcode::databar_expanded("(01)98898765432106(3202)012345(15)991231");
    codec::barcode rows =
        codec::barcode::databar_expanded("(01)98898765432106(3202)012345(15)991231", {.segments = 4});
    println("{} {}", one.linear(), rows.linear());
}
```

Output:

```text
true false
```

## See also

- [databar_expanded](barcode/databar_expanded.md)
- [sgcl::codec::barcode](barcode/README.md)
