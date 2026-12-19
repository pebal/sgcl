[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::octets

```cpp
static value octets(span<const byte> bytes);
```

An OCTET STRING of the bytes as they are: a MAC address, binary data. The bytes are copied into the value, so any
contiguous memory passes, an array on the stack among it.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the bytes |

## Return value

The value.

## Complexity

Linear in the bytes: one copy.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    vector<byte> mac = {byte(0x02), byte(0x00), byte(0x5e), byte(0x10), byte(0x00), byte(0x01)};
    println("{}", net::snmp::value::octets(mac).to_string());
}
```

Output:

```text
Hex-STRING: 02 00 5E 10 00 01
```

## See also

- [type](type.md)
- [to_string](to_string.md)
- [value](README.md)
