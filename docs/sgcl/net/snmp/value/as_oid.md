[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::as_oid

```cpp
optional<oid> as_oid() const noexcept;
```

An OBJECT IDENTIFIER's value.

## Parameters

None.

## Return value

The OID, or `nullopt` for another type.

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
    println("{}", *net::snmp::value::object_id(net::snmp::oid("1.3.6.1")).as_oid());
}
```

Output:

```text
1.3.6.1
```

## See also

- [object_id](object_id.md)
- [value](README.md)
