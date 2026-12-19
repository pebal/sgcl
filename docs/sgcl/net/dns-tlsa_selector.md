[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › tlsa_selector

# sgcl::net::dns::tlsa_selector

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum class tlsa_selector : uint8_t { cert = 0, spki = 1 };
    };
}
```

The selector of a [TLSA record](dns-tlsa/README.md) (RFC 6698 §2.1.2): what of the certificate is matched.

| Value | Description |
|---|---|
| `cert` | 0: the whole certificate, its DER |
| `spki` | 1: its SubjectPublicKeyInfo, the key alone, which survives a certificate renewed with the same key |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tlsa t;
    println("{}", t.selector == net::dns::tlsa_selector::spki);
}
```

Output:

```text
true
```

## See also

- [tlsa](dns-tlsa/README.md)
- [sgcl::net::dns](dns/README.md)
