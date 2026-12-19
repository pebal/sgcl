[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::variable

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    struct variable {
        oid name;
        snmp::value value;

        friend bool operator==(const variable&, const variable&) noexcept = default;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::variable` is a variable binding: a name and its [value](value/README.md), what a GET answers, a
SET takes and a notification carries. Two are equal when their names and values are.

## Member objects

| Member | Description |
|---|---|
| `name` | the variable's OBJECT IDENTIFIER, an instance (`1.3.6.1.2.1.1.5.0`) |
| `value` | its [value](value/README.md); NULL in a request |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::variable v = {net::snmp::oid("1.3.6.1.2.1.1.5.0"),
                             net::snmp::value::text("router-7")};
    println("{} = {}", v.name, v.value.to_string());
}
```

Output:

```text
1.3.6.1.2.1.1.5.0 = STRING: "router-7"
```

## See also

- [value](value/README.md)
- [snmp](README.md)
