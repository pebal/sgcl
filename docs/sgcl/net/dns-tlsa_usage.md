[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › tlsa_usage

# sgcl::net::dns::tlsa_usage

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum class tlsa_usage : uint8_t { pkix_ta = 0, pkix_ee = 1, dane_ta = 2, dane_ee = 3 };
    };
}
```

The certificate usage of a [TLSA record](dns-tlsa/README.md) (RFC 6698 §2.1.1, the names of RFC 7218): which
certificate of the server's chain must match, and whether the usual verification against the roots still applies.

| Value | Description |
|---|---|
| `pkix_ta` | 0, PKIX-TA: a certificate of the chain must match, and the chain must also verify to the roots and name the server |
| `pkix_ee` | 1, PKIX-EE: the leaf must match, and the chain must also verify to the roots and name the server |
| `dane_ta` | 2, DANE-TA: a certificate of the chain sent (or a full "2 0 0" record) is the only anchor the chain must lead to, the name checked, the roots not |
| `dane_ee` | 3, DANE-EE: the leaf must match; its name, its issuer and its dates are not looked at (RFC 7671 §5.1) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tlsa t;
    println("{}", int(t.usage));
}
```

Output:

```text
3
```

## See also

- [tlsa](dns-tlsa/README.md)
- [tls::config](tls/config.md): `dane`
- [sgcl::net::dns](dns/README.md)
