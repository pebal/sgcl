[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [value](README.md)

# sgcl::net::snmp::value::to_string

```cpp
string to_string() const;
```

The value as net-snmp's tools write it: `"INTEGER: 5"`, `"STRING: \"eth0\""` (`"Hex-STRING: 01 FF"` for bytes that are
not printable), `"Timeticks: (4711) 0:00:47.11"`, `"Counter64: 7"`, the exceptions' sentences.

## Parameters

None.

## Return value

The text.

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
    println("{}", net::snmp::value::octets(vector<byte>{byte(1), byte(255)}).to_string());
    println("{}", net::snmp::value::exception(net::snmp::type::no_such_instance).to_string());
}
```

Output:

```text
Hex-STRING: 01 FF
No Such Instance currently exists at this OID
```

## See also

- [type](type.md)
- [value](README.md)
