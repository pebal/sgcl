[sgcl](../../README.md) › [net](../README.md) › [proxy_protocol](README.md)

# sgcl::net::proxy_protocol::version

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    enum class version : uint8_t {
        v1 = 1,
        v2 = 2
    };
}
```

The two forms of a [header](header/README.md). A listener reads either; a header is written in its own.

| Value | Description |
|---|---|
| `v1` | a line of text: `PROXY TCP4 203.0.113.7 192.0.2.1 51000 443\r\n`, at most 107 bytes, no TLVs |
| `v2` | a binary block: a 12-byte signature, the command, the family, the addresses, the TLVs |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::header h;
    h.source = net::endpoint("203.0.113.7:51000");
    h.destination = net::endpoint("192.0.2.1:443");
    println("{}", h.to_bytes().size());
    h.version = net::proxy_protocol::version::v1;
    println("{}", h.to_bytes().size());
}
```

Output:

```text
28
44
```

## See also

- [header](header/README.md)
- [proxy_protocol](README.md)
