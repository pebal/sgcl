[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::as_text

```cpp
optional<string> as_text() const;
```

An OCTET STRING's bytes as a string, as they are (no check that they are UTF-8).

## Parameters

None.

## Return value

The text, or `nullopt` for another type.

## Complexity

Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{}", *net::snmp::value::text("eth0").as_text());
}
```

Output:

```text
eth0
```

## See also

- [as_bytes](as_bytes.md)
- [value](README.md)
