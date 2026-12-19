[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::access

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    enum class access : uint8_t { read, write };
}
```

What an [agent](agent/README.md)'s `authorize` is asked for a user and a name: may it read, may it write.

| Value | Description |
|---|---|
| `read` | GET, GETNEXT, GETBULK |
| `write` | SET |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::agent a;
    a.authorize = [](const string& user, const net::snmp::oid& name, net::snmp::access x) {
        return x == net::snmp::access::read || user == "admin";
    };
    println("{}", bool(a.authorize));
}
```

Output:

```text
true
```

## See also

- [agent](agent/README.md)
- [snmp](README.md)
