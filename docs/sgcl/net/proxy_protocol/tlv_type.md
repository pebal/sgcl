[sgcl](../../README.md) › [net](../README.md) › [proxy_protocol](README.md)

# sgcl::net::proxy_protocol::tlv_type

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    struct tlv_type {
        static constexpr uint8_t alpn = 0x01;
        static constexpr uint8_t authority = 0x02;
        static constexpr uint8_t crc32c = 0x03;
        static constexpr uint8_t noop = 0x04;
        static constexpr uint8_t unique_id = 0x05;
        static constexpr uint8_t ssl = 0x20;
        static constexpr uint8_t netns = 0x30;
    };
}
```

The types of a v2 [tlv](tlv/README.md) the specification names: constants, not an enumeration, since any byte is a type on
the wire.

| Value | Description |
|---|---|
| `alpn` | the protocol the client agreed on by ALPN ([header::alpn](header/alpn.md)) |
| `authority` | the host name the client asked for, TLS's SNI ([header::authority](header/authority.md)) |
| `crc32c` | the header's checksum: checked when read, written by `to_bytes(true)`, not kept |
| `noop` | padding: not kept |
| `unique_id` | the balancer's id of the connection, at most 128 bytes |
| `ssl` | the client's TLS: a flags byte, a verify word, sub-TLVs (the version, the certificate's CN, the cipher), kept raw |
| `netns` | the network namespace the connection came in |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::header h;
    h.tlvs = {{net::proxy_protocol::tlv_type::noop, vector<byte>(4)}};
    auto read = net::proxy_protocol::header::parse(h.to_bytes(true));
    println("{} bytes, {} kept", read->second, read->first.tlvs.size());
}
```

Output:

```text
30 bytes, 0 kept
```

## See also

- [tlv](tlv/README.md)
- [header](header/README.md)
- [proxy_protocol](README.md)
