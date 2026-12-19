[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::type

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    enum class type : uint8_t {
        integer,
        octet_string,
        null,
        object_identifier,
        ip_address,
        counter32,
        gauge32,
        timeticks,
        opaque,
        counter64,
        no_such_object,
        no_such_instance,
        end_of_mib_view
    };
}
```

The types of SMIv2's values (RFC 2578, RFC 3416 §3) a [value](value/README.md) holds, and the three exceptions an
agent answers a name with.

| Value | Description |
|---|---|
| `integer` | INTEGER, Integer32: a signed 32-bit number |
| `octet_string` | OCTET STRING: bytes, often text (DisplayString) |
| `null` | NULL: the value of a binding asked for |
| `object_identifier` | OBJECT IDENTIFIER |
| `ip_address` | IpAddress: an IPv4 address |
| `counter32` | Counter32: a counter that wraps at 2^32 |
| `gauge32` | Gauge32, Unsigned32: an unsigned 32-bit number that goes up and down |
| `timeticks` | TimeTicks: hundredths of a second |
| `opaque` | Opaque: bytes of a BER encoding |
| `counter64` | Counter64: a counter that wraps at 2^64 |
| `no_such_object` | noSuchObject: no such variable on the agent |
| `no_such_instance` | noSuchInstance: no such instance of the variable |
| `end_of_mib_view` | endOfMibView: nothing after the name asked |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{}", net::snmp::value::gauge32(7).type() == net::snmp::type::gauge32);
}
```

Output:

```text
true
```

## See also

- [value](value/README.md)
- [snmp](README.md)
