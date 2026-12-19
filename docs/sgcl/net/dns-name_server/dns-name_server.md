[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::name_server

```cpp
name_server();                                      // (1)
name_server(const name_server& other) = default;    // (2)
```

1. A server: no zones, no blocklist, an empty cache, its fields at their defaults; it serves nothing until a
   [serve](serve.md) is called.
2. A copy: the same server (the fields copied, the state shared).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle copied |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    net::dns::name_server same = ns;
    println("{} {}", ns.zones().size(), same == ns);
}
```

Output:

```text
0 true
```

## See also

- [sgcl::net::dns::name_server](README.md)
