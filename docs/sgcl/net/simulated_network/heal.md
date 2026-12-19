[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::heal

```cpp
void heal();                                // (1)
void heal(const host& a, const host& b);    // (2)
void heal(const host& h);                   // (3)
```

Undoes cuts: the bytes the cut held leave now, in the order they were written, and arrive a latency later; the
connects waiting go on; datagrams go through again (those sent across the cut stay lost).

1. Every cut of the network: every [partition](partition.md) and [isolation](isolate.md).
2. The cuts between `a` and `b`, both ways, whether made by [partition](partition.md) or
   [partition_one_way](partition_one_way.md); an isolation of either stays.
3. The [isolation](isolate.md) of `h`, and every cut between `h` and another host.

The hosts must be of this network.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the two hosts |
| `h` | the host |

## Return value

None.

## Complexity

Linear in the connections of the network.

## Exceptions

- (2–3) `std::logic_error` when a host is empty (default-constructed).
- (2–3) `std::invalid_argument` when a host is of another network.

Nothing is changed then.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> heal_later(net::simulated_network& sim, net::simulated_network::host h) {
    co_await async::sleep(3s);
    sim.heal(h);
}

int main() {
    async::manual_clock clock;
    clock.install();
    net::simulated_network sim;
    sim.install();
    auto server = sim.add_host("server");
    net::listener l = server.run(net::tcp::async_listen(":7")).wait();
    sim.isolate(server);
    auto healing = async::spawn(heal_later(sim, server));
    time_point start = clock.now();
    auto c = clock.run(net::tcp::async_connect("server:7"));
    println("{} after {}", c->remote_endpoint(), duration(clock.now() - start).to_string());
}
```

Output:

```text
10.0.0.2:7 after 3s
```

## See also

- [partition](partition.md), [partition_one_way](partition_one_way.md), [isolate](isolate.md): the cuts
- [sgcl::net::simulated_network](README.md)
