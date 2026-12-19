[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::agent

```cpp
agent();                // (1)
agent(const agent&);    // (2), implicitly declared
```

1. An agent with an empty MIB but its system group, the snmpEngine group and usmStats, and an engine id made of
   enterprise 67295 (`80 01 06 DF`), format 5 and 8 random bytes.
2. A handle that shares the MIB, the sockets and the counters, with a copy of the fields.

## Parameters

None.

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
    net::snmp::agent a;
    println("{}", a.serving_engine_id().size());
}
```

Output:

```text
13
```

## See also

- [serve, async_serve](serve.md)
- [agent](README.md)
