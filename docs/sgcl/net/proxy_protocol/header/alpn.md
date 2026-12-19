[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md) › [header](README.md)

# sgcl::net::proxy_protocol::header::alpn

```cpp
optional<string> alpn() const noexcept;
```

The protocol the client agreed on with the balancer by ALPN (`"h2"`, `"http/1.1"`): the value of the header's TLV of
type [tlv_type::alpn](../tlv_type.md), as text.

## Parameters

None.

## Return value

The protocol; `nullopt` when the header has no such TLV.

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
    h.tlvs = {{net::proxy_protocol::tlv_type::alpn, "h2"}};
    println("{}", *h.alpn());
}
```

Output:

```text
h2
```

## See also

- [authority](authority.md)
- [find](find.md)
- [header](README.md)
