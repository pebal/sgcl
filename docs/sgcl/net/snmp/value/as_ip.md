[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::as_ip

```cpp
optional<ip_address> as_ip() const noexcept;
```

An IpAddress's address.

## Parameters

None.

## Return value

The address, or `nullopt` for another type.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{}", *net::snmp::value::ip(net::ip_address("10.0.0.1")).as_ip());
}
```

Output:

```text
10.0.0.1
```

## See also

- [ip](ip.md)
- [value](README.md)
