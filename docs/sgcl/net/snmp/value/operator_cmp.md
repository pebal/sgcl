[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::operator==

```cpp
friend bool operator==(const value& a, const value& b) noexcept;
```

Whether two values are equal: the same type and the same number or bytes. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the values |

## Return value

`true` when equal.

## Complexity

Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{} {}", net::snmp::value::gauge32(1) == net::snmp::value::gauge32(1),
            net::snmp::value::gauge32(1) == net::snmp::value::counter32(1));
}
```

Output:

```text
true false
```

## See also

- [type](type.md)
- [value](README.md)
