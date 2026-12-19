[sgcl](../../README.md) › [net](../README.md)

# sgcl::net::ip_set

```cpp
#include <sgcl/net/ip_set.h>   // or <sgcl/net.h>

namespace sgcl::net {
    class ip_set;
}
```

`sgcl::net::ip_set` is a set of IP addresses held as networks, Go's `netipx.IPSet`: an allow or deny list (the
trusted proxies of a server, the clients of a SOCKS5 proxy), networks added and removed, an address or a whole
network looked up in at most 32 or 128 steps whatever the number of networks held — a binary trie of the
addresses' bits, one for each family. It is kept in its fewest networks: two halves added are their parent, a part
removed from a network leaves the networks around it. Go's standard library has none; netipx builds an immutable set
of sorted ranges, searched in logarithmic time.

## Rules

- An IPv4-mapped address is looked up as its IPv4 address, and a zone is ignored, so that the address of a connection
  is found whatever socket accepted it. An IPv4-mapped network of 96 bits or more is its IPv4 network
  (`::ffff:10.0.0.0/104` is `10.0.0.0/8`), so that a list written in that form holds the addresses it names; a
  shorter one is an IPv6 network. Among the IPv6 networks, `::ffff:0:0/96` (IPv4's `0.0.0.0/0`) counts as neither
  held nor free: `::fffe:0:0/95` is held when its other half, `::fffe:0:0/96`, is, and never lists the mapped half
  as a network of its own. So a part removed and added back gives the set back, two sets of the same addresses are
  equal across that range, and the set's list and text read back as the set; `::fffe:0:0/96` added alone is listed
  as `::fffe:0:0/95`, which holds the same addresses by this rule, and `::/0` less `::fffe:0:0/96` is 95 networks.
- A value: a copy is another set, and two sets are equal when they hold the same addresses. It holds no tracked
  word.
- A set read by several threads at once is safe; a write beside a read is not, as for a vector.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](ip_set.md) | the empty set, or one of networks, or of a text |
| [parse](parse.md) | a set of a text: networks and addresses parted by commas or blanks |
| [add](add.md) | a network or an address in |
| [remove](remove.md) | a network or an address out |
| [clear](clear.md) | every address out |
| [contains](contains.md) | whether an address, or every address of a network, is in |
| [overlaps](overlaps.md) | whether an address of a network is in |
| [empty](empty.md) | whether no address is in |
| [networks](networks.md) | the fewest networks that hold the set |
| [to_string](to_string.md) | the networks as text |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two sets hold the same addresses |

## Complexity

A lookup, an addition or a removal takes 32 steps at most for IPv4, 128 for IPv6; the memory is a node per bit of
the networks' prefixes not shared with another.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set denied("10.0.0.0/8, 2001:db8::/32");
    denied.remove(net::ip_network("10.10.0.0/16"));  // the office's own
    for (const char* who : {"10.1.2.3", "10.10.0.7", "2001:db8::1", "192.0.2.1"}) {
        println("{}: {}", who, denied.contains(net::ip_address(who)) ? "denied" : "let in");
    }
}
```

Output:

```text
10.1.2.3: denied
10.10.0.7: let in
2001:db8::1: denied
192.0.2.1: let in
```

## See also

- [prefix_map](../prefix_map/README.md): networks with values, looked up by the longest prefix
- [ip_network](../ip_network/README.md)
- [proxy_protocol::options](../proxy_protocol/options.md), [socks5::server](../socks5-server/README.md): sets of
  trusted sources and clients
