[sgcl](../README.md) › [crypto](README.md) › [sealer](sealer/README.md)

# sgcl::crypto::sealer::key_info

```cpp
#include <sgcl/crypto/sealer.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class sealer {
    public:
        struct key_info {
            uint32_t id = 0;
            time::datetime created;
            bool primary = false;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::sealer::key_info` is a key of a [sealer](sealer/README.md)'s set as [keys](sealer/keys.md) lists it:
what a program shows or logs of its keys, and the id [retire](sealer/retire.md) takes. The key itself is not in it.

## Member objects

| Member | Description |
|---|---|
| `id` | the key's id, the first 4 bytes of HMAC-SHA256(key, `"id"`), which sealed data carries |
| `created` | when the key was made or added to a set, in UTC, to the millisecond |
| `primary` | whether it is the key that seals; `false` by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate().rotate().rotate();
    for (const auto& k : keys.keys()) {
        println("{:08x} {}", k.id, k.primary ? "primary" : "opens");
    }
}
```

Sample output:

```text
f5953100 primary
5f8a12ad opens
aade710c opens
```

## See also

- [keys](sealer/keys.md): the list
- [sgcl::crypto::sealer](sealer/README.md)
