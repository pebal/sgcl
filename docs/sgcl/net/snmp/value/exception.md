[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::exception

```cpp
static value exception(snmp::type t) noexcept;
```

One of the exceptions of an answer (RFC 3416 §4.2.1): noSuchObject, noSuchInstance, endOfMibView — what an agent
answers a name it does not have with. Another type gives NULL.

## Parameters

| Parameter | Description |
|---|---|
| `t` | `no_such_object`, `no_such_instance` or `end_of_mib_view` |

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
    net::snmp::value v = net::snmp::value::exception(net::snmp::type::end_of_mib_view);
    println("{} {}", v.is_exception(), v.to_string());
}
```

Output:

```text
true No more variables left in this MIB View (It is past the end of the MIB tree)
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
