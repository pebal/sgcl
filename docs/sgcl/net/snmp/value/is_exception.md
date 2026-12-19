[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::is_exception

```cpp
bool is_exception() const noexcept;
```

Whether the value is noSuchObject, noSuchInstance or endOfMibView.

## Parameters

None.

## Return value

`true` for an exception.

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
    println("{} {}", net::snmp::value().is_exception(),
            net::snmp::value::exception(net::snmp::type::no_such_object).is_exception());
}
```

Output:

```text
false true
```

## See also

- [exception](exception.md)
- [value](README.md)
