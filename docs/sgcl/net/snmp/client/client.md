[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::client

```cpp
client() noexcept;                 // (1)
client(const client&) noexcept;    // (2), implicitly declared
```

1. No client: `operator bool` is false and `==` compares; every other operation throws `std::logic_error`, an async
   form at the call, before its task is made.
2. The same client: a copy of the handle.

A client is made by [connect](connect.md).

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
    net::snmp::client none;
    println("{}", bool(none));
}
```

Output:

```text
false
```

## See also

- [connect, async_connect](connect.md)
- [client](README.md)
