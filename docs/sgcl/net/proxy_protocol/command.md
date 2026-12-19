[sgcl](../../README.md) › [net](../README.md) › [proxy_protocol](README.md)

# sgcl::net::proxy_protocol::command

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    enum class command : uint8_t {
        local,
        proxy
    };
}
```

What a [header](header/README.md) says of the connection.

| Value | Description |
|---|---|
| `local` | the balancer's own connection (a health check): its addresses are not a client's, and the socket's stand; v2's LOCAL, v1's `UNKNOWN` |
| `proxy` | a client's connection passed on: the header's addresses are the client's and the one it connected to |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::listener incoming = net::proxy_protocol::listen("127.0.0.1:0");
    net::connection c = net::tcp::connect(incoming.local_endpoint());
    c.write("PROXY UNKNOWN\r\n");
    net::connection s = incoming.accept();
    auto h = net::proxy_protocol::header_of(s);
    println("{}", h->command == net::proxy_protocol::command::local);
    println("{}", s.remote_endpoint() == c.local_endpoint());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
true
```

## See also

- [header](header/README.md)
- [proxy_protocol](README.md)
