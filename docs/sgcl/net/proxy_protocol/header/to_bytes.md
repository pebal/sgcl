[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md) › [header](README.md)

# sgcl::net::proxy_protocol::header::to_bytes

```cpp
vector<byte> to_bytes(bool crc32c = false) const;
```

The header's bytes in its `version`, as a balancer writes them at the start of a connection:

- v1, a line: `PROXY TCP4` with two IPv4 addresses, `PROXY TCP6` otherwise (an IPv4 address IPv4-mapped beside an
  IPv6 one, no zone), the ports in decimal, `\r\n`; `PROXY UNKNOWN\r\n` for `command::local` or an endpoint that is
  not valid. No TLVs.
- v2, a block: the signature, version 2 and the command, AF_INET or AF_INET6 over STREAM (AF_UNSPEC without
  addresses), the length, the addresses and ports, the TLVs in their order and, when `crc32c` is true, a CRC32C TLV
  last whose value is the checksum of the whole header.

## Parameters

| Parameter | Description |
|---|---|
| `crc32c` | v2: a checksum TLV added; false by default |

## Return value

The bytes.

## Complexity

Linear in the TLVs' bytes.

## Exceptions

`invalid_argument` for a v2 header whose addresses and TLVs pass 65535 bytes, or a TLV past 65535 bytes.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::header h;
    h.version = net::proxy_protocol::version::v1;
    h.source = net::endpoint("[2001:db8::1]:4000");
    h.destination = net::endpoint("10.0.0.1:443");
    print("{}", string(h.to_bytes()));
    h.command = net::proxy_protocol::command::local;
    print("{}", string(h.to_bytes()));
}
```

Output:

```text
PROXY TCP6 2001:db8::1 ::ffff:10.0.0.1 4000 443
PROXY UNKNOWN
```

## See also

- [parse](parse.md)
- [connect, async_connect](../connect.md)
- [header](README.md)
