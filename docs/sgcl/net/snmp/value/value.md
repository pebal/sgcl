[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::value

```cpp
value() noexcept;       // (1)
value(const value&);    // (2), implicitly declared
```

1. NULL: the value of a binding asked for.
2. A copy: the same type and the same bytes.

## Parameters

None.

## Complexity

- (1) Constant.
- (2) Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::value v;
    println("{}", v.to_string());
}
```

Output:

```text
NULL
```

## See also

- [type](type.md)
- [value](README.md)
