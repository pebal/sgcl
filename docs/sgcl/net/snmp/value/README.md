[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md)

# sgcl::net::snmp::value

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    class value;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::value` is the value of a variable binding: an immutable value of any of SMIv2's
[types](../type.md), or one of the exceptions an agent answers a name with. The numbers are kept in a word, the
strings, the opaque bytes, the address and the OID's encoding in a vector of their own. Made by the static functions,
one per type; read by the `as_` functions, each `nullopt` (or empty) for a value of another type; written as net-snmp
writes it by [to_string](to_string.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](value.md) | NULL, or a copy |
| `operator=` | another value |
| [integer](integer.md) | an INTEGER (static) |
| [octets](octets.md) | an OCTET STRING of bytes (static) |
| [text](text.md) | an OCTET STRING of a text's bytes (static) |
| [object_id](object_id.md) | an OBJECT IDENTIFIER (static) |
| [ip](ip.md) | an IpAddress (static) |
| [counter32](counter32.md) | a Counter32 (static) |
| [gauge32](gauge32.md) | a Gauge32, an Unsigned32 (static) |
| [timeticks](timeticks.md) | a TimeTicks (static) |
| [counter64](counter64.md) | a Counter64 (static) |
| [opaque](opaque.md) | an Opaque (static) |
| [exception](exception.md) | noSuchObject, noSuchInstance, endOfMibView (static) |
| [type](type.md) | the value's type |
| [is_exception](is_exception.md) | whether it is one of the exceptions |
| [as_int](as_int.md) | a number as a signed one |
| [as_unsigned](as_unsigned.md) | a number as an unsigned one |
| [as_text](as_text.md) | an OCTET STRING's bytes as a string |
| [as_bytes](as_bytes.md) | an OCTET STRING's or an Opaque's bytes |
| [as_oid](as_oid.md) | an OBJECT IDENTIFIER |
| [as_ip](as_ip.md) | an IpAddress |
| [to_string](to_string.md) | net-snmp's text of it |
| [operator==](operator_cmp.md) | whether two values are equal |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    for (auto v : {net::snmp::value::integer(-3), net::snmp::value::counter64(1),
                   net::snmp::value::text("eth0")}) {
        println("{}", v.to_string());
    }
}
```

Output:

```text
INTEGER: -3
Counter64: 1
STRING: "eth0"
```

## See also

- [variable](../variable.md): a name and its value
- [type](../type.md)
- [snmp](../README.md)
