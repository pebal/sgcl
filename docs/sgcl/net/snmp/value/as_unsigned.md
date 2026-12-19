[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::as_unsigned

```cpp
optional<uint64_t> as_unsigned() const noexcept;
```

A number as an unsigned one: the counters, a Gauge32, a TimeTicks, an INTEGER that is not negative.

## Parameters

None.

## Return value

The number, or `nullopt` for another type or a negative INTEGER.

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
    optional<uint64_t> n = net::snmp::value::counter64(7).as_unsigned();
    println("{} {}", *n, net::snmp::value::integer(-1).as_unsigned().has_value());
}
```

Output:

```text
7 false
```

## See also

- [as_int](as_int.md)
- [value](README.md)
