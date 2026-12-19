[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::object_id

```cpp
static value object_id(const oid& id);
```

An OBJECT IDENTIFIER.

## Parameters

| Parameter | Description |
|---|---|
| `id` | the OID |

## Return value

The value.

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
    println("{}", net::snmp::value::object_id(net::snmp::oid("1.3.6.1.4.1.8072")).to_string());
}
```

Output:

```text
OID: 1.3.6.1.4.1.8072
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
