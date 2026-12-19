[sgcl](../README.md) › [net](README.md) › [simulated_network](simulated_network/README.md) › link

# sgcl::net::simulated_network::link

```cpp
#include <sgcl/net/simulated_network.h>   // or <sgcl/net.h>

namespace sgcl::net {
    class simulated_network {
    public:
        struct link {
            duration latency = duration::zero();
            duration jitter = duration::zero();
            uint64_t bandwidth = 0;
            double loss = 0.0;
            double duplicate = 0.0;
            double reorder = 0.0;
            duration reorder_delay = 10 * millisecond;
        };
    };
}
```

`sgcl::net::simulated_network::link` is the conditions of a path of a [simulated network](simulated_network/README.md),
one direction: what every segment of a connection and every datagram from one host to another goes through. A plain
struct, its fields set by name, `{.latency = 50ms, .loss = 0.01}`; the default is a path without delay or loss. The
network's [options](simulated_network-options.md) hold the one of every path [set_link](simulated_network/set_link.md)
does not set.

A connection is reliable and in order, as TCP is: its segments take the latency, the bandwidth and the jitter, and
never pass one another. Loss, duplication and reordering are the datagrams'. Each draw is a hash of the network's
seed, of the sender and of its count of what it has sent: the same program draws the same.

## Member objects

| Member | Description |
|---|---|
| `latency` | the time from the sending of a segment or a datagram to its arrival, one way; zero by default |
| `jitter` | up to this added to each arrival, uniformly; a connection's segments still arrive in order; zero by default |
| `bandwidth` | bytes a second, shared by everything on the path: a segment or a datagram leaves when the one before has left, and takes its size divided by this to leave; 0, the default, no limit |
| `loss` | the share of datagrams lost, 0 to 1; zero by default |
| `duplicate` | the share of datagrams delivered twice, the second copy with a jitter of its own; zero by default |
| `reorder` | the share of datagrams held back by `reorder_delay`, so that those sent after them pass them; zero by default |
| `reorder_delay` | how long a datagram held back waits; 10 ms by default |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::simulated_network sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.reorder = 0.5});
    net::udp::socket there = server.run(net::udp::async_bind(":9")).wait();
    net::udp::socket here = net::udp::connect("server:9");
    for (int i : range(6)) {
        here.send(to_string(i).as_span());
    }
    vector<byte> room(8);
    for (int i : range(6)) {
        size_t n = there.receive_from(room).value().size;
        print("{} ", string(room.as_slice().first(n)));
    }
    println("({} held back)", sim.get_statistics().reordered);
}
```

Output:

```text
0 1 3 5 2 4 (2 held back)
```

## See also

- [set_link](simulated_network/set_link.md): a path's conditions
- [options](simulated_network-options.md): the default link
- [sgcl::net::simulated_network](simulated_network/README.md)
