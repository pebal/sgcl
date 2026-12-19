[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::integer

```cpp
static value integer(int32_t v) noexcept;
```

An INTEGER, Integer32: a signed 32-bit number.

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
    println("{}", net::snmp::value::integer(-1).to_string());
}
```

Output:

```text
INTEGER: -1
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
