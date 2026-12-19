[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a receiver: false for a default-constructed one.

## Parameters

None.

## Return value

`true` for a receiver.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0").value();
    println("{} {}", bool(net::snmp::trap_receiver()), bool(rx));
    rx.close();
}
```

Output:

```text
false true
```

## See also

- [(constructor)](trap_receiver.md)
- [trap_receiver](README.md)
