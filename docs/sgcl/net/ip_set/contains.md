[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::contains

```cpp
bool contains(const ip_address& a) const noexcept;    // (1)
bool contains(const ip_network& n) const noexcept;    // (2)
```

1. Whether the address `a` is in the set: an IPv4-mapped address looked up as its IPv4 address, a zone ignored,
   unlike [ip_network::contains](../ip_network/contains.md), so that the address of a connection is found whatever
   socket accepted it.
2. Whether every address of the network `n` is in the set.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the address |
| `n` | the network |

## Return value

`true` when it is; `false` otherwise, and for an empty address or network.

## Complexity

In 32 or 128 steps at most, whatever the number of networks.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set trusted("10.0.0.0/8, fe80::/10");
    println("{}", trusted.contains(net::ip_address("10.9.8.7")));
    println("{}", trusted.contains(net::ip_address("::ffff:10.9.8.7")));
    println("{}", trusted.contains(net::ip_address("fe80::1%en0")));
    println("{} {}", trusted.contains(net::ip_network("10.1.0.0/16")), trusted.contains(net::ip_network("0.0.0.0/0")));
}
```

Output:

```text
true
true
true
true false
```

## See also

- [overlaps](overlaps.md)
- [ip_set](README.md)
