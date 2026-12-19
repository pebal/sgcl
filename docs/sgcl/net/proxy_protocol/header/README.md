[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md)

# sgcl::net::proxy_protocol::header

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    struct header {
        proxy_protocol::version version = proxy_protocol::version::v2;
        proxy_protocol::command command = proxy_protocol::command::proxy;
        endpoint source;
        endpoint destination;
        vector<tlv> tlvs;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::proxy_protocol::header` is what a balancer says of a connection at its start: the client, the address it
connected to, and in version 2 the [TLVs](../tlv/README.md). A value: its TLVs and their bytes are its own, a copy is
another header. A [listener](../listen.md) reads it ([header_of](../header_of.md)); [connect](../connect.md) and
[to_bytes](to_bytes.md) write it.

## Rules

- An IPv4-mapped address reads as the IPv4 address; an IPv4 address beside an IPv6 one is written IPv4-mapped
  (TCP6, AF_INET6), the two of a header always of one family on the wire.
- Addresses are written only for `command::proxy` with both endpoints valid; else v1 writes `PROXY UNKNOWN` and v2 a
  block of no family.

## Member objects

| Member | Description |
|---|---|
| `version` | `v2` by default; the form [to_bytes](to_bytes.md) writes |
| `command` | `proxy` by default: a client's connection; `local`: the balancer's own |
| `source` | the client, as the balancer saw it |
| `destination` | the address the client connected to |
| `tlvs` | v2's TLVs in their order, CRC32C and NOOP left out |

## Member functions

| Function | Description |
|---|---|
| [find](find.md) | the value of a TLV of the type |
| [alpn](alpn.md) | the protocol the client agreed on |
| [authority](authority.md) | the host name the client asked for |
| [to_bytes](to_bytes.md) | the header's bytes |
| [parse](parse.md) | a header at the front of bytes |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    string start = "PROXY TCP4 192.168.0.1 192.168.0.11 56324 443\r\nGET / HTTP/1.1\r\n";
    auto r = net::proxy_protocol::header::parse(start.as_span());
    net::proxy_protocol::header h = r->first;
    println("{} -> {}, {} bytes", h.source, h.destination, r->second);
}
```

Output:

```text
192.168.0.1:56324 -> 192.168.0.11:443, 47 bytes
```

## See also

- [tlv](../tlv/README.md)
- [header_of](../header_of.md)
- [connect, async_connect](../connect.md)
- [proxy_protocol](../README.md)
