[sgcl](../README.md) › [net](README.md) › [simulated_network](simulated_network/README.md) › statistics

# sgcl::net::simulated_network::statistics

```cpp
#include <sgcl/net/simulated_network.h>   // or <sgcl/net.h>

namespace sgcl::net {
    class simulated_network {
    public:
        struct statistics {
            uint64_t connections = 0;
            uint64_t refused = 0;
            uint64_t bytes = 0;
            uint64_t datagrams = 0;
            uint64_t lost = 0;
            uint64_t duplicated = 0;
            uint64_t reordered = 0;
        };
    };
}
```

`sgcl::net::simulated_network::statistics` is the counts of what went through a
[simulated network](simulated_network/README.md) since it was made, what
[get_statistics](simulated_network/get_statistics.md) returns: a plain struct, its fields read together under the
network's lock. A test checks with them that its conditions took effect: that a share of its datagrams was lost, that
a connect was refused.

## Member objects

| Member | Description |
|---|---|
| `connections` | the connections made: a connect a listener took |
| `refused` | the connects refused: no listener at the port (a full backlog drops the SYN and is not counted) |
| `bytes` | the bytes written to the network's connections |
| `datagrams` | the datagrams sent, one for each socket a datagram to a group reaches |
| `lost` | the datagrams lost: by the link's loss, across a cut, to a port no socket holds, into a full queue |
| `duplicated` | the datagrams delivered a second time |
| `reordered` | the datagrams held back by the link's reordering |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::simulated_network sim;
    sim.install();
    auto web = sim.add_host("web");
    net::listener l = web.run(net::tcp::async_listen(":80")).wait();
    auto ok = net::tcp::connect("web:80");
    auto no = net::tcp::connect("web:81");
    println("{}", no.error().code() == std::errc::connection_refused);
    auto st = sim.get_statistics();
    println("{} made, {} refused", st.connections, st.refused);
}
```

Output:

```text
true
1 made, 1 refused
```

## See also

- [get_statistics](simulated_network/get_statistics.md): the counts read
- [sgcl::net::simulated_network](simulated_network/README.md)
