[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md) › [header](README.md)

# sgcl::net::proxy_protocol::header::authority

```cpp
optional<string> authority() const noexcept;
```

The host name the client asked the balancer for (TLS's SNI): the value of the header's TLV of type
[tlv_type::authority](../tlv_type.md), as text.

## Parameters

None.

## Return value

The name; `nullopt` when the header has no such TLV.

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
    h.tlvs = {{net::proxy_protocol::tlv_type::authority, "example.com"}};
    println("{}", *h.authority());
    println("{}", h.alpn().has_value());
}
```

Output:

```text
example.com
false
```

## See also

- [alpn](alpn.md)
- [find](find.md)
- [header](README.md)
