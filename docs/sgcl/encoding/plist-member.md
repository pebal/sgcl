[sgcl](../README.md) › [encoding](README.md) › [plist](plist/README.md)

# sgcl::encoding::plist::member

```cpp
#include <sgcl/encoding/plist.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class plist {
    public:
        struct member {
            string key;
            plist value;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::plist::member` is a key of a dictionary and its value, what [members](plist/size.md) gives in order
and [dictionary](plist/array.md) takes; it works with `[key, value]`.

## Member objects

| Object | Description |
|---|---|
| `key` | the key |
| `value` | its value |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto p = encoding::plist::dictionary({{"a", 1}, {"b", true}});
    for (const auto& [key, value] : p.members()) {
        println("{} {}", key, int(value.type()));
    }
}
```

Output:

```text
a 3
b 5
```

## See also

- [size, elements, members](plist/size.md)
- [sgcl::encoding::plist](plist/README.md)
