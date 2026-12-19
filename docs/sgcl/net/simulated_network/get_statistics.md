[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::get_statistics

```cpp
statistics get_statistics() const noexcept;
```

Returns the counts of what went through the network since it was made: the connections made and refused, the bytes
written to its connections, the datagrams sent, lost, duplicated and held back
([statistics](../simulated_network-statistics.md)). The counts are read together, under the network's lock.

## Parameters

None.

## Return value

The counts.

## Complexity

Constant.

## Exceptions

None.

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
    sim.set_link(sim.main_host(), server, {.loss = 0.25});
    net::udp::socket there = server.run(net::udp::async_bind(":9")).wait();
    net::udp::socket here = net::udp::connect("server:9");
    for (int i : range(1000)) {
        here.send(string("tick").as_span());
    }
    vector<byte> room(64);
    there.set_read_deadline(sgcl::clock::now() + 50ms);
    int received = 0;
    while (there.receive_from(room)) {
        ++received;
    }
    auto st = sim.get_statistics();
    println("{} sent, {} lost, {} received", st.datagrams, st.lost, received);
}
```

Output:

```text
1000 sent, 254 lost, 746 received
```

## See also

- [statistics](../simulated_network-statistics.md): the counts
- [sgcl::net::simulated_network](README.md)
