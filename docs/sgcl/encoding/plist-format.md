[sgcl](../README.md) › [encoding](README.md) › [plist](plist/README.md)

# sgcl::encoding::plist::format

```cpp
#include <sgcl/encoding/plist.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class plist {
    public:
        enum class format : uint8_t {
            xml,
            binary
        };
    };
}
```

The forms [save](plist/load.md) writes a property list in.

| Value | Description |
|---|---|
| `xml` | the XML of `PropertyList-1.0.dtd`, [to_xml](plist/to_xml.md) |
| `binary` | `bplist00`, [to_binary](plist/to_xml.md) |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(int(encoding::plist::format::binary));
}
```

Output:

```text
1
```

## See also

- [load, save](plist/load.md)
- [sgcl::encoding::plist](plist/README.md)
