[sgcl](../../README.md) › [net](../README.md) › [udp](../udp/README.md) › [socket](README.md)

# sgcl::net::udp::socket::is_closed

```cpp
bool is_closed() const;
```

Checks whether the socket was closed, by [close](close.md) on this handle or on any copy.

## Parameters

None.

## Return value

`true` after `close`, `false` before it.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::udp::socket s = net::udp::bind("127.0.0.1:0");
    println("{}", s.is_closed());
    if (auto done = s.close(); !done) println("{}", done.error().message());
    println("{}", s.is_closed());
}
```

Output:

```text
false
true
```

## See also

- [close](close.md): closes the socket
- [sgcl::net::udp::socket](README.md)
