[sgcl](../README.md) › [net](README.md) › [simulated_network](simulated_network/README.md) › options

# sgcl::net::simulated_network::options

```cpp
#include <sgcl/net/simulated_network.h>   // or <sgcl/net.h>

namespace sgcl::net {
    class simulated_network {
    public:
        struct options {
            uint64_t seed = 1;
            link default_link;
            size_t buffer = 256 * 1024;
            duration connect_timeout = 75 * second;
        };
    };
}
```

`sgcl::net::simulated_network::options` is what a [simulated network](simulated_network/README.md) is made with: the
seed of its draws, the conditions of the paths no [set_link](simulated_network/set_link.md) sets, how much a
connection holds unread, and how long a connect waits across a partition or for a full backlog. A plain struct, its
fields set by name; the [constructor](simulated_network/simulated_network.md) without it takes its defaults.

## Member objects

| Member | Description |
|---|---|
| `seed` | the seed of every draw (loss, duplication, reordering, jitter): another seed, another run of the same conditions; 1 by default |
| `default_link` | the [link](simulated_network-link.md) of every path between two hosts that set_link does not set; no delay, no loss by default |
| `buffer` | the bytes a connection's direction holds written and not read before a write waits, as a socket's buffer; the bytes a UDP socket's queue holds before what comes is lost; 256 KB by default |
| `connect_timeout` | how long a connect across a cut waits for the heal, or sends its SYN again to a full backlog, before it fails with `ETIMEDOUT`; 75 s by default, macOS's |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

uint64_t lost_with(uint64_t seed) {
    net::simulated_network::options o;
    o.seed = seed;
    o.default_link.loss = 0.5;
    net::simulated_network sim(o);
    sim.install();
    auto server = sim.add_host("server");
    net::udp::socket there = server.run(net::udp::async_bind(":9")).wait();
    net::udp::socket here = net::udp::connect("server:9");
    for (int i : range(100)) {
        here.send(string("datagram").as_span());
    }
    return sim.get_statistics().lost;
}

int main() {
    println("seed 1: {} lost", lost_with(1));
    println("seed 2: {} lost", lost_with(2));
    println("seed 1: {} lost", lost_with(1));
}
```

Output:

```text
seed 1: 52 lost
seed 2: 48 lost
seed 1: 52 lost
```

## See also

- [link](simulated_network-link.md): a path's conditions
- [(constructor)](simulated_network/simulated_network.md): a network made with them
- [sgcl::net::simulated_network](simulated_network/README.md)
