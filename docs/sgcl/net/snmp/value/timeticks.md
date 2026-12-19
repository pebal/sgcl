[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::timeticks

```cpp
static value timeticks(uint32_t hundredths) noexcept;
```

A TimeTicks: a time in hundredths of a second, sysUpTime's.

## Parameters

| Parameter | Description |
|---|---|
| `hundredths` | hundredths of a second |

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
    println("{}", net::snmp::value::timeticks(4711).to_string());
}
```

Output:

```text
Timeticks: (4711) 0:00:47.11
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
