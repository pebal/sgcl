[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::as_bytes

```cpp
slice<const byte> as_bytes() const noexcept;
```

An OCTET STRING's or an Opaque's bytes: a slice of the value's own, with no copy, which holds them, so it stays valid
after the value goes.

## Parameters

None.

## Return value

The bytes, empty for another type.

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
    net::snmp::value v = net::snmp::value::text("abc");
    println("{}", v.as_bytes().size());
}
```

Output:

```text
3
```

## See also

- [as_text](as_text.md)
- [value](README.md)
