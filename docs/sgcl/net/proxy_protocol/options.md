[sgcl](../../README.md) › [net](../README.md) › [proxy_protocol](README.md)

# sgcl::net::proxy_protocol::options

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    struct options {
        ip_set trusted;
        bool required = true;
        duration header_timeout = std::chrono::seconds(5);
        size_t max_pending = 1024;
    };
}
```

`sgcl::net::proxy_protocol::options` is what a [listener](listen.md) takes from whom.

## Member objects

| Member | Description |
|---|---|
| `trusted` | the networks whose connections' headers are read ([ip_set](../ip_set/README.md)); empty by default: every source. A connection from any other is handed out as it came; one from no IP address (a unix socket) is read. Empty, any client that reaches the port names the address it pleases: only the balancers may reach it then (a firewall, a private network) |
| `required` | a trusted connection without a header is closed; true by default; false: handed out as it came, its bytes untouched. False needs `trusted`: with every source trusted, every client could name its own address while an ordinary one still works, so [listen](listen.md) refuses it (`std::errc::invalid_argument`), but over a unix socket, where `trusted` has no say |
| `header_timeout` | the whole header, from the accept; 5 s by default |
| `max_pending` | the connections taken from the listener inside and not yet handed out (their headers being read, each up to `header_timeout`, or waiting for `accept`); past it the listener takes no more until one leaves, and the kernel's backlog holds the rest, as it does for a slow server; 1024 by default; zero: none |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::options o;
    o.trusted = net::ip_set("10.0.0.0/8");  // the balancers; this client is not one
    net::listener incoming = net::proxy_protocol::listen("127.0.0.1:0", o);
    net::connection c = net::tcp::connect(incoming.local_endpoint());
    c.write("PROXY TCP4 203.0.113.7 192.0.2.1 51000 443\r\n");
    net::connection s = incoming.accept();
    println("{}", s.remote_endpoint() == c.local_endpoint());
    println("{}", **s.read_line());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
PROXY TCP4 203.0.113.7 192.0.2.1 51000 443
```

## See also

- [listen, async_listen](listen.md)
- [proxy_protocol](README.md)
