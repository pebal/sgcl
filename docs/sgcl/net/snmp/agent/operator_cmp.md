[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::operator==

```cpp
friend bool operator==(const agent& a, const agent& b) noexcept;
```

Whether `a` and `b` share one MIB, sockets and counters: copies of one agent (their fields may differ). `!=` is its
negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the agents |

## Return value

`true` for copies of one agent.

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
    net::snmp::agent a;
    net::snmp::agent copy = a;
    println("{} {}", copy == a, net::snmp::agent() == a);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](agent.md)
- [agent](README.md)
