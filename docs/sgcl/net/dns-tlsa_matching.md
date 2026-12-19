[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › tlsa_matching

# sgcl::net::dns::tlsa_matching

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum class tlsa_matching : uint8_t { full = 0, sha256 = 1, sha512 = 2 };
    };
}
```

The matching type of a [TLSA record](dns-tlsa/README.md) (RFC 6698 §2.1.3): how the selected bytes are compared with
its data.

| Value | Description |
|---|---|
| `full` | 0: the bytes themselves |
| `sha256` | 1: their SHA-256, 32 bytes |
| `sha512` | 2: their SHA-512, 64 bytes |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tlsa t;
    println("{}", int(t.matching));
}
```

Output:

```text
1
```

## See also

- [tlsa](dns-tlsa/README.md)
- [sgcl::net::dns](dns/README.md)
