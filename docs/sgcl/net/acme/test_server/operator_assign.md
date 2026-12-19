[sgcl](../../../README.md) › [net](../../README.md) › [acme](../README.md) › [test_server](README.md)

# sgcl::net::acme::test_server::operator=

```cpp
test_server& operator=(test_server&& other) noexcept;    // (1)
test_server& operator=(const test_server&) = delete;     // (2)
```

1. The server this object held stopped, as by [close](close.md), and the server of `other` taken over: `other` is left
   as a closed server with nothing in it (an empty [directory_url](directory_url.md), its [close](close.md) nothing,
   [fail_next](fail_next.md) and [set_renewal_window](set_renewal_window.md) throwing `invalid_argument`), and may be
   assigned a live server again. An assignment of an object to itself does nothing.
2. Not copied: the object is the server, stopped once.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the server to take |

## Return value

`*this`.

## Complexity

Linear in the connections open of the server stopped.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/acme.h>

using namespace sgcl;

int main() {
    net::acme::test_server ca;
    net::acme::test_server other;
    string url = other.directory_url();
    ca = std::move(other);
    println("{} {} {}", ca.directory_url() == url, other.directory_url().empty(), other.orders());
    try {
        other.fail_next(net::acme::errc::bad_nonce);
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true true 0
acme::test_server: moved from
```

## See also

- [(constructor)](test_server.md): a server taken over at its making
- [sgcl::net::acme::test_server](README.md)
