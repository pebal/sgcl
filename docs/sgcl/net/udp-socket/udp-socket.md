[sgcl](../../README.md) › [net](../README.md) › [udp](../udp/README.md) › [socket](README.md)

# sgcl::net::udp::socket::socket

```cpp
socket() noexcept = default;             // (1)
socket(const socket& other) noexcept;    // (2), implicitly declared
socket(socket&& other) noexcept;         // (3), implicitly declared
```

1. A handle that holds no socket: `!s`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a socket by an assignment.
2. A handle of the same socket as `other`: one descriptor, one deadline per direction, shared.
3. The same; `other` keeps holding it, a move of the word being a copy.

A socket with a descriptor is made by [udp::bind](../udp/bind.md) and [udp::connect](../udp/connect.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle whose socket this one shares |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::udp::socket none;
    println("{}", static_cast<bool>(none));

    net::udp::socket s = net::udp::bind("127.0.0.1:0");
    net::udp::socket same = s;
    if (auto done = same.close(); !done) println("{}", done.error().message());
    println("{} {}", s.is_closed(), same == s);
}
```

Output:

```text
false
true true
```

## See also

- [operator bool](operator_bool.md): whether the handle holds a socket
- [operator==](operator_cmp.md): whether two handles are the same socket
- [sgcl::net::udp::socket](README.md)
