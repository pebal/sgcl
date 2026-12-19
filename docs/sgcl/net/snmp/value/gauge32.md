[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::gauge32

```cpp
static value gauge32(uint32_t v) noexcept;
```

A Gauge32, also Unsigned32: an unsigned number that goes up and down.

## Parameters

| Parameter | Description |
|---|---|
| `v` | the number |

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
    println("{}", net::snmp::value::gauge32(1000000000).to_string());
}
```

Output:

```text
Gauge32: 1000000000
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
