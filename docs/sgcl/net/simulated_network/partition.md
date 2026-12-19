[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::partition

```cpp
void partition(const host& a, const host& b);
```

Cuts the paths between `a` and `b`, both ways. What is sent across the cut from then on does not arrive while it
lasts: the bytes of a connection wait, in order, and leave when the cut [heals](heal.md); a connect waits for the
heal (and fails with `ETIMEDOUT` after the options' `connect_timeout`, `ECANCELED` on its stop); a datagram is lost.
What was on its way when the cut came arrives. The connections stay open: a reader waits, as for a peer that says
nothing, until its deadline, as across a real partition TCP retransmits until the network comes back. A host is never
cut from itself. Both hosts must be of this network.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the two hosts |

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
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<string> first_line(net::listener l) {
    auto c = co_await l.async_accept();
    auto line = co_await c->async_read_line();
    co_return **line;
}

async::task<> scenario(net::simulated_network& sim, net::simulated_network::host server,
                       net::listener l) {
    auto reader = async::spawn(server.run(first_line(l)));
    auto c = co_await net::tcp::async_connect("server:7");
    time_point start = sgcl::clock::now();
    sim.partition(sim.main_host(), server);
    co_await c->async_write("hello\n");
    co_await async::sleep(5s);
    println("after 5s: {}", reader.done());
    sim.heal();
    string line = co_await reader;
    println("{} after {}", line, duration(sgcl::clock::now() - start).to_string());
}

int main() {
    async::manual_clock clock;
    clock.install();
    net::simulated_network sim;
    sim.install();
    auto server = sim.add_host("server");
    net::listener l = server.run(net::tcp::async_listen(":7")).wait();
    clock.run(scenario(sim, server, l));
}
```

Output:

```text
after 5s: false
hello after 5s
```

## See also

- [partition_one_way](partition_one_way.md): one way only
- [isolate](isolate.md): a host cut from every other
- [heal](heal.md): the cuts undone
- [sgcl::net::simulated_network](README.md)
