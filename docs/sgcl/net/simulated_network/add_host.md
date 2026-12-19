[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::add_host

```cpp
host add_host(string_view name);                               // (1)
host add_host(string_view name, const ip_address& address);    // (2)
```

Adds a host to the network and returns it.

1. The host takes the next address of `10.0.0.0/16` in order: `10.0.0.2` for the first one added, then `10.0.0.3`,
   and so on (an address another host took is skipped, as are those ending in `.0` and `.255`).
2. The host takes `address`, IPv4 or IPv6 (an IPv4-mapped one as its IPv4 address).

The name is what a lookup of the network finds the host by: [dns::lookup](../dns/lookup.md) of it, a connect to
`"name:port"`, a URL with it. Names are compared without case, and a trailing dot is ignored. The paths from and to the
new host take the [default link](../simulated_network-options.md) until [set_link](set_link.md) sets theirs.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the host's name, not empty, not `localhost`, not another host's |
| `address` | the host's address: not a loopback, unspecified, multicast or zoned one, not another host's |

## Return value

The host.

## Complexity

Linear in the number of hosts.

## Exceptions

- `std::invalid_argument` when the name is empty, `localhost` or another host's, when the address is one a host
  cannot have or another host's, or when (1) finds no address left.

The network is left as it was.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    net::simulated_network sim;
    sim.install();
    auto db = sim.add_host("db");
    auto cache = sim.add_host("cache", net::ip_address("192.168.1.20"));
    println("{} {}", db.name(), db.address());
    println("{} {}", cache.name(), cache.address());
    println("{}", net::dns::lookup("DB.")->front());
    try {
        sim.add_host("Db");
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
db 10.0.0.2
cache 192.168.1.20
10.0.0.2
simulated_network::add_host: the name is empty or taken
```

## See also

- [main_host](main_host.md): the host every network has
- [set_link](set_link.md): the paths between hosts
- [simulated_network::host](../simulated_network-host/README.md)
- [sgcl::net::simulated_network](README.md)
