[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::trap_receiver

```cpp
trap_receiver() noexcept;                        // (1)
trap_receiver(const trap_receiver&) noexcept;    // (2), implicitly declared
```

1. No receiver: `operator bool` is false and `==` compares; every other operation throws `std::logic_error`, an
   async form at the call, before its task is made.
2. The same receiver: a copy of the handle.

A receiver is made by [listen](listen.md).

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
    println("{}", bool(net::snmp::trap_receiver()));
}
```

Output:

```text
false
```

## See also

- [listen, async_listen](listen.md)
- [trap_receiver](README.md)
