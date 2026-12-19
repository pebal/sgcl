[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::partition_one_way

```cpp
void partition_one_way(const host& from, const host& to);
```

Cuts the path from `from` to `to`, and that one alone: what `to` sends to `from` arrives as before. An asymmetric
partition, a firewall's rule gone wrong or a link that fails one way, under which a connect waits (its first packet
does not arrive, or its answer does not), a connection's bytes one way wait and the other way flow, and the datagrams
of one way are lost. What a cut does is as for [partition](partition.md). Both hosts must be of this network.

## Parameters

| Parameter | Description |
|---|---|
| `from` | the host whose sending is cut |
| `to` | the host it no longer reaches |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when a host is empty (default-constructed).
- `std::invalid_argument` when a host is of another network.

Nothing is changed then.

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
    net::udp::socket there = server.run(net::udp::async_bind(":9")).wait();
    net::udp::socket here = net::udp::connect("server:9");
    sim.partition_one_way(sim.main_host(), server);

    vector<byte> room(64);
    here.send(string("ping").as_span());
    there.set_read_deadline(sgcl::clock::now() + 50ms);
    auto got = there.receive_from(room);
    println("to the server: {}", got ? "delivered" : "lost");

    there.send_to(string("pong").as_span(), here.local_endpoint());
    println("to the main host: {} bytes", here.receive(room).value());
}
```

Output:

```text
to the server: lost
to the main host: 4 bytes
```

## See also

- [partition](partition.md): both ways
- [heal](heal.md): the cut undone
- [sgcl::net::simulated_network](README.md)
