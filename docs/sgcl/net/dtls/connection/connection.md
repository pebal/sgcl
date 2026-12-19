[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::connection

```cpp
connection() noexcept;                     // (1)
connection(const connection&) noexcept;    // (2), implicitly declared
```

1. A handle that holds no association: `!c`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a connection by an assignment.
2. The same association as `other`: a copy of the handle, one word.

An association is made by [connect](../connect.md), [client](../client.md) and
[listener::accept](../listener/accept.md).

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dtls::connection none;
    println("{}", bool(none));
}
```

Output:

```text
false
```

## See also

- [connect, async_connect](../connect.md)
- [connection](README.md)
