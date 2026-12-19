[sgcl](../README.md) › [encoding](README.md) › [mime](mime/README.md)

# sgcl::encoding::mime::parameter

```cpp
#include <sgcl/encoding/mime.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class mime {
    public:
        struct parameter {
            string name;
            string value;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::mime::parameter` is a parameter of a [mime](mime/README.md): its name, lower-cased, and its value as
it was decoded, quotes and RFC 2231's percent forms taken off; it works with `[name, value]`.

## Member objects

| Object | Description |
|---|---|
| `name` | the name, lower-cased |
| `value` | the value |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto type = encoding::mime::parse("multipart/form-data; Boundary=\"--a b\"; q=1").value();
    for (const auto& [name, value] : type.params()) {
        println("{}: {}", name, value);
    }
}
```

Output:

```text
boundary: --a b
q: 1
```

## See also

- [params, param](mime/param.md)
- [sgcl::encoding::mime](mime/README.md)
