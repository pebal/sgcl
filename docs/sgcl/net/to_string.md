[sgcl](../README.md) › [net](README.md)

# sgcl::net::to_string

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    string to_string(dns::type t);         // (1)
    string to_string(dns::rcode r);        // (2)
    string to_string(dns::transport t);    // (3)
}
```

The names of the DNS server's enumerations, as dig and the RFCs write them.

1. The type's mnemonic, `"A"`, `"NSEC3PARAM"`, or `"TYPE"` and its number for a type without one (RFC 3597 §5).
2. The rcode's name, `"NOERROR"`, `"NXDOMAIN"`, or `"RCODE"` and its number for one without; `"DROP"` for no response.
3. `"udp"`, `"tcp"`, `"tls"`, `"https"`.

Found by argument-dependent lookup: `to_string(q.type)` in a hook needs no `net::`.

## Parameters

| Parameter | Description |
|---|---|
| `t`, `r` | the value named |

## Return value

The name.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    println("{} {} {}", to_string(net::dns::type::aaaa), to_string(net::dns::rcode(11)), to_string(net::dns::transport::tls));
}
```

Output:

```text
AAAA RCODE11 tls
```

## See also

- [dns::type](dns-type.md), [dns::rcode](dns-rcode.md), [dns::transport](dns-transport.md)
