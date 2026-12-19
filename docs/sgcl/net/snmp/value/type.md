[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::type

```cpp
snmp::type type() const noexcept;
```

The value's [type](../type.md).

## Parameters

None.

## Return value

The type.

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
    println("{}", net::snmp::value::timeticks(1).type() == net::snmp::type::timeticks);
}
```

Output:

```text
true
```

## See also

- [type](../type.md)
- [value](README.md)
