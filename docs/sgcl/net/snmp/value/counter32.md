[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::counter32

```cpp
static value counter32(uint32_t v) noexcept;
```

A Counter32: a count that only goes up and wraps at 2^32.

## Parameters

| Parameter | Description |
|---|---|
| `v` | the count |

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
    println("{}", net::snmp::value::counter32(4294967295u).to_string());
}
```

Output:

```text
Counter32: 4294967295
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
