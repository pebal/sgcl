[sgcl](../README.md) › [encoding](README.md) › [plist](plist/README.md)

# sgcl::encoding::plist::kind

```cpp
#include <sgcl/encoding/plist.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class plist {
    public:
        enum class kind : uint8_t {
            dictionary,
            array,
            string,
            integer,
            real,
            boolean,
            date,
            data,
            uid
        };
    };
}
```

The kinds of a property list's value, what [type](plist/type.md) gives.

| Value | Description |
|---|---|
| `dictionary` | keys and their values, in order |
| `array` | values in order |
| `string` | a text |
| `integer` | an integer of 64 bits, signed, or unsigned past `int64_t` |
| `real` | a double |
| `boolean` | `true` or `false` |
| `date` | an instant |
| `data` | bytes |
| `uid` | NSKeyedArchiver's reference to an object, of the binary form |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::plist(2.5).type() == encoding::plist::kind::real);
}
```

Output:

```text
true
```

## See also

- [type](plist/type.md)
- [sgcl::encoding::plist](plist/README.md)
