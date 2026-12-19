[sgcl](../../README.md) › [net](../README.md)

# sgcl::net::prefix_map\<T\>

```cpp
#include <sgcl/net/ip_set.h>   // or <sgcl/net.h>

namespace sgcl::net {
    template<class T>
    class prefix_map;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::prefix_map<T>` is a map from IP networks to values with a lookup by the longest prefix: the value of
the most specific network that holds an address — a routing table, a GeoIP table, rules by network with
exceptions inside them. Go's `bart.Table`, outside Go's standard library. A lookup walks at most 32 or 128 nodes of a
binary trie of the networks' bits, whatever the number of entries.

## Rules

- A network is a key as masked (`10.1.2.3/8` is `10.0.0.0/8`); an empty network is no key.
- An IPv4-mapped address is looked up as its IPv4 address and a zone is ignored; an IPv4-mapped network of 96 bits
  or more is the key of its IPv4 network (`::ffff:10.0.0.0/104` is `10.0.0.0/8`), a shorter one an IPv6 key.
- A value, as `std::map` is: a copy copies the values. A pointer from [find](find.md) or [lookup](lookup.md) is good
  until the map changes.
- A map read by several threads at once is safe; a write beside a read is not.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | the value: default-constructible and movable |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](prefix_map.md) | the empty map, or one of entries |
| `operator=` | the entries of another map, copied |

#### Lookup

| Function | Description |
|---|---|
| [lookup](lookup.md) | the value of the longest network that holds an address |
| [lookup_prefix](lookup_prefix.md) | that network and its value |
| [contains](contains.md) | whether a network holds an address |
| [find](find.md) | the value of a network itself |
| [entries](entries.md) | every entry, in order |

#### Capacity

| Function | Description |
|---|---|
| [size](size.md) | the number of entries |
| [empty](empty.md) | whether there is none |

#### Modifiers

| Function | Description |
|---|---|
| [insert_or_assign](insert_or_assign.md) | a network's value set |
| [erase](erase.md) | a network's entry out |
| [clear](clear.md) | every entry out |

## Complexity

A lookup, an insertion or an erasure takes 32 steps at most for IPv4, 128 for IPv6.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<string> routes;
    routes.insert_or_assign(net::ip_network("0.0.0.0/0"), "default via 192.0.2.1");
    routes.insert_or_assign(net::ip_network("10.0.0.0/8"), "via the VPN");
    routes.insert_or_assign(net::ip_network("10.99.0.0/16"), "direct");
    for (const char* to : {"10.99.1.2", "10.1.1.1", "203.0.113.9"}) {
        println("{}: {}", to, *routes.lookup(net::ip_address(to)));
    }
}
```

Output:

```text
10.99.1.2: direct
10.1.1.1: via the VPN
203.0.113.9: default via 192.0.2.1
```

## See also

- [ip_set](../ip_set/README.md): networks without values
- [ip_network](../ip_network/README.md)
