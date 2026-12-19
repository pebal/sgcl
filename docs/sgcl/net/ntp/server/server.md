[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [server](README.md)

# sgcl::net::ntp::server::server

```cpp
server();                       // (1)
server(const server& other);    // (2)
```

1. A server with no socket yet, stratum 10, reference `"LOCL"`, answering from the system's clock.
2. The same server: a copy shares its sockets and counts.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the server to share |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::server srv;
    println("{} {} {}", srv.stratum, srv.reference_id, srv.answered());
}
```

Output:

```text
10 LOCL 0
```

## See also

- [serve, async_serve](serve.md)
- [server](README.md)
