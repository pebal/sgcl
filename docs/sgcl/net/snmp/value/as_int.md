[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::as_int

```cpp
optional<int64_t> as_int() const noexcept;
```

A number as a signed one: an INTEGER, a Counter32, a Gauge32, a TimeTicks, and a Counter64 below 2^63.

## Parameters

None.

## Return value

The number, or `nullopt` for another type or a Counter64 of 2^63 or more.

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
    optional<int64_t> n = net::snmp::value::integer(-5).as_int();
    println("{} {}", *n, net::snmp::value::text("5").as_int().has_value());
}
```

Output:

```text
-5 false
```

## See also

- [as_unsigned](as_unsigned.md)
- [value](README.md)
