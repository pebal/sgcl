[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::find_zone

```cpp
optional<dns::zone> find_zone(string_view origin) const;
```

The version of the origin the server answers from: the view for every client, else its first view. A secondary
without data has none.

## Parameters

| Parameter | Description |
|---|---|
| `origin` | the zone's origin |

## Return value

The zone, or none.

## Complexity

Constant: one probe.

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
    ns.put_zone(net::dns::zone("example.test.", {{.name = "www", .data = "192.0.2.10"}}));
    println("{} {}", ns.find_zone("example.test.")->size(), ns.find_zone("other.test.").has_value());
}
```

Output:

```text
2 false
```

## See also

- [zones](zones.md)
- [sgcl::net::dns::name_server](README.md)
