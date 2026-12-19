[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::counter64

```cpp
static value counter64(uint64_t v) noexcept;
```

A Counter64: a count that wraps at 2^64, the bytes of a fast interface.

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
    println("{}", net::snmp::value::counter64(18446744073709551615ull).to_string());
}
```

Output:

```text
Counter64: 18446744073709551615
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
