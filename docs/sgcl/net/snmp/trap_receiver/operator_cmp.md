[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::operator==

```cpp
friend bool operator==(const trap_receiver& a, const trap_receiver& b) noexcept;
```

Whether `a` and `b` are the same receiver: copies of one handle. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same receiver.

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
    net::snmp::trap_receiver same = rx;
    println("{} {}", same == rx, net::snmp::trap_receiver() == rx);
    rx.close();
}
```

Output:

```text
true false
```

## See also

- [operator bool](operator_bool.md)
- [trap_receiver](README.md)
