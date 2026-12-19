[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [listener](README.md)

# sgcl::net::dtls::listener::listener

```cpp
listener() noexcept;                   // (1)
listener(const listener&) noexcept;    // (2), implicitly declared
```

1. A handle that holds no listener: `!l`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a listener by an assignment.
2. The same listener as `other`: a copy of the handle, one word.

A listener is made by [listen](../listen.md).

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
    net::dtls::listener none;
    println("{}", bool(none));
}
```

Output:

```text
false
```

## See also

- [listen, async_listen](../listen.md)
- [listener](README.md)
