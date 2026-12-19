[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md) › [header](README.md)

# sgcl::net::proxy_protocol::header::find

```cpp
optional<vector<byte>> find(uint8_t type) const noexcept;
```

The value of the header's first [TLV](../tlv/README.md) of the type, a copy.

## Parameters

| Parameter | Description |
|---|---|
| `type` | one of [tlv_type](../tlv_type.md), or a type of the balancer's own |

## Return value

The value; `nullopt` when the header has no TLV of the type (a CRC32C and a NOOP are never kept).

## Complexity

Linear in the TLVs and in the value's bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::header h;
    h.tlvs = {{net::proxy_protocol::tlv_type::unique_id, "conn-42"}};
    auto id = h.find(net::proxy_protocol::tlv_type::unique_id);
    println("{}", string(*id));
    println("{}", h.find(net::proxy_protocol::tlv_type::netns).has_value());
}
```

Output:

```text
conn-42
false
```

## See also

- [alpn](alpn.md)
- [authority](authority.md)
- [header](README.md)
