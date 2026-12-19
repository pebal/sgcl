[sgcl](../README.md) › [codec](README.md) › [barcode](barcode/README.md)

# sgcl::codec::barcode::databar_options

```cpp
#include <sgcl/codec/barcode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class barcode {
    public:
        struct databar_options {
            bool stacked = false;
            bool truncated = false;
        };
    };
}
```

`sgcl::codec::barcode::databar_options` is the layout of a GS1 DataBar Omnidirectional symbol made by
[databar](barcode/databar.md): one row 33 modules tall (neither), Truncated (`truncated`: 13 tall), Stacked
(`stacked` and `truncated`: two short rows) or Stacked Omnidirectional (`stacked`: two rows 33 tall). The data and
its reading are the same in each.

## Member objects

| Member | Description |
|---|---|
| `stacked` | two rows, the left half over the right; false unless told |
| `truncated` | the short height; false unless told |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (codec::barcode::databar_options o : {codec::barcode::databar_options{},
                                             codec::barcode::databar_options{.truncated = true},
                                             codec::barcode::databar_options{.stacked = true}}) {
        codec::barcode item = codec::barcode::databar("0950110153000", o);
        println("{}x{} {}", item.width(), item.height(), item.linear());
    }
}
```

Output:

```text
96x1 true
96x1 true
50x69 false
```

## See also

- [databar](barcode/databar.md)
- [sgcl::codec::barcode](barcode/README.md)
