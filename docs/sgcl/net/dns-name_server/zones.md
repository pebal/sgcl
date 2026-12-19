[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::zones

```cpp
vector<dns::zone> zones() const;
```

Every zone of the server and every view with data, by origin.

## Parameters

None.

## Return value

The zones.

## Complexity

Linear in the zones.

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
    ns.put_zone(net::dns::zone("a.test.", {}));
    ns.put_zone(net::dns::zone("b.test.", {}));
    for (auto& z : ns.zones()) {
        println("{}", z.origin());
    }
}
```

Output:

```text
a.test.
b.test.
```

## See also

- [find_zone](find_zone.md)
- [sgcl::net::dns::name_server](README.md)
