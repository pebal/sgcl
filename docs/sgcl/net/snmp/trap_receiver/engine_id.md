[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::engine_id

```cpp
vector<byte> engine_id() const;
```

The receiver's engine id (v3): the one informs are sent to, `receiver_options::engine_id` or a random one.

## Parameters

None.

## Return value

The engine id.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0").value();
    println("{}", rx.engine_id().empty());
    rx.close();
}
```

Output:

```text
false
```

## See also

- [receiver_options](../receiver_options.md)
- [trap_receiver](README.md)
