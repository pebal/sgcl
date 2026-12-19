[sgcl](../../README.md) › [net](../README.md) › [proxy_protocol](README.md)

# sgcl::net::proxy_protocol::connect, async_connect

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    expected<net::connection, io::error> connect(const string& address, const header& h);    // (1)
    async::task<expected<net::connection, io::error>> async_connect(string address,          // (2)
                                                                    header h) noexcept;
}
```

The balancer's side: a TCP connection to `address`, as [tcp::connect](../tcp/connect.md) makes it, whose first bytes
are the header `h` in its version ([header::to_bytes](header/to_bytes.md)); what the program then writes follows
it.

1. On the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"`, as [tcp::connect](../tcp/connect.md) takes it |
| `h` | the header: the version, the command, the addresses, the TLVs |

## Return value

The connection, the header written. Or the [io::error](../../io/error/README.md) of the connect (`ECONNREFUSED`, a
name not found) or of the write; the connection is then closed.

## Complexity

The connect, and one write of the header.

## Exceptions

- `invalid_argument` when `h` is a v2 header past 65535 bytes of addresses and TLVs, or has a TLV past 65535 bytes.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::listener incoming = net::tcp::listen("127.0.0.1:0");
    net::proxy_protocol::header h;
    h.version = net::proxy_protocol::version::v1;
    h.source = net::endpoint("203.0.113.7:51000");
    h.destination = net::endpoint("192.0.2.1:443");
    net::connection c = net::proxy_protocol::connect(incoming.local_endpoint().to_string(), h);
    net::connection s = incoming.accept();
    println("{}", **s.read_line());
}
```

Output:

```text
PROXY TCP4 203.0.113.7 192.0.2.1 51000 443
```

## See also

- [header](header/README.md)
- [listen, async_listen](listen.md): the other side
- [proxy_protocol](README.md)
