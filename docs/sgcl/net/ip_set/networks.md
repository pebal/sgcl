[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::networks

```cpp
vector<ip_network> networks() const;
```

The fewest networks that hold the set's addresses: IPv4 first, then IPv6, each family by address. `::ffff:0:0/96`
counts as neither held nor free among the IPv6 networks, so `::fffe:0:0/96` alone is listed as `::fffe:0:0/95`
([Rules](README.md#rules)).

## Parameters

None.

## Return value

The networks; empty for the empty set.

## Complexity

Linear in the nodes held.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set s("192.0.2.0/25, 192.0.2.128/25, 10.0.0.1, 2001:db8::/48");
    for (auto& n : s.networks()) {
        println("{}", n);
    }
    net::ip_set half("::fffe:0:0/96");
    println("{} {}", half.networks().size(), half.networks()[0]);
}
```

Output:

```text
10.0.0.1/32
192.0.2.0/24
2001:db8::/48
1 ::fffe:0:0/95
```

## See also

- [to_string](to_string.md)
- [ip_set](README.md)
