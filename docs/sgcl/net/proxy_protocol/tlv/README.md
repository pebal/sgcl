[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md)

# sgcl::net::proxy_protocol::tlv

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    struct tlv {
        uint8_t type = 0;
        vector<byte> value;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::proxy_protocol::tlv` is one of the type-length-value fields of a v2 [header](../header/README.md), after its
addresses: the protocol the client agreed on, the host name it asked for, the balancer's id of the connection, its
TLS, or a type of the balancer's own. Any type is kept as it came; a CRC32C and a NOOP are not kept.

## Member objects

| Member | Description |
|---|---|
| `type` | the type, one of [tlv_type](../tlv_type.md) or another byte; 0 by default |
| `value` | its bytes, at most 65535; empty by default |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](tlv.md) | an empty TLV, or one of bytes or of a text's bytes |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::header h;
    h.tlvs = {{net::proxy_protocol::tlv_type::unique_id, "conn-42"}, {0xE0, "own"}};
    auto read = net::proxy_protocol::header::parse(h.to_bytes());
    for (auto& t : read->first.tlvs) {
        println("{:#x} {}", t.type, t.value.size());
    }
}
```

Output:

```text
0x5 7
0xe0 3
```

## See also

- [tlv_type](../tlv_type.md)
- [header](../header/README.md)
- [proxy_protocol](../README.md)
