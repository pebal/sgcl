[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::serving_engine_id

```cpp
vector<byte> serving_engine_id() const;
```

The engine id the agent serves under: `engine_id` when the program set one, else the one made at construction.

## Parameters

None.

## Return value

The engine id.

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
    a.engine_id = {byte(0x80), byte(0), byte(0), byte(0), byte(4), byte('l'), byte('a'), byte('b')};
    println("{}", a.serving_engine_id().size());
}
```

Output:

```text
8
```

## See also

- [client::engine_id](../client/engine_id.md)
- [agent](README.md)
