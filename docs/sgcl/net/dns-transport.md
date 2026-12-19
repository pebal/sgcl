[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › transport

# sgcl::net::dns::transport

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum class transport : uint8_t {
            udp,
            tcp,
            tls,
            https
        };
    };
}
```

`sgcl::net::dns::transport` is how a query came to a [name_server](dns-name_server/README.md): a field of the
[query](dns-query.md) its hooks see.

| Value | Description |
|---|---|
| `udp` | a datagram (RFC 1035 §4.2.1) |
| `tcp` | a TCP connection, the message after its length (RFC 7766) |
| `tls` | DNS over TLS (RFC 7858) |
| `https` | DNS over HTTPS (RFC 8484) |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    println("{}", to_string(net::dns::transport::https));
}
```

Output:

```text
https
```

## See also

- [query](dns-query.md): the fact of a hook
- [to_string](to_string.md): the name
