[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::ip

```cpp
static value ip(const ip_address& a);
```

An IpAddress: IPv4 alone, SMIv2 has no other.

## Parameters

| Parameter | Description |
|---|---|
| `a` | an IPv4 address |

## Return value

The value.

## Complexity

Constant.

## Exceptions

`invalid_argument` for an IPv6 address.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{}", net::snmp::value::ip(net::ip_address("192.0.2.1")).to_string());
}
```

Output:

```text
IpAddress: 192.0.2.1
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
