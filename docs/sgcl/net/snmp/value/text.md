[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::text

```cpp
static value text(string_view s);
```

An OCTET STRING of the text's bytes, copied into the value: a DisplayString.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the text |

## Return value

The value.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{}", net::snmp::value::text("router-7").to_string());
}
```

Output:

```text
STRING: "router-7"
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
