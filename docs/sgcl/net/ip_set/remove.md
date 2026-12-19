[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::remove

```cpp
void remove(const ip_network& n);    // (1)
void remove(const ip_address& a);    // (2)
```

1. The addresses of the network `n` out: a network held around it is split, and the parts around `n` stay, but for
   `::ffff:0:0/96`, IPv4's, which counts as neither held nor free among the IPv6 networks: `::fffe:0:0/95` split
   leaves its other half alone, and that half added back is the /95 again ([Rules](README.md#rules)).
2. The address `a` out, as (1) with a network of 32 or 128 bits.
- (1–2) An empty network or address, or one not held, removes nothing.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the network |
| `a` | the address |

## Return value

None.

## Complexity

In 32 or 128 steps at most, and the nodes given back.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set s("10.0.0.0/8");
    s.remove(net::ip_network("10.128.0.0/9"));
    s.remove(net::ip_network("10.64.0.0/10"));
    println("{}", s.to_string());
    println("{} {}", s.contains(net::ip_address("10.1.2.3")), s.contains(net::ip_address("10.200.0.1")));
    net::ip_set all("::/0");
    all.remove(net::ip_network("::fffe:0:0/96"));
    println("{}", all.networks().size());
    all.add(net::ip_network("::fffe:0:0/96"));
    println("{} {}", all.to_string(), all == net::ip_set("::/0"));
}
```

Output:

```text
10.0.0.0/10
true false
95
::/0 true
```

## See also

- [add](add.md)
- [ip_set](README.md)
