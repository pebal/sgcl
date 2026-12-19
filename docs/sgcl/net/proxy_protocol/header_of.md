[sgcl](../../README.md) › [net](../README.md) › [proxy_protocol](README.md)

# sgcl::net::proxy_protocol::header_of

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    optional<header> header_of(const net::connection& c);
}
```

The header the connection came with, read by a [listener](listen.md) of the protocol: its version, its command,
its addresses and its TLVs. A copy; over TLS, the header of the connection under it.

## Parameters

| Parameter | Description |
|---|---|
| `c` | a connection, not empty |

## Return value

The header; `nullopt` for a connection without one (from a source not trusted, without a header that was not
required, or of any other listener).

## Complexity

Linear in the header's TLVs.

## Exceptions

`std::logic_error` when `c` is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::listener incoming = net::proxy_protocol::listen("127.0.0.1:0");
    net::proxy_protocol::header h;
    h.source = net::endpoint("203.0.113.7:51000");
    h.destination = net::endpoint("192.0.2.1:443");
    h.tlvs = {{net::proxy_protocol::tlv_type::authority, "example.com"}};
    net::connection c = net::proxy_protocol::connect(incoming.local_endpoint().to_string(), h);
    net::connection s = incoming.accept();
    auto got = net::proxy_protocol::header_of(s);
    println("{} {}", got->source, *got->authority());
    println("{}", net::proxy_protocol::header_of(c).has_value());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
203.0.113.7:51000 example.com
false
```

## See also

- [header](header/README.md)
- [listen, async_listen](listen.md)
- [proxy_protocol](README.md)
