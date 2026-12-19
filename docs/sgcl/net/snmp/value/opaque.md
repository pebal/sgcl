[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::opaque

```cpp
static value opaque(span<const byte> bytes);
```

An Opaque: bytes of a BER encoding of something else, carried as they are, copied into the value.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the bytes |

## Return value

The value.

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
    println("{}", net::snmp::value::opaque(vector<byte>{byte(0x9f), byte(0x78)}).to_string());
}
```

Output:

```text
OPAQUE: 9F 78
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
