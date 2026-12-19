[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::local_endpoint

```cpp
endpoint local_endpoint() const;
```

The address and port the receiver is bound to: the port the system chose for `":0"`.

## Parameters

None.

## Return value

The [endpoint](../../endpoint/README.md).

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
    println("{}", rx.local_endpoint().address());
    rx.close();
}
```

Output:

```text
127.0.0.1
```

## See also

- [listen, async_listen](listen.md)
- [trap_receiver](README.md)
